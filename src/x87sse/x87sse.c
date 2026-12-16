/* x87sse: turns the x87 code of a loaded 32-bit module into SSE2 code while it runs.
   MIT licence, see LICENSE. The design is in DESIGN.md, the API in x87sse.h.

   In order: helpers, the instruction decoder, finding the functions, one function's control flow, its x87
   stack depth, the precision of every value, flags and AX, the code writer, and the API. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <string.h>
#include "x87sse.h"

#if defined(_M_X64) || defined(__x86_64__)
#error x87sse is for 32-bit x86 only
#endif

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef int32_t i32;

/* ------------------------------------------------------------------ the decoder's instruction */

enum { C_OTHER, C_JCC, C_JMP, C_JMPI, C_CALL, C_CALLI, C_RET, C_STOP, C_LOOP, C_X87, C_SIMD, C_BAD };
enum { P_66 = 1, P_F2 = 2, P_F3 = 4, P_SEG = 8, P_LOCK = 16 };
enum { F_CF = 1, F_OTHER = 2, F_ALL = 3 };
/* x87 operations */
enum {
    X_FLD, X_FST, X_ARITH, X_COM, X_COMI, X_XCH, X_CHS, X_ABS, X_SQRT, X_CONST, X_SWAX, X_FIST,
    X_NAT1,   /* st0 = f(st0) */
    X_NAT2,   /* st0 = f(st0, st1), both stay */
    X_NAT2P,  /* st1 = f(st0, st1), pop */
    X_NATPUSH,/* st0 = f(st0), then one more is pushed */
    X_NOP,    /* no effect on the stack: copied */
    X_CW,     /* changes the control word: the depth is known, but it isn't converted */
    X_HARD    /* the depth isn't known after it */
};
enum { M_NONE, M_REG, M_32, M_64, M_80, M_I16, M_I32, M_I64 };

typedef struct ins {
    u32 off;                 /* rva */
    u8 len, cls, op, ob;     /* op: opcode byte (the second for 0F xx, then two is set); ob: its place */
    u8 mb, modrm, pfx, two;  /* mb: the modrm byte's place, 0 if none */
    u8 rd, kill, may;        /* flags read, surely written, perhaps written */
    u8 xop, mt, si, pop, aop, dst; /* x87: dst 0 = st0, 1 = st(si); aop: as in the opcode, 5 and 7 reversed */
    u8 tgt;                  /* something in this function branches here */
    u8 mode;                 /* compares and fnstsw: see CM_ */
    u8 d;                    /* depth before it */
    i32 target;              /* branch or call target, rva, or -1 */
    i32 next, br;            /* indices; -1 none */
    i32 sw;                  /* jump table, or -1 */
    i32 var;                 /* call: the unknown for its result, or -1 */
    u8 net;                  /* call: values it leaves (after solving), + 8 */
    u8 need;                 /* call: values it takes */
    u8 retp;                 /* call: precision of what it leaves */
    u8 pin[8];               /* precision of the slots before it */
    u8 nu[8];                /* where each slot is wanted next: 0 unknown, 1 xmm, 2 x87 */
    u8 live;                 /* flags live after it */
} ins;

enum { CM_SSE, CM_EARLY, CM_NATIVE };

/* ------------------------------------------------------------------ the rest of the types */

typedef struct vec { u8* p; u32 n, cap; } vec; /* bytes */
typedef struct range { u32 a, b; } range;
typedef struct konst { u32 rva; u8 size, p; } konst;
typedef struct place { u32 off, rva; } place_t; /* the copy at off stands for rva; off's top bit: and so on byte for byte */
typedef struct copy { u8* at; u32 n; place_t* map; u32 nmap; } copy; /* a piece of converted code */
typedef struct slot { u32 rva; u8 arg; } slot; /* where an import lies that starts threads; which push, counted back from the call, is the routine */
typedef struct site { u8* at; u8* other; i32 owner, callee; } site; /* a call that has two ways */

typedef struct fn {
    x87sse_function pub;
    i32* callee; u32 ncallee;
    range* rng; u32 nrng;
    konst* k; u32 nk;
    u8* vcode;               /* a copy that leaves its result in xmm0 */
    u8* xcode;               /* a copy with its x87 code as it was, for other threads */
    u8 orig[8];
    u8 strong;               /* called from code, or pointed to */
    u8 known;                /* net, need and retp are settled */
    signed char net; u8 need, retp;
    u8 ftol;                 /* truncates st0 to edx:eax */
    u8 patchable;
    u8 clob;                 /* xmm registers it and its callees may change */
    u8 busy, tried, elig;
    u8 other;                /* may run in a thread that isn't the one the FPU was set up on */
    u8 cw;                   /* CW_ flags: what it does to the FPU's control word */
    u32 when, seen;          /* order of analysis */
} fn;

typedef struct con { u8 eq; i32 at; i32 ac, av, an, bc, bv, bn; } con; /* a (>= or ==) b; b without variables for >= */
typedef struct expr { i32 c, v, n; } expr;
typedef struct swt { u32 table, count; i32 first; } swt;

typedef struct st {          /* where the x87 stack's slots are */
    u8 n;                    /* depth */
    signed char loc[8];      /* 0-7: xmm register; -1: on the real x87 stack */
    u8 p[8];                 /* bits of precision: up to 53 fits a double, 64 is anything */
    u8 nf, f[8];             /* the real stack, bottom first: slot numbers */
} st;

struct x87sse {
    x87sse_options o;
    HANDLE heap;
    u8* base; u32 image; u32 va, vs;       /* the module and its .text */
    u8* snap;                              /* .text as it was when it was read */
    u8* bf;                                /* a byte of BF_ flags for each byte of .text, only while opening */
    range ro[8]; u32 nro;                  /* read-only sections */
    fn* f; u32 nf, capf;
    i32* hash; u32 nhash;
    u32* list; u32 nlist;                  /* functions with x87 code, by address */
    copy* copies; u32 ncopies, capcopies;  /* by address */
    slot slots[64]; u32 nslots; u32 roots[256]; u32 nroots; /* routines that are given to other threads */
    u32 thread; u32* exclude; u32 nexclude;
    void* own;                             /* the host's DLL, which stays loaded */
    site* sites; u32 nsites, capsites;
    u8* chunk; u32 chunk_used, chunk_size;
    int oom;
    /* work for one function */
    ins* in; i32 n, capin;
    i32* order;                            /* indices by address */
    i32* ih; u32 nih;                      /* address -> index */
    i32* todo; u32 ntodo, captodo;
    expr* ex;
    i32* var; u32 nvar_l, capvar;          /* lists of unknowns */
    con* cons; u32 ncons, capcons;
    u8* lo; u8* hi; i32* vsite; i32 nvars, capvars;
    swt* sw; u32 nsw, capsw; i32* swt_t; u32 nswt, capswt;
    const char* bad; const char* hard;     /* why not: no depth; depth but not convertible */
    i32 cfn; u32 where;
    /* code writer */
    struct emitter* e;
};

/* sets it itself; leaves it as it was; puts the caller's back; leaves it changed; may be called while it is changed; part of it runs so */
enum { CW_SETS = 1, CW_SAME = 2, CW_BACK = 4, CW_CHANGED = 8, CW_CALLED = 16, CW_INSIDE = 32 };
enum { BF_INS = 1, BF_BODY = 2, BF_TGT = 4, BF_CALL = 8, BF_PTR = 16, BF_ENTRY = 32, BF_TABLE = 64 };

/* ------------------------------------------------------------------ helpers */

static void* xalloc(x87sse* x, u32 n) {
    void* p = HeapAlloc(x->heap, HEAP_ZERO_MEMORY, n ? n : 1);
    if (!p) x->oom = 1;
    return p;
}
static void xfree(x87sse* x, void* p) { if (p) HeapFree(x->heap, 0, p); }
/* grows *p (elements of size sz) to hold at least need; 0 if out of memory */
static int grow(x87sse* x, void** p, u32* cap, u32 need, u32 sz) {
    u32 c = *cap ? *cap : 64; void* q;
    if (need <= *cap) return 1;
    while (c < need) c *= 2;
    q = *p ? HeapReAlloc(x->heap, HEAP_ZERO_MEMORY, *p, c * sz) : HeapAlloc(x->heap, HEAP_ZERO_MEMORY, c * sz);
    if (!q) { x->oom = 1; return 0; }
    *p = q; *cap = c;
    return 1;
}
static u32 rd32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }
static int in_text(x87sse* x, u32 rva) { return rva >= x->va && rva < x->va + x->vs; }
static int in_ro(x87sse* x, u32 rva, u32 n) {
    u32 i;
    for (i = 0; i < x->nro; i++) if (rva >= x->ro[i].a && rva + n <= x->ro[i].b) return 1;
    return 0;
}
static const u8* tx(x87sse* x, u32 rva) { return x->snap + (rva - x->va); }

/* how many bytes from p on can be read, up to n */
static u32 readable(const u8* p, u32 n) {
    MEMORY_BASIC_INFORMATION m; u32 got = 0;
    while (got < n && VirtualQuery(p + got, &m, sizeof m) && m.State == MEM_COMMIT && !(m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        got = (u32)((u8*)m.BaseAddress + m.RegionSize - p);
    return got < n ? got : n;
}

/* Is this the address of something outside the module that may be gone one day: in another DLL, or code in memory of its own? Asked of a
   number in an instruction, which need not be an address at all. (A multiple of 64K is none: as a float it is a common number.) */
static int outside(x87sse* x, u32 v) {
    MEMORY_BASIC_INFORMATION m;
    if (v - (u32)(size_t)x->base < x->image || v < 0x10000 || !(v & 0xFFFF)) return 0;
    if (!VirtualQuery((const void*)(size_t)v, &m, sizeof m) || m.State != MEM_COMMIT) return 0;
    if (x->own && m.AllocationBase == x->own) return 0;
    return m.Type == MEM_IMAGE || (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

static void put_s(char** o, char* end, const char* s) { while (*s && *o < end) *(*o)++ = *s++; }
static void put_u(char** o, char* end, u32 v, u32 b) {
    char t[12]; int n = 0;
    do { t[n++] = "0123456789abcdef"[v % b]; v /= b; } while (v);
    while (n && *o < end) *(*o)++ = t[--n];
}
static void say(x87sse* x, const char* a, u32 v, u32 base, const char* b, const char* c) {
    char l[256]; char* o = l; char* end = l + 250;
    if (!x->o.log) return;
    put_s(&o, end, a);
    if (base) { if (base == 16) put_s(&o, end, "0x"); put_u(&o, end, v, base); }
    put_s(&o, end, b); put_s(&o, end, c); *o = 0;
    x->o.log(l, x->o.ctx);
}

/* sorts an array of u32 (heap sort: no recursion, no worst case) */
static void sort32(u32* a, u32 n) {
    u32 i, r, c, t;
    if (n < 2) return;
    for (i = n / 2; i-- > 0;) {
        for (r = i; (c = 2 * r + 1) < n; r = c) {
            if (c + 1 < n && a[c + 1] > a[c]) c++;
            if (a[r] >= a[c]) break;
            t = a[r]; a[r] = a[c]; a[c] = t;
        }
    }
    for (i = n - 1; i > 0; i--) {
        t = a[0]; a[0] = a[i]; a[i] = t;
        for (r = 0; (c = 2 * r + 1) < i; r = c) {
            if (c + 1 < i && a[c + 1] > a[c]) c++;
            if (a[r] >= a[c]) break;
            t = a[r]; a[r] = a[c]; a[c] = t;
        }
    }
}

/* ------------------------------------------------------------------ the decoder */

/* one-byte opcodes: 0 nothing more, 1 modrm, 2 imm8, 3 imm by operand size, 4 modrm+imm8, 5 modrm+imm,
   6 address, 7 imm16, 8 not supported, 9 special */
static const u8 T1[256] = {
    1,1,1,1,2,3,0,0, 1,1,1,1,2,3,0,9,  1,1,1,1,2,3,0,0, 1,1,1,1,2,3,0,0,
    1,1,1,1,2,3,9,0, 1,1,1,1,2,3,9,0,  1,1,1,1,2,3,9,0, 1,1,1,1,2,3,9,0,
    0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,  0,0,0,0,0,0,0,0, 0,0,0,0,0,0,0,0,
    0,0,8,1,9,9,9,8, 3,5,2,4,0,0,0,0,  2,2,2,2,2,2,2,2, 2,2,2,2,2,2,2,2,
    4,5,4,4,1,1,1,1, 1,1,1,1,1,1,1,1,  0,0,0,0,0,0,0,0, 0,0,8,0,0,0,0,0,
    6,6,6,6,0,0,0,0, 2,3,0,0,0,0,0,0,  2,2,2,2,2,2,2,2, 3,3,3,3,3,3,3,3,
    4,4,7,0,8,8,4,5, 8,0,7,0,0,2,0,0,  1,1,1,1,2,2,0,0, 1,1,1,1,1,1,1,1,
    2,2,2,2,2,2,2,2, 3,3,8,2,0,0,0,0,  9,0,9,9,0,0,1,1, 0,0,0,0,0,0,1,1 };
/* 0F xx: 0 nothing, 1 modrm, 2 modrm+imm8, 3 rel32, 8 not supported */
static const u8 T2[256] = {
    1,1,1,1,8,0,0,0, 0,0,8,0,8,1,0,2,  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
    1,1,1,1,8,8,8,8, 1,1,1,1,1,1,1,1,  0,0,0,0,0,0,8,8, 8,8,8,8,8,8,8,8,
    1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,  2,2,2,2,1,1,1,0, 1,1,8,8,1,1,1,1,
    3,3,3,3,3,3,3,3, 3,3,3,3,3,3,3,3,  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
    0,0,0,1,2,1,8,8, 0,0,0,1,2,1,1,1,  1,1,1,1,1,1,1,1, 8,1,2,1,1,1,1,1,
    1,1,2,1,2,2,2,1, 0,0,0,0,0,0,0,0,  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,1,  1,1,1,1,1,1,1,1, 1,1,1,1,1,1,1,8 };

static void x87_kind(ins* i) {
    int esc = i->op & 7, reg = (i->modrm >> 3) & 7, rm = i->modrm & 7;
    i->xop = X_HARD; i->mt = M_NONE; i->si = 0; i->pop = 0; i->aop = 0; i->dst = 0;
    if (i->modrm < 0xC0) {
        static const u8 amt[8] = { M_32, 0, M_I32, 0, M_64, 0, M_I16, 0 };
        if (!(esc & 1)) {
            i->mt = amt[esc];
            if (reg == 2 || reg == 3) { i->xop = X_COM; i->pop = (u8)(reg == 3); }
            else { i->xop = X_ARITH; i->aop = (u8)reg; }
            return;
        }
        switch (esc * 8 + reg) {
        case 1 * 8 + 0: i->xop = X_FLD; i->mt = M_32; break;
        case 1 * 8 + 2: i->xop = X_FST; i->mt = M_32; break;
        case 1 * 8 + 3: i->xop = X_FST; i->mt = M_32; i->pop = 1; break;
        case 1 * 8 + 5: i->xop = X_CW; break;
        case 1 * 8 + 7: i->xop = X_NOP; break;
        case 3 * 8 + 0: i->xop = X_FLD; i->mt = M_I32; break;
        case 3 * 8 + 1: i->xop = X_FIST; i->mt = M_I32; i->pop = 1; i->aop = 1; break;
        case 3 * 8 + 2: i->xop = X_FIST; i->mt = M_I32; break;
        case 3 * 8 + 3: i->xop = X_FIST; i->mt = M_I32; i->pop = 1; break;
        case 3 * 8 + 5: i->xop = X_FLD; i->mt = M_80; break;
        case 3 * 8 + 7: i->xop = X_FST; i->mt = M_80; i->pop = 1; break;
        case 5 * 8 + 0: i->xop = X_FLD; i->mt = M_64; break;
        case 5 * 8 + 1: i->xop = X_FIST; i->mt = M_I64; i->pop = 1; i->aop = 1; break;
        case 5 * 8 + 2: i->xop = X_FST; i->mt = M_64; break;
        case 5 * 8 + 3: i->xop = X_FST; i->mt = M_64; i->pop = 1; break;
        case 7 * 8 + 0: i->xop = X_FLD; i->mt = M_I16; break;
        case 7 * 8 + 1: i->xop = X_FIST; i->mt = M_I16; i->pop = 1; i->aop = 1; break;
        case 7 * 8 + 2: i->xop = X_FIST; i->mt = M_I16; break;
        case 7 * 8 + 3: i->xop = X_FIST; i->mt = M_I16; i->pop = 1; break;
        case 7 * 8 + 5: i->xop = X_FLD; i->mt = M_I64; break;
        case 7 * 8 + 7: i->xop = X_FIST; i->mt = M_I64; i->pop = 1; break;
        default: break;
        }
        return;
    }
    i->si = (u8)rm;
    switch (esc) {
    case 0:
        i->mt = M_REG;
        if (reg == 2 || reg == 3) { i->xop = X_COM; i->pop = (u8)(reg == 3); }
        else { i->xop = X_ARITH; i->aop = (u8)reg; }
        break;
    case 1:
        if (reg == 0) { i->xop = X_FLD; i->mt = M_REG; }
        else if (reg == 1) { i->xop = X_XCH; i->mt = M_REG; }
        else switch (i->modrm) {
        case 0xD0: i->xop = X_NOP; break;
        case 0xE0: i->xop = X_CHS; break;
        case 0xE1: i->xop = X_ABS; break;
        case 0xE4: i->xop = X_COM; i->mt = M_NONE; break;
        case 0xE5: i->xop = X_NAT1; break;
        case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0xEC: case 0xED: case 0xEE: i->xop = X_CONST; break;
        case 0xF0: case 0xFC: case 0xFE: case 0xFF: i->xop = X_NAT1; break;
        case 0xF1: case 0xF3: case 0xF9: i->xop = X_NAT2P; break;
        case 0xF2: case 0xF4: case 0xFB: i->xop = X_NATPUSH; break;
        case 0xF5: case 0xF8: case 0xFD: i->xop = X_NAT2; break;
        case 0xFA: i->xop = X_SQRT; break;
        default: break;
        }
        break;
    case 2:
        if (i->modrm == 0xE9) { i->xop = X_COM; i->mt = M_REG; i->si = 1; i->pop = 2; }
        break;
    case 3:
        if (i->modrm == 0xE2) i->xop = X_NOP;
        else if (reg == 5 || reg == 6) { i->xop = X_COMI; i->mt = M_REG; }
        break;
    case 4:
        i->mt = M_REG;
        if (reg == 2 || reg == 3) { i->xop = X_COM; i->pop = (u8)(reg == 3); }
        else { i->xop = X_ARITH; i->dst = 1; i->aop = (u8)(reg < 4 ? reg : reg ^ 1); }
        break;
    case 5:
        if (reg == 2 || reg == 3) { i->xop = X_FST; i->mt = M_REG; i->pop = (u8)(reg == 3); }
        else if (reg == 4 || reg == 5) { i->xop = X_COM; i->mt = M_REG; i->pop = (u8)(reg == 5); }
        break;
    case 6:
        if (i->modrm == 0xD9) { i->xop = X_COM; i->mt = M_REG; i->si = 1; i->pop = 2; }
        else if (reg != 2 && reg != 3) {
            i->xop = X_ARITH; i->mt = M_REG; i->dst = 1; i->pop = 1; i->aop = (u8)(reg < 4 ? reg : reg ^ 1);
            if (!i->si) i->xop = X_HARD; /* pops its own result */
        }
        break;
    case 7:
        if (i->modrm == 0xE0) i->xop = X_SWAX;
        else if (reg == 5 || reg == 6) { i->xop = X_COMI; i->mt = M_REG; i->pop = 1; }
        break;
    }
}

/* Decodes the instruction at rva. cls is C_BAD if it isn't one this file knows. */
static void decode(x87sse* x, u32 rva, ins* i) {
    const u8* s = tx(x, rva);
    u32 left = x->va + x->vs - rva, p = 0, imm = 0;
    int t, osz = 4, reg;
    u8 b;
    memset(i, 0, sizeof *i);
    i->off = rva; i->cls = C_BAD; i->target = i->next = i->br = i->sw = i->var = -1;
    for (;; p++) {
        if (p > 4) return;
        b = s[p];
        if (b == 0x66) i->pfx |= P_66;
        else if (b == 0xF2) i->pfx |= P_F2;
        else if (b == 0xF3) i->pfx |= P_F3;
        else if (b == 0xF0) i->pfx |= P_LOCK;
        else if (b == 0x2E || b == 0x3E || b == 0x26 || b == 0x36 || b == 0x64 || b == 0x65) i->pfx |= P_SEG;
        else break;
    }
    if (b == 0x67) return;
    if (i->pfx & P_66) osz = 2;
    i->ob = (u8)p; p++;
    if (b == 0x0F) {
        b = s[p++]; i->two = 1; i->ob++;
        t = T2[b];
        if (t == 8) return;
        if (t == 2) imm = 1;
        else if (t == 3) imm = 4;
        t = t == 1 || t == 2;
    } else {
        t = T1[b];
        if (t == 8 || t == 9) return;
        if (t == 2 || t == 4) imm = 1;
        else if (t == 3 || t == 5) imm = (u32)osz;
        else if (t == 6) imm = 4;
        else if (t == 7) imm = 2;
        t = t == 1 || t == 4 || t == 5;
    }
    i->op = b;
    if (t) {
        u8 m = s[p];
        int mod = m >> 6, rm = m & 7;
        i->mb = (u8)p; i->modrm = m; p++;
        if (mod != 3) {
            if (rm == 4) { u8 sib = s[p++]; if (mod == 0 && (sib & 7) == 5) p += 4; }
            else if (mod == 0 && rm == 5) p += 4;
            if (mod == 1) p += 1;
            if (mod == 2) p += 4;
        }
        if (!i->two && (b == 0xF6 || b == 0xF7) && ((m >> 3) & 7) < 2) imm = b == 0xF6 ? 1 : (u32)osz;
    }
    p += imm;
    if (p > 15 || p > left) return;
    i->len = (u8)p; i->cls = C_OTHER;
    reg = (i->modrm >> 3) & 7;

    if (i->two) {
        if (b >= 0x80 && b <= 0x8F) {
            if (osz != 4) { i->cls = C_BAD; return; }
            i->cls = C_JCC; i->target = (i32)(rva + p + rd32(s + p - 4));
        } else if (b == 0x0B) i->cls = C_STOP;
        else if ((b >= 0x10 && b <= 0x17) || (b >= 0x28 && b <= 0x2F) || (b >= 0x50 && b <= 0x7F) || b == 0xC2 ||
                 (b >= 0xC4 && b <= 0xC6) || b >= 0xD0 || b == 0x0E || b == 0x0F || (b == 0xAE && i->modrm < 0xC0 && reg < 4))
            i->cls = C_SIMD;
        /* flags */
        if ((b >= 0x40 && b <= 0x4F) || (b >= 0x80 && b <= 0x9F)) {
            int cc = b & 15;
            i->rd = (cc >> 1) == 1 ? F_CF : (cc >> 1) == 3 ? F_ALL : F_OTHER;
        } else if (b == 0xA3 || b == 0xAB || b == 0xB3 || b == 0xBB || b == 0xBA) { i->kill = F_CF; i->may = F_ALL; }
        else if (b == 0xA4 || b == 0xAC) { i->may = F_ALL; i->kill = s[p - 1] & 31 ? F_ALL : 0; }
        else if (b == 0xA5 || b == 0xAD) i->may = F_ALL;
        else if (b == 0xAF || b == 0xB0 || b == 0xB1 || b == 0xC0 || b == 0xC1) i->may = i->kill = F_ALL;
        else if (b == 0xBC || b == 0xBD) { i->may = F_ALL; i->kill = F_OTHER; }
        else if (b == 0xC7 || b == 0x00 || b == 0x01 || b == 0x02 || b == 0x03) i->may = F_ALL;
        return;
    }
    switch (b) {
    case 0xE8: case 0xE9:
        if (osz != 4) { i->cls = C_BAD; return; }
        i->cls = b == 0xE8 ? C_CALL : C_JMP; i->target = (i32)(rva + p + rd32(s + p - 4)); break;
    case 0xEB: i->cls = C_JMP; i->target = (i32)(rva + p + (u32)(i32)(signed char)s[p - 1]); break;
    case 0xE0: case 0xE1: case 0xE2: case 0xE3:
        i->cls = C_LOOP; i->target = (i32)(rva + p + (u32)(i32)(signed char)s[p - 1]); i->rd = b < 0xE2 ? F_OTHER : 0; break;
    case 0xC2: case 0xC3: i->cls = C_RET; break;
    case 0xCA: case 0xCB: case 0xCF: i->cls = C_BAD; return;
    case 0xCC: case 0xF4: i->cls = C_STOP; break;
    case 0xCD: case 0xCE: case 0xF1: i->rd = F_ALL; break;
    case 0xFF:
        if (reg == 2) i->cls = C_CALLI;
        else if (reg == 4) i->cls = C_JMPI;
        else if (reg == 3 || reg == 5 || reg == 7) { i->cls = C_BAD; return; }
        else if (reg < 2) { i->may = i->kill = F_OTHER; }
        break;
    case 0x9B: i->cls = C_X87; i->xop = X_NOP; break;
    default:
        if (b >= 0x70 && b <= 0x7F) {
            int cc = b & 15;
            i->cls = C_JCC; i->target = (i32)(rva + p + (u32)(i32)(signed char)s[p - 1]);
            i->rd = (cc >> 1) == 1 ? F_CF : (cc >> 1) == 3 ? F_ALL : F_OTHER;
        } else if (b >= 0xD8 && b <= 0xDF) {
            i->cls = C_X87; x87_kind(i);
            if (i->xop == X_COMI) i->may = i->kill = F_ALL;
        }
    }
    if (i->cls == C_OTHER) {
        if (b < 0x40 && (b & 7) < 6) {
            i->may = i->kill = F_ALL;
            if ((b >> 3) == 2 || (b >> 3) == 3) i->rd = F_CF;
        } else if (b < 0x40) { if (b == 0x27 || b == 0x2F || b == 0x37 || b == 0x3F) i->rd = i->may = F_ALL; }
        else if (b < 0x50) i->may = i->kill = F_OTHER;
        else switch (b) {
        case 0x63: i->may = F_ALL; break;
        case 0x69: case 0x6B: case 0x84: case 0x85: case 0xA8: case 0xA9: i->may = i->kill = F_ALL; break;
        case 0x80: case 0x81: case 0x82: case 0x83: i->may = i->kill = F_ALL; if (reg == 2 || reg == 3) i->rd = F_CF; break;
        case 0x9C: case 0x9F: i->rd = F_ALL; break;
        case 0x9D: i->may = i->kill = F_ALL; break;
        case 0x9E: i->may = F_ALL; i->kill = F_CF; break;
        case 0xA6: case 0xA7: case 0xAE: case 0xAF: i->may = F_ALL; i->kill = i->pfx & (P_F2 | P_F3) ? 0 : F_ALL; break;
        case 0xC0: case 0xC1: case 0xD0: case 0xD1: case 0xD2: case 0xD3:
            i->may = F_ALL;
            if (reg == 2 || reg == 3) i->rd = F_CF;
            if (reg >= 4 && b < 0xD2 && (b >= 0xD0 || (s[p - 1] & 31))) i->kill = F_ALL;
            break;
        case 0xD4: case 0xD5: i->rd = i->may = F_ALL; break;
        case 0xD6: case 0xF5: i->rd = F_CF; if (b == 0xF5) i->may = F_CF; break;
        case 0xF8: case 0xF9: i->may = i->kill = F_CF; break;
        case 0xF6: case 0xF7: if (reg != 2) i->may = i->kill = F_ALL; break;
        case 0xFE: i->may = i->kill = F_OTHER; if (reg > 1) i->cls = C_BAD; break;
        default: break;
        }
    }
}

/* registers an instruction may write (a bit each, eax first); everything when unsure */
static int regs_written(const ins* i) {
    int reg = (i->modrm >> 3) & 7, rm = i->modrm & 7, m3 = i->mb && i->modrm >= 0xC0, b = i->op;
    if (i->cls == C_JCC || i->cls == C_JMP || i->cls == C_X87) return b == 0xDF && i->xop == X_SWAX ? 1 : 0;
    if (i->cls != C_OTHER) return 0xFF;
    if (i->two) {
        if (b >= 0x90 && b <= 0x9F) return m3 ? 1 << (rm & 3) : 0;
        if ((b >= 0x40 && b <= 0x4F) || (b >= 0xB6 && b <= 0xB7) || b == 0xBE || b == 0xBF || b == 0xAF) return 1 << reg;
        return 0xFF;
    }
    if (b < 0x40) {
        int k = b & 7;
        if (k > 5) return 0xFF;
        if ((b >> 3) == 7) return 0;
        if (k == 0) return m3 ? 1 << (rm & 3) : 0;
        if (k == 1) return m3 ? 1 << rm : 0;
        if (k == 2) return 1 << (reg & 3);
        if (k == 3) return 1 << reg;
        return 1;
    }
    if (b < 0x50) return 1 << (b & 7);
    if (b < 0x58) return 0;
    if (b < 0x60) return 1 << (b & 7);
    switch (b) {
    case 0x68: case 0x6A: case 0x84: case 0x85: case 0x90: case 0xA2: case 0xA3: case 0xA8: case 0xA9: return 0;
    case 0x69: case 0x6B: case 0x8B: case 0x8D: return 1 << reg;
    case 0x8A: return 1 << (reg & 3);
    case 0x80: case 0x82: return reg == 7 ? 0 : m3 ? 1 << (rm & 3) : 0;
    case 0x81: case 0x83: return reg == 7 ? 0 : m3 ? 1 << rm : 0;
    case 0x88: case 0xC6: case 0xC0: case 0xD0: case 0xD2: case 0xFE: return m3 ? 1 << (rm & 3) : 0;
    case 0x89: case 0xC7: case 0xC1: case 0xD1: case 0xD3: return m3 ? 1 << rm : 0;
    case 0x98: case 0xA0: case 0xA1: return 1;
    case 0x99: return 4;
    default: break;
    }
    if (b >= 0xB0 && b <= 0xB7) return 1 << (b & 3);
    if (b >= 0xB8 && b <= 0xBF) return 1 << (b & 7);
    return 0xFF;
}

/* what an instruction does to EAX: 1 AL, 2 AH, 4 the upper half */
static void eax_use(const x87sse* x, const ins* i, int* rd, int* wr) {
    int reg = (i->modrm >> 3) & 7, rm = i->modrm & 7, m3 = i->mb && i->modrm >= 0xC0, b = i->op, byte, r = 0, w = 0;
    const u8* s = x->snap + (i->off - x->va);
    *rd = 7; *wr = 0;
    if (i->cls == C_JCC || i->cls == C_JMP || i->cls == C_STOP) { *rd = 0; return; }
    if (i->cls == C_LOOP || i->cls == C_BAD || i->cls == C_SIMD) return;
    if (i->cls == C_CALL) { *rd = 0; *wr = 7; return; } /* no calling convention passes a status word in AX */
    if (i->cls == C_RET) { *rd = 0; *wr = 7; return; }
    if (i->cls == C_X87 && i->xop == X_SWAX) { *rd = 0; *wr = 3; return; }
    if (i->mb && i->modrm < 0xC0) { /* the address */
        if (rm == 4) { u8 sib = s[i->mb + 1]; if ((sib & 7) == 0 || ((sib >> 3) & 7) == 0) r = 7; }
        else if (rm == 0) r = 7;
    }
    if (i->cls == C_X87) { *rd = r; return; }
    if (i->cls == C_CALLI || i->cls == C_JMPI) { if (m3 && rm == 0) r = 7; *rd = r; *wr = 7; return; }
    if (i->two) {
        if (b >= 0x90 && b <= 0x9F) { if (m3 && rm == 0) w = 1; if (m3 && rm == 4) w = 2; *rd = r; *wr = w; return; }
        if (b == 0xB6 || b == 0xBE || b == 0xB7 || b == 0xBF) {
            if (m3 && rm == 0) r |= b & 1 ? 3 : 1;
            if (m3 && rm == 4 && !(b & 1)) r |= 2;
            *rd = r; *wr = reg == 0 ? (i->pfx & P_66 ? 3 : 7) : 0; return;
        }
        if (b == 0x31) { *rd = 0; *wr = 7; return; }
        if (!i->mb || (b >= 0xC8 && b <= 0xCF)) { if (b > 0xC8 && b <= 0xCF) *rd = 0; return; }
        if (b == 0xB0 || b == 0xB1 || b == 0xC7) return;
        if (b == 0xBC || b == 0xBD) { *rd = m3 && rm == 0 ? 7 : r; *wr = 0; return; }
        if (reg == 0 || (m3 && rm == 0)) r = 7;
        *rd = r; return;
    }
    if ((b == 0x33 || b == 0x2B || b == 0x31 || b == 0x29) && i->modrm == 0xC0) { *rd = 0; *wr = i->pfx & P_66 ? 3 : 7; return; }
    if ((b == 0x32 || b == 0x2A || b == 0x30 || b == 0x28) && i->modrm == 0xC0) { *rd = 0; *wr = 1; return; }
    if (i->mb) {
        byte = b < 0x40 ? !(b & 1) : b == 0x80 || b == 0x82 || b == 0x84 || b == 0x86 || b == 0x88 || b == 0x8A ||
               b == 0xC0 || b == 0xC6 || b == 0xD0 || b == 0xD2 || b == 0xF6 || b == 0xFE;
        if ((b == 0xF6 || b == 0xF7) && reg >= 4) return; /* mul, div */
        if (b == 0x8B || b == 0x8A || b == 0x8D) { /* mov and lea write reg */
            if (m3) { if (byte) { if (rm == 0) r |= 1; if (rm == 4) r |= 2; } else if (rm == 0) r = 7; }
            if (byte) w = reg == 0 ? 1 : reg == 4 ? 2 : 0;
            else w = reg == 0 ? (i->pfx & P_66 ? 3 : 7) : 0;
            *rd = r; *wr = w; return;
        }
        if (b == 0x69 || b == 0x6B) { *rd = m3 && rm == 0 ? 7 : r; *wr = reg == 0 && !(i->pfx & P_66) ? 7 : 0; return; }
        if (b == 0x88 || b == 0x89) {
            if (byte) { if (reg == 0) r |= 1; if (reg == 4) r |= 2; if (m3 && rm == 0) w = 1; if (m3 && rm == 4) w = 2; }
            else { if (reg == 0) r = 7; if (m3 && rm == 0) w = i->pfx & P_66 ? 3 : 7; }
            *rd = r; *wr = w; return;
        }
        if (b == 0x80 || b == 0x81 || b == 0x82 || b == 0x83 || b == 0xC0 || b == 0xC1 || b == 0xC6 || b == 0xC7 ||
            (b >= 0xD0 && b <= 0xD3) || b == 0xF6 || b == 0xF7 || b == 0xFE || b == 0xFF || b == 0x8F) reg = 1; /* not a register */
        if (byte) {
            if (reg == 0 || (m3 && rm == 0)) r |= 1;
            if (reg == 4 || (m3 && rm == 4)) r |= 2;
        } else if (reg == 0 || (m3 && rm == 0)) r = 7;
        *rd = r; return;
    }
    if (b == 0x58 || b == 0xB8) { *rd = 0; *wr = i->pfx & P_66 ? 3 : 7; return; }
    if (b == 0xB0) { *rd = 0; *wr = 1; return; }
    if (b == 0xB4) { *rd = 0; *wr = 2; return; }
    if (b == 0xA1) { *rd = 0; *wr = i->pfx & P_66 ? 3 : 7; return; }
    if (b == 0xA0) { *rd = 0; *wr = 1; return; }
    if ((b >= 0x41 && b <= 0x47) || (b >= 0x49 && b <= 0x4F) || (b >= 0x51 && b <= 0x57) || (b >= 0x59 && b <= 0x5F) ||
        (b >= 0xB1 && b <= 0xBF && (b & 7) && b != 0xB4) || b == 0x68 || b == 0x6A || b == 0x90 || b == 0xA4 || b == 0xA5 ||
        b == 0xFC || b == 0xFD || b == 0xF8 || b == 0xF9 || b == 0x9D || b == 0x9C || b == 0xC9) *rd = 0;
}

/* ------------------------------------------------------------------ jump tables */

static int plain_base(const ins* i, const u8* s, int* idx, u32* disp) { /* [idx*4 + disp32] */
    u8 sib;
    if (!i->mb || i->modrm >> 6 || (i->modrm & 7) != 4) return 0;
    sib = s[i->mb + 1];
    if ((sib & 7) != 5 || (sib >> 6) != 2 || ((sib >> 3) & 7) == 4) return 0;
    *idx = (sib >> 3) & 7; *disp = rd32(s + i->mb + 2);
    return 1;
}

static u32 table_entry(x87sse* x, u32 table, u32 q) {
    const u8* p = in_text(x, table) ? tx(x, table) : x->base + table;
    return rd32(p + 4 * q) - (u32)(size_t)x->base;
}

/* A jump through a table: finds how many entries it has from the bounds check in front of it.
   hist: the instructions before it, in order. */
static int find_table(x87sse* x, const ins* j, const u32* hist, int nh, u32* table, u32* count) {
    int idx, k, ja = 0, bytes = 0, t;
    u32 disp, bt = 0, n = 0, q, v, mx;
    ins i;
    if (!plain_base(j, tx(x, j->off), &idx, &disp)) return 0;
    *table = disp - (u32)(size_t)x->base;
    if (!in_text(x, *table) && !in_ro(x, *table, 4)) return 0;
    for (k = nh - 1; k >= 0; k--) {
        const u8* s = tx(x, hist[k]);
        int reg, rm;
        decode(x, hist[k], &i);
        reg = (i.modrm >> 3) & 7; rm = i.modrm & 7;
        if (i.cls == C_JCC) {
            t = i.op & 15;
            if (t == 7) { ja = 1; continue; } /* ja */
            if (t == 3) { ja = 2; continue; } /* jae */
            ja = 0; continue;
        }
        if (!i.two && ((i.op == 0x83 || i.op == 0x81) && i.modrm >= 0xC0 && rm == idx)) {
            v = i.op == 0x83 ? (u32)(i32)(signed char)s[i.len - 1] : rd32(s + i.len - 4);
            if (reg == 7 && ja) { n = ja == 1 ? v + 1 : v; break; }
            if (reg == 4 && v < 1024) { n = v + 1; break; }
        }
        if (!i.two && i.op == 0x3D && idx == 0 && ja) { v = rd32(s + i.len - 4); n = ja == 1 ? v + 1 : v; break; }
        if (!bytes && ((!i.two && i.op == 0x8A && (reg == idx)) || (i.two && i.op == 0xB6 && reg == idx)) &&
            i.modrm >> 6 == 2 && rm != 4) { /* mov r8, [r2 + table of bytes] */
            bytes = 1; bt = rd32(s + i.mb + 1) - (u32)(size_t)x->base; ja = 0;
            if (!in_text(x, bt)) break;
            if (!i.two) { /* the rest of the register must be zero */
                int z = k - 1, ok = 0;
                for (; z >= 0; z--) {
                    ins c; const u8* sc = tx(x, hist[z]);
                    decode(x, hist[z], &c);
                    if (!c.two && (c.op == 0x33 || c.op == 0x31) && c.modrm == (0xC0 | idx << 3 | idx) && sc) { ok = 1; break; }
                    if (regs_written(&c) >> idx & 1) break;
                }
                if (!ok || rm == idx) break;
            }
            idx = rm; continue;
        }
        if (regs_written(&i) >> idx & 1) break;
        if (i.may) ja = 0;
    }
    if (!n || n > 4096) {
        /* no bounds check that is understood: every entry that points into the code. A real one
           always does, so that is never too few */
        for (n = bytes = 0; n < 4096 && (in_text(x, *table + 4 * n + 3) || in_ro(x, *table + 4 * n, 4)) && in_text(x, table_entry(x, *table, n)); n++) {}
        if (!n || n == 4096) return 0;
    }
    if (bytes) {
        for (q = mx = 0; q < n; q++) {
            if (!in_text(x, bt + q)) return 0;
            if (*tx(x, bt + q) > mx) mx = *tx(x, bt + q);
        }
        n = mx + 1;
    }
    if (!in_text(x, *table + 4 * n - 1) && !in_ro(x, *table, 4 * n)) return 0;
    for (q = 0; q < n; q++) {
        if (!in_text(x, table_entry(x, *table, q))) return 0;
    }
    *count = n;
    return 1;
}

/* ------------------------------------------------------------------ finding the functions */

static i32 fn_at(x87sse* x, u32 rva) {
    u32 h;
    if (!x->nhash) return -1;
    h = (rva * 2654435761u) & (x->nhash - 1);
    for (; x->hash[h]; h = (h + 1) & (x->nhash - 1))
        if (x->f[x->hash[h] - 1].pub.rva == rva) return x->hash[h] - 1;
    return -1;
}
static int hash_all(x87sse* x) {
    u32 i, n = 1024;
    while (n < x->nf * 3) n *= 2;
    xfree(x, x->hash);
    x->hash = (i32*)xalloc(x, n * 4); x->nhash = n;
    if (!x->hash) return 0;
    for (i = 0; i < x->nf; i++) {
        u32 h = (x->f[i].pub.rva * 2654435761u) & (n - 1);
        while (x->hash[h]) h = (h + 1) & (n - 1);
        x->hash[h] = (i32)i + 1;
    }
    return 1;
}
static int push_todo(x87sse* x, u32 v) {
    if (!grow(x, (void**)&x->todo, &x->captodo, x->ntodo + 1, 4)) return 0;
    x->todo[x->ntodo++] = (i32)v;
    return 1;
}

/* is rva a plausible start of a function: aligned, and what is before it ends a function or pads */
static int start_like(x87sse* x, u32 rva) {
    const u8* s = tx(x, rva);
    if (rva & 15) return 0;
    if (rva == x->va) return 1;
    if (s[-1] == 0x90 || s[-1] == 0xCC || s[-1] == 0xC3) return 1;
    if (rva - x->va >= 5 && (s[-3] == 0xC2 || s[-5] == 0xE9)) return 1;
    return 0;
}

/* The imports that start threads or call back on others, and which push before the call is the routine. */
static void find_slots(x87sse* x) {
    static const struct { const char* name; u8 arg; } wanted[] = { { "CreateThread", 3 }, { "timeSetEvent", 3 }, { "CreateTimerQueueTimer", 3 },
                                                                 { "RegisterWaitForSingleObject", 3 }, { "QueueUserWorkItem", 1 } };
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(x->base + ((IMAGE_DOS_HEADER*)x->base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u32 a = nt->OptionalHeader.DataDirectory[1].VirtualAddress, d, k, w, t, n, q;
    HMODULE km = GetModuleHandleA("kernel32.dll"); u32 real = km ? (u32)(size_t)GetProcAddress(km, "CreateThread") : 0;
    /* by name */
    for (d = 0; a && d < 256 && a < x->image - 40 && readable(x->base + a, 20) == 20; d++, a += 20) {
        u32 names = rd32(x->base + a), first = rd32(x->base + a + 16);
        if (!rd32(x->base + a + 12)) break;
        if (!names) names = first;
        for (k = 0; k < 4096 && names + 4 * k < x->image - 64 && first + 4 * k < x->image; k++) {
            if (readable(x->base + names + 4 * k, 4) < 4) break;
            t = rd32(x->base + names + 4 * k);
            if (!t) break;
            if (t >> 31 || t > x->image - 64 || readable(x->base + t, 40) < 40) continue;
            for (w = 0; w < sizeof wanted / sizeof *wanted; w++) {
                const char* nm = (const char*)x->base + t + 2; n = (u32)strlen(wanted[w].name) + 1;
                if (!memcmp(nm, wanted[w].name, n) && x->nslots < 64) { x->slots[x->nslots].rva = first + 4 * k; x->slots[x->nslots++].arg = wanted[w].arg; }
            }
        }
    }
    /* and by address, for a module that keeps its imports elsewhere */
    for (k = 0; real && k < nt->FileHeader.NumberOfSections; k++) {
        a = s[k].VirtualAddress; n = s[k].Misc.VirtualSize;
        if (a == x->va || a >= x->image || (s[k].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        if (n > x->image - a) n = x->image - a;
        n = readable(x->base + a, n);
        for (q = 0; q + 4 <= n; q += 4) if (rd32(x->base + a + q) == real) {
            for (w = 0; w < x->nslots && x->slots[w].rva != a + q; w++) {}
            if (w == x->nslots && x->nslots < 64) { x->slots[x->nslots].rva = a + q; x->slots[x->nslots++].arg = 3; }
        }
    }
}
/* the fixed address an instruction's memory operand names is one of the slots: which push is the routine; else 0 */
static int slot_arg(x87sse* x, const ins* i) {
    u32 k, a;
    if (!x->nslots || i->two || !i->mb || (i->modrm & 0xC7) != 5) return 0;
    a = rd32(tx(x, i->off) + i->mb + 1) - (u32)(size_t)x->base;
    for (k = 0; k < x->nslots; k++) if (x->slots[k].rva == a) return x->slots[k].arg;
    return 0;
}
static void add_root(x87sse* x, u32 rva) {
    u32 k;
    for (k = 0; k < x->nroots; k++) if (x->roots[k] == rva) return;
    if (x->nroots < 256) x->roots[x->nroots++] = rva;
    x->bf[rva - x->va] |= BF_PTR;
    push_todo(x, rva);
}
/* The instructions before a call (hist, in order) that takes the address of a routine as its arg-th push, counted back from it; arg
   0xFF: one of them somewhere. 1 if the routine is there as a constant: then it is noted. */
static int find_routine(x87sse* x, const u32* hist, int nh, int arg) {
    int k, n = 0, r = -1, got = 0; ins i; u32 v;
    for (k = nh - 1; k >= 0 && k >= nh - 20; k--) {
        const u8* s = tx(x, hist[k]);
        decode(x, hist[k], &i);
        if (i.cls != C_OTHER && i.cls != C_X87 && i.cls != C_JCC) break;
        if (i.two || i.cls != C_OTHER) continue;
        if (arg == 0xFF) { /* push imm, mov reg, imm or mov [..], imm that names code */
            if (i.op != 0x68 && i.op != 0xC7 && (i.op & 0xF8) != 0xB8) continue;
            v = rd32(s + i.len - 4) - (u32)(size_t)x->base;
            if (i.len >= 5 && in_text(x, v)) { add_root(x, v); got = 1; }
            continue;
        }
        if (r >= 0) { /* what the pushed register holds */
            if (i.op == 0xB8 + r && i.len == 5) { v = rd32(s + 1) - (u32)(size_t)x->base; if (in_text(x, v)) { add_root(x, v); return 1; } return 0; }
            if (regs_written(&i) >> r & 1) return 0;
            continue;
        }
        if ((i.op >= 0x50 && i.op <= 0x57) || i.op == 0x68 || i.op == 0x6A || (i.op == 0xFF && (i.modrm >> 3 & 7) == 6)) {
            if (++n != arg) continue;
            if (i.op == 0x68) { v = rd32(s + i.len - 4) - (u32)(size_t)x->base; if (in_text(x, v)) { add_root(x, v); return 1; } return 0; }
            if (i.op >= 0x50 && i.op <= 0x57) { r = i.op & 7; continue; }
            return 0;
        }
    }
    return got;
}

/* Follows the code from everything in the to-do list, once for each address. */
static void explore(x87sse* x) {
    u32 hist[24]; int nh;
    ins i;
    while (x->ntodo && !x->oom) {
        u32 p = (u32)x->todo[--x->ntodo];
        nh = 0;
        while (in_text(x, p) && !(x->bf[p - x->va] & BF_INS)) {
            u32 o = p - x->va, k;
            decode(x, p, &i);
            if (i.cls == C_BAD) break;
            x->bf[o] |= BF_INS;
            for (k = 1; k < i.len && o + k < x->vs; k++) x->bf[o + k] |= BF_BODY;
            if (i.target != -1 && in_text(x, (u32)i.target)) {
                x->bf[(u32)i.target - x->va] |= i.cls == C_CALL ? BF_CALL : BF_TGT;
                if (!push_todo(x, (u32)i.target)) return;
            }
            if (i.cls == C_JMPI) {
                u32 t, c, q;
                if (find_table(x, &i, hist, nh, &t, &c))
                    for (q = 0; q < c; q++) {
                        u32 v = table_entry(x, t, q);
                        x->bf[v - x->va] |= BF_TGT;
                        if (in_text(x, t + 4 * q)) for (k = 0; k < 4; k++) x->bf[t + 4 * q + k - x->va] |= BF_TABLE;
                        if (!push_todo(x, v)) return;
                    }
            }
            if (i.cls == C_CALLI && slot_arg(x, &i)) find_routine(x, hist, nh, slot_arg(x, &i));
            if (i.cls == C_OTHER || i.cls == C_CALLI) { /* addresses of functions in the code */
                const u8* s = tx(x, p);
                for (k = i.ob + 1u; k + 4 <= i.len; k++) {
                    u32 v = rd32(s + k) - (u32)(size_t)x->base;
                    if (in_text(x, v) && start_like(x, v)) { x->bf[v - x->va] |= BF_PTR; if (!push_todo(x, v)) return; }
                }
            }
            if (i.cls == C_JMP || i.cls == C_JMPI || i.cls == C_RET || i.cls == C_STOP) break;
            if (nh == 24) { memmove(hist, hist + 1, 23 * 4); nh--; }
            hist[nh++] = p;
            p += i.len;
        }
    }
}

static int add_fn(x87sse* x, u32 rva, int strong) {
    fn* f;
    if (!grow(x, (void**)&x->f, &x->capf, x->nf + 1, sizeof(fn))) return 0;
    f = &x->f[x->nf++];
    memset(f, 0, sizeof *f);
    f->pub.rva = rva; f->pub.entry = x->base + rva; f->strong = (u8)strong; f->retp = 64; f->clob = 0xFF;
    return 1;
}

static int find_functions(x87sse* x) {
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(x->base + ((IMAGE_DOS_HEADER*)x->base)->e_lfanew);
    IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    u32 i, q, v;
    if (in_text(x, nt->OptionalHeader.AddressOfEntryPoint)) {
        x->bf[nt->OptionalHeader.AddressOfEntryPoint - x->va] |= BF_PTR;
        push_todo(x, nt->OptionalHeader.AddressOfEntryPoint);
    }
    v = nt->OptionalHeader.DataDirectory[0].VirtualAddress; /* exports */
    if (v && nt->OptionalHeader.DataDirectory[0].Size && v < x->image - sizeof(IMAGE_EXPORT_DIRECTORY)) {
        IMAGE_EXPORT_DIRECTORY* ed = (IMAGE_EXPORT_DIRECTORY*)(x->base + v);
        u32 at = ed->AddressOfFunctions, n = ed->NumberOfFunctions;
        if (n < 65536 && at < x->image && at + n * 4 <= x->image)
            for (i = 0; i < n; i++) {
                q = rd32(x->base + at + 4 * i);
                if (in_text(x, q)) { x->bf[q - x->va] |= BF_PTR; push_todo(x, q); }
            }
    }
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) { /* pointers in the data */
        u32 a = s[i].VirtualAddress, n = s[i].Misc.VirtualSize;
        if (a == x->va || a >= x->image || (s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        if (n > x->image - a) n = x->image - a;
        n = readable(x->base + a, n);
        for (q = 0; q + 4 <= n; q += 4) {
            v = rd32(x->base + a + q) - (u32)(size_t)x->base;
            if (in_text(x, v) && start_like(x, v)) { x->bf[v - x->va] |= BF_PTR; if (!push_todo(x, v)) return 0; }
        }
    }
    find_slots(x);
    explore(x);
    for (q = 0; q < x->vs; q++) if (x->bf[q] & (BF_CALL | BF_PTR)) x->bf[q] |= BF_ENTRY;
    /* what nothing seen so far refers to: looked at, but never enabled */
    for (q = 16 - (x->va & 15 ? x->va & 15 : 16); q + 16 < x->vs; q += 16) {
        u8 b = x->snap[q];
        if ((x->bf[q] & (BF_INS | BF_BODY | BF_TABLE)) || b == 0x90 || b == 0xCC || b == 0 || !start_like(x, x->va + q)) continue;
        x->bf[q] |= BF_CALL;
        if (!push_todo(x, x->va + q)) return 0;
        explore(x);
    }
    for (q = 0; q < x->vs && !x->oom; q++)
        if ((x->bf[q] & (BF_CALL | BF_PTR)) && (x->bf[q] & BF_INS)) add_fn(x, x->va + q, (x->bf[q] & BF_ENTRY) != 0);
    return !x->oom && hash_all(x);
}

/* ------------------------------------------------------------------ one function's control flow */

static i32 in_at(x87sse* x, u32 rva) {
    u32 h = (rva * 2654435761u) & (x->nih - 1);
    for (; x->ih[h]; h = (h + 1) & (x->nih - 1)) if (x->in[x->ih[h] - 1].off == rva) return x->ih[h] - 1;
    return -1;
}
static int in_hash(x87sse* x, u32 size) {
    i32 k;
    if (size != x->nih) { xfree(x, x->ih); x->ih = (i32*)xalloc(x, size * 4); x->nih = size; if (!x->ih) { x->nih = 0; return 0; } }
    else memset(x->ih, 0, size * 4);
    for (k = 0; k < x->n; k++) {
        u32 h = (x->in[k].off * 2654435761u) & (size - 1);
        while (x->ih[h]) h = (h + 1) & (size - 1);
        x->ih[h] = k + 1;
    }
    return 1;
}
static i32 in_add(x87sse* x, const ins* i) {
    u32 h, cap = (u32)x->capin;
    if ((u32)x->n + 1 > cap) {
        if (!grow(x, (void**)&x->in, &cap, (u32)x->n + 1, sizeof(ins))) return -1;
        x->capin = (i32)cap;
    }
    x->in[x->n++] = *i;
    if ((u32)x->n * 2 > x->nih) { if (!in_hash(x, x->nih ? x->nih * 2 : 4096)) return -1; return x->n - 1; }
    h = (i->off * 2654435761u) & (x->nih - 1);
    while (x->ih[h]) h = (h + 1) & (x->nih - 1);
    x->ih[h] = x->n;
    return x->n - 1;
}

/* Reads the function's instructions, from its entry, into x->in; links them. A jmp to another function is a
   tail call (br stays -1). Sets x->bad or x->hard. */
static void read_fn(x87sse* x, i32 fi) {
    u32 entry = x->f[fi].pub.rva, hist[24];
    int nh;
    i32 k, idx, last;
    ins i;
    x->n = 0; x->where = 0; x->bad = x->hard = 0; x->nsw = x->nswt = 0; x->ntodo = 0; x->cfn = fi;
    if (!in_hash(x, 4096)) return;
    push_todo(x, entry);
    while (x->ntodo && !x->bad && !x->oom) {
        u32 p = (u32)x->todo[--x->ntodo];
        nh = 0; last = -1;
        for (;;) {
            if (!in_text(x, p)) { x->bad = "runs out of the code section"; break; }
            idx = in_at(x, p);
            if (idx >= 0) { if (last >= 0) x->in[last].next = idx; break; }
            decode(x, p, &i);
            if (i.cls == C_BAD) { x->bad = "an instruction that isn't known"; break; }
            idx = in_add(x, &i);
            if (idx < 0) return;
            if (last >= 0) x->in[last].next = idx;
            last = idx;
            if (x->n > 60000) { x->bad = "too long"; break; }
            if (i.cls == C_JCC || i.cls == C_LOOP) {
                if (!in_text(x, (u32)i.target)) { x->bad = "jumps out of the code section"; break; }
                push_todo(x, (u32)i.target);
            } else if (i.cls == C_JMP) {
                i32 g;
                if (!in_text(x, (u32)i.target)) { x->bad = "jumps out of the code section"; break; }
                g = fn_at(x, (u32)i.target);
                if (g < 0 || g == fi || !x->f[g].strong || in_at(x, (u32)i.target) >= 0) push_todo(x, (u32)i.target);
                break;
            } else if (i.cls == C_JMPI) {
                u32 t, c, q;
                if (find_table(x, &i, hist, nh, &t, &c)) {
                    swt* w;
                    if (!grow(x, (void**)&x->sw, &x->capsw, x->nsw + 1, sizeof(swt))) return;
                    if (!grow(x, (void**)&x->swt_t, &x->capswt, x->nswt + c, 4)) return;
                    w = &x->sw[x->nsw]; w->table = t; w->count = c; w->first = (i32)x->nswt;
                    x->in[idx].sw = (i32)x->nsw++;
                    for (q = 0; q < c; q++) { u32 v = table_entry(x, t, q); x->swt_t[x->nswt++] = (i32)v; push_todo(x, v); }
                } else {
                    const u8* s = tx(x, p); int r; u32 d;
                    if (plain_base(&i, s, &r, &d)) { x->bad = "a jump table whose size isn't known"; break; }
                }
                break;
            } else if (i.cls == C_RET || i.cls == C_STOP) break;
            if (nh == 24) { memmove(hist, hist + 1, 23 * 4); nh--; }
            hist[nh++] = p;
            p += i.len;
        }
    }
    if (x->bad || x->oom) return;
    for (k = 0; k < x->n; k++) {
        ins* j = &x->in[k];
        if (j->cls == C_JCC || j->cls == C_LOOP || j->cls == C_JMP) {
            j->br = in_at(x, (u32)j->target);
            if (j->br >= 0) x->in[j->br].tgt = 1;
        }
        if (j->sw >= 0) {
            u32 q; swt* w = &x->sw[j->sw];
            for (q = 0; q < w->count; q++) {
                i32 t = in_at(x, (u32)x->swt_t[w->first + (i32)q]);
                x->swt_t[w->first + (i32)q] = t; x->in[t].tgt = 1;
            }
        }
    }
}

static int order_ins(x87sse* x) { /* x->order: indices by address; also finds overlaps */
    u32* a = (u32*)xalloc(x, (u32)x->n * 4 + 4);
    i32 k;
    xfree(x, x->order); x->order = 0;
    if (!a) return 0;
    for (k = 0; k < x->n; k++) a[k] = x->in[k].off;
    sort32(a, (u32)x->n);
    for (k = 0; k < x->n; k++) {
        i32 j = in_at(x, a[k]);
        if (k + 1 < x->n && a[k] + x->in[j].len > a[k + 1]) x->bad = "overlapping instructions";
        a[k] = (u32)j;
    }
    x->order = (i32*)a;
    return 1;
}

/* succ(i, n): the n-th instruction that may follow i, -1 when there are no more */
static i32 succ(x87sse* x, const ins* i, u32 n) {
    if (i->cls == C_RET || i->cls == C_STOP) return -1;
    if (i->next >= 0) { if (!n) return i->next; n--; }
    if (i->br >= 0) { if (!n) return i->br; n--; }
    if (i->sw >= 0 && n < x->sw[i->sw].count) return x->swt_t[x->sw[i->sw].first + (i32)n];
    return -1;
}

/* ------------------------------------------------------------------ the stack depth */

/* Depths are sums c + v1 + v2 ...: each v is a call whose result isn't known, 0 or 1 value left in st0. */

static int need_of(const ins* i) { /* values an x87 instruction reads */
    switch (i->xop) {
    case X_FLD: return i->mt == M_REG ? i->si + 1 : 0;
    case X_XCH: return i->si + 1;
    case X_CONST: case X_NOP: case X_SWAX: case X_CW: case X_HARD: return 0;
    case X_FST: case X_ARITH: case X_COM: case X_COMI: return i->mt == M_REG ? i->si + 1 : 1;
    case X_NAT2: case X_NAT2P: return 2;
    default: return 1;
    }
}
static int delta_of(const ins* i) {
    switch (i->xop) {
    case X_FLD: case X_CONST: case X_NATPUSH: return 1;
    case X_NAT2P: return -1;
    default: return -(int)i->pop;
    }
}
static void need_con(x87sse* x, i32 at, const expr* e, int n) { /* e >= n */
    con* c;
    if (!grow(x, (void**)&x->cons, &x->capcons, x->ncons + 1, sizeof(con))) return;
    c = &x->cons[x->ncons++]; memset(c, 0, sizeof *c);
    c->at = at; c->ac = e->c; c->av = e->v; c->an = e->n; c->bc = n;
}
static void same_con(x87sse* x, i32 at, const expr* a, const expr* b) {
    con* c;
    if (a->c == b->c && a->n == b->n && (a->v == b->v || !a->n)) return;
    if (!grow(x, (void**)&x->cons, &x->capcons, x->ncons + 1, sizeof(con))) return;
    c = &x->cons[x->ncons++];
    c->eq = 1; c->at = at; c->ac = a->c; c->av = a->v; c->an = a->n; c->bc = b->c; c->bv = b->v; c->bn = b->n;
}
static int new_var(x87sse* x, i32 site) {
    u32 c1 = (u32)x->capvars, c2 = c1, c3 = c1, n = (u32)x->nvars + 1;
    if (!grow(x, (void**)&x->lo, &c1, n, 1) || !grow(x, (void**)&x->hi, &c2, n, 1) || !grow(x, (void**)&x->vsite, &c3, n, 4)) return -1;
    x->capvars = (i32)c1; x->lo[x->nvars] = 0; x->hi[x->nvars] = 1; x->vsite[x->nvars] = site;
    return x->nvars++;
}
static void add_var(x87sse* x, expr* e, i32 v) {
    if (!grow(x, (void**)&x->var, &x->capvar, x->nvar_l + (u32)e->n + 1, 4)) return;
    memcpy(x->var + x->nvar_l, x->var + e->v, (u32)e->n * 4);
    e->v = (i32)x->nvar_l; x->var[x->nvar_l + (u32)e->n] = v; e->n++; x->nvar_l += (u32)e->n;
}
/* does it plainly use EAX as a value or an address? */
static int uses_eax(const x87sse* x, const ins* i) {
    int reg = (i->modrm >> 3) & 7, rm = i->modrm & 7, b = i->op;
    if (i->mb && i->modrm < 0xC0) {
        const u8* s = x->snap + (i->off - x->va);
        if (rm == 4 ? (s[i->mb + 1] & 7) == 0 && !(i->modrm < 0x40 && (s[i->mb + 1] & 7) == 5) : rm == 0) return 1;
        return i->cls == C_OTHER && !i->two && (b == 0x89 || b == 0x3B || b == 0x39 || b == 0x85) && reg == 0;
    }
    if (i->cls != C_OTHER || i->two) return 0;
    if (b == 0x50 || b == 0xA3 || b == 0x3D || b == 0xA9 || b == 0x25 || b == 0x05 || b == 0x2D) return 1;
    if (!i->mb) return 0;
    if (b == 0x85 || b == 0x3B || b == 0x39) return (reg == 0 || rm == 0) && !(reg == rm && b != 0x85);
    if (b == 0x84) return i->modrm == 0xC0;
    if (b == 0x8B || b == 0x83 || b == 0x81) return rm == 0;
    return b == 0x89 && reg == 0;
}
/* after a call: is EAX used before it is written? then the call returned an integer, so nothing in st0 */
static int eax_read_after(x87sse* x, i32 k) {
    int n, rd, wr;
    for (n = 0; n < 12 && k >= 0; n++) {
        const ins* i = &x->in[k];
        if (i->cls == C_X87 && i->xop != X_SWAX && need_of(i) > 0) return 0;
        if (uses_eax(x, i)) return 1;
        eax_use(x, i, &rd, &wr);
        if (rd || wr || i->cls == C_JCC || i->cls == C_JMP || i->cls == C_RET || i->cls == C_STOP) return 0;
        k = i->next;
    }
    return 0;
}

static int evalx(x87sse* x, i32 c, i32 v, i32 n) { i32 k; for (k = 0; k < n; k++) c += x->lo[x->var[v + k]]; return c; }

/* Narrows the unknowns by every constraint until nothing changes; 0 if two can't both hold. */
static int propagate(x87sse* x, int nret, const expr* rete, int* below) {
    u32 q; int again;
    /* the function leaves 0 or 1 value: an upper bound that settles calls whose results would be left over */
    do {
        again = 0;
        for (q = 0; q <= x->ncons; q++) {
            con* c = q < x->ncons ? &x->cons[q] : 0;
            i32 av = c ? c->av : rete->v, an = c ? c->an : rete->n, ac = c ? c->ac : rete->c, t;
            int lo = ac, hi = ac;
            for (t = 0; t < an; t++) { lo += x->lo[x->var[av + t]]; hi += x->hi[x->var[av + t]]; }
            if (!c) { /* the return: at most 1 */
                if (nret && lo == 1 && hi > 1) for (t = 0; t < an; t++) { i32 v = x->var[av + t]; if (x->lo[v] != x->hi[v]) { x->hi[v] = 0; again = 1; } }
                continue;
            }
            if (!c->eq) {
                if (hi < c->bc) { if (c->bc - hi > *below) *below = c->bc - hi; continue; }
                if (hi == c->bc && lo < hi) for (t = 0; t < an; t++) { i32 v = x->var[av + t]; if (x->lo[v] != x->hi[v]) { x->lo[v] = 1; again = 1; } }
            } else {
                /* take away the calls both sides share (their lists grow from a common start) */
                i32 s = 0, w;
                int l2 = c->bc, h2 = c->bc;
                while (s < an && s < c->bn && x->var[av + s] == x->var[c->bv + s]) s++;
                lo = hi = ac;
                for (w = s; w < an; w++) { lo += x->lo[x->var[av + w]]; hi += x->hi[x->var[av + w]]; }
                for (w = s; w < c->bn; w++) { l2 += x->lo[x->var[c->bv + w]]; h2 += x->hi[x->var[c->bv + w]]; }
                if (hi < l2 || h2 < lo) { x->where = x->in[c->at].off; return 0; }
                if (hi == l2 && (lo < hi || l2 < h2)) {
                    for (w = s; w < an; w++) { i32 v = x->var[av + w]; if (x->lo[v] != x->hi[v]) { x->lo[v] = 1; again = 1; } }
                    for (w = s; w < c->bn; w++) { i32 v = x->var[c->bv + w]; if (x->lo[v] != x->hi[v]) { x->hi[v] = 0; again = 1; } }
                } else if (h2 == lo && (lo < hi || l2 < h2)) {
                    for (w = s; w < an; w++) { i32 v = x->var[av + w]; if (x->lo[v] != x->hi[v]) { x->hi[v] = 0; again = 1; } }
                    for (w = s; w < c->bn; w++) { i32 v = x->var[c->bv + w]; if (x->lo[v] != x->hi[v]) { x->lo[v] = 1; again = 1; } }
                }
            }
        }
    } while (again);
    return 1;
}

/* Settles the depth before every instruction (ins.d), what each call leaves, and the function's own summary.
   x->bad says why not. *need: values it takes from its caller's stack; *net: what it leaves; *sure: both certain. */
static void solve(x87sse* x, int* net, int* need, int* sure) {
    i32 k, nret = 0;
    u32 q;
    int below = 0;
    u8* open;
    expr e, rete;
    *net = 0; *need = 0; *sure = 0;
    rete.c = rete.v = rete.n = 0;
    xfree(x, x->ex); x->ex = (expr*)xalloc(x, (u32)x->n * sizeof(expr));
    if (!x->ex) return;
    x->ncons = 0; x->nvars = 0; x->nvar_l = 0; x->ntodo = 0;
    for (k = 0; k < x->n; k++) x->ex[k].n = -1;
    x->ex[0].c = x->ex[0].v = x->ex[0].n = 0;
    push_todo(x, 0);
    while (x->ntodo && !x->oom && !x->bad) {
        k = x->todo[--x->ntodo];
        for (;;) {
            ins* i = &x->in[k];
            i32 nx = i->next, g;
            int leaves = 0;
            e = x->ex[k];
            if (i->cls == C_X87) {
                int n = need_of(i);
                if (i->xop == X_HARD) { x->bad = "an x87 instruction whose effect on the stack isn't followed"; break; }
                if (n) need_con(x, k, &e, n);
                e.c += delta_of(i);
            } else if (i->cls == C_SIMD) {
                if (!x->hard) x->hard = "MMX, 3DNow! or SSE code";
                if (!i->two) { x->bad = "MMX"; break; }
                if (i->op == 0x77 || i->op == 0x0E) { x->bad = "MMX or 3DNow! code"; break; }
            } else if (i->cls == C_CALL || i->cls == C_CALLI || (i->cls == C_JMP && i->br < 0) || (i->cls == C_JMPI && i->sw < 0)) {
                g = i->target != -1 ? fn_at(x, (u32)i->target) : -1;
                if (g >= 0 && x->f[g].known) {
                    if (x->f[g].need) need_con(x, k, &e, x->f[g].need);
                    i->need = x->f[g].need; i->retp = x->f[g].retp; i->var = -1; i->net = (u8)(8 + x->f[g].net);
                    e.c += x->f[g].net;
                } else {
                    if (i->target != -1 && !in_text(x, (u32)i->target) && !x->hard) x->hard = "calls out of the code section";
                    i->need = 0; i->retp = 64;
                    i->var = new_var(x, k);
                    if (i->var < 0) return;
                    if (i->cls != C_JMP && i->cls != C_JMPI && nx >= 0 && eax_read_after(x, nx)) { x->hi[i->var] = 0; }
                    else add_var(x, &e, i->var);
                }
                leaves = i->cls == C_JMP || i->cls == C_JMPI;
            }
            if (i->cls == C_RET || leaves) {
                if (!nret++) rete = e; else same_con(x, k, &rete, &e);
                break;
            }
            if (i->cls == C_STOP) break;
            if (i->sw >= 0) {
                swt* w = &x->sw[i->sw];
                for (q = 0; q < w->count; q++) {
                    i32 t = x->swt_t[w->first + (i32)q];
                    if (x->ex[t].n < 0) { x->ex[t] = e; push_todo(x, (u32)t); } else same_con(x, t, &x->ex[t], &e);
                }
                break;
            }
            if (i->br >= 0) {
                if (i->cls == C_JMP) nx = i->br;
                else if (x->ex[i->br].n < 0) { x->ex[i->br] = e; push_todo(x, (u32)i->br); }
                else same_con(x, i->br, &x->ex[i->br], &e);
            }
            if (nx < 0) { x->bad = "runs off its end"; break; }
            if (x->ex[nx].n >= 0) { same_con(x, nx, &x->ex[nx], &e); break; }
            x->ex[nx] = e; k = nx;
        }
    }
    if (x->bad || x->oom) return;
    if (!propagate(x, nret, &rete, &below)) { x->bad = "paths meet with different x87 stack depths"; if (x->where) say(x, "conflict at ", x->where, 16, "", ""); return; }
    /* certain summary: no unknown left in the return's depth */
    *sure = nret > 0;
    for (k = 0; k < rete.n; k++) { i32 v = x->var[rete.v + k]; if (x->lo[v] != x->hi[v]) *sure = 0; }
    if (below && x->nvars) *sure = 0;
    /* What is still open can't be told from the code, but it needn't be, as long as the stack is empty (as this
       counts it) at every such call: take a call as leaving nothing unless something needs a value, and then the
       last call that could have left it. If that is wrong for one of them, the stack has a value more or less
       under what is counted, which nothing here ever touches, and the same value on top when one is used. */
    open = (u8*)xalloc(x, (u32)x->nvars + 1);
    if (!open) return;
    for (k = 0; k < x->nvars; k++) open[k] = x->lo[k] != x->hi[k];
    for (q = 0; q < x->ncons && !x->bad; q++) {
        con* c = &x->cons[q];
        int a = evalx(x, c->ac, c->av, c->an), b = c->eq ? evalx(x, c->bc, c->bv, c->bn) : c->bc - below, t = below;
        i32 v = c->av, n = c->an, m;
        if (c->eq ? a == b : a >= b) continue;
        if (a > b) { v = c->bv; n = c->bn; }
        for (m = n - 1; m >= 0; m--) if (x->lo[x->var[v + m]] != x->hi[x->var[v + m]]) break;
        if (m < 0) { x->bad = "a call's result (none, or a value in st0) isn't settled"; break; }
        x->lo[x->var[v + m]] = 1;
        if (!propagate(x, nret, &rete, &t) || t != below) { x->bad = "a call's result (none, or a value in st0) isn't settled"; break; }
        q = (u32)-1; /* from the start again */
    }
    if (x->bad) { xfree(x, open); return; }
    *net = evalx(x, rete.c, rete.v, rete.n); *need = below;
    for (k = 0; k < x->n; k++) {
        ins* i = &x->in[k];
        int d = evalx(x, x->ex[k].c, x->ex[k].v, x->ex[k].n);
        if (d + below < 0) { x->bad = "the x87 stack goes below what the function was given"; xfree(x, open); return; }
        if (d > 8 || (i->cls == C_X87 && d + delta_of(i) > 8)) { x->bad = "more than 8 values on the x87 stack"; xfree(x, open); return; }
        i->d = (u8)(d < 0 ? 0 : d);
        if (i->var >= 0) {
            i->net = (u8)(8 + x->lo[i->var]);
            if (d > 0 && !x->bad) { /* it may leave a value or take some: what is kept would be mistaken */
                x->bad = "values kept across a call to a function that isn't known"; xfree(x, open); return;
            }
        }
    }
    xfree(x, open);
    if (nret && (*net > 1 || (*net < 0 && !below))) { x->bad = "leaves more than one value"; return; }
    if (below > 2) { x->bad = "takes more than two values from its caller's x87 stack"; return; }
    for (k = 0; k < x->n; k++) if (x->in[k].cls == C_X87 && x->in[k].xop == X_CW && !x->hard) x->hard = "changes the FPU's control word";
    if (below && !x->hard) x->hard = "takes values from its caller's x87 stack";
}

/* ------------------------------------------------------------------ the precision of every value */

/* significant bits of a constant; 0 for zero; big if it isn't finite or is outside a float's normal range */
static int bits_of(const u8* p, int size) {
    uint64_t v, m; int e, n = 53;
    if (size == 4) {
        u32 f = rd32(p);
        e = (int)(f >> 23 & 255); m = f & 0x7FFFFF;
        if (!e && !m) return 0;
        if (!e || e == 255) return 24;
        m |= 0x800000; n = 24;
    } else {
        memcpy(&v, p, 8);
        e = (int)(v >> 52 & 2047); m = v & 0xFFFFFFFFFFFFFull;
        if (!e && !m) return 0;
        if (e < 1023 - 126 || e > 1023 + 127) return 53;
        m |= 1ull << 52;
    }
    while (!(m & 1)) { m >>= 1; n--; }
    return n;
}
/* the fixed address of an instruction's memory operand, if it is one in a read-only section */
static int ro_operand(x87sse* x, const ins* i, u32 n, u32* rva) {
    if (!i->mb || (i->modrm & 0xC7) != 5 || (i->pfx & P_SEG)) return 0;
    *rva = rd32(tx(x, i->off) + i->mb + 1) - (u32)(size_t)x->base;
    return in_ro(x, *rva, n);
}
static int mem_bits(x87sse* x, const ins* i) {
    u32 a;
    switch (i->mt) {
    case M_32: return ro_operand(x, i, 4, &a) ? bits_of(x->base + a, 4) : 24;
    case M_64: return ro_operand(x, i, 8, &a) ? bits_of(x->base + a, 8) : 53;
    case M_I16: return 16;
    case M_I32: return 32;
    default: return 64;
    }
}
/* bits of an exact product; one bit is a power of two */
static int mul_bits(int a, int b) { return !a || !b ? 1 : a == 1 ? b : b == 1 ? a : a + b; }
static int res_bits(x87sse* x, int aop, int a, int b) {
    int n = x->o.pc24 ? 24 : 53;
    if (aop == 1 && mul_bits(a, b) < n) n = mul_bits(a, b);
    return n;
}
/* the slots' precision after an instruction */
static void flow_bits(x87sse* x, const ins* i, u8* p) {
    int d = i->d, t = d - 1, o, k, b;
    if (i->cls == C_CALL || i->cls == C_CALLI || ((i->cls == C_JMP || i->cls == C_JMPI) && i->br < 0 && i->sw < 0)) {
        int net = (int)i->net - 8, f = d - i->need;
        for (k = f < 0 ? 0 : f; k < 8; k++) p[k] = k < d + net ? i->retp : 0;
        return;
    }
    if (i->cls != C_X87 || d < need_of(i)) return; /* the second: only in functions that take values */
    o = d - 1 - i->si;
    switch (i->xop) {
    case X_FLD: if (d < 8) p[d] = (u8)(i->mt == M_REG ? p[d - 1 - i->si] : mem_bits(x, i)); break;
    case X_CONST: if (d < 8) p[d] = (u8)(i->modrm == 0xE8 ? 1 : i->modrm == 0xEE ? 0 : 64); break;
    case X_FST: if (i->mt == M_REG) p[o] = p[t]; break;
    case X_XCH: b = p[t]; p[t] = p[o]; p[o] = (u8)b; break;
    case X_ARITH:
        b = i->mt == M_REG ? p[i->dst ? t : o] : mem_bits(x, i);
        k = i->dst ? o : t;
        p[k] = (u8)res_bits(x, i->aop, p[k], b);
        break;
    case X_SQRT: p[t] = (u8)(x->o.pc24 ? 24 : 53); break;
    case X_NAT1: if (i->modrm != 0xFC && i->modrm != 0xE5) p[t] = 64; break;
    case X_NAT2: p[t] = 64; break;
    case X_NAT2P: p[t - 1] = 64; break;
    case X_NATPUSH: p[t] = 64; if (d < 8) p[d] = 64; break;
    default: break;
    }
    k = d + delta_of(i);
    if (k < 0) k = 0;
    for (; k < 8; k++) p[k] = 0;
}
static int join_bits(ins* to, const u8* p) {
    int k, ch = 0;
    if (!to->live) { memcpy(to->pin, p, 8); to->live = 1; return 1; } /* live: here, "reached" */
    for (k = 0; k < 8; k++) if (p[k] > to->pin[k]) { to->pin[k] = p[k]; ch = 1; }
    return ch;
}
/* returns the precision of what the function leaves */
static int precision(x87sse* x) {
    i32 k; int ch, r = 0; u32 q; u8 p[8];
    for (k = 0; k < x->n; k++) { x->in[k].live = 0; memset(x->in[k].pin, 0, 8); }
    memset(p, 64, 8); /* what a caller's stack holds, for functions that take from it */
    if (x->in[0].d == 0) memset(p, 0, 8);
    join_bits(&x->in[0], p);
    do {
        ch = 0;
        for (k = 0; k < x->n; k++) {
            ins* i = &x->in[x->order[k]];
            if (!i->live) continue;
            memcpy(p, i->pin, 8);
            flow_bits(x, i, p);
            if (i->cls == C_RET) { if (i->d > 0 && p[i->d - 1] > r) r = p[i->d - 1]; continue; }
            if ((i->cls == C_JMP || i->cls == C_JMPI) && i->br < 0 && i->sw < 0) { r = 64; continue; }
            if (i->next >= 0) ch |= join_bits(&x->in[i->next], p);
            if (i->br >= 0) ch |= join_bits(&x->in[i->br], p);
            if (i->sw >= 0) for (q = 0; q < x->sw[i->sw].count; q++) ch |= join_bits(&x->in[x->swt_t[x->sw[i->sw].first + (i32)q]], p);
        }
    } while (ch);
    return r;
}

/* ------------------------------------------------------------------ flags, AX, and how each compare is done */

static int is_com(const ins* i) { return i->cls == C_X87 && i->xop == X_COM; }

static void live_flags(x87sse* x) { /* ins.live: flags the original code still reads after it */
    i32 k; int ch; u32 q;
    for (k = 0; k < x->n; k++) x->in[k].live = 0;
    do {
        ch = 0;
        for (k = x->n - 1; k >= 0; k--) {
            ins* i = &x->in[x->order[k]];
            int out = 0;
#define LIVE_IN(t) ((x->in[t].live & ~x->in[t].kill) | x->in[t].rd)
            if (i->cls == C_CALL || i->cls == C_CALLI || i->cls == C_RET) out = 0;
            else {
                if (i->next >= 0) out |= LIVE_IN(i->next);
                if (i->br >= 0) out |= LIVE_IN(i->br);
                if (i->sw >= 0) for (q = 0; q < x->sw[i->sw].count; q++) out |= LIVE_IN(x->swt_t[x->sw[i->sw].first + (i32)q]);
            }
            if (out != i->live) { i->live = (u8)out; ch = 1; }
        }
    } while (ch);
}

/* AX after the fnstsw at k: only C0, C2 and C3 of it are used (the rest differs with lahf) */
static int ax_fits(x87sse* x, i32 k, u8* seen) {
    i32 s; u32 n; int rd, wr; i32 j;
    for (j = 0; j < x->n; j++) seen[j] = 0;
    x->ntodo = 0;
    for (n = 0; (s = succ(x, &x->in[k], n)) >= 0; n++) push_todo(x, (u32)s << 2 | 3);
    while (x->ntodo && !x->oom) {
        u32 v = (u32)x->todo[--x->ntodo]; int dirty = (int)(v & 3);
        const ins* i; const u8* b;
        j = (i32)(v >> 2);
        if (seen[j] >> dirty & 1) continue;
        seen[j] |= (u8)(1 << dirty);
        i = &x->in[j]; b = tx(x, i->off);
        if (i->cls == C_OTHER && !i->two) {
            u32 im;
            if (i->op == 0xF6 && i->modrm == 0xC4) { if (b[i->len - 1] & ~0x45) return 0; rd = wr = 0; }         /* test ah, imm */
            else if (i->op == 0x80 && i->modrm == 0xE4) { if (b[i->len - 1] & ~0x45) return 0; rd = 0; wr = 2; } /* and ah, imm */
            else if (i->op == 0x25 && !(i->pfx & P_66)) { im = rd32(b + i->len - 4); if (im & 0xBAFF) return 0; rd = 0; wr = 3; }
            else if (i->op == 0xA9 && !(i->pfx & P_66)) { im = rd32(b + i->len - 4); if (im & 0xBAFF) return 0; rd = wr = 0; }
            else if (i->op == 0x9E) rd = wr = 0; /* sahf */
            else eax_use(x, i, &rd, &wr);
        } else eax_use(x, i, &rd, &wr);
        if (rd & dirty) return 0;
        dirty &= ~wr;
        if (!dirty) continue;
        for (n = 0; (s = succ(x, i, n)) >= 0; n++) push_todo(x, (u32)s << 2 | (u32)dirty);
    }
    return 1;
}

/* from the compare at k, can AH be written at once: EAX isn't touched on any way to an fnstsw */
static int early_fits(x87sse* x, i32 k, u8* seen) {
    i32 s, j; u32 n; int rd, wr;
    for (j = 0; j < x->n; j++) seen[j] = 0;
    x->ntodo = 0;
    for (n = 0; (s = succ(x, &x->in[k], n)) >= 0; n++) push_todo(x, (u32)s);
    while (x->ntodo && !x->oom) {
        const ins* i;
        j = x->todo[--x->ntodo];
        if (seen[j]) continue;
        seen[j] = 1; i = &x->in[j];
        if (i->cls == C_X87 && i->xop == X_SWAX) continue;
        if (is_com(i) || i->cls == C_CALL || i->cls == C_CALLI || i->cls == C_RET || i->cls == C_JMPI || i->cls == C_STOP) return 0;
        eax_use(x, i, &rd, &wr);
        if (rd || wr) return 0;
        for (n = 0; (s = succ(x, i, n)) >= 0; n++) push_todo(x, (u32)s);
    }
    return 1;
}

static int com_wide(const ins* i) { /* an operand that isn't a double */
    int t = i->d - 1;
    return i->pin[t] > 53 || (i->mt == M_REG && i->pin[t - i->si] > 53) || i->mt == M_I64;
}

/* Chooses for every compare and fnstsw: comisd with lahf at the fnstsw; lahf at once; or the x87's own. */
static void choose_compares(x87sse* x) {
    u8* seen = (u8*)xalloc(x, (u32)x->n + 1);
    u8* back = (u8*)xalloc(x, (u32)x->n + 1);
    u8* src = (u8*)xalloc(x, (u32)x->n + 1); /* what wrote the x87 status before each instruction: 1 comisd, flags intact; 2 the same, flags lost;
                                              4 lahf done; 8 the x87; 16 unknown */
    i32 k, s, j, m; u32 n; int ch, again;
    if (!seen || !src || !back) return;
    for (k = 0; k < x->n; k++) {
        ins* i = &x->in[k];
        if (is_com(i)) i->mode = (u8)(com_wide(i) || i->live ? CM_NATIVE : CM_SSE);
    }
    do {
        again = 0;
        for (k = 0; k < x->n; k++) src[k] = 0;
        src[0] = 16;
        do {
            ch = 0;
            for (k = 0; k < x->n; k++) {
                const ins* i = &x->in[j = x->order[k]];
                u8 o = src[j];
                if (!o) continue;
                if (is_com(i)) o = i->mode == CM_SSE ? 1 : i->mode == CM_EARLY ? 4 : 8;
                else if (i->cls == C_X87) { if (i->xop >= X_NAT1 && i->xop <= X_NATPUSH) o = 8; else if (i->may && (o & 1)) o = (u8)((o & ~1) | 2); }
                else if (i->cls == C_CALL || i->cls == C_CALLI) o = 16;
                else if (i->may && (o & 1)) o = (u8)((o & ~1) | 2);
                for (n = 0; (s = succ(x, i, n)) >= 0; n++) if ((src[s] | o) != src[s]) { src[s] |= o; ch = 1; }
            }
        } while (ch);
        for (k = 0; k < x->n; k++) {
            ins* i = &x->in[k];
            int want;
            if (i->cls != C_X87 || i->xop != X_SWAX) continue;
            j = src[k];
            if (j == 8 || j == 16 || j == 24 || j == 0) { i->mode = CM_NATIVE; continue; }
            if (!ax_fits(x, k, seen)) want = CM_NATIVE;
            else if (j == 1) { i->mode = CM_SSE; continue; }
            else if (j == 4) { i->mode = CM_EARLY; continue; }
            else want = j & ~7 ? CM_NATIVE : CM_EARLY;
            for (j = 0; j < x->n; j++) back[j] = 0; /* every compare that reaches it has to change */
            back[k] = 1;
            do {
                ch = 0;
                for (m = x->n - 1; m >= 0; m--) {
                    j = x->order[m];
                    if (back[j]) continue;
                    for (n = 0; (s = succ(x, &x->in[j], n)) >= 0; n++)
                        if (back[s] && (s == k || !is_com(&x->in[s]))) { back[j] = 1; ch = 1; break; }
                }
            } while (ch);
            for (m = 0; m < x->n; m++) if (back[m] && is_com(&x->in[m])) {
                back[m] = 2;
                if (want == CM_EARLY && x->in[m].mode != CM_SSE) want = CM_NATIVE;
                if (want == CM_EARLY && !early_fits(x, m, seen)) want = CM_NATIVE;
            }
            for (m = 0; m < x->n; m++) if (back[m] == 2 && x->in[m].mode < want) { x->in[m].mode = (u8)want; again = 1; }
            if (!again) i->mode = CM_NATIVE;
            if (again) break;
        }
    } while (again && !x->oom);
    xfree(x, seen); xfree(x, src); xfree(x, back);
}

/* the original's flags, read after an instruction, plus those a comisd carries to its lahf */
static void live_all(x87sse* x) {
    i32 k;
    for (k = 0; k < x->n; k++) if (x->in[k].cls == C_X87 && x->in[k].xop == X_SWAX) x->in[k].rd = x->in[k].mode == CM_SSE ? F_ALL : 0;
    for (k = 0; k < x->n; k++) if (is_com(&x->in[k])) x->in[k].kill = x->in[k].mode == CM_SSE ? F_ALL : 0;
    live_flags(x);
}

/* ------------------------------------------------------------------ analysing every function */

static int is_ftol(x87sse* x, u32 rva) {
    static const u8 pat[] = { 0x55,0x8B,0xEC,0x83,0xC4,0xF4,0x9B,0xD9,0x7D,0xFE,0x9B,0x66,0x8B,0x45,0xFE,0x80,0xCC,0x0C,0x66,0x89,0x45,0xFC,
                              0xD9,0x6D,0xFC,0xDF,0x7D,0xF4,0xD9,0x6D,0xFE,0x8B,0x45,0xF4,0x8B,0x55,0xF8,0xC9,0xC3 };
    return rva + sizeof pat <= x->va + x->vs && !memcmp(tx(x, rva), pat, sizeof pat);
}

/* The C runtime's power, fmod and arc cosine helpers work on the x87 stack and juggle its environment, so they
   can't be followed; they are known by their code (0x100: any byte). What they take, and what that becomes: */
static int is_helper(x87sse* x, u32 rva, int* need, int* net) {
    enum { A = 0x100 };
    static const u16 two[] = { 0x83,0xEC,0x10,0xD9,0xC9,0xDD,0x1C,0x24,0xDD,0x54,0x24,0x08,0x8B,0x44,0x24,0x0C,0xE8,A,A,A,A,0x83,0xC4,0x10,0xC3 };
    static const u16 one[] = { 0x83,0xEC,0x08,0xDD,0x14,0x24,0xE8,A,A,A,A,0xE8,A,A,A,A,0x83,0xC4,0x08,0xC3 };
    static const u16 disp2[] = { 0x55,0x8B,0xEC,0x81,0xC4,0x30,0xFD,0xFF,0xFF,0x53,0x9B,0xD9,0xBD,0x5C,0xFF,0xFF,0xFF,0x9B,0x83,0x3D,A,A,A,A,
                                 0x00,0x74,0x14,0xE8,A,A,A,A,0x80,0x8D,0x38,0xFD,0xFF,0xFF,0x03,0xE8,A,A,A,A,0x5B,0xC9,0xC3 };
    static const struct { const u16* p; int n, need, net; } pat[3] = { { two, 25, 2, -1 }, { one, 20, 1, 0 }, { disp2, 47, 2, -1 } };
    int k, j;
    if (tx(x, rva)[0] == 0xBA && tx(x, rva)[5] == 0xE9) rva += 10 + rd32(tx(x, rva) + 6); /* mov edx, table; jmp */
    if (!in_text(x, rva)) return 0;
    for (k = 0; k < 3; k++) {
        if (rva + (u32)pat[k].n > x->va + x->vs) continue;
        for (j = 0; j < pat[k].n && (pat[k].p[j] == A || pat[k].p[j] == tx(x, rva)[j]); j++) {}
        if (j == pat[k].n) { *need = pat[k].need; *net = pat[k].net; return 1; }
    }
    return 0;
}

/* fills x->in with the solved function; sets pub.why */
static void analyse(x87sse* x, i32 fi) {
    int net, need, sure, p;
    fn* f = &x->f[fi];
    read_fn(x, fi);
    if (!x->bad && !x->oom) order_ins(x);
    if (!x->bad && !x->oom) {
        solve(x, &net, &need, &sure);
        if (!x->bad && !x->oom) {
            p = precision(x);
            f->known = (u8)sure;
            if (sure) { f->net = (signed char)net; f->need = (u8)need; f->retp = (u8)(need ? 64 : net > 0 ? p : 0); }
        } else f->known = 0;
    }
    if (is_helper(x, f->pub.rva, &need, &net)) {
        f->known = 1; f->need = (u8)need; f->net = (signed char)net; f->retp = 64; x->hard = "a C runtime helper that works on the x87 stack";
    }
    f->pub.leaves = f->known ? f->net : -1;
    f->pub.why = x->bad ? x->bad : x->hard;
}

static void make_ranges(x87sse* x, fn* f) { /* the original bytes the copy stands for */
    i32 k; u32 n = 0, size = 0, q;
    range* r = (range*)xalloc(x, ((u32)x->n + x->nsw) * sizeof(range));
    if (!r) return;
    for (k = 0; k < x->n; k++) {
        const ins* i = &x->in[x->order[k]];
        if (n && r[n - 1].b == i->off) r[n - 1].b += i->len; else { r[n].a = i->off; r[n].b = i->off + i->len; n++; }
        size += i->len;
    }
    for (q = 0; q < x->nsw; q++) if (in_text(x, x->sw[q].table)) { r[n].a = x->sw[q].table; r[n].b = r[n].a + 4 * x->sw[q].count; n++; }
    f->rng = (range*)xalloc(x, n * sizeof(range));
    if (f->rng) { memcpy(f->rng, r, n * sizeof(range)); f->nrng = n; }
    f->pub.size = size;
    xfree(x, r);
}

/* the control word: an x87 instruction that sets it, with or without the rest of the FPU's state */
static int sets_cw(const ins* i) {
    int reg = i->modrm >> 3 & 7;
    if (i->cls != C_X87) return 0;
    if (i->modrm < 0xC0) return (i->op == 0xD9 && (reg == 4 || reg == 5)) || (i->op == 0xDD && (reg == 4 || reg == 6));
    return i->op == 0xDB && i->modrm == 0xE3;
}

static int list_callees(x87sse* x, u32 from) { /* of each function from that one on; also counts */
    u32 i, k, n; int other;
    for (i = from; i < x->nf; i++) {
        fn* f = &x->f[i];
        read_fn(x, (i32)i);
        if (x->oom) return 0;
        f->pub.insns = (u32)x->n;
        f->pub.x87 = 0; n = 0; other = 0;
        for (k = 0; k < (u32)x->n; k++) {
            if (x->in[k].cls == C_X87 && x->in[k].op != 0x9B) f->pub.x87++;
            if (x->in[k].cls == C_CALL || (x->in[k].cls == C_JMP && x->in[k].br < 0)) n++;
            else if (x->in[k].cls == C_CALLI || (x->in[k].cls == C_JMPI && x->in[k].sw < 0)) other = 1;
        }
        f->pub.leaf = !n && !other;
        f->callee = (i32*)xalloc(x, n * 4); f->ncallee = 0;
        if (!f->callee) return 0;
        for (k = 0; k < (u32)x->n; k++)
            if (x->in[k].cls == C_CALL || (x->in[k].cls == C_JMP && x->in[k].br < 0)) {
                i32 g = in_text(x, (u32)x->in[k].target) ? fn_at(x, (u32)x->in[k].target) : -1;
                if (g >= 0) f->callee[f->ncallee++] = g;
            }
        f->ftol = (u8)is_ftol(x, f->pub.rva);
        for (k = 0; k < (u32)x->n; k++) if (sets_cw(&x->in[k])) f->cw |= CW_SETS;
    }
    return 1;
}

/* Marks what may run in other threads: the routines that are given to CreateThread and the like, as constants, directly or through
   functions that pass them on, and everything those call. Their FPU has the precision Windows gave the thread, not the module's. */
static int mark_threads(x87sse* x) {
    u8* via = (u8*)xalloc(x, x->nf + 256); u32 i, k, nf = x->nf, q, sp = 0; int level; u32* stack;
    if (!via) return 0;
    for (i = 0; i < x->nf; i++) { /* those that call an import of that kind with a routine that isn't a constant there, or jump to one */
        fn* f = &x->f[i]; i32 j;
        if (!x->nslots) break;
        if (f->pub.insns > 4000) continue;
        read_fn(x, (i32)i);
        for (j = 0; j < x->n; j++) if (slot_arg(x, &x->in[j])) break;
        if (j == x->n || x->bad || !order_ins(x)) continue;
        for (j = 0; j < x->n; j++) {
            const ins* c = &x->in[x->order[j]]; u32 hist[24]; int h, arg = slot_arg(x, c);
            if (!arg) continue;
            for (h = 0; h < 24 && h < j && x->in[x->order[j - h - 1]].off + x->in[x->order[j - h - 1]].len == x->in[x->order[j - h]].off; h++) {}
            for (k = 0; k < (u32)h; k++) hist[k] = x->in[x->order[j - h + (i32)k]].off;
            if (c->cls == C_JMPI && j == 0) via[i] = (u8)arg;
            else if (c->cls != C_CALLI || !find_routine(x, hist, h, arg)) via[i] = 0xFF;
        }
    }
    for (level = 0; level < 3; level++) { /* their callers */
        u8* next = (u8*)xalloc(x, x->nf + 1); int any = 0;
        if (!next) return 0;
        for (i = 0; i < x->nf; i++) {
            fn* f = &x->f[i]; i32 j; int calls = 0;
            for (k = 0; k < f->ncallee; k++) if (via[f->callee[k]]) calls = 1;
            if (!calls || via[i]) continue;
            read_fn(x, (i32)i);
            if (x->bad || !order_ins(x)) continue;
            for (j = 0; j < x->n; j++) {
                const ins* c = &x->in[x->order[j]]; u32 hist[24]; int h; i32 g;
                if (c->cls != C_CALL || !in_text(x, (u32)c->target) || (g = fn_at(x, (u32)c->target)) < 0 || !via[g]) continue;
                for (h = 0; h < 24 && h < j && x->in[x->order[j - h - 1]].off + x->in[x->order[j - h - 1]].len == x->in[x->order[j - h]].off; h++) {}
                for (k = 0; k < (u32)h; k++) hist[k] = x->in[x->order[j - h + (i32)k]].off;
                if (!find_routine(x, hist, h, via[g])) { next[i] = 0xFF; any = 1; }
            }
        }
        for (i = 0; i < x->nf; i++) if (next[i]) via[i] = next[i];
        xfree(x, next);
        if (!any) break;
    }
    xfree(x, via);
    /* routines that nothing else refers to aren't in the list of functions yet */
    x->ntodo = 0;
    for (k = 0; k < x->nroots; k++) push_todo(x, x->roots[k]);
    explore(x);
    for (q = 0; q < x->vs && !x->oom; q++)
        if ((x->bf[q] & (BF_CALL | BF_PTR)) && (x->bf[q] & BF_INS) && fn_at(x, x->va + q) < 0) { add_fn(x, x->va + q, 1); x->bf[q] |= BF_ENTRY; }
    if (x->oom || (x->nf != nf && (!hash_all(x) || !list_callees(x, nf)))) return 0;
    /* and what they call */
    stack = (u32*)xalloc(x, x->nf * 4 + 4);
    if (!stack) return 0;
    for (k = 0; k < x->nroots; k++) { i32 g = fn_at(x, x->roots[k]); if (g >= 0 && !x->f[g].other) { x->f[g].other = 1; stack[sp++] = (u32)g; say(x, "runs in another thread: ", x->roots[k], 16, "", ""); } }
    while (sp) {
        fn* f = &x->f[stack[--sp]];
        for (k = 0; k < f->ncallee; k++) if (!x->f[f->callee[k]].other) { x->f[f->callee[k]].other = 1; stack[sp++] = (u32)f->callee[k]; }
    }
    xfree(x, stack);
    return !x->oom;
}

/* what the n-th push before the instruction at index k (by address order) pushes: 1 a constant (in *v), 2 fixed memory, 3 something else, 0 not found */
static int pushed(x87sse* x, i32 k, int n, u32* v) {
    int steps = 0;
    for (; k > 0; k--) {
        const ins* i = &x->in[x->order[k - 1]]; const u8* s = tx(x, i->off);
        if (i->next < 0 && steps++ < 4) { /* reached only by a branch: from there, if there is one */
            i32 m, from = -1;
            for (m = 0; m < x->n; m++) if (x->in[x->order[m]].br == x->order[k]) { if (from >= 0) return 0; from = m; }
            if (from < 0) return 0;
            k = from + 1; continue;
        }
        if (i->cls != C_OTHER && i->cls != C_JCC && i->cls != C_X87) return 0;
        if (i->cls != C_OTHER || i->two) continue;
        if ((i->op >= 0x50 && i->op <= 0x57) || i->op == 0x68 || i->op == 0x6A || (i->op == 0xFF && (i->modrm >> 3 & 7) == 6)) {
            if (--n) continue;
            if (i->op == 0x68) { *v = rd32(s + i->len - 4); return 1; }
            if (i->op == 0x6A) { *v = (u32)(i32)(signed char)s[i->len - 1]; return 1; }
            return i->op == 0xFF && (i->modrm & 0xC7) == 5 ? 2 : 3;
        }
    }
    return 0;
}
/* The C runtime's _control87(new, mask) and _ctrlfp(new, mask), known by how they start: what a call to them does. 0: not one of them. */
static int cw_setter(x87sse* x, i32 k, u32 target) {
    static const u8 c87[] = { 0x55,0x8B,0xEC,0x51,0x56,0x9B,0xD9,0x7D,0xFC,0xFF,0x75,0xFC,0xE8 }, cfp[] = { 0x55,0x8B,0xEC,0x51,0x9B,0xD9,0x7D,0xFC,0x8B,0x45,0x0C,0x8B,0xC8 };
    u32 v;
    if (!in_text(x, target) || !in_text(x, target + 16)) return 0;
    if (!memcmp(tx(x, target), c87, sizeof c87)) /* only the precision and the rounding matter here, not which exceptions are masked */
        return pushed(x, k, 2, &v) == 1 && !(v & 0x30300) ? CW_SAME : CW_CHANGED;
    if (!memcmp(tx(x, target), cfp, sizeof cfp)) /* given a constant it sets; given what an earlier call returned it puts back */
        return pushed(x, k, 1, &v) == 3 ? CW_BACK : CW_CHANGED;
    return 0;
}
/* Does the fldcw at index k put back an earlier control word (then: which state that was; else 0): what an fnstcw of this function stored at the same place in the frame while it
   was unchanged (st: the state at every instruction), or what was kept in fixed memory? */
static int puts_back(x87sse* x, i32 k, const u8* st) {
    const ins* i = &x->in[x->order[k]]; const u8* a = tx(x, i->off); i32 j; int r = -1, n;
    if (i->op != 0xD9 || i->modrm >= 0xC0 || (i->modrm >> 3 & 7) != 5) return 0;
    if ((i->modrm & 7) == 5) for (j = 0; j < x->n; j++) {
        const ins* c = &x->in[j];
        if (c->cls != C_X87 || c->op != 0xD9 || c->modrm >= 0xC0 || (c->modrm >> 3 & 7) != 7 || (c->modrm & 0xC7) != (i->modrm & 0xC7) || (st[j] & CW_CHANGED)) continue;
        if (c->len - c->mb == i->len - i->mb && !memcmp(tx(x, c->off) + c->mb + 1, a + i->mb + 1, (u32)(i->len - i->mb - 1))) return st[j] ? st[j] : CW_SAME;
    }
    for (n = 0, j = k - 1; j >= 0 && n < 8; j--, n++) { /* mov r, [fixed]; mov [same place], r; fldcw [same place] */
        const ins* c = &x->in[x->order[j]]; const u8* q = tx(x, c->off);
        if (c->cls != C_OTHER || c->two) continue;
        if (r < 0) {
            if (c->op == 0x89 && c->modrm < 0xC0 && (c->modrm & 0xC7) == (i->modrm & 0xC7) && c->len - c->mb == i->len - i->mb && !memcmp(q + c->mb + 1, a + i->mb + 1, (u32)(i->len - i->mb - 1))) r = c->modrm >> 3 & 7;
        } else if ((c->op == 0xA1 && r == 0) || (c->op == 0x8B && (c->modrm & 0xC7) == 5 && (c->modrm >> 3 & 7) == r)) return CW_BACK;
        else if (regs_written(c) >> r & 1) return 0;
    }
    return 0;
}

/* Follows the control word through one function: as it was at the entry, put back, or changed, at every instruction (CW_SAME, CW_BACK,
   CW_CHANGED). Pass 0 finds what the function does to it; a function that puts it back on some path is taken to do so on all (the C
   runtime's do, through error handlers that aren't followed). Pass 1 marks what runs while it is changed. Returns 1 for news. */
static int follow_cw(x87sse* x, i32 fi, int pass) {
    fn* f = &x->f[fi]; u8* st; i32 k, j, s; u32 n; int ch, news = 0, cw = 0;
    read_fn(x, fi);
    if (x->n == 0 || x->bad || x->oom || !order_ins(x)) return 0;
    st = (u8*)xalloc(x, (u32)x->n);
    if (!st) return 0;
    st[0] = CW_SAME;
    do {
        ch = 0;
        for (k = 0; k < x->n; k++) {
            const ins* i = &x->in[j = x->order[k]]; u8 o = st[j]; i32 g;
            if (!o) continue;
            if (pass && (o & CW_CHANGED)) cw |= CW_INSIDE;
            if (sets_cw(i)) { o = (u8)puts_back(x, k, st); if (!o) o = CW_CHANGED; }
            if (i->cls == C_CALL || (i->cls == C_JMP && i->br < 0)) {
                int e = cw_setter(x, k, (u32)i->target);
                g = in_text(x, (u32)i->target) ? fn_at(x, (u32)i->target) : -1;
                if (pass && g >= 0 && (o & CW_CHANGED) && !(x->f[g].cw & CW_CALLED)) { x->f[g].cw |= CW_CALLED; news = 1; }
                if (!e && g >= 0) e = x->f[g].cw & (CW_SAME | CW_BACK | CW_CHANGED);
                if (e) o = (u8)((e & CW_SAME ? o : 0) | (e & (CW_BACK | CW_CHANGED)));
            }
            if (i->cls == C_RET || ((i->cls == C_JMP || i->cls == C_JMPI) && i->br < 0 && i->sw < 0)) cw |= o;
            for (n = 0; (s = succ(x, i, n)) >= 0; n++) if ((st[s] | o) != st[s]) { st[s] |= o; ch = 1; }
        }
    } while (ch);
    xfree(x, st);
    if (pass) { if (cw & CW_INSIDE) f->cw |= CW_INSIDE; return news; }
    if (cw & CW_BACK) cw &= ~CW_CHANGED;
    cw |= f->cw & CW_SETS;
    if (cw != f->cw) { f->cw = (u8)cw; news = 1; }
    return news;
}
static int is_helper(x87sse* x, u32 rva, int* need, int* net);
static int mark_cw(x87sse* x) {
    u32 i, k; int news, a, b, round;
    for (round = 0; round < 12; round++) {
        news = 0;
        for (i = 0; i < x->nf && !x->oom; i++) {
            fn* f = &x->f[i]; int look = f->cw & CW_SETS;
            for (k = 0; k < f->ncallee; k++) if (x->f[f->callee[k]].cw & (CW_BACK | CW_CHANGED | CW_SETS)) look = 1;
            if (look && !is_helper(x, f->pub.rva, &a, &b)) news |= follow_cw(x, (i32)i, 0); /* the helpers are known to put it back */
        }
        if (!news) break;
    }
    for (i = 0; i < x->nf && !x->oom; i++) {
        fn* f = &x->f[i]; int look = f->cw & CW_SETS;
        for (k = 0; k < f->ncallee; k++) if (x->f[f->callee[k]].cw & CW_CHANGED) look = 1;
        if (look) follow_cw(x, (i32)i, 1);
    }
    do { /* what a function calls that runs so, runs so as well */
        news = 0;
        for (i = 0; i < x->nf; i++) if (x->f[i].cw & CW_CALLED)
            for (k = 0; k < x->f[i].ncallee; k++) if (!(x->f[x->f[i].callee[k]].cw & CW_CALLED)) { x->f[x->f[i].callee[k]].cw |= CW_CALLED; news = 1; }
    } while (news);
    return !x->oom;
}

static int analyse_all(x87sse* x) {
    u32 i, k; int round, ch;
    u32* stack; u8* state; u32* post; u32 np = 0, sp, clock = 0;
    if (!list_callees(x, 0) || !mark_threads(x) || !mark_cw(x)) return 0;
    /* callees first */
    stack = (u32*)xalloc(x, x->nf * 8); state = (u8*)xalloc(x, x->nf); post = (u32*)xalloc(x, x->nf * 4);
    if (!stack || !state || !post) return 0;
    for (i = 0; i < x->nf; i++) {
        if (state[i]) continue;
        sp = 0; stack[0] = i; stack[1] = 0; state[i] = 1;
        for (;;) {
            fn* f = &x->f[stack[2 * sp]];
            if (stack[2 * sp + 1] < f->ncallee) {
                u32 g = (u32)f->callee[stack[2 * sp + 1]++];
                if (!state[g]) { state[g] = 1; sp++; stack[2 * sp] = g; stack[2 * sp + 1] = 0; }
            } else {
                post[np++] = stack[2 * sp];
                if (!sp) break;
                sp--;
            }
        }
    }
    /* and again, for functions that call each other in a circle, when a callee was settled later */
    for (i = 0; i < x->nf; i++) x->f[i].when = x->f[i].seen = 0;
    for (round = 0; round < 5; round++) {
        for (ch = 0, k = 0; k < np; k++) {
            fn* f = &x->f[post[k]]; u8 was = f->known, wp = f->retp;
            int open = !round;
            for (i = 0; i < f->ncallee; i++) if (x->f[f->callee[i]].when > f->seen) open = 1;
            if (!open) continue;
            analyse(x, (i32)post[k]);
            if (x->oom) return 0;
            f->seen = ++clock;
            if (f->known != was || f->retp != wp) { f->when = clock; ch = 1; }
        }
        if (!ch) break;
    }
    xfree(x, stack); xfree(x, state); xfree(x, post);
    return 1;
}

/* can the first 5 bytes be replaced by a jmp? */
static const char* entry_fits(x87sse* x, const fn* f) {
    u32 o = f->pub.rva - x->va, k;
    if (!f->strong) return "nothing in the module refers to it";
    if (x->bf[o] & BF_BODY) return "its start is inside another instruction";
    for (k = 0; k < 4;) { /* a call that ends inside them returns into the jmp */
        ins i;
        decode(x, f->pub.rva + k, &i);
        if (i.cls == C_BAD) break;
        k += i.len;
        if ((i.cls == C_CALL || i.cls == C_CALLI) && k < 5) return "a call in its first 5 bytes returns into them";
    }
    for (k = 1; k < 5; k++) {
        if (x->bf[o + k] & (BF_TGT | BF_CALL | BF_PTR)) return "something jumps into its first 5 bytes";
        if (!(x->bf[o + k] & (BF_INS | BF_BODY))) return "shorter than 5 bytes";
    }
    /* the bytes must be the function's own */
    for (k = 0; k < f->nrng; k++) if (f->rng[k].a == f->pub.rva && f->rng[k].b >= f->pub.rva + 5) return 0;
    return "shorter than 5 bytes";
}

/* ------------------------------------------------------------------ the code writer */

typedef struct rel { u32 at; u32 abs; } rel;              /* rel32 at `at` to a fixed address */
typedef struct jfix { u32 at; i32 to; } jfix;              /* rel32 at `at` to instruction `to` */
typedef struct stub { u32 at; i32 to; st s; int table; } stub; /* a branch whose way needs values moved */
typedef struct slow { u32 at[2]; u32 back; u8 kind, l, r, res, popf, aop, mem; i32 ins; u32 cont; } slow;
typedef struct other { u32 at; u32 back; u32 after; i32 callee; st s; u8 net, resreg; u8 resp; } other; /* a call's second way */

typedef struct emitter {
    x87sse* x; i32 fi;
    vec b;                       /* the code */
    int keep;                    /* the x87 code as it was */
    u32 elsewhere;               /* where other threads go instead, or 0 */
    int dry;                     /* count nothing, write nothing: only follow the state */
    int variant;                 /* leaves its result in xmm0 */
    st s; int live;              /* the state now; does control get here */
    u8 lock;                     /* registers the instruction being written uses */
    u8 clob;
    u32 left[X87SSE_LEFT_KINDS];
    const char* err;
    u32* strays;                 /* three counters, or NULL */
    u32* pos;                    /* instruction -> offset + 1 */
    i32* reci; st* rec; u32 nrec, caprec; /* state at branch targets */
    rel* rel; u32 nrel, caprel;
    jfix* jf; u32 njf, capjf;
    stub* sb; u32 nsb, capsb;
    slow* sl; u32 nsl, capsl;
    other* ot; u32 not_, capot;
    place_t* map; u32 nmap, capmap; /* what each part of the code stands for, in order */
    u32* tabs; u32 ntabs, captabs;  /* triples: place of the disp32, switch, table offset */
} emitter;

/* constants, two copies of each so a 16-byte operand can be used; upper halves zero */
typedef struct consts {
    uint64_t chs[2], abs_[2], one[2], half[2], keep[2], low[2], oneb[2], mid[2], d1[2];
    u32 fchs[4], fabs_[4], f1[4];
    double zero[2];
} consts;
static consts* K;

/* Counters the copies use. Away from the code, because writing to a page that has code is slow where the code is translated; and
   never freed, like the code. */
static u8* data_page; static u32 data_used;
static void* place_data(u32 n) {
    void* p;
    n = (n + 15) & ~15u;
    if (!data_page || data_used + n > 0x10000) {
        data_page = (u8*)VirtualAlloc(0, 0x10000, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); data_used = 0;
        if (!data_page) return 0;
    }
    p = data_page + data_used; data_used += n;
    return p;
}

static int init_consts(void) { /* in a page of their own that can't be written: a stray pointer would spoil every copy at once */
    consts* k = (consts*)VirtualAlloc(0, sizeof(consts), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE); DWORD old;
    if (!k) return 0;
    k->chs[0] = 0x8000000000000000ull; k->abs_[0] = 0x7FFFFFFFFFFFFFFFull;
    k->one[0] = 1; k->half[0] = 0x0FFFFFFF; k->keep[0] = 0xFFFFFFFFE0000000ull;
    k->low[0] = 0x1FFFFFFF; k->oneb[0] = 0x3FF0000000000000ull; k->mid[0] = 0x3FF0000010000000ull;
    k->d1[0] = 0x3FF0000000000000ull;
    k->fchs[0] = 0x80000000u; k->fabs_[0] = 0x7FFFFFFFu; k->f1[0] = 0x3F800000u;
    VirtualProtect(k, sizeof(consts), PAGE_READONLY, &old);
    K = k;
    return 1;
}

static u32 here(emitter* e) { return e->b.n; }
static void b1(emitter* e, int v) {
    if (e->dry) return;
    if (!grow(e->x, (void**)&e->b.p, &e->b.cap, e->b.n + 1, 1)) { e->err = "out of memory"; e->b.n = 0; return; }
    e->b.p[e->b.n++] = (u8)v;
}
static void bn(emitter* e, const u8* p, u32 n) { while (n--) b1(e, *p++); }
static void b4(emitter* e, u32 v) { b1(e, (int)(v & 255)); b1(e, (int)(v >> 8 & 255)); b1(e, (int)(v >> 16 & 255)); b1(e, (int)(v >> 24)); }
static void abs32(emitter* e, const void* p) { b4(e, (u32)(size_t)p); }

#define FAST(e) ((e)->x->o.float_range)
static int is_f(emitter* e, int p) { return FAST(e) && p <= 24; } /* held as a float */

/* SSE encodings: pfx 0 for none */
static void sse_rr(emitter* e, int pfx, int op, int reg, int rm) { if (pfx) b1(e, pfx); b1(e, 0x0F); b1(e, op); b1(e, 0xC0 | reg << 3 | rm); }
static void sse_rk(emitter* e, int pfx, int op, int reg, const void* k) { if (pfx) b1(e, pfx); b1(e, 0x0F); b1(e, op); b1(e, reg << 3 | 5); abs32(e, k); }
static void sse_rt(emitter* e, int pfx, int op, int reg, int disp) { if (pfx) b1(e, pfx); b1(e, 0x0F); b1(e, op); b1(e, 0x44 | reg << 3); b1(e, 0x24); b1(e, disp & 255); } /* [esp+disp8] */
static void sse_rm(emitter* e, int pfx, int op, int reg, const ins* i) { /* i's memory operand */
    const u8* s = tx(e->x, i->off); u32 k;
    for (k = 0; k + 1 < (u32)i->ob + 1; k++) if (s[k] != 0x66 && s[k] != 0xF2 && s[k] != 0xF3) b1(e, s[k]);
    if (pfx) b1(e, pfx);
    b1(e, 0x0F); b1(e, op);
    b1(e, (i->modrm & 0xC7) | reg << 3);
    bn(e, s + i->mb + 1, (u32)(i->len - i->mb - 1));
}
static void mov_rr(emitter* e, int d, int s) { if (d != s) sse_rr(e, 0, 0x28, d, s); } /* movaps */

static int slot_reg(emitter* e, int reg) { int k; for (k = 0; k < e->s.n; k++) if (e->s.loc[k] == reg) return k; return -1; }
static int pos_of(emitter* e, int slot) { int k; for (k = 0; k < e->s.nf; k++) if (e->s.f[k] == slot) return e->s.nf - 1 - k; return -1; }
/* from here on the code stands for the original at rva; same: byte for byte, until the next mark */
static void mark(emitter* e, u32 rva, int same) {
    place_t* m; u32 at = here(e);
    if (e->dry) return;
    if (e->nmap) {
        m = &e->map[e->nmap - 1];
        if (same && m->off >> 31 && rva - m->rva == at - (m->off & 0x7FFFFFFF)) return;
        if ((m->off & 0x7FFFFFFF) == at) { m->off = at | (same ? 0x80000000u : 0); m->rva = rva; return; }
    }
    if (!grow(e->x, (void**)&e->map, &e->capmap, e->nmap + 1, sizeof(place_t))) { e->err = "out of memory"; return; }
    e->map[e->nmap].off = at | (same ? 0x80000000u : 0); e->map[e->nmap++].rva = rva;
}
static void count(emitter* e, int why) { if (!e->dry) e->left[why]++; }

static void fxch(emitter* e, int pos, int why) {
    st* s = &e->s; u8 t;
    if (!pos) return;
    b1(e, 0xD9); b1(e, 0xC8 + pos); count(e, why);
    t = s->f[s->nf - 1]; s->f[s->nf - 1] = s->f[s->nf - 1 - pos]; s->f[s->nf - 1 - pos] = t;
}
static void to_f(emitter* e, int slot, int why);

static int alloc(emitter* e) { /* a free register, locked until the instruction is written */
    int r, k;
    for (r = 0; r < 8; r++) if (!(e->lock >> r & 1) && slot_reg(e, r) < 0) { e->lock |= (u8)(1 << r); e->clob |= (u8)(1 << r); return r; }
    for (k = 0; k < e->s.n; k++) if (e->s.loc[k] >= 0 && !(e->lock >> e->s.loc[k] & 1)) {
        r = e->s.loc[k]; to_f(e, k, X87SSE_LEFT_SAVE); e->lock |= (u8)(1 << r); return r;
    }
    e->err = "no register left";
    return 0;
}
static void to_f(emitter* e, int slot, int why) {
    int r = e->s.loc[slot], f = is_f(e, e->s.p[slot]);
    if (r < 0) return;
    sse_rt(e, f ? 0xF3 : 0xF2, 0x11, r, -8);
    b1(e, f ? 0xD9 : 0xDD); b1(e, 0x44); b1(e, 0x24); b1(e, 0xF8); count(e, why);
    e->s.loc[slot] = -1; e->s.f[e->s.nf++] = (u8)slot;
}
static void to_x(emitter* e, int slot, int why) {
    int f = is_f(e, e->s.p[slot]), r;
    if (e->s.loc[slot] >= 0) { e->lock |= (u8)(1 << e->s.loc[slot]); return; }
    if (e->s.p[slot] > 53) { e->err = "a wide value where a double is needed"; return; }
    r = alloc(e);
    fxch(e, pos_of(e, slot), why);
    b1(e, f ? 0xD9 : 0xDD); b1(e, 0x5C); b1(e, 0x24); b1(e, 0xF8); count(e, why);
    e->s.nf--;
    sse_rt(e, f ? 0xF3 : 0xF2, 0x10, r, -8);
    e->s.loc[slot] = (signed char)r;
}
static void to_x2(emitter* e, int a, int b, int why) { /* the upper one first, which saves an fxch */
    if (e->s.loc[a] < 0 && e->s.loc[b] < 0 && pos_of(e, b) < pos_of(e, a)) { to_x(e, b, why); to_x(e, a, why); }
    else { to_x(e, a, why); to_x(e, b, why); }
}
static void drop(emitter* e, int slot, int why) { /* forget a value */
    int p;
    if (e->s.loc[slot] >= 0) { e->s.loc[slot] = -2; return; }
    p = pos_of(e, slot);
    b1(e, 0xDD); b1(e, 0xD8 + p); count(e, why); /* fstp st(p): the top one takes its place */
    e->s.f[e->s.nf - 1 - p] = e->s.f[e->s.nf - 1]; e->s.nf--;
    e->s.loc[slot] = -2;
}
static void top_f(emitter* e, int slot, int why) { to_f(e, slot, why); fxch(e, pos_of(e, slot), why); }

static void widen(emitter* e, int r) { sse_rr(e, 0, 0x5A, r, r); } /* cvtps2pd */

/* --- arithmetic */

static const u8 sse_op[8] = { 0x58, 0x59, 0, 0, 0x5C, 0x5C, 0x5E, 0x5E };

static void round24(emitter* e, int r) { /* to 24 bits, nearest, ties to even, with the exponent left alone */
    int t = alloc(e);
    sse_rr(e, 0x66, 0x6F, t, r);                                     /* movdqa t, r */
    b1(e, 0x66); b1(e, 0x0F); b1(e, 0x73); b1(e, 0xD0 | t); b1(e, 29); /* psrlq t, 29 */
    sse_rk(e, 0x66, 0xDB, t, K->one);                                /* pand: the last bit kept */
    sse_rk(e, 0x66, 0xD4, r, K->half);                               /* paddq */
    sse_rr(e, 0x66, 0xD4, r, t);
    sse_rk(e, 0x66, 0xDB, r, K->keep);
    e->lock &= (u8)~(1 << t);
}
static slow* new_slow(emitter* e) {
    slow* s;
    if (e->dry) return 0;
    if (!grow(e->x, (void**)&e->sl, &e->capsl, e->nsl + 1, sizeof(slow))) { e->err = "out of memory"; return 0; }
    s = &e->sl[e->nsl++]; memset(s, 0, sizeof *s);
    return s;
}
static u32 jcc_hole(emitter* e, int cc) { b1(e, 0x0F); b1(e, 0x80 | cc); b4(e, 0); return here(e) - 4; }

/* A double result r of l op right (left and right unchanged) that has to be rounded to 24 bits, when the operands
   have too many bits for rounding twice to be the same: if r is exactly between two 24-bit values, or a NaN, the
   x87 does it. kind 0: op, right a register (R) or i's m64; 1: square root of l */
static void round_checked(emitter* e, int kind, int aop, int r, int l, int right, const ins* i) {
    int t = alloc(e), f;
    slow* s;
    int live = i->live;
    u32 at0, at1;
    f = t;
    sse_rr(e, 0, 0x28, t, r);
    sse_rk(e, 0x66, 0xDB, t, K->low);
    sse_rk(e, 0x66, 0xEB, t, K->oneb);          /* por */
    if (live) b1(e, 0x9C);                      /* pushfd */
    sse_rk(e, 0x66, 0x2E, t, K->mid);           /* ucomisd: equal when the 29 bits are 1000... */
    at0 = jcc_hole(e, 4);
    sse_rr(e, 0x66, 0x2E, r, r);
    at1 = jcc_hole(e, 10);
    if (live) b1(e, 0x9D);
    e->lock &= (u8)~(1 << f);
    if (FAST(e)) sse_rr(e, 0x66, 0x5A, r, r);   /* cvtpd2ps */
    else round24(e, r);
    s = new_slow(e);
    if (s) {
        s->at[0] = at0; s->at[1] = at1; s->back = here(e); s->kind = (u8)kind; s->aop = (u8)aop; s->l = (u8)l; s->r = (u8)right;
        s->res = (u8)r; s->popf = (u8)(live != 0); s->ins = (i32)(i - e->x->in); s->mem = (u8)(right < 0);
    }
}
static void write_slow(emitter* e) {
    u32 k; int j;
    for (k = 0; k < e->nsl && !e->err; k++) {
        slow* s = &e->sl[k]; u32 at = here(e); const ins* i = &e->x->in[s->ins];
        mark(e, i->off, 0);
        for (j = 0; j < 2; j++) if (s->at[j]) { u32 d = at - s->at[j] - 4; memcpy(e->b.p + s->at[j], &d, 4); }
        if (s->popf) b1(e, 0x9D);
        if (s->kind < 2) {
            sse_rt(e, 0xF2, 0x11, s->l, -8);
            b1(e, 0xDD); b1(e, 0x44); b1(e, 0x24); b1(e, 0xF8); count(e, X87SSE_LEFT_RARE);
            if (s->kind == 1) { b1(e, 0xD9); b1(e, 0xFA); count(e, X87SSE_LEFT_RARE); }
            else {
                int op = s->aop & ~1; /* the operands are already in order */
                if (s->aop == 1) op = 1;
                if (s->mem) { const u8* o = tx(e->x, i->off); bn(e, o, i->ob); b1(e, 0xDC); b1(e, (i->modrm & 0xC7) | op << 3); bn(e, o + i->mb + 1, (u32)(i->len - i->mb - 1)); }
                else { sse_rt(e, 0xF2, 0x11, s->r, -16); b1(e, 0xDC); b1(e, 0x44 | op << 3); b1(e, 0x24); b1(e, 0xF0); }
                count(e, X87SSE_LEFT_RARE);
            }
            if (FAST(e)) { b1(e, 0xD9); b1(e, 0x5C); b1(e, 0x24); b1(e, 0xF8); sse_rt(e, 0xF3, 0x10, s->res, -8); }
            else { b1(e, 0xDD); b1(e, 0x5C); b1(e, 0x24); b1(e, 0xF8); sse_rt(e, 0xF2, 0x10, s->res, -8); }
            count(e, X87SSE_LEFT_RARE);
        } else { /* __ftol of something out of an int's range */
            sse_rt(e, s->aop ? 0xF3 : 0xF2, 0x11, s->l, -8);
            b1(e, s->aop ? 0xD9 : 0xDD); b1(e, 0x44); b1(e, 0x24); b1(e, 0xF8); count(e, X87SSE_LEFT_RARE);
            b1(e, 0xE8); b4(e, 0);
            if (!grow(e->x, (void**)&e->rel, &e->caprel, e->nrel + 1, sizeof(rel))) { e->err = "out of memory"; return; }
            e->rel[e->nrel].at = here(e) - 4; e->rel[e->nrel++].abs = (u32)(size_t)e->x->base + (u32)i->target;
            mark(e, i->off + i->len, 0); /* where the call returns to */
        }
        b1(e, 0xE9); b4(e, s->back - here(e) - 4);
    }
}

/* loads i's memory operand into a new register, as a double (or a float when held so); gives its bits */
static int load_mem(emitter* e, const ins* i, int* p) {
    int r = alloc(e);
    *p = mem_bits(e->x, i);
    switch (i->mt) {
    case M_32: sse_rm(e, 0xF3, 0x10, r, i); if (!is_f(e, *p)) widen(e, r); break;
    case M_64: sse_rm(e, 0xF2, 0x10, r, i); if (is_f(e, *p)) sse_rr(e, 0x66, 0x5A, r, r); break;
    case M_I32: sse_rm(e, 0x66, 0x6E, r, i); sse_rr(e, 0xF3, 0xE6, r, r); break;       /* movd, cvtdq2pd */
    case M_I16:
        sse_rr(e, 0x66, 0xEF, r, r);
        { const u8* s = tx(e->x, i->off); u32 k;
          for (k = 0; k < i->ob; k++) if (s[k] != 0x66) b1(e, s[k]);
          b1(e, 0x66); b1(e, 0x0F); b1(e, 0xC4); b1(e, (i->modrm & 0xC7) | r << 3); bn(e, s + i->mb + 1, (u32)(i->len - i->mb - 1)); b1(e, 1); }
        b1(e, 0x66); b1(e, 0x0F); b1(e, 0x72); b1(e, 0xE0 | r); b1(e, 16);              /* psrad r, 16 */
        if (is_f(e, 16)) sse_rr(e, 0, 0x5B, r, r); else sse_rr(e, 0xF3, 0xE6, r, r);
        break;
    default: e->err = "a memory operand that can't be loaded"; break;
    }
    return r;
}

static void note_const(emitter* e, const ins* i) { /* a constant whose value the code relies on */
    u32 a, n = i->mt == M_32 ? 4 : i->mt == M_64 ? 8 : 0, k; fn* f = &e->x->f[e->fi]; konst* q;
    int p;
    if (e->dry || !n || !ro_operand(e->x, i, n, &a)) return;
    p = bits_of(e->x->base + a, (int)n);
    if (p >= (n == 4 ? 24 : 53)) return;
    for (k = 0; k < f->nk; k++) if (f->k[k].rva == a && f->k[k].size == n) return;
    q = (konst*)xalloc(e->x, (f->nk + 1) * sizeof(konst));
    if (!q) return;
    if (f->nk) memcpy(q, f->k, f->nk * sizeof(konst));
    xfree(e->x, f->k); f->k = q;
    q[f->nk].rva = a; q[f->nk].size = (u8)n; q[f->nk].p = (u8)p; f->nk++;
}

/* r = l op right. l and right are registers (right -1: i's memory operand, m64, or m32 for floats); pl, pr: their
   bits, both doubles unless both are floats. keepl: l must survive. Returns the register of the result. */
static int do_op(emitter* e, const ins* i, int aop, int l, int keepl, int right, int pl, int pr) {
    int f = is_f(e, pl) && is_f(e, pr), r = l, op = sse_op[aop], safe = 1, pc = e->x->o.pc24;
    if (pc && !f) {
        if (aop == 1) safe = mul_bits(pl, pr) <= 53;
        else safe = pl <= 24 && pr <= 24;
    }
    if (keepl || !safe) { r = alloc(e); mov_rr(e, r, l); }
    if (right >= 0) sse_rr(e, f ? 0xF3 : 0xF2, op, r, right);
    else sse_rm(e, f ? 0xF3 : 0xF2, op, r, i);
    if (f || !pc) return r;
    if (safe && aop == 1 && mul_bits(pl, pr) <= 24) { if (FAST(e)) sse_rr(e, 0x66, 0x5A, r, r); return r; }
    if (!safe) round_checked(e, 0, aop, r, l, right, i);
    else if (FAST(e)) sse_rr(e, 0x66, 0x5A, r, r);
    else round24(e, r);
    return r;
}

/* the x87 itself does it: an operand has more bits than a double */
static void arith_native(emitter* e, const ins* i) {
    st* s = &e->s; int t = s->n - 1, D, S, pr, k;
    const int why = X87SSE_LEFT_WIDE;
    if (i->mt != M_REG) { /* st0 op m */
        top_f(e, t, why);
        bn(e, tx(e->x, i->off), i->len); count(e, why);
        s->p[t] = (u8)res_bits(e->x, i->aop, s->p[t], mem_bits(e->x, i));
        return;
    }
    D = i->dst ? t - i->si : t; S = i->dst ? t : t - i->si;
    pr = res_bits(e->x, i->aop, s->p[D], s->p[S]);
    if (s->loc[D] == -1 && s->loc[S] >= 0) { /* D op m64 */
        fxch(e, pos_of(e, D), why);
        sse_rt(e, is_f(e, s->p[S]) ? 0xF3 : 0xF2, 0x11, s->loc[S], -8);
        b1(e, is_f(e, s->p[S]) ? 0xD8 : 0xDC); b1(e, 0x44 | i->aop << 3); b1(e, 0x24); b1(e, 0xF8); count(e, why);
        if (i->pop) s->loc[S] = -2;
    } else if (s->loc[S] == -1 && s->loc[D] >= 0 && i->pop) { /* the same the other way round, in S's place */
        fxch(e, pos_of(e, S), why);
        sse_rt(e, is_f(e, s->p[D]) ? 0xF3 : 0xF2, 0x11, s->loc[D], -8);
        b1(e, is_f(e, s->p[D]) ? 0xD8 : 0xDC); b1(e, 0x44 | (i->aop < 4 ? i->aop : i->aop ^ 1) << 3); b1(e, 0x24); b1(e, 0xF8); count(e, why);
        s->f[s->nf - 1] = (u8)D; s->loc[D] = -1; s->loc[S] = -2;
    } else {
        to_f(e, S, why); to_f(e, D, why);
        if (D == S) { fxch(e, pos_of(e, D), why); b1(e, 0xD8); b1(e, 0xC0 | i->aop << 3); count(e, why); }
        else {
            if (i->pop && !pos_of(e, D)) { /* D on top: into S's place, which becomes D's */
                k = pos_of(e, S);
                b1(e, 0xDE); b1(e, 0xC0 | i->aop << 3 | k); count(e, why);
                s->f[s->nf - 1 - k] = (u8)D; s->nf--; s->loc[S] = -2;
            } else if (i->pop) {
                fxch(e, pos_of(e, S), why);
                k = pos_of(e, D);
                b1(e, 0xDE); b1(e, 0xC0 | (i->aop < 4 ? i->aop : i->aop ^ 1) << 3 | k); count(e, why);
                s->nf--; s->loc[S] = -2;
            } else if (!pos_of(e, S)) {
                b1(e, 0xDC); b1(e, 0xC0 | (i->aop < 4 ? i->aop : i->aop ^ 1) << 3 | pos_of(e, D)); count(e, why);
            } else {
                fxch(e, pos_of(e, D), why);
                k = pos_of(e, S);
                b1(e, 0xD8); b1(e, 0xC0 | i->aop << 3 | k); count(e, why);
            }
        }
    }
    s->p[D] = (u8)pr;
    if (i->pop) s->n--;
}

static void arith(emitter* e, const ins* i) {
    st* s = &e->s; int t = s->n - 1, D, S, pd, ps, rd, rs, r, rev = i->aop >= 4 && (i->aop & 1), aop = i->aop, pr;
    if (i->mt != M_REG) {
        int pm = mem_bits(e->x, i);
        if (s->p[t] > 53) { arith_native(e, i); return; }
        note_const(e, i);
        pd = s->p[t]; pr = res_bits(e->x, aop, pd, pm);
        to_x(e, t, X87SSE_LEFT_RESULT); rd = s->loc[t];
        if (is_f(e, pd) && !is_f(e, pm)) { widen(e, rd); }
        if (!rev && ((i->mt == M_64 && !is_f(e, pm)) || (i->mt == M_32 && is_f(e, pd) && is_f(e, pm)))) r = do_op(e, i, aop, rd, 0, -1, pd, pm);
        else {
            rs = load_mem(e, i, &ps);
            if (is_f(e, ps) && !is_f(e, pd)) widen(e, rs);
            r = rev ? do_op(e, i, aop, rs, 0, rd, pm, pd) : do_op(e, i, aop, rd, 0, rs, pd, pm);
        }
        s->loc[t] = (signed char)r; s->p[t] = (u8)pr;
        return;
    }
    D = i->dst ? t - i->si : t; S = i->dst ? t : t - i->si;
    pd = s->p[D]; ps = s->p[S];
    if (pd > 53 || ps > 53 || (D != S && s->loc[D] == -1 && s->loc[S] == -1)) { arith_native(e, i); return; } /* both there already: one instruction */
    pr = res_bits(e->x, aop, pd, ps);
    to_x2(e, D, S, X87SSE_LEFT_RESULT);
    rd = s->loc[D]; rs = s->loc[S];
    if (is_f(e, pd) && !is_f(e, ps)) widen(e, rd);
    if (is_f(e, ps) && !is_f(e, pd)) { if (i->pop) widen(e, rs); else { r = alloc(e); sse_rr(e, 0, 0x5A, r, rs); rs = r; } }
    if (!rev) r = do_op(e, i, aop, rd, 0, rs, pd, ps);
    else r = do_op(e, i, aop, rs, D == S || !i->pop, rd, ps, pd);
    s->loc[D] = (signed char)r; s->p[D] = (u8)pr;
    if (i->pop) { s->loc[S] = -2; s->n--; }
}

static void square_root(emitter* e, const ins* i) {
    st* s = &e->s; int t = s->n - 1, r, l;
    if (s->p[t] > 53) { top_f(e, t, X87SSE_LEFT_WIDE); b1(e, 0xD9); b1(e, 0xFA); count(e, X87SSE_LEFT_WIDE); s->p[t] = (u8)(e->x->o.pc24 ? 24 : 53); return; }
    to_x(e, t, X87SSE_LEFT_RESULT); l = s->loc[t];
    if (is_f(e, s->p[t])) { sse_rr(e, 0xF3, 0x51, l, l); s->p[t] = 24; return; }
    if (!e->x->o.pc24) { sse_rr(e, 0xF2, 0x51, l, l); s->p[t] = 53; return; }
    if (s->p[t] <= 24) { sse_rr(e, 0xF2, 0x51, l, l); round24(e, l); }
    else { r = alloc(e); sse_rr(e, 0xF2, 0x51, r, l); round_checked(e, 1, 0, r, l, 0, i); s->loc[t] = (signed char)r; }
    s->p[t] = 24;
}

/* --- compares */

static void compare(emitter* e, const ins* i) {
    st* s = &e->s; int t = s->n - 1, o = t - i->si, a, b = -1, pb = 0, k, f;
    if (i->mode == CM_NATIVE && i->xop == X_COM) {
        const int why = X87SSE_LEFT_WIDE;
        if (i->mt != M_REG) { top_f(e, t, why); bn(e, tx(e->x, i->off), i->len); count(e, why); if (i->pop) { s->nf--; s->loc[t] = -2; s->n--; } return; }
        to_f(e, o, why); top_f(e, t, why);
        b1(e, 0xD8); b1(e, 0xD0 | pos_of(e, o)); count(e, why);
        for (k = 0; k < i->pop; k++) { drop(e, s->n - 1, why); s->n--; }
        return;
    }
    if (i->xop == X_COMI && (s->p[t] > 53 || s->p[o] > 53)) {
        const int why = X87SSE_LEFT_WIDE;
        to_f(e, o, why); top_f(e, t, why);
        b1(e, 0xDB); b1(e, 0xE8 | pos_of(e, o)); count(e, why);
        if (i->pop) { drop(e, t, why); s->n--; }
        return;
    }
    if (i->mt == M_REG) to_x2(e, t, o, X87SSE_LEFT_RESULT); else to_x(e, t, X87SSE_LEFT_RESULT);
    a = s->loc[t];
    f = is_f(e, s->p[t]);
    if (i->mt == M_REG) {
        b = s->loc[o]; pb = s->p[o];
        if (f != is_f(e, pb)) {
            int r = alloc(e);
            sse_rr(e, 0, 0x5A, r, f ? a : b);
            if (f) a = r; else b = r;
            f = 0;
        }
        sse_rr(e, f ? 0 : 0x66, 0x2E, a, b);
    } else if (i->mt == M_NONE) sse_rk(e, f ? 0 : 0x66, 0x2E, a, K->zero);
    else {
        pb = mem_bits(e->x, i); note_const(e, i);
        if (i->mt == M_64 && !f && !is_f(e, pb)) sse_rm(e, 0x66, 0x2E, a, i);
        else if (i->mt == M_32 && f && is_f(e, pb)) sse_rm(e, 0, 0x2E, a, i);
        else {
            b = load_mem(e, i, &pb);
            if (f != is_f(e, pb)) {
                if (f) { int r = alloc(e); sse_rr(e, 0, 0x5A, r, a); a = r; } else widen(e, b);
                f = 0;
            }
            sse_rr(e, f ? 0 : 0x66, 0x2E, a, b);
        }
    }
    if (i->xop == X_COM && i->mode == CM_EARLY) b1(e, 0x9F); /* lahf */
    for (k = 0; k < i->pop; k++) { drop(e, s->n - 1, X87SSE_LEFT_RESULT); s->n--; }
}

/* --- the other x87 instructions */

static void x87_ins(emitter* e, const ins* i) {
    st* s = &e->s; int t = s->n - 1, o = t - i->si, r, p, k;
    const u8* src = tx(e->x, i->off);
    const int br = X87SSE_LEFT_BRIDGE;
    switch (i->xop) {
    case X_FLD:
        k = s->n;
        if (i->mt == M_REG) {
            p = s->p[o];
            if (p > 53) { b1(e, 0xD9); b1(e, 0xC0 | pos_of(e, o)); count(e, X87SSE_LEFT_WIDE); s->loc[k] = -1; s->f[s->nf++] = (u8)k; }
            else { to_x(e, o, X87SSE_LEFT_RESULT); r = alloc(e); mov_rr(e, r, s->loc[o]); s->loc[k] = (signed char)r; }
        } else {
            p = mem_bits(e->x, i); note_const(e, i);
            if (p > 53 || (i->next >= 0 && e->x->in[i->next].nu[k] == 2)) {
                int nu = p > 53 ? X87SSE_LEFT_WIDE : X87SSE_LEFT_SAVE;
                i32 nx = i->next;
                if (nx >= 0 && p <= 53) { /* what it is wanted for */
                    while (nx >= 0 && e->x->in[nx].cls != C_RET && e->x->in[nx].cls != C_CALL && e->x->in[nx].cls != C_CALLI && e->x->in[nx].cls != C_X87) nx = e->x->in[nx].next;
                    if (nx >= 0 && e->x->in[nx].cls == C_RET) nu = X87SSE_LEFT_RETURN;
                    if (nx >= 0 && e->x->in[nx].cls == C_X87) nu = br;
                }
                bn(e, src, i->len); count(e, nu); s->loc[k] = -1; s->f[s->nf++] = (u8)k;
            } else { r = load_mem(e, i, &p); s->loc[k] = (signed char)r; }
        }
        s->p[k] = (u8)p; s->n++;
        break;
    case X_CONST:
        k = s->n;
        if (i->modrm == 0xEE) { r = alloc(e); sse_rr(e, 0, 0x57, r, r); s->loc[k] = (signed char)r; s->p[k] = 0; }
        else if (i->modrm == 0xE8) {
            r = alloc(e); s->loc[k] = (signed char)r; s->p[k] = 1;
            if (FAST(e)) sse_rk(e, 0xF3, 0x10, r, K->f1); else sse_rk(e, 0xF2, 0x10, r, K->d1);
        } else { bn(e, src, i->len); count(e, br); s->loc[k] = -1; s->f[s->nf++] = (u8)k; s->p[k] = 64; }
        s->n++;
        break;
    case X_FST:
        if (i->mt == M_REG) {
            if (!i->si) { if (i->pop) { drop(e, t, X87SSE_LEFT_RESULT); s->n--; } break; }
            if (s->p[t] > 53 && !i->pop) { /* a copy of a wide value into another slot */
                top_f(e, t, X87SSE_LEFT_WIDE); drop(e, o, X87SSE_LEFT_WIDE); fxch(e, pos_of(e, t), X87SSE_LEFT_WIDE);
                b1(e, 0xD9); b1(e, 0xC0); count(e, X87SSE_LEFT_WIDE); s->loc[o] = -1; s->f[s->nf++] = (u8)o; s->p[o] = s->p[t];
                break;
            }
            if (!i->pop) { to_x(e, t, X87SSE_LEFT_RESULT); if (s->loc[o] >= 0) r = s->loc[o]; else { drop(e, o, X87SSE_LEFT_RESULT); r = alloc(e); }
                           mov_rr(e, r, s->loc[t]); s->loc[o] = (signed char)r; s->p[o] = s->p[t]; break; }
            /* fstp st(i): the value takes the other slot's place */
            if (s->loc[o] >= 0) s->loc[o] = -2;
            else if (s->loc[t] >= 0) drop(e, o, X87SSE_LEFT_RESULT);
            else { fxch(e, pos_of(e, t), X87SSE_LEFT_RESULT); k = pos_of(e, o); b1(e, 0xDD); b1(e, 0xD8 | k); count(e, X87SSE_LEFT_RESULT); s->nf--; s->loc[o] = -1; s->p[o] = s->p[t]; s->n--; break; }
            s->loc[o] = s->loc[t];
            if (s->loc[t] == -1) s->f[s->nf - 1 - pos_of(e, t)] = (u8)o;
            s->p[o] = s->p[t]; s->n--;
            break;
        }
        if (i->mt == M_80) { top_f(e, t, br); bn(e, src, i->len); count(e, br); s->nf--; s->loc[t] = -2; s->n--; break; }
        if (s->loc[t] < 0) {
            const int why = X87SSE_LEFT_RESULT;
            fxch(e, pos_of(e, t), why); bn(e, src, i->len); count(e, why);
            if (i->pop) { s->nf--; s->loc[t] = -2; s->n--; }
            break;
        }
        r = s->loc[t]; e->lock |= (u8)(1 << r);
        if (i->mt == M_32) {
            if (is_f(e, s->p[t])) sse_rm(e, 0xF3, 0x11, r, i);
            else { k = i->pop ? r : alloc(e); sse_rr(e, 0x66, 0x5A, k, r); sse_rm(e, 0xF3, 0x11, k, i); }
        } else {
            if (is_f(e, s->p[t])) { k = i->pop ? r : alloc(e); sse_rr(e, 0, 0x5A, k, r); sse_rm(e, 0xF2, 0x11, k, i); }
            else sse_rm(e, 0xF2, 0x11, r, i);
        }
        if (i->pop) { s->loc[t] = -2; s->n--; }
        break;
    case X_ARITH: arith(e, i); break;
    case X_COM: case X_COMI: compare(e, i); break;
    case X_XCH:
        if (i->si) {
            signed char l = s->loc[t]; int pt = -1, po = -1;
            if (s->loc[t] == -1) pt = s->nf - 1 - pos_of(e, t);
            if (s->loc[o] == -1) po = s->nf - 1 - pos_of(e, o);
            s->loc[t] = s->loc[o]; s->loc[o] = l;
            if (pt >= 0) s->f[pt] = (u8)o;
            if (po >= 0) s->f[po] = (u8)t;
            p = s->p[t]; s->p[t] = s->p[o]; s->p[o] = (u8)p;
        }
        break;
    case X_CHS: case X_ABS:
        if (s->p[t] > 53) { top_f(e, t, X87SSE_LEFT_WIDE); bn(e, src, i->len); count(e, X87SSE_LEFT_WIDE); break; }
        to_x(e, t, X87SSE_LEFT_RESULT); r = s->loc[t];
        if (i->xop == X_CHS) sse_rk(e, 0, 0x57, r, is_f(e, s->p[t]) ? (const void*)K->fchs : (const void*)K->chs);
        else sse_rk(e, 0, 0x54, r, is_f(e, s->p[t]) ? (const void*)K->fabs_ : (const void*)K->abs_);
        break;
    case X_SQRT: square_root(e, i); break;
    case X_SWAX:
        if (i->mode == CM_SSE) b1(e, 0x9F);
        else if (i->mode == CM_NATIVE) { bn(e, src, i->len); count(e, X87SSE_LEFT_WIDE); }
        break;
    case X_FIST:
        if (i->mt == M_I32 && !i->aop && s->p[t] <= 53 && s->loc[t] >= 0) {
            k = alloc(e);
            if (is_f(e, s->p[t])) sse_rr(e, 0x66, 0x5B, k, s->loc[t]); else sse_rr(e, 0xF2, 0xE6, k, s->loc[t]);
            sse_rm(e, 0x66, 0x7E, k, i);
            if (i->pop) { s->loc[t] = -2; s->n--; }
            break;
        }
        top_f(e, t, br); bn(e, src, i->len); count(e, br);
        if (i->pop) { s->nf--; s->loc[t] = -2; s->n--; }
        break;
    case X_NAT1:
        top_f(e, t, br); bn(e, src, i->len); count(e, br);
        if (i->modrm != 0xFC && i->modrm != 0xE5) s->p[t] = 64;
        break;
    case X_NATPUSH:
        top_f(e, t, br); bn(e, src, i->len); count(e, br); s->p[t] = 64;
        k = s->n++; s->loc[k] = -1; s->p[k] = 64; s->f[s->nf++] = (u8)k;
        break;
    case X_NAT2: case X_NAT2P:
        if (s->loc[t] >= 0) { to_f(e, t - 1, br); fxch(e, pos_of(e, t - 1), br); to_f(e, t, br); }
        else {
            to_f(e, t - 1, br);
            if (!(pos_of(e, t) == 0 && pos_of(e, t - 1) == 1)) { fxch(e, pos_of(e, t - 1), br); fxch(e, 1, br); fxch(e, pos_of(e, t), br); }
        }
        bn(e, src, i->len); count(e, br);
        if (i->xop == X_NAT2P) { s->nf--; s->loc[t] = -2; s->n--; s->p[t - 1] = 64; } else s->p[t] = 64;
        break;
    case X_NOP: bn(e, src, i->len); if (i->op != 0x9B) count(e, br); break;
    default: e->err = "an x87 instruction that isn't converted"; break;
    }
}

/* --- states at branches */

static int same_st(const st* a, const st* b) {
    int k;
    if (a->n != b->n || a->nf != b->nf) return 0;
    for (k = 0; k < a->n; k++) if (a->loc[k] != b->loc[k] || a->p[k] != b->p[k]) return 0;
    for (k = 0; k < a->nf; k++) if (a->f[k] != b->f[k]) return 0;
    return 1;
}
static void match(emitter* e, const st* to) { /* moves values until the state is `to`; no flag changes */
    st* s = &e->s; int k, r, t, again;
    if (e->keep) { *s = *to; return; }
    e->lock = 0;
    for (k = 0; k < s->n; k++) if (s->loc[k] >= 0 && to->loc[k] < 0) to_f(e, k, X87SSE_LEFT_SAVE);
    for (k = s->nf - 1; k >= 0; k--) if (k < s->nf && to->loc[s->f[k]] >= 0) { to_x(e, s->f[k], X87SSE_LEFT_RESULT); k = s->nf; }
    e->lock = 0;
    for (k = 0; k < s->nf; k++) if (s->f[k] != to->f[k]) { fxch(e, pos_of(e, to->f[k]), X87SSE_LEFT_SAVE); fxch(e, s->nf - 1 - k, X87SSE_LEFT_SAVE); }
    for (k = 0; k < s->n; k++) {
        if (s->loc[k] >= 0 && is_f(e, s->p[k]) && !is_f(e, to->p[k])) widen(e, s->loc[k]);
        s->p[k] = to->p[k];
    }
    do {
        again = 0;
        for (k = 0; k < s->n; k++) {
            if (s->loc[k] < 0 || s->loc[k] == to->loc[k]) continue;
            r = s->loc[k]; t = slot_reg(e, to->loc[k]);
            e->clob |= (u8)(1 << to->loc[k]);
            if (t < 0) mov_rr(e, to->loc[k], r);
            else { int q = to->loc[k]; sse_rr(e, 0, 0x57, r, q); sse_rr(e, 0, 0x57, q, r); sse_rr(e, 0, 0x57, r, q); s->loc[t] = (signed char)r; }
            s->loc[k] = to->loc[k]; again = 1;
        }
    } while (again);
}
/* changes the state for a place where paths meet: the precision all paths allow, values where they are wanted next */
static void settle(emitter* e, i32 at) {
    st* s = &e->s; const ins* i = &e->x->in[at]; int k;
    if (e->keep) { memcpy(s->p, i->pin, 8); return; }
    e->lock = 0;
    for (k = 0; k < s->n; k++) {
        if (i->pin[k] > 53 || (i->nu[k] == 2 && s->loc[k] >= 0)) to_f(e, k, X87SSE_LEFT_SAVE);
        else if (s->loc[k] >= 0 && is_f(e, s->p[k]) && !is_f(e, i->pin[k])) widen(e, s->loc[k]);
        s->p[k] = i->pin[k];
    }
    for (k = s->nf - 1; k >= 0; k--) /* from the top down */
        if (i->nu[s->f[k]] == 1 && s->p[s->f[k]] <= 53) { to_x(e, s->f[k], X87SSE_LEFT_RESULT); e->lock = 0; }
}
static st* rec_of(emitter* e, i32 at) { return e->reci[at] ? &e->rec[e->reci[at] - 1] : 0; }
static void record(emitter* e, i32 at, const st* s) {
    if (!grow(e->x, (void**)&e->rec, &e->caprec, e->nrec + 1, sizeof(st))) { e->err = "out of memory"; return; }
    e->rec[e->nrec++] = *s; e->reci[at] = (i32)e->nrec;
}
static void jump_fix(emitter* e, u32 at, i32 to) {
    if (!grow(e->x, (void**)&e->jf, &e->capjf, e->njf + 1, sizeof(jfix))) { e->err = "out of memory"; return; }
    e->jf[e->njf].at = at; e->jf[e->njf++].to = to;
}
static const st* target_state(emitter* e, i32 to) { /* records one for a place first reached by a branch */
    st* r = rec_of(e, to);
    if (!r) {
        st keep = e->s;
        e->dry++; settle(e, to); e->dry--;
        record(e, to, &e->s); e->s = keep;
        r = rec_of(e, to);
    }
    return r;
}
static void branch_from(emitter* e, u32 at, i32 to, int table) { /* the rel32 (or table entry) at `at` goes to `to` */
    const st* r = target_state(e, to);
    if (e->err) return;
    if (same_st(r, &e->s) && !table) { jump_fix(e, at, to); return; }
    if (!grow(e->x, (void**)&e->sb, &e->capsb, e->nsb + 1, sizeof(stub))) { e->err = "out of memory"; return; }
    e->sb[e->nsb].at = at; e->sb[e->nsb].to = to; e->sb[e->nsb].s = e->s; e->sb[e->nsb++].table = table;
}

/* --- calls and returns */

static void call_abs(emitter* e, int op, u32 target) { /* op: E8 or E9 */
    b1(e, op); b4(e, 0);
    if (!grow(e->x, (void**)&e->rel, &e->caprel, e->nrel + 1, sizeof(rel))) { e->err = "out of memory"; return; }
    e->rel[e->nrel].at = here(e) - 4; e->rel[e->nrel++].abs = target;
}
/* can a call to g pass values in registers? */
static int can_direct(x87sse* x, i32 g, const ins* i) {
    const fn* f;
    if (g < 0 || x->o.plain_calls || i->cls != C_CALL) return 0;
    f = &x->f[g];
    if (!f->pub.code || f->busy || !f->known || f->need || !f->patchable) return 0;
    if (f->net == 1) return f->vcode != 0;
    return f->net == 0;
}
static void push_result(emitter* e, int n, int p) { /* a call left a value in st0 */
    st* s = &e->s;
    if (n) { s->loc[s->n] = -1; s->p[s->n] = (u8)p; s->f[s->nf++] = s->n; s->n++; }
}
static void pass_values(emitter* e, const ins* i) { /* everything on the x87 stack; what the callee takes on top, in order */
    st* s = &e->s; int k;
    for (k = 0; k < s->n; k++) to_f(e, k, k >= s->n - i->need ? X87SSE_LEFT_BRIDGE : X87SSE_LEFT_SAVE);
    if (!i->need) return;
    for (k = 0; k < s->nf; k++) if (s->f[k] != k) { fxch(e, pos_of(e, k), X87SSE_LEFT_SAVE); fxch(e, s->nf - 1 - k, X87SSE_LEFT_SAVE); }
}
static void call_ins(emitter* e, const ins* i) {
    x87sse* x = e->x; st* s = &e->s; int k, net = (int)i->net - 8;
    i32 g = i->target != -1 && in_text(x, (u32)i->target) ? fn_at(x, (u32)i->target) : -1;
    if (g >= 0 && x->f[g].ftol && i->cls == C_CALL && s->p[s->n - 1] <= 53) { /* __ftol, in line */
        int t = s->n - 1, f = is_f(e, s->p[t]), r; slow* w; u32 at;
        to_x(e, t, X87SSE_LEFT_RESULT); r = s->loc[t];
        b1(e, f ? 0xF3 : 0xF2); b1(e, 0x0F); b1(e, 0x2C); b1(e, 0xC0 | r); /* cvttsd2si eax, r */
        b1(e, 0x3D); b4(e, 0x80000000u);
        at = jcc_hole(e, 4);
        b1(e, 0x99);
        w = new_slow(e);
        if (w) { w->at[0] = at; w->back = here(e); w->kind = 2; w->l = (u8)r; w->aop = (u8)f; w->ins = (i32)(i - x->in); }
        s->loc[t] = -2; s->n--;
        return;
    }
    if (can_direct(x, g, i)) {
        const fn* f = &x->f[g]; int clob = f->clob | (net ? 1 : 0), keep = 0; other* o; st before;
        for (k = 0; k < s->n; k++) if (s->loc[k] >= 0) keep = 1;
        if (keep || net) {
            /* move what lives in registers the callee changes */
            for (k = 0; k < s->n; k++) if (s->loc[k] >= 0 && (clob >> s->loc[k] & 1)) {
                int r;
                for (r = 0; r < 8; r++) if (!(clob >> r & 1) && slot_reg(e, r) < 0) break;
                if (r < 8) { mov_rr(e, r, s->loc[k]); e->clob |= (u8)(1 << r); s->loc[k] = (signed char)r; } else to_f(e, k, X87SSE_LEFT_SAVE);
            }
            before = *s;
            while ((here(e) & 7) > 3) b1(e, 0x90); /* the five bytes that choose the way lie in one 8-byte word */
            if (!grow(x, (void**)&e->ot, &e->capot, e->not_ + 1, sizeof(other))) { e->err = "out of memory"; return; }
            o = &e->ot[e->not_++];
            o->at = here(e);
            b1(e, 0x0F); b1(e, 0x1F); b1(e, 0x44); b1(e, 0); b1(e, 0);
            call_abs(e, 0xE8, (u32)(size_t)(net ? f->vcode : f->pub.code));
            e->clob |= (u8)clob;
            mark(e, i->off + i->len, 0);
            o->back = here(e); o->after = i->off + i->len; o->callee = g; o->s = before; o->net = (u8)net; o->resp = f->retp;
            if (net) { s->loc[s->n] = 0; s->p[s->n] = f->retp; s->n++; }
            return;
        }
    }
    pass_values(e, i);
    if (i->need) { for (k = 0; k < i->need; k++) { s->loc[s->n - 1] = -2; s->n--; s->nf--; } net += i->need; }
    if (i->cls == C_CALL) call_abs(e, 0xE8, (u32)(size_t)x->base + (u32)i->target);
    else bn(e, tx(x, i->off), i->len);
    mark(e, i->off + i->len, 0);
    e->clob = 0xFF;
    for (k = 0; k < net; k++) push_result(e, 1, i->retp);
}
static void write_others(emitter* e) { /* the second way of each direct call: the callee as the module has it */
    u32 k; int j, r;
    for (k = 0; k < e->not_ && !e->err; k++) {
        other o = e->ot[k]; u32 at = here(e); u32 d;
        int order[8], n = 0;
        mark(e, o.after - 5, 0);
        e->ot[k].at = o.at; e->ot[k].resreg = 0;
        for (j = 0; j < o.s.n; j++) if (o.s.loc[j] >= 0) {
            int f = is_f(e, o.s.p[j]);
            r = o.s.loc[j]; order[n++] = j;
            sse_rt(e, f ? 0xF3 : 0xF2, 0x11, r, -8); b1(e, f ? 0xD9 : 0xDD); b1(e, 0x44); b1(e, 0x24); b1(e, 0xF8); count(e, X87SSE_LEFT_RARE);
        }
        call_abs(e, 0xE8, (u32)(size_t)e->x->base + e->x->f[o.callee].pub.rva);
        mark(e, o.after, 0);
        if (o.net) { int f = is_f(e, o.resp); b1(e, f ? 0xD9 : 0xDD); b1(e, 0x5C); b1(e, 0x24); b1(e, 0xF8); sse_rt(e, f ? 0xF3 : 0xF2, 0x10, 0, -8); count(e, X87SSE_LEFT_RARE); }
        while (n) {
            int f; j = order[--n]; f = is_f(e, o.s.p[j]);
            b1(e, f ? 0xD9 : 0xDD); b1(e, 0x5C); b1(e, 0x24); b1(e, 0xF8); sse_rt(e, f ? 0xF3 : 0xF2, 0x10, o.s.loc[j], -8); count(e, X87SSE_LEFT_RARE);
        }
        b1(e, 0xE9); b4(e, o.back - here(e) - 4);
        d = at; e->ot[k].s.n = 0; e->ot[k].back = d; /* from now on: where the second way starts */
    }
}
static void ret_ins(emitter* e, const ins* i) {
    st* s = &e->s; const fn* f = &e->x->f[e->fi];
    if (s->n == 1) {
        if (e->variant) {
            to_x(e, 0, X87SSE_LEFT_RESULT);
            e->clob |= 1;
            mov_rr(e, 0, s->loc[0]);
            if (is_f(e, s->p[0]) && !is_f(e, f->retp)) widen(e, 0);
        } else to_f(e, 0, X87SSE_LEFT_RETURN);
    }
    bn(e, tx(e->x, i->off), i->len);
}

/* --- where values are wanted */

static void want(x87sse* x, emitter* e) {
    i32 k; int ch, j; u32 q; u8 w[8];
    for (k = 0; k < x->n; k++) memset(x->in[k].nu, 0, 8);
    do {
        ch = 0;
        for (k = x->n - 1; k >= 0; k--) {
            ins* i = &x->in[x->order[k]]; i32 s; int d = i->d, t = d - 1, o = t - i->si;
            memset(w, 0, 8);
            for (q = 0; (s = succ(x, i, q)) >= 0; q++)
                for (j = 0; j < 8; j++) { u8 v = x->in[s].nu[j]; if (v && w[j] && v != w[j]) w[j] = 1; else if (v) w[j] = v; }
            if (i->cls == C_RET) { if (d) w[0] = e->variant ? 1 : 2; }
            else if (i->cls == C_CALL || i->cls == C_CALLI || ((i->cls == C_JMP || i->cls == C_JMPI) && i->br < 0 && i->sw < 0)) {
                i32 g = i->target != -1 && in_text(x, (u32)i->target) ? fn_at(x, (u32)i->target) : -1;
                if (g >= 0 && x->f[g].ftol && i->cls == C_CALL) w[t] = i->pin[t] > 53 ? 2 : 1;
                else if (can_direct(x, g, i) && x->f[g].clob != 0xFF) { for (j = d; j < 8; j++) w[j] = 0; }
                else for (j = 0; j < 8; j++) w[j] = j < d ? 2 : 0;
            } else if (i->cls == C_X87) {
#define AS(sl) ((u8)(i->pin[sl] > 53 ? 2 : 1))
                switch (i->xop) {
                case X_FLD: { u8 v = d < 8 ? w[d] : 0; if (d < 8) w[d] = 0; if (i->mt == M_REG && !w[o]) w[o] = v ? v : AS(o); break; }
                case X_CONST: if (d < 8) w[d] = 0; break;
                case X_FST: if (i->mt == M_REG) { if (i->si) { u8 v = w[o]; w[o] = 0; if (i->pop) w[t] = v; else if (!w[t]) w[t] = v; } else if (i->pop) w[t] = 0; }
                            else if (i->pop) w[t] = i->mt == M_80 ? 2 : 0; break;
                case X_XCH: { u8 v = w[o]; w[o] = w[t]; w[t] = v; break; }
                case X_ARITH: if (i->mt == M_REG) { int wide = i->pin[o] > 53 || i->pin[t] > 53; w[o] = wide ? AS(o) : 1; w[t] = wide ? AS(t) : 1; } else w[t] = AS(t); break;
                case X_COM: case X_COMI: w[t] = (u8)(i->mode == CM_NATIVE && i->xop == X_COM ? 2 : AS(t));
                            if (i->mt == M_REG) w[o] = (u8)(i->mode == CM_NATIVE && i->xop == X_COM ? 2 : AS(o)); break;
                case X_CHS: case X_ABS: case X_SQRT: w[t] = AS(t); break;
                case X_FIST: w[t] = (u8)(i->mt == M_I32 && !i->aop && i->pin[t] <= 53 ? 1 : 2); break;
                case X_NAT1: case X_NATPUSH: w[t] = 2; if (i->xop == X_NATPUSH && d < 8) w[d] = 0; break;
                case X_NAT2: case X_NAT2P: w[t] = w[t - 1] = 2; break;
                default: break;
                }
            }
            for (j = d; j < 8; j++) w[j] = 0;
            /* once a slot is wanted in both places it stays at xmm: no swinging */
            for (j = 0; j < 8; j++) if (i->nu[j] != w[j] && !(i->nu[j] == 1)) { i->nu[j] = w[j]; ch = 1; }
        }
    } while (ch);
}

/* --- the whole function */

static void emit_free(emitter* e) {
    x87sse* x = e->x;
    xfree(x, e->b.p); xfree(x, e->pos); xfree(x, e->reci); xfree(x, e->rec); xfree(x, e->rel); xfree(x, e->jf); xfree(x, e->sb);
    xfree(x, e->sl); xfree(x, e->ot); xfree(x, e->tabs); xfree(x, e->map);
    memset(e, 0, sizeof *e);
}

/* Counts an entry with a value on the x87 stack: fxam says whether st0 is empty. Flags are free at an entry; no register is. */
static void write_strays(emitter* e) {
    static const u8 test[] = { 0xD9, 0xE5, 0xDD, 0x7C, 0x24, 0xF0,             /* fxam; fnstsw [esp-16] */
                               0x66, 0x81, 0x64, 0x24, 0xF0, 0x00, 0x45,       /* and word [esp-16], 4500h */
                               0x66, 0x81, 0x7C, 0x24, 0xF0, 0x00, 0x41,       /* cmp word [esp-16], 4100h: empty */
                               0x74, 0x16 };                                  /* je past the rest */
    bn(e, test, sizeof test);
    b1(e, 0xF0); b1(e, 0xFF); b1(e, 0x05); abs32(e, e->strays);                  /* lock inc [0] */
    b1(e, 0xFF); b1(e, 0x34); b1(e, 0x24); b1(e, 0x8F); b1(e, 0x05); abs32(e, e->strays + 1); /* push [esp]; pop [1] */
    b1(e, 0xDD); b1(e, 0x3D); abs32(e, e->strays + 2);                           /* fnstsw [2] */
    count(e, X87SSE_LEFT_BRIDGE); count(e, X87SSE_LEFT_BRIDGE); count(e, X87SSE_LEFT_RARE);
}

static void write_fn(emitter* e) {
    x87sse* x = e->x; i32 k, at; u32 q; int j;
    st* r;
    memset(&e->s, 0, sizeof e->s);
    e->live = 1;
    if (e->elsewhere) { /* cmp fs:[24h], this thread; jne: flags are free at an entry */
        b1(e, 0x64); b1(e, 0x81); b1(e, 0x3D); b4(e, 0x24); b4(e, x->thread);
        b1(e, 0x0F); b1(e, 0x85); b4(e, 0);
        if (!grow(x, (void**)&e->rel, &e->caprel, e->nrel + 1, sizeof(rel))) { e->err = "out of memory"; return; }
        e->rel[e->nrel].at = here(e) - 4; e->rel[e->nrel++].abs = e->elsewhere;
    }
    if (e->strays) write_strays(e);
    if (x->order[0] != 0) { b1(e, 0xE9); b4(e, 0); jump_fix(e, here(e) - 4, 0); record(e, 0, &e->s); e->live = 0; } /* the entry isn't the lowest address */
    for (k = 0; k < x->n && !e->err && !x->oom; k++) {
        const ins* i = &x->in[at = x->order[k]]; const u8* s = tx(x, i->off);
        e->lock = 0;
        if (i->tgt || !e->live || at == 0) {
            r = rec_of(e, at);
            if (e->live) {
                if (r) { st to = *r; match(e, &to); }
                else { settle(e, at); record(e, at, &e->s); }
            } else {
                if (!r) { /* only reached from further on: everything in its own register */
                    int nf = 0, c; const int kx = e->keep;
                    memset(&e->s, 0, sizeof e->s);
                    e->s.n = i->d;
                    for (c = 0; c < i->d; c++) {
                        e->s.p[c] = i->pin[c];
                        if (!kx && (i->pin[c] > 53 || i->nu[c] == 2)) { e->s.loc[c] = -1; e->s.f[nf++] = (u8)c; } else { e->s.loc[c] = (signed char)c; e->clob |= (u8)(1 << c); }
                    }
                    e->s.nf = (u8)nf;
                    record(e, at, &e->s);
                } else e->s = *r;
            }
            e->live = 1; e->lock = 0;
        }
        if (e->s.n != i->d) { e->err = "internal: depth"; break; }
        for (j = 0; j < e->s.n; j++) if (e->s.p[j] > i->pin[j]) { e->err = "internal: precision"; break; }
        e->pos[at] = here(e) + 1;
        mark(e, i->off, i->cls == C_OTHER);
        if (e->keep && (i->cls == C_X87 || i->cls == C_CALL || i->cls == C_CALLI || i->cls == C_RET)) { /* as it is */
            if (i->cls == C_CALL) call_abs(e, 0xE8, (u32)(size_t)x->base + (u32)i->target); else bn(e, s, i->len);
            if (i->cls != C_RET) mark(e, i->off + i->len, 0);
            e->s.n = (u8)(i->d + (i->cls == C_X87 ? delta_of(i) : i->cls == C_RET ? 0 : (int)i->net - 8));
            if (i->next >= 0) for (j = 0; j < 8; j++) { e->s.loc[j] = (signed char)j; e->s.p[j] = x->in[i->next].pin[j]; }
            if (i->cls == C_RET) e->live = 0;
        } else switch (i->cls) {
        case C_OTHER: bn(e, s, i->len); break;
        case C_STOP: bn(e, s, i->len); e->live = 0; break;
        case C_X87: x87_ins(e, i); break;
        case C_JCC: branch_from(e, jcc_hole(e, i->op & 15), i->br, 0); break;
        case C_LOOP: /* loop +2; jmp +5; jmp target */
            b1(e, i->op); b1(e, 2); b1(e, 0xEB); b1(e, 5); b1(e, 0xE9); b4(e, 0); branch_from(e, here(e) - 4, i->br, 0); break;
        case C_JMP:
            if (i->br >= 0) {
                const st* to = target_state(e, i->br); st c;
                if (e->err) break;
                c = *to; match(e, &c);
                b1(e, 0xE9); b4(e, 0); jump_fix(e, here(e) - 4, i->br);
            } else {
                if (!e->keep) pass_values(e, i);
                if (e->s.n && e->variant) { e->err = "variant"; break; }
                e->clob = 0xFF;
                call_abs(e, 0xE9, (u32)(size_t)x->base + (u32)i->target);
            }
            e->live = 0;
            break;
        case C_JMPI:
            if (i->sw >= 0) {
                swt* w = &x->sw[i->sw]; u32 c;
                bn(e, s, (u32)i->mb + 2); b4(e, 0);
                if (!grow(x, (void**)&e->tabs, &e->captabs, e->ntabs + 3, 4)) { e->err = "out of memory"; break; }
                e->tabs[e->ntabs] = here(e) - 4; e->tabs[e->ntabs + 1] = (u32)i->sw; e->tabs[e->ntabs + 2] = e->nsb; e->ntabs += 3;
                for (c = 0; c < w->count; c++) branch_from(e, c, x->swt_t[w->first + (i32)c], 1);
            } else {
                if (!e->keep) for (j = 0; j < e->s.n; j++) to_f(e, j, X87SSE_LEFT_SAVE);
                e->clob = 0xFF;
                bn(e, s, i->len);
            }
            e->live = 0;
            break;
        case C_CALL: case C_CALLI: call_ins(e, i); break;
        case C_RET: ret_ins(e, i); e->live = 0; break;
        default: e->err = "an instruction that isn't converted"; break;
        }
        if (e->live && i->next < 0 && i->cls != C_JMP) { e->err = "internal: end"; break; }
        if (e->live && i->next >= 0 && (k + 1 >= x->n || x->order[k + 1] != i->next)) { /* the next one lies elsewhere */
            const st* to = target_state(e, i->next); st c;
            if (e->err) break;
            c = *to; match(e, &c);
            b1(e, 0xE9); b4(e, 0); jump_fix(e, here(e) - 4, i->next);
            e->live = 0;
        }
    }
    if (e->err || x->oom) return;
    for (q = 0; q < e->nsb && !e->err; q++) { /* ways that move values first */
        stub b = e->sb[q]; st to = *rec_of(e, b.to);
        if (b.table && same_st(&to, &b.s)) { e->sb[q].at = e->pos[b.to] - 1; continue; }
        if (!b.table) { u32 d = here(e) - b.at - 4; memcpy(e->b.p + b.at, &d, 4); }
        e->sb[q].at = here(e);
        mark(e, x->in[b.to].off, 0);
        e->s = b.s; match(e, &to);
        b1(e, 0xE9); b4(e, 0); jump_fix(e, here(e) - 4, b.to);
    }
    write_slow(e);
    write_others(e);
    for (q = 0; q < e->njf && !e->err; q++) {
        u32 d;
        if (!e->pos[e->jf[q].to]) { e->err = "internal: target"; break; }
        d = e->pos[e->jf[q].to] - 1 - e->jf[q].at - 4; memcpy(e->b.p + e->jf[q].at, &d, 4);
    }
}

/* Does the function hold the address of something outside the module? Compiled code has none: a patch put it there. Whoever made the patch
   may take it out and free what it leads to in one go, and a copy would go on using it until it is noticed. */
static int leads_out(x87sse* x) {
    i32 k;
    for (k = 0; k < x->n; k++) {
        const ins* i = &x->in[k]; const u8* s = tx(x, i->off); u32 v; int p = 0;
        if (i->mb && i->modrm < 0xC0) { /* an operand at a fixed address, alone or with an index */
            int mod = i->modrm >> 6, rm = i->modrm & 7;
            if (rm == 4) { if (mod == 0 && (s[i->mb + 1] & 7) == 5) p = i->mb + 2; } else if (rm == 5 && mod == 0) p = i->mb + 1;
        } else if (!i->two && i->op >= 0xA0 && i->op <= 0xA3) p = i->ob + 1;
        if (p && !(i->pfx && s[0] == 0x64)) { /* (not fs:) */
            v = rd32(s + p);
            if (v - (u32)(size_t)x->base >= x->image && v >= 0x10000 && v < 0xFFFF0000u) { /* (above: an offset below nothing, as [esi*4-12]) */
                MEMORY_BASIC_INFORMATION m;
                if (!x->own || !VirtualQuery((const void*)(size_t)v, &m, sizeof m) || m.AllocationBase != x->own) return 1;
            }
        }
        if (i->op == 0xE8 || i->op == 0xE9) continue; /* (a distance, not an address) */
        if (!i->two && i->len >= 5 && (T1[i->op] == 3 || T1[i->op] == 5 || (i->op == 0xF7 && !(i->modrm & 0x30))) && outside(x, rd32(s + i->len - 4))) return 1;
    }
    return 0;
}

/* memory the original reaches below esp would meet the few bytes used there */
static int below_esp(x87sse* x) {
    i32 k;
    for (k = 0; k < x->n; k++) {
        const ins* i = &x->in[k]; const u8* s = tx(x, i->off); int mod;
        if (!i->mb || i->modrm >= 0xC0 || (i->modrm & 7) != 4 || (s[i->mb + 1] & 7) != 4) continue;
        if (!i->two && i->op == 0x8D) continue;
        mod = i->modrm >> 6;
        if (mod == 1 && (signed char)s[i->mb + 2] < 0) return 1;
        if (mod == 2 && (i32)rd32(s + i->mb + 2) < 0) return 1;
    }
    return 0;
}

/* The same through ebp: what the function reaches under its frame. The frame is what the first instructions make: registers that are
   saved, and the room they take from esp. Only for functions that set ebp to esp. */
static int below_frame(x87sse* x) {
    i32 k = 0, h = 0, e = 1, low = 0, steps; u32 eax = 0; /* h: esp, e: ebp, low: the least esp, from the entry's */
    for (steps = 0; steps < 40 && k >= 0; steps++) {
        const ins* i = &x->in[k]; const u8* s = tx(x, i->off); int b = i->op;
        if (i->tgt && steps) break;
        if (i->cls == C_CALL && eax) { /* the stack probe: takes eax */
            const u8* c = in_text(x, (u32)i->target) && in_text(x, (u32)i->target + 8) ? tx(x, (u32)i->target) : 0;
            if (!c || !((c[0] == 0x51 && c[1] == 0x3D) || (c[0] == 0x3D && c[5] == 0x73))) break;
            h -= (i32)eax; if (h < low) low = h;
            k = i->next; continue;
        }
        if (i->cls != C_OTHER && i->cls != C_X87) break;
        if (i->cls == C_OTHER && !i->two) {
            if (b == 0x50 || b == 0x52 || b == 0x68 || b == 0x6A || (b == 0xFF && (i->modrm >> 3 & 7) == 6)) { if (e <= 0) break; h -= 4; } /* arguments: the frame is made */
            else if (b >= 0x51 && b <= 0x57) h -= 4;
            else if (b >= 0x58 && b <= 0x5F) h += 4;
            else if ((b == 0x8B && i->modrm == 0xEC) || (b == 0x89 && i->modrm == 0xE5)) e = h;
            else if ((b == 0x83 || b == 0x81) && (i->modrm == 0xEC || i->modrm == 0xC4)) {
                i32 v = b == 0x83 ? (i32)(signed char)s[i->len - 1] : (i32)rd32(s + i->len - 4);
                h += i->modrm == 0xEC ? -v : v;
            } else if (b == 0xB8) eax = rd32(s + 1);
            else if (b == 0xC8) return 1; /* enter: not followed */
        }
        if (h < low) low = h;
        k = i->next;
    }
    if (e > 0) return 0;
    low -= e;
    for (k = 0; k < x->n; k++) {
        const ins* i = &x->in[k]; const u8* s = tx(x, i->off); int mod = i->modrm >> 6, rm = i->modrm & 7; u32 at; i32 v;
        if (!i->mb || mod == 0 || mod == 3 || (!i->two && i->op == 0x8D)) continue;
        if (rm == 5) at = i->mb + 1u; else if (rm == 4 && (s[i->mb + 1] & 7) == 5) at = i->mb + 2u; else continue;
        v = mod == 1 ? (i32)(signed char)s[at] : (i32)rd32(s + at);
        if (v < low) return 1;
    }
    return 0;
}

static u8* place(x87sse* x, u32 n) { /* room in the converted code, 16-byte aligned */
    u8* p;
    n = (n + 15) & ~15u;
    if (x->chunk_used + n > x->chunk_size) {
        u32 size = n > 0x100000 ? (n + 0xFFFF) & ~0xFFFFu : 0x100000;
        p = (u8*)VirtualAlloc(0, size, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
        if (!p) { x->oom = 1; return 0; }
        x->chunk = p; x->chunk_used = 0; x->chunk_size = size;
    }
    p = x->chunk + x->chunk_used; x->chunk_used += n;
    memset(p, 0xCC, n);
    return p;
}

static u8* finish(emitter* e, u32* code, u32* tables) { /* puts the written code in its place */
    x87sse* x = e->x; u32 n = (e->b.n + 3) & ~3u, q, t = 0, c, nt = 0; u8* p;
    for (q = 0; q < e->ntabs; q += 3) nt += x->sw[e->tabs[q + 1]].count * 4;
    p = place(x, n + nt);
    if (!p) return 0;
    memcpy(p, e->b.p, e->b.n);
    for (q = 0; q < e->nrel; q++) { u32 v = e->rel[q].abs - (u32)(size_t)(p + e->rel[q].at + 4); memcpy(p + e->rel[q].at, &v, 4); }
    for (q = 0; q < e->ntabs; q += 3) {
        u32 v = (u32)(size_t)(p + n + t), cnt = x->sw[e->tabs[q + 1]].count;
        memcpy(p + e->tabs[q], &v, 4);
        for (c = 0; c < cnt; c++, t += 4) { v = (u32)(size_t)(p + e->sb[e->tabs[q + 2] + c].at); memcpy(p + n + t, &v, 4); }
    }
    for (q = 0; q < e->not_; q++) {
        site* s; u8* at = p + e->ot[q].at;
        if (!grow(x, (void**)&x->sites, &x->capsites, x->nsites + 1, sizeof(site))) return 0;
        s = &x->sites[x->nsites++]; s->at = at; s->other = p + e->ot[q].back; s->owner = e->fi; s->callee = e->ot[q].callee;
        { u32 v = (u32)(s->other - at - 5); at[0] = 0xE9; memcpy(at + 1, &v, 4); } /* the safe way until both are on */
    }
    { /* where it came from, in the order of the copies' addresses */
        copy* c2; u32 at; place_t* m = (place_t*)xalloc(x, e->nmap * sizeof(place_t));
        if (!m || !grow(x, (void**)&x->copies, &x->capcopies, x->ncopies + 1, sizeof(copy))) return 0;
        memcpy(m, e->map, e->nmap * sizeof(place_t));
        for (at = x->ncopies; at > 0 && x->copies[at - 1].at > p; at--) x->copies[at] = x->copies[at - 1];
        c2 = &x->copies[at]; c2->at = p; c2->n = e->b.n; c2->map = m; c2->nmap = e->nmap; x->ncopies++;
    }
    *code = e->b.n; *tables = nt;
    return p;
}

/* ------------------------------------------------------------------ the API */

static void write5(u8* at, const u8* b) { /* at once when they lie in one 8-byte word; the page can be written */
    u32 o = (u32)(size_t)at & 7;
    if (o <= 3) {
        volatile LONGLONG* w = (volatile LONGLONG*)(at - o); LONGLONG was, now;
        do { was = *w; now = was; memcpy((u8*)&now + o, b, 5); } while (InterlockedCompareExchange64(w, now, was) != was);
    } else memcpy(at, b, 5);
}

/* Each direct call goes straight to the converted callee only while that callee, and all it calls that way, is on. */
static void refresh_sites(x87sse* x) {
    u32 i; int ch;
    for (i = 0; i < x->nf; i++) x->f[i].elig = (u8)x->f[i].pub.on;
    do {
        ch = 0;
        for (i = 0; i < x->nsites; i++) if (!x->f[x->sites[i].callee].elig && x->f[x->sites[i].owner].elig) { x->f[x->sites[i].owner].elig = 0; ch = 1; }
    } while (ch);
    for (i = 0; i < x->nsites; i++) {
        static const u8 nop[5] = { 0x0F, 0x1F, 0x44, 0, 0 };
        site* s = &x->sites[i]; u8 b[5]; u32 v = (u32)(s->other - s->at - 5);
        b[0] = 0xE9; memcpy(b + 1, &v, 4);
        if (x->f[s->callee].elig) memcpy(b, nop, 5);
        if (memcmp(s->at, b, 5)) { write5(s->at, b); FlushInstructionCache(GetCurrentProcess(), s->at, 5); }
    }
}

/* the calling thread's FPU control word and MXCSR */
static u32 fpu_cw(void) {
    u16 w = 0;
#ifdef _MSC_VER
    __asm { fnstcw w }
#else
    __asm__ __volatile__("fnstcw %0" : "=m"(w));
#endif
    return w;
}
static u32 sse_csr(void) {
    u32 w = 0;
#ifdef _MSC_VER
    __asm { stmxcsr w }
#else
    __asm__ __volatile__("stmxcsr %0" : "=m"(w));
#endif
    return w;
}
static int state_is(int pc24) {
    u32 w = fpu_cw(), m = sse_csr();
    return (w & 0x300) == (pc24 ? 0u : 0x200u) && !(w & 0xC00) && !(m & 0xE040); /* precision, rounding; flush to zero, rounding, denormals are zero */
}
int x87sse_state_ok(x87sse* x) { return x ? state_is(x->o.pc24) : 0; }

x87sse* x87sse_open(uint8_t* base, const x87sse_options* o) {
    IMAGE_NT_HEADERS32* nt; IMAGE_SECTION_HEADER* s; x87sse* x; HANDLE h; u32 i, n;
    if (!base || ((IMAGE_DOS_HEADER*)base)->e_magic != IMAGE_DOS_SIGNATURE) return 0;
    nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) return 0;
    if ((fpu_cw() & 0x300) == 0x300) { /* 64 bits: a double can't stand for that */
        if (o && o->log) o->log("not opened: the FPU is in 64-bit precision", o->ctx);
        return 0;
    }
    h = HeapCreate(0, 0, 0);
    if (!h) return 0;
    x = (x87sse*)HeapAlloc(h, HEAP_ZERO_MEMORY, sizeof *x);
    if (!x) { HeapDestroy(h); return 0; }
    x->heap = h; x->base = base; x->image = nt->OptionalHeader.SizeOfImage;
    if (o) x->o = *o;
    if (!x->o.pc24 || x->o.keep_x87) x->o.float_range = 0;
    if (x->o.keep_x87) x->o.plain_calls = 1;
    if (!K && !init_consts()) { HeapDestroy(h); return 0; }
    if (x->o.nexclude && x->o.exclude) { x->exclude = (u32*)xalloc(x, x->o.nexclude * 4); if (x->exclude) { memcpy(x->exclude, x->o.exclude, x->o.nexclude * 4); x->nexclude = x->o.nexclude; } }
    x->o.exclude = 0; x->thread = GetCurrentThreadId();
    if (x->o.own) { MEMORY_BASIC_INFORMATION m; if (VirtualQuery(x->o.own, &m, sizeof m)) x->own = m.AllocationBase; }
    if (!state_is(x->o.pc24)) say(x, "this thread's FPU or SSE isn't set as the options say", 0, 0, "", "");
    s = IMAGE_FIRST_SECTION(nt);
    for (i = 0; i < nt->FileHeader.NumberOfSections; i++) {
        if (!x->vs && !memcmp(s[i].Name, ".text", 6)) { x->va = s[i].VirtualAddress; x->vs = s[i].Misc.VirtualSize; }
        else if (!(s[i].Characteristics & (IMAGE_SCN_MEM_WRITE | IMAGE_SCN_MEM_EXECUTE)) && x->nro < 8) {
            u32 a = s[i].VirtualAddress, len = s[i].Misc.VirtualSize;
            if (a < x->image && len <= x->image - a && readable(base + a, len) == len) { x->ro[x->nro].a = a; x->ro[x->nro++].b = a + len; }
        }
    }
    if (!x->vs || x->va + x->vs > x->image || readable(base + x->va, x->vs) < x->vs) { HeapDestroy(h); return 0; }
    x->snap = (u8*)VirtualAlloc(0, x->vs + 32, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    x->bf = (u8*)VirtualAlloc(0, x->vs + 32, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!x->snap || !x->bf) x->oom = 1;
    else {
        memcpy(x->snap, base + x->va, x->vs);
        if (find_functions(x) && analyse_all(x)) {
            x->list = (u32*)xalloc(x, x->nf * 4);
            for (i = 0; i < x->nf && !x->oom; i++) {
                fn* f = &x->f[i]; const char* e;
                if (!f->pub.x87) continue;
                x->list[x->nlist++] = i;
                read_fn(x, (i32)i);
                if (f->cw & (CW_CALLED | CW_INSIDE)) f->pub.why = "runs while the FPU's control word is changed";
                if (f->other && !x->o.thread_check) f->pub.why = "may run in another thread, whose FPU is set by itself";
                if (!f->strong) f->pub.why = "nothing in the module refers to it";
                for (n = 0; n < x->nexclude; n++) if (x->exclude[n] == f->pub.rva) f->pub.why = "left out by the host";
                if (x->bad || !order_ins(x)) continue;
                make_ranges(x, f);
                memcpy(f->orig, tx(x, f->pub.rva), 5);
                if (!f->pub.why && (below_esp(x) || below_frame(x))) f->pub.why = "uses memory below esp";
                if (!f->pub.why && leads_out(x)) f->pub.why = "holds an address outside the module";
                e = entry_fits(x, f);
                f->patchable = !e;
                if (!f->pub.why) { f->pub.why = e; f->pub.convertible = !e; }
            }
        }
    }
    if (x->list && !x->oom) { /* by address: what was found last came last */
        for (i = 0; i < x->nlist; i++) x->list[i] = x->f[x->list[i]].pub.rva;
        sort32(x->list, x->nlist);
        for (i = 0; i < x->nlist; i++) x->list[i] = (u32)fn_at(x, x->list[i]);
    }
    if (x->bf) { VirtualFree(x->bf, 0, MEM_RELEASE); x->bf = 0; }
    if (x->oom) { if (x->snap) VirtualFree(x->snap, 0, MEM_RELEASE); HeapDestroy(h); return 0; }
    for (i = n = 0; i < x->nlist; i++) n += x->f[x->list[i]].pub.convertible != 0;
    say(x, "", x->nf, 10, " functions found", "");
    say(x, "", x->nlist, 10, " have x87 code", "");
    say(x, "", n, 10, " can be converted", "");
    return x;
}

uint32_t x87sse_count(x87sse* x) { return x ? x->nlist : 0; }
const x87sse_function* x87sse_get(x87sse* x, uint32_t i) { return x && i < x->nlist ? &x->f[x->list[i]].pub : 0; }
const x87sse_function* x87sse_find(x87sse* x, uint32_t rva) { i32 g = x ? fn_at(x, rva) : -1; return g < 0 || !x->f[g].pub.x87 ? 0 : &x->f[g].pub; }

static int changed(x87sse* x, const fn* f) { /* have the original bytes changed (but for our own jmp)? */
    u32 k;
    for (k = 0; k < f->nrng; k++) {
        u32 a = f->rng[k].a, n = f->rng[k].b - a;
        if (f->pub.on && a == f->pub.rva) { a += 5; n -= 5; }
        if (memcmp(x->base + a, tx(x, a), n)) return 1;
    }
    for (k = 0; k < f->nk; k++) if (bits_of(x->base + f->k[k].rva, f->k[k].size) > f->k[k].p) return 1;
    return 0;
}

/* variant 0: the copy; 1: the one that leaves its result in xmm0; 2: the one with the x87 code as it was */
static int write_one(x87sse* x, i32 fi, int variant) {
    emitter e; u8* p; u32 code = 0, tables = 0, k; fn* f = &x->f[fi]; int ok = 0;
    memset(&e, 0, sizeof e);
    e.x = x; e.fi = fi; e.variant = variant == 1; e.keep = x->o.keep_x87 || variant == 2;
    if (!variant) e.elsewhere = (u32)(size_t)f->xcode;
    if (x->o.count_strays) {
        if (!f->pub.strays) { f->pub.strays = (const volatile u32*)place_data(16); if (!f->pub.strays) return 0; }
        e.strays = (u32*)f->pub.strays;
    }
    e.pos = (u32*)xalloc(x, (u32)x->n * 4); e.reci = (i32*)xalloc(x, (u32)x->n * 4);
    if (e.pos && e.reci) {
        want(x, &e);
        write_fn(&e);
        if (!e.err && !x->oom && (p = finish(&e, &code, &tables)) != 0) {
            ok = 1;
            if (variant) *(variant == 1 ? &f->vcode : &f->xcode) = p;
            else {
                f->pub.code = p; f->pub.code_size = code; f->pub.table_size = tables;
                for (k = 0; k < X87SSE_LEFT_KINDS; k++) f->pub.left[k] = e.left[k];
            }
        } else if (!variant) f->pub.why = e.err ? e.err : "out of memory";
        if (!variant) f->clob = e.clob; else if (variant == 1) f->clob |= e.clob;
    }
    emit_free(&e);
    return ok;
}

static int convert(x87sse* x, i32 fi) {
    fn* f = &x->f[fi]; u32 k;
    if (f->pub.code) return 1;
    if (f->tried || f->busy || !f->pub.convertible) return 0;
    f->busy = 1;
    if (!x->o.plain_calls) for (k = 0; k < f->ncallee; k++) convert(x, f->callee[k]); /* callees first */
    f = &x->f[fi];
    if (changed(x, f)) { f->pub.why = "its code changed since it was read"; f->busy = 0; return 0; }
    analyse(x, fi);
    if (x->bad || x->hard || x->oom) { f->busy = 0; f->tried = 1; return 0; }
    live_flags(x); choose_compares(x); live_all(x);
    f->tried = 1;
    if (x->o.thread_check && (f->other || x->o.thread_check > 1) && !write_one(x, fi, 2)) { f->busy = 0; f->pub.convertible = 0; f->pub.why = "out of memory"; return 0; }
    if (!x->oom && write_one(x, fi, 0)) {
        if (f->known && f->net == 1 && !f->need && f->retp <= 53 && !x->o.plain_calls) write_one(x, fi, 1);
        FlushInstructionCache(GetCurrentProcess(), f->pub.code, f->pub.code_size);
    }
    f->busy = 0;
    if (!f->pub.code) { f->pub.convertible = 0; say(x, "not converted: ", f->pub.rva, 16, ": ", f->pub.why ? f->pub.why : "?"); }
    return f->pub.code != 0;
}

int x87sse_convert(x87sse* x, uint32_t rva, x87sse_function* out) {
    i32 g = x ? fn_at(x, rva) : -1; int ok;
    if (g < 0) return 0;
    ok = convert(x, g);
    if (out) *out = x->f[g].pub;
    return ok;
}
uint32_t x87sse_convert_all(x87sse* x, uint32_t min) {
    u32 i, n = 0;
    if (!x) return 0;
    for (i = 0; i < x->nlist; i++) if (x->f[x->list[i]].pub.x87 >= min) n += (u32)convert(x, (i32)x->list[i]);
    say(x, "", n, 10, " converted", "");
    return n;
}

static void our_jmp(const fn* f, u8* b) {
    u32 v = (u32)(size_t)f->pub.code - (u32)(size_t)f->pub.entry - 5;
    b[0] = 0xE9; memcpy(b + 1, &v, 4);
}

/* Stops every other thread of the process; their handles in h, where each is in ip. *safe is 0 when one can't be stopped or looked at. */
static u32 stop_threads(HANDLE* h, u32* ip, u32 max, CONTEXT* c, int* safe) {
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 t; u32 n = 0, i; DWORD code;
    *safe = 1;
    if (s == INVALID_HANDLE_VALUE) { *safe = 0; return 0; }
    t.dwSize = sizeof t;
    if (Thread32First(s, &t)) do {
        if (t.th32OwnerProcessID != GetCurrentProcessId() || t.th32ThreadID == GetCurrentThreadId()) continue;
        if (n == max) { *safe = 0; break; }
        h[n] = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, t.th32ThreadID);
        if (h[n]) n++; else if (GetLastError() != ERROR_INVALID_PARAMETER) *safe = 0; /* that one: it has ended */
    } while (Thread32Next(s, &t));
    CloseHandle(s);
    /* from here to the end of the stop: no heap, no loader, only memory writes */
    for (i = 0; i < n; i++) {
        ip[i] = 0;
        if (SuspendThread(h[i]) == (DWORD)-1) { if (GetExitCodeThread(h[i], &code) && code == STILL_ACTIVE) *safe = 0; CloseHandle(h[i]); h[i] = 0; }
    }
    for (i = 0; i < n; i++) if (h[i]) {
        c->ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(h[i], c)) ip[i] = c->Eip; else if (GetExitCodeThread(h[i], &code) && code == STILL_ACTIVE) *safe = 0;
    }
    return n;
}

/* Turns functions on or off, all in one stop of the other threads. Everything that takes time is done before it: reading, comparing,
   and making the code section writable. Returns how many are as asked for. */
static u32 switch_many(x87sse* x, const i32* which, u32 n, int on) {
    u32 i, k, m = 0, done = 0, nreg = 0, nt, at; int safe = 0, wr = 1;
    i32* todo = (i32*)xalloc(x, n * 4 + 4); struct { u8* a; u32 n; DWORD p; } reg[64]; DWORD old;
    HANDLE* h = (HANDLE*)xalloc(x, 2048 * 8 + sizeof(CONTEXT) + 16); u32* ip = (u32*)(h + 2048); CONTEXT* c = (CONTEXT*)(((size_t)(ip + 2048) + 15) & ~(size_t)15);
    u8 b[5];
    if (!todo || !h) { xfree(x, todo); xfree(x, h); return 0; }
    for (i = 0; i < n; i++) {
        fn* f = which[i] < 0 ? 0 : &x->f[which[i]];
        if (!f || !f->pub.code) continue;
        if (f->pub.on == !!on) { done++; continue; }
        our_jmp(f, b);
        if (on && changed(x, f)) { f->pub.why = "its code changed since it was read"; continue; }
        if (!on && memcmp(f->pub.entry, b, 5)) { f->pub.on = 0; continue; } /* someone else's patch is there now: theirs to take back */
        todo[m++] = which[i];
    }
    if (m) {
        /* one change of protection for the whole section, and back, region by region */
        for (at = 0; at < x->vs && nreg < 64;) {
            MEMORY_BASIC_INFORMATION q;
            if (!VirtualQuery(x->base + x->va + at, &q, sizeof q)) break;
            reg[nreg].a = x->base + x->va + at; reg[nreg].n = (u32)((u8*)q.BaseAddress + q.RegionSize - reg[nreg].a); reg[nreg].p = q.Protect;
            if (reg[nreg].n > x->vs - at) reg[nreg].n = x->vs - at;
            if (!(q.Protect & (PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) wr = 0;
            at += reg[nreg++].n;
        }
        if (!wr && (at < x->vs || !VirtualProtect(x->base + x->va, x->vs, PAGE_EXECUTE_READWRITE, &old))) m = 0;
    }
    if (m) {
        nt = stop_threads(h, ip, 2048, c, &safe);
        for (i = 0; i < m && safe; i++) {
            fn* f = &x->f[todo[i]]; u32 e = (u32)(size_t)f->pub.entry;
            for (k = 0; k < nt && !(ip[k] > e && ip[k] < e + 5); k++) {}
            if (k < nt) continue; /* a thread is in its first bytes */
            our_jmp(f, b);
            if (memcmp(f->pub.entry, on ? f->orig : b, 5)) continue;
            write5(f->pub.entry, on ? b : f->orig);
            f->pub.on = (u8)!!on; done++;
            if (on) f->pub.why = 0;
        }
        for (i = 0; i < nt; i++) if (h[i]) { ResumeThread(h[i]); CloseHandle(h[i]); }
        if (!wr) for (i = 0; i < nreg; i++) VirtualProtect(reg[i].a, reg[i].n, reg[i].p, &old);
        FlushInstructionCache(GetCurrentProcess(), x->base + x->va, x->vs);
        if (!safe) say(x, "a thread couldn't be stopped: nothing was switched", 0, 0, "", "");
    }
    refresh_sites(x); /* each of these is written at once, and both ways are right at any time */
    xfree(x, todo); xfree(x, h);
    return done;
}

int x87sse_enable(x87sse* x, uint32_t rva, int on) {
    i32 g = x ? fn_at(x, rva) : -1;
    if (g < 0) return 0;
    return (int)switch_many(x, &g, 1, on);
}
uint32_t x87sse_enable_list(x87sse* x, const uint32_t* rvas, uint32_t n, int on) {
    i32* w; u32 i, done;
    if (!x) return 0;
    if (!rvas) return switch_many(x, (const i32*)x->list, x->nlist, on);
    w = (i32*)xalloc(x, n * 4 + 4);
    if (!w) return 0;
    for (i = 0; i < n; i++) w[i] = fn_at(x, rvas[i]);
    done = switch_many(x, w, n, on);
    xfree(x, w);
    return done;
}

uint32_t x87sse_check(x87sse* x) {
    u32 i, n = 0; i32* w;
    if (!x) return 0;
    for (i = 0; i < x->nlist; i++) { /* usually nothing: no memory, no stop */
        fn* f = &x->f[x->list[i]]; u8 b[5];
        if (!f->pub.on) continue;
        our_jmp(f, b);
        if (memcmp(f->pub.entry, b, 5) || changed(x, f)) n++;
    }
    if (!n) return 0;
    w = (i32*)xalloc(x, n * 4);
    if (!w) return 0;
    for (n = i = 0; i < x->nlist; i++) {
        fn* f = &x->f[x->list[i]]; u8 b[5];
        if (!f->pub.on) continue;
        our_jmp(f, b);
        if (!memcmp(f->pub.entry, b, 5) && !changed(x, f)) continue;
        w[n++] = (i32)x->list[i];
        say(x, "to be turned off: ", f->pub.rva, 16, "", "");
    }
    switch_many(x, w, n, 0);
    for (i = 0; i < n; i++) if (!x->f[w[i]].pub.on) x->f[w[i]].pub.why = "something else changed its code";
    xfree(x, w);
    return n;
}

uint8_t* x87sse_original_address(x87sse* x, const void* p) {
    u32 lo = 0, hi, m, o; const copy* c; const u8* q = (const u8*)p;
    if (!x || !x->ncopies) return (uint8_t*)p;
    for (hi = x->ncopies; hi - lo > 1;) { m = (lo + hi) / 2; if (x->copies[m].at <= q) lo = m; else hi = m; }
    c = &x->copies[lo];
    if (q < c->at || q > c->at + c->n || !c->nmap) return (uint8_t*)p; /* > : a call may be the last thing in it */
    o = (u32)(q - c->at);
    for (lo = 0, hi = c->nmap; hi - lo > 1;) { m = (lo + hi) / 2; if ((c->map[m].off & 0x7FFFFFFF) <= o) lo = m; else hi = m; }
    if (o < (c->map[lo].off & 0x7FFFFFFF)) return x->base + c->map[lo].rva; /* the check at its start */
    return x->base + c->map[lo].rva + (c->map[lo].off >> 31 ? o - (c->map[lo].off & 0x7FFFFFFF) : 0);
}

void x87sse_original_bytes(x87sse* x, const void* from, void* to, size_t n) {
    const u8* a = (const u8*)from; u8* t = (u8*)to; u32 lo, hi, m, k;
    memcpy(t, a, n);
    if (!x || !x->nlist || a >= x->base + x->image || a + n <= x->base) return;
    for (lo = 0, hi = x->nlist; lo < hi;) { m = (lo + hi) / 2; if (x->f[x->list[m]].pub.entry + 5 <= a) lo = m + 1; else hi = m; }
    for (; lo < x->nlist && x->f[x->list[lo]].pub.entry < a + n; lo++) {
        const fn* f = &x->f[x->list[lo]]; u8 b[5];
        if (!f->pub.code || !f->pub.on) continue;
        our_jmp(f, b);
        if (memcmp(f->pub.entry, b, 5)) continue;
        for (k = 0; k < 5; k++) if (f->pub.entry + k >= a && f->pub.entry + k < a + n) t[f->pub.entry + k - a] = f->orig[k];
    }
}

void x87sse_close(x87sse* x) {
    if (!x) return;
    x87sse_enable_list(x, 0, 0, 0);
    VirtualFree(x->snap, 0, MEM_RELEASE);
    HeapDestroy(x->heap);
}
