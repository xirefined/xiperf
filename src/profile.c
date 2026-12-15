// xiperf: /xiperf profile - where the game's frame time goes, sampled from inside the game (an outside tool
// cannot open a game run as administrator). A background thread suspends the game thread (the one that draws:
// xp_game_tid) about once a millisecond, reads where it is (EIP) and the
// return addresses on its stack, and resumes it; nothing is changed. Between suspend and resume nothing that could
// take a lock (the heap, stdio) is called: the suspended thread may hold it. The report (CPU per thread, time by
// module, the busiest addresses, who called into each module, and the game's code under each sample) is written
// when it is done. Unlike the stall sampler, it covers every frame, not just long ones.
//
// While it runs, the device's CreateTexture and textures' LockRect and UnlockRect are also timed (a vtable entry each,
// put on top of what is there for the run and taken off after): how many textures the game makes, of which sizes and
// formats, and how long making and filling them takes, per frame, so the slow frames can be set against the rest.
#include <windows.h>
#include <d3d8.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
void xp_chain_register(void *hook, void **next);                         /* chain.c */
void xp_chain_place(void **vtbl, int slot, void *hook, void **next);
int xp_chain_unhook(void **vtbl, int slot, void *hook, void *next);
int xp_write(void *at, const void *b, int n);                         /* util.c */
int xp_looks_like_return(uint32_t v);
uint32_t xp_game_code(uint32_t a);   // x87.c: a place in a converted copy as the game's it stands for
/* a value on the stack (in a known module) that points just past a call instruction */
#define LooksLikeReturn(v) xp_looks_like_return(v)

static volatile DWORD g_prof_tid;            /* the game thread */
DWORD xp_game_tid(void);                      /* xiperf.c: the thread that draws */
static volatile DWORD g_prof_caller;          /* the thread the profile was asked from (a command's) */
static volatile LONG g_prof_busy;
static char g_prof_path[MAX_PATH]; static DWORD g_prof_ms;

typedef struct { DWORD base, size; char name[48]; } Mod;
static Mod p_mods[512]; static int p_nmods;
static int modof(DWORD a) { for (int i = 0; i < p_nmods; i++) if (a - p_mods[i].base < p_mods[i].size) return i; return -1; }

typedef struct { DWORD key; int n; } Ent;
#define HN 32768
static Ent h_ip[HN], h_call[HN], h_game[HN];
/* for samples where the thread is waiting (in ntdll or KERNELBASE): the nearest return address in each of these */
static const char *const kWaitIn[3] = { "d3d8.dll", "d3d9.dll", "xiperf" };
static Ent h_wait[3][HN];
static Ent h_cr_ip[HN], h_cr8[HN], h_cr9[HN];   /* samples taken while a texture was being made: where, and the nearest d3d8/d3d9 return */
static int g_ncr;
static Ent hb_ip[HN], hb8[HN], hb9[HN];   /* the same while a buffer was being made or locked */
static int g_nbs;
void xiperf_glare_stats(double *out);   /* glare.c */
static int m_n[512], m_from[512][512];
static void add(Ent *h, DWORD k) { unsigned i = (k * 2654435761u) % HN; for (int t = 0; t < HN && h[i].n && h[i].key != k; t++) i = (i + 1) % HN; h[i].key = k; h[i].n++; }
static int cmp(const void *a, const void *b) { return ((const Ent *)b)->n - ((const Ent *)a)->n; }
/* the module's exported function an address is in (the nearest export at or below it), or NULL: read from the loaded
 * image's export table (for Windows' DLLs and the like; the game's own code has none) */
static const char *export_of(int m, DWORD a, DWORD *off) {
    const uint8_t *b = (const uint8_t *)(uintptr_t)p_mods[m].base;
    if (IsBadReadPtr(b, 0x400)) return NULL;
    const IMAGE_NT_HEADERS *nt = (const IMAGE_NT_HEADERS *)(b + ((const IMAGE_DOS_HEADER *)b)->e_lfanew);
    if (IsBadReadPtr(nt, sizeof *nt) || nt->Signature != IMAGE_NT_SIGNATURE) return NULL;
    DWORD er = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    if (!er) return NULL;
    const IMAGE_EXPORT_DIRECTORY *ed = (const IMAGE_EXPORT_DIRECTORY *)(b + er);
    if (IsBadReadPtr(ed, sizeof *ed)) return NULL;
    const DWORD *funcs = (const DWORD *)(b + ed->AddressOfFunctions), *names = (const DWORD *)(b + ed->AddressOfNames);
    const WORD *ords = (const WORD *)(b + ed->AddressOfNameOrdinals);
    if (IsBadReadPtr(funcs, ed->NumberOfFunctions * 4) || IsBadReadPtr(names, ed->NumberOfNames * 4) || IsBadReadPtr(ords, ed->NumberOfNames * 2)) return NULL;
    DWORD rva = a - p_mods[m].base, best = 0; const char *bn = NULL;
    for (DWORD i = 0; i < ed->NumberOfNames; i++) {
        DWORD f = funcs[ords[i]];
        if (f <= rva && f > best) { best = f; bn = (const char *)(b + names[i]); }
    }
    if (bn && IsBadReadPtr(bn, 1)) return NULL;
    *off = rva - best;
    return bn;
}
static void name(char *o, size_t on, DWORD a) {
    int m = modof(a);
    if (m < 0) { snprintf(o, on, "?%08lx", (unsigned long)a); return; }
    DWORD off = 0; const char *ex = export_of(m, a, &off);
    if (ex && off < 0x4000) snprintf(o, on, "%s+%lx (%s+%lx)", p_mods[m].name, (unsigned long)(a - p_mods[m].base), ex, (unsigned long)off);
    else snprintf(o, on, "%s+%lx", p_mods[m].name, (unsigned long)(a - p_mods[m].base));
}

/* frame times over the run (xiperf_frame calls profile_frame at every Present), and which frame each sample fell
 * in: the slow frames' samples are reported on their own (a hitch: what the game was doing in it) */
#define PFR_MAX 16384
#define PS_MAX 65536
static double g_pf_ms[PFR_MAX];
static volatile LONG g_pf_n; static volatile int g_pf_on; static LONGLONG g_pf_last;
static int s_fr[PS_MAX], s_mod[PS_MAX]; static DWORD s_game[PS_MAX], s_ip[PS_MAX];
/* each sample's own code: where the thread was if that is not Windows' or a C runtime's, else the nearest return
 * address that is not (the game, DXVK, an addon, xihdui, xiperf: whose work it was) */
static DWORD s_own[PS_MAX];
/* each sample's chain: where the thread was, then the first return address in each next module up the stack */
#define CH_N 8
static DWORD s_chain[PS_MAX][CH_N];
/* each sample's return addresses in the game's own code, nearest first (for its functions, counted inclusive) */
#define GS_N 10
static DWORD s_gstk[PS_MAX][GS_N];
/* the start of the game's function an address is in: back to the first byte after a run of padding (nop or int3)
 * that is 3+ bytes long, or 2+ right after a ret (the compiler pads between functions so); 0 if none within 16 KB.
 * (A function after a jump table, with no padding, is counted in the one before it.) */
static DWORD func_start(DWORD a, DWORD lo) {
    const uint8_t *p = (const uint8_t *)(uintptr_t)a;
#define PADB(x) ((x) == 0x90 || (x) == 0xCC)
    for (int i = 0; i < 0x4000 && (DWORD)(uintptr_t)(p - i) > lo + 80; i++) {
        const uint8_t *q = p - i;
        if (IsBadReadPtr(q - 70, 71)) return 0;
        if (PADB(q[0]) || !PADB(q[-1]) || !PADB(q[-2])) continue;
        const uint8_t *r = q - 1;
        while (PADB(r[-1]) && q - r < 64) r--;
        if (q - r >= 3 || r[-1] == 0xC3 || r[-3] == 0xC2) return (DWORD)(uintptr_t)q;
    }
#undef PADB
    return 0;
}
typedef struct { DWORD key; int all, slow, iall, islow; } FnCount;
static FnCount g_fn[HN];
static FnCount *fn_slot(DWORD k) {
    unsigned i = (k * 2654435761u) % HN;
    for (int t = 0; t < HN && g_fn[i].key && g_fn[i].key != k; t++) i = (i + 1) % HN;
    if (!g_fn[i].key) g_fn[i].key = k;
    return &g_fn[i];
}
static int fncmp_all(const void *a, const void *b) { return ((const FnCount *)b)->iall - ((const FnCount *)a)->iall; }
static unsigned char p_sys[512];
static const char *const kSys[] = { "ntdll.dll", "KERNELBASE.dll", "KERNEL32.DLL", "ucrtbase.dll", "msvcrt.dll", "VCRUNTIME140.dll",
                                    "win32u.dll", "user32.dll", "gdi32.dll", "gdi32full.dll", "nvoglv32.dll", "MSVCP140.dll" };
/* code that turns up in the slow frames: in how many slow frames and how many others (counted once a frame) */
typedef struct { DWORD key; int slow, norm, last, samples; } KeyFr;
static KeyFr k_own[HN], k_game[HN];
static void key_frame(KeyFr *h, DWORD k, int fr, int slow) {
    if (!k) return;
    unsigned i = (k * 2654435761u) % HN;
    for (int t = 0; t < HN && h[i].key && h[i].key != k; t++) i = (i + 1) % HN;
    if (!h[i].key) { h[i].key = k; h[i].last = -1; }
    if (slow) h[i].samples++;
    if (h[i].last == fr) return;
    h[i].last = fr;
    if (slow) h[i].slow++; else h[i].norm++;
}
static double g_ks_nslow, g_ks_nnorm;
static int kscmp(const void *a, const void *b) {
    const KeyFr *x = a, *y = b;
    double sx = x->key ? x->slow / g_ks_nslow - x->norm / g_ks_nnorm : -9, sy = y->key ? y->slow / g_ks_nslow - y->norm / g_ks_nnorm : -9;
    return sx < sy ? 1 : sx > sy ? -1 : 0;
}
/* set by the profile's thread when its run is over: profile_frame takes the hooks out, on the game thread (where every
 * hook in these chains is put in and taken out, so the chains are never changed by two threads at once) */
static volatile LONG g_unhook;
static void tex_hooks_off(void);
void profile_frame(void) {
    if (g_unhook && InterlockedExchange(&g_unhook, 0)) tex_hooks_off();
    if (!g_pf_on) return;
    LARGE_INTEGER t, fq; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&fq);
    if (g_pf_last && g_pf_n < PFR_MAX) { g_pf_ms[g_pf_n] = (t.QuadPart - g_pf_last) * 1000.0 / fq.QuadPart; InterlockedIncrement(&g_pf_n); }
    g_pf_last = t.QuadPart;
}
/* texture timing (game thread only) */
typedef HRESULT(__stdcall *CreateTex_t)(IDirect3DDevice8 *, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture8 **);
typedef HRESULT(__stdcall *TLock_t)(IDirect3DTexture8 *, UINT, D3DLOCKED_RECT *, const RECT *, DWORD);
typedef HRESULT(__stdcall *TUnlock_t)(IDirect3DTexture8 *, UINT);
static void **g_dvt, **g_tvt;
static CreateTex_t g_ct_orig; static TLock_t g_tl_orig; static TUnlock_t g_tu_orig;
static volatile int g_tx_on;
static double g_pf_ct[PFR_MAX], g_pf_lk[PFR_MAX]; static int g_pf_cn[PFR_MAX];
typedef struct { UINT w, h, lv; DWORD usage; D3DFORMAT fmt; D3DPOOL pool; int n; double ms, max; } TexKind;
#define TK_MAX 96
static TexKind g_tk[TK_MAX]; static int g_ntk;
static double g_ct_ms, g_ct_max, g_lk_ms, g_lk_max, g_ul_ms, g_ul_max; static int g_ct_n, g_lk_n, g_ul_n, g_ct_fail;
/* every texture made, in order: when (its frame, ms into it), how long, its size, whether reuse handed it back; and
 * what the game thread was doing while one was being made (the sampler's samples taken then) */
typedef struct { int fr; float at, ms; UINT w, h; int reused; } TexMade;
#define TM_MAX 2048
static TexMade g_tm[TM_MAX]; static int g_ntm;
static volatile int g_in_create;
double texpool_reused(void);   /* texpool.c */
static double qms(void) { LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); return t.QuadPart * 1000.0 / f.QuadPart; }
static void slot_put(void **vt, int i, void *fn) { xp_write(&vt[i], &fn, sizeof fn); }
static HRESULT __stdcall tx_lock(IDirect3DTexture8 *t, UINT lv, D3DLOCKED_RECT *lr, const RECT *r, DWORD fl) {
    if (!g_tx_on) return g_tl_orig(t, lv, lr, r, fl);
    double a = qms(); HRESULT hr = g_tl_orig(t, lv, lr, r, fl); double d = qms() - a;
    g_lk_n++; g_lk_ms += d; if (d > g_lk_max) g_lk_max = d;
    if (g_pf_n < PFR_MAX) g_pf_lk[g_pf_n] += d;
    return hr;
}
static HRESULT __stdcall tx_unlock(IDirect3DTexture8 *t, UINT lv) {
    if (!g_tx_on) return g_tu_orig(t, lv);
    double a = qms(); HRESULT hr = g_tu_orig(t, lv); double d = qms() - a;
    g_ul_n++; g_ul_ms += d; if (d > g_ul_max) g_ul_max = d;
    if (g_pf_n < PFR_MAX) g_pf_lk[g_pf_n] += d;
    return hr;
}
static HRESULT __stdcall tx_create(IDirect3DDevice8 *dev, UINT w, UINT h, UINT lv, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture8 **out) {
    if (!g_tx_on) return g_ct_orig(dev, w, h, lv, usage, fmt, pool, out);
    double r0 = texpool_reused();
    g_in_create = 1;
    double a = qms(); HRESULT hr = g_ct_orig(dev, w, h, lv, usage, fmt, pool, out); double d = qms() - a;
    g_in_create = 0;
    if (FAILED(hr)) { g_ct_fail++; return hr; }
    if (g_ntm < TM_MAX) {
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        TexMade e = { g_pf_n, g_pf_last ? (float)(a - g_pf_last * 1000.0 / fq.QuadPart) : -1, (float)d, w, h, texpool_reused() != r0 };
        g_tm[g_ntm++] = e;
    }
    g_ct_n++; g_ct_ms += d; if (d > g_ct_max) g_ct_max = d;
    if (g_pf_n < PFR_MAX) { g_pf_ct[g_pf_n] += d; g_pf_cn[g_pf_n]++; }
    UINT lvs = out && *out ? IDirect3DTexture8_GetLevelCount(*out) : lv;
    int k = 0;
    while (k < g_ntk && !(g_tk[k].w == w && g_tk[k].h == h && g_tk[k].lv == lvs && g_tk[k].usage == usage && g_tk[k].fmt == fmt && g_tk[k].pool == pool)) k++;
    if (k == g_ntk && g_ntk < TK_MAX) { TexKind z = { w, h, lvs, usage, fmt, pool, 0, 0, 0 }; g_tk[g_ntk++] = z; }
    if (k < g_ntk) { g_tk[k].n++; g_tk[k].ms += d; if (d > g_tk[k].max) g_tk[k].max = d; }
    /* the textures' own methods: hooked once the first one is seen (all of a kind share one vtable) */
    if (!g_tvt && out && *out) {
        g_tvt = *(void ***)*out;
        g_tl_orig = (TLock_t)g_tvt[16]; g_tu_orig = (TUnlock_t)g_tvt[17];
        slot_put(g_tvt, 16, (void *)tx_lock); slot_put(g_tvt, 17, (void *)tx_unlock);
        xp_chain_register((void *)tx_lock, (void **)&g_tl_orig); xp_chain_register((void *)tx_unlock, (void **)&g_tu_orig);
    }
    return hr;
}
/* vertex and index buffers: made (device slots 23, 24) and locked (their slot 11), timed the same way; each one
 * that took 0.2 ms or more logged (the game builds a model's buffers when it loads, locking them whole, flags 0) */
typedef HRESULT(__stdcall *CreateVB_t)(IDirect3DDevice8 *, UINT, DWORD, DWORD, D3DPOOL, IDirect3DVertexBuffer8 **);
typedef HRESULT(__stdcall *CreateIB_t)(IDirect3DDevice8 *, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DIndexBuffer8 **);
typedef HRESULT(__stdcall *BLock_t)(void *, UINT, UINT, BYTE **, DWORD);
static CreateVB_t g_cvb_orig; static CreateIB_t g_cib_orig; static BLock_t g_vbl_orig, g_ibl_orig;
static void **g_vbvt, **g_ibvt;
static int g_cvb_in, g_cib_in;   /* (still in the device's chain at slots 23, 24) */
typedef struct { int fr; float at, ms; int kind; UINT size, off; DWORD usage, flags; D3DPOOL pool; } BufOp;
#define BO_MAX 4096
static BufOp g_bo[BO_MAX]; static int g_nbo;
static double g_bk_ms[4], g_bk_max[4]; static int g_bk_n[4];   /* VB made, IB made, VB locked, IB locked */
static double g_pf_bf[PFR_MAX];
static const char *const kBufKind[4] = { "VB made", "IB made", "VB lock", "IB lock" };
static void buf_note(int kind, double a, double d, UINT size, UINT off, DWORD usage, D3DPOOL pool, DWORD flags) {
    g_bk_n[kind]++; g_bk_ms[kind] += d; if (d > g_bk_max[kind]) g_bk_max[kind] = d;
    if (g_pf_n < PFR_MAX) g_pf_bf[g_pf_n] += d;
    if (d >= 0.2 && g_nbo < BO_MAX) {
        LARGE_INTEGER fq; QueryPerformanceFrequency(&fq);
        BufOp e = { g_pf_n, g_pf_last ? (float)(a - g_pf_last * 1000.0 / fq.QuadPart) : -1, (float)d, kind, size, off, usage, flags, pool };
        g_bo[g_nbo++] = e;
    }
}
static HRESULT __stdcall bf_cvb(IDirect3DDevice8 *dev, UINT len, DWORD usage, DWORD fvf, D3DPOOL pool, IDirect3DVertexBuffer8 **out) {
    if (!g_tx_on) return g_cvb_orig(dev, len, usage, fvf, pool, out);
    g_in_create = 2; double a = qms(); HRESULT hr = g_cvb_orig(dev, len, usage, fvf, pool, out); double d = qms() - a; g_in_create = 0;
    if (SUCCEEDED(hr)) buf_note(0, a, d, len, 0, usage, pool, 0);
    return hr;
}
static HRESULT __stdcall bf_cib(IDirect3DDevice8 *dev, UINT len, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DIndexBuffer8 **out) {
    if (!g_tx_on) return g_cib_orig(dev, len, usage, fmt, pool, out);
    g_in_create = 2; double a = qms(); HRESULT hr = g_cib_orig(dev, len, usage, fmt, pool, out); double d = qms() - a; g_in_create = 0;
    if (SUCCEEDED(hr)) buf_note(1, a, d, len, 0, usage, pool, 0);
    return hr;
}
static HRESULT __stdcall bf_vbl(void *b, UINT off, UINT size, BYTE **data, DWORD flags) {
    if (!g_tx_on) return g_vbl_orig(b, off, size, data, flags);
    g_in_create = 2; double a = qms(); HRESULT hr = g_vbl_orig(b, off, size, data, flags); double d = qms() - a; g_in_create = 0;
    D3DVERTEXBUFFER_DESC ds; memset(&ds, 0, sizeof ds); IDirect3DVertexBuffer8_GetDesc((IDirect3DVertexBuffer8 *)b, &ds);
    buf_note(2, a, d, size ? size : ds.Size, off, ds.Usage, ds.Pool, flags);
    return hr;
}
static HRESULT __stdcall bf_ibl(void *b, UINT off, UINT size, BYTE **data, DWORD flags) {
    if (!g_tx_on) return g_ibl_orig(b, off, size, data, flags);
    g_in_create = 2; double a = qms(); HRESULT hr = g_ibl_orig(b, off, size, data, flags); double d = qms() - a; g_in_create = 0;
    D3DINDEXBUFFER_DESC ds; memset(&ds, 0, sizeof ds); IDirect3DIndexBuffer8_GetDesc((IDirect3DIndexBuffer8 *)b, &ds);
    buf_note(3, a, d, size ? size : ds.Size, off, ds.Usage, ds.Pool, flags);
    return hr;
}
static void buf_hooks_on(IDirect3DDevice8 *dev) {
    g_nbo = 0; memset(g_bk_ms, 0, sizeof g_bk_ms); memset(g_bk_max, 0, sizeof g_bk_max); memset(g_bk_n, 0, sizeof g_bk_n); memset(g_pf_bf, 0, sizeof g_pf_bf);
    if (!dev || !g_dvt) return;
    /* (the device's slots by the suite's rules: under the hooks there that are to be called first) */
    if (!g_cvb_in) { xp_chain_register((void *)bf_cvb, (void **)&g_cvb_orig); xp_chain_place(g_dvt, 23, (void *)bf_cvb, (void **)&g_cvb_orig); g_cvb_in = 1; }
    if (!g_cib_in) { xp_chain_register((void *)bf_cib, (void **)&g_cib_orig); xp_chain_place(g_dvt, 24, (void *)bf_cib, (void **)&g_cib_orig); g_cib_in = 1; }
    /* the buffers' own vtables: from a small one of each, made and let go of at once */
    IDirect3DVertexBuffer8 *vb = NULL; IDirect3DIndexBuffer8 *ib = NULL;
    if (!g_vbvt && SUCCEEDED(g_cvb_orig(dev, 64, 0, 0, D3DPOOL_MANAGED, &vb)) && vb) {
        g_vbvt = *(void ***)vb; g_vbl_orig = (BLock_t)g_vbvt[11]; slot_put(g_vbvt, 11, (void *)bf_vbl); IDirect3DVertexBuffer8_Release(vb);
        xp_chain_register((void *)bf_vbl, (void **)&g_vbl_orig);
    }
    if (!g_ibvt && SUCCEEDED(g_cib_orig(dev, 64, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib)) && ib) {
        g_ibvt = *(void ***)ib; g_ibl_orig = (BLock_t)g_ibvt[11];
        if (g_ibvt != g_vbvt) { slot_put(g_ibvt, 11, (void *)bf_ibl); xp_chain_register((void *)bf_ibl, (void **)&g_ibl_orig); } else g_ibvt = NULL;
        IDirect3DIndexBuffer8_Release(ib);
    }
}
/* out of each chain: put back, or spliced out from under a later hook (else left in, passing straight through) */
static void buf_hooks_off(void *dvt_was) {
    void **d = (void **)dvt_was;
    if (d && g_cvb_in && xp_chain_unhook(d, 23, (void *)bf_cvb, (void *)g_cvb_orig)) g_cvb_in = 0;
    if (d && g_cib_in && xp_chain_unhook(d, 24, (void *)bf_cib, (void *)g_cib_orig)) g_cib_in = 0;
    if (g_vbvt && xp_chain_unhook(g_vbvt, 11, (void *)bf_vbl, (void *)g_vbl_orig)) g_vbvt = NULL;
    if (g_ibvt && xp_chain_unhook(g_ibvt, 11, (void *)bf_ibl, (void *)g_ibl_orig)) g_ibvt = NULL;
}
static void tex_hooks_on(void *dev) {
    g_unhook = 0;
    g_ntm = 0; g_ntk = 0; g_ct_ms = g_ct_max = g_lk_ms = g_lk_max = g_ul_ms = g_ul_max = 0; g_ct_n = g_lk_n = g_ul_n = g_ct_fail = 0;
    memset(g_pf_ct, 0, sizeof g_pf_ct); memset(g_pf_lk, 0, sizeof g_pf_lk); memset(g_pf_cn, 0, sizeof g_pf_cn);
    if (!dev) return;
    if (!g_dvt) { g_dvt = *(void ***)dev; xp_chain_register((void *)tx_create, (void **)&g_ct_orig); xp_chain_place(g_dvt, 20, (void *)tx_create, (void **)&g_ct_orig); }
    buf_hooks_on((IDirect3DDevice8 *)dev);
    g_tx_on = 1;
}
/* off (game thread): the hooks pass straight through; taken out of the vtables, put back or spliced out (else left,
 * passing through) */
static void tex_hooks_off(void) {
    g_tx_on = 0;
    buf_hooks_off(g_dvt);
    if (g_dvt && xp_chain_unhook(g_dvt, 20, (void *)tx_create, (void *)g_ct_orig)) g_dvt = NULL;
    if (g_tvt) {
        int a = xp_chain_unhook(g_tvt, 16, (void *)tx_lock, (void *)g_tl_orig), b = xp_chain_unhook(g_tvt, 17, (void *)tx_unlock, (void *)g_tu_orig);
        if (a && b) g_tvt = NULL;   /* (one left in: both kept, passing through, so they are not put in twice) */
    }
}
static const char *fmtname(D3DFORMAT f) {
    switch ((int)f) {
        case D3DFMT_A8R8G8B8: return "A8R8G8B8"; case D3DFMT_X8R8G8B8: return "X8R8G8B8"; case D3DFMT_A1R5G5B5: return "A1R5G5B5";
        case D3DFMT_R5G6B5: return "R5G6B5"; case D3DFMT_A4R4G4B4: return "A4R4G4B4"; case D3DFMT_P8: return "P8";
        case D3DFMT_DXT1: return "DXT1"; case D3DFMT_DXT3: return "DXT3"; case D3DFMT_DXT5: return "DXT5";
    }
    static char b[16]; snprintf(b, sizeof b, "fmt %d", (int)f); return b;
}
static const char *poolname(D3DPOOL p) { return p == D3DPOOL_MANAGED ? "managed" : p == D3DPOOL_DEFAULT ? "default" : p == D3DPOOL_SYSTEMMEM ? "sysmem" : "scratch"; }
static int tkcmp(const void *a, const void *b) { double x = ((const TexKind *)a)->ms, y = ((const TexKind *)b)->ms; return x < y ? 1 : x > y ? -1 : 0; }
static int dcmp(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }

static ULONGLONG cpu(HANDLE t) { FILETIME c, e, k, u; GetThreadTimes(t, &c, &e, &k, &u); return ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime); }

static DWORD WINAPI prof_thread(void *unused) {
    (void)unused;
    memset(h_ip, 0, sizeof h_ip); memset(h_call, 0, sizeof h_call); memset(h_game, 0, sizeof h_game); memset(h_wait, 0, sizeof h_wait);
    memset(h_cr_ip, 0, sizeof h_cr_ip); memset(h_cr8, 0, sizeof h_cr8); memset(h_cr9, 0, sizeof h_cr9); g_ncr = 0;
    memset(hb_ip, 0, sizeof hb_ip); memset(hb8, 0, sizeof hb8); memset(hb9, 0, sizeof hb9); g_nbs = 0;
    memset(m_n, 0, sizeof m_n); memset(m_from, 0, sizeof m_from); p_nmods = 0;
    HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    MODULEENTRY32 me = { .dwSize = sizeof me };
    for (BOOL ok = Module32First(sn, &me); ok && p_nmods < 512; ok = Module32Next(sn, &me)) {
        p_mods[p_nmods].base = (DWORD)(uintptr_t)me.modBaseAddr; p_mods[p_nmods].size = me.modBaseSize;
        snprintf(p_mods[p_nmods].name, sizeof p_mods[0].name, "%s", me.szModule); p_nmods++;
    }
    CloseHandle(sn);
    int game = -1;
    for (int i = 0; i < p_nmods; i++) if (!_stricmp(p_mods[i].name, "FFXiMain.dll")) game = i;
    int waitmod[3] = { -1, -1, -1 }, ntdll = -1, kbase = -1;
    for (int i = 0; i < p_nmods; i++) {
        for (int j = 0; j < 3; j++) if (!_strnicmp(p_mods[i].name, kWaitIn[j], strlen(kWaitIn[j]))) waitmod[j] = i;
        if (!_stricmp(p_mods[i].name, "ntdll.dll")) ntdll = i;
        if (!_stricmp(p_mods[i].name, "KERNELBASE.dll")) kbase = i;
        p_sys[i] = 0;
        for (unsigned j = 0; j < sizeof kSys / sizeof kSys[0]; j++) if (!_stricmp(p_mods[i].name, kSys[j])) p_sys[i] = 1;
    }
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_prof_tid);
    FILE *f = fopen(g_prof_path, "w");
    if (!t || !f) { if (t) CloseHandle(t); if (f) fclose(f); g_tx_on = 0; InterlockedExchange(&g_unhook, 1); InterlockedExchange(&g_prof_busy, 0); return 0; }
    /* every thread's CPU over the run, too (is the main thread the one that is busy?) */
    DWORD tids[128]; HANDLE ths[128]; ULONGLONG t0[128]; int nt = 0;
    sn = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { .dwSize = sizeof te };
    for (BOOL ok = Thread32First(sn, &te); ok && nt < 128; ok = Thread32Next(sn, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE h = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (h) { tids[nt] = te.th32ThreadID; ths[nt] = h; t0[nt] = cpu(h); nt++; }
    }
    CloseHandle(sn);
    timeBeginPeriod(1);
    g_pf_last = 0; g_pf_n = 0; g_pf_on = 1;
    DWORD start = GetTickCount(); int n = 0, nfail = 0;
    static DWORD stk[1024];
    while (GetTickCount() - start < g_prof_ms) {   /* (as a difference: right across the tick count's wrap, at 49.7 days) */
        if (SuspendThread(t) == (DWORD)-1) break;
        CONTEXT cx; memset(&cx, 0, sizeof cx); cx.ContextFlags = CONTEXT_CONTROL;
        SIZE_T got = 0;
        BOOL ok = GetThreadContext(t, &cx);
        if (ok) ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)cx.Esp, stk, sizeof stk, &got);
        int increate = g_in_create;
        ResumeThread(t);
        if (!ok) { nfail++; Sleep(1); continue; }
        cx.Eip = xp_game_code(cx.Eip);
        for (unsigned i = 0; i < got / 4; i++) stk[i] = xp_game_code(stk[i]);
        int fr = g_pf_n;                            /* (the frame under way: stored at this index when it ends) */
        n++;
        int m = modof(cx.Eip);
        int si = n - 1 < PS_MAX ? n - 1 : -1;
        if (si >= 0) { s_fr[si] = fr; s_mod[si] = m; s_game[si] = m == game ? cx.Eip : 0; s_ip[si] = cx.Eip; s_own[si] = m >= 0 && !p_sys[m] ? cx.Eip : 0; }
        int seen_own = si < 0 || s_own[si] != 0;
        if (si >= 0) {
            memset(s_gstk[si], 0, sizeof s_gstk[si]);
            int ng = 0;
            for (unsigned i = 0; i < got / 4 && ng < GS_N; i++) {
                if (modof(stk[i]) != game) continue;
                if (!LooksLikeReturn(stk[i])) continue;
                s_gstk[si][ng++] = stk[i];
            }
            memset(s_chain[si], 0, sizeof s_chain[si]);
            s_chain[si][0] = cx.Eip;
            int nc = 1, lastm = m;
            for (unsigned i = 0; i < got / 4 && nc < CH_N; i++) {
                int mm = modof(stk[i]);
                if (mm < 0 || mm == lastm) continue;
                if (!LooksLikeReturn(stk[i])) continue;
                s_chain[si][nc++] = stk[i]; lastm = mm;
            }
        }
        add(h_ip, cx.Eip);
        if (m >= 0) m_n[m]++;
        if (increate) {
            Ent *hip = increate == 1 ? h_cr_ip : hb_ip, *h8 = increate == 1 ? h_cr8 : hb8, *h9 = increate == 1 ? h_cr9 : hb9;
            if (increate == 1) g_ncr++; else g_nbs++;
            add(hip, cx.Eip);
            int s8 = 0, s9 = 0;
            for (unsigned i = 0; i < got / 4 && !(s8 && s9); i++) {
                int mm = modof(stk[i]);
                if (mm < 0 || (mm != waitmod[0] && mm != waitmod[1])) continue;
                if (!LooksLikeReturn(stk[i])) continue;
                if (mm == waitmod[0] && !s8) { add(h8, stk[i]); s8 = 1; }
                if (mm == waitmod[1] && !s9) { add(h9, stk[i]); s9 = 1; }
            }
        }
        int seen_other = 0, seen_game = m == game, waiting = m >= 0 && (m == ntdll || m == kbase), seen_w = waiting ? 0 : 7;
        for (unsigned i = 0; i < got / 4 && !(seen_other && seen_game && seen_w == 7 && seen_own); i++) {
            int mm = modof(stk[i]);
            if (mm < 0) continue;
            if (!LooksLikeReturn(stk[i])) continue;
            if (!seen_own && !p_sys[mm]) { s_own[si] = stk[i]; seen_own = 1; }
            if (!seen_other && mm != m) { add(h_call, stk[i]); if (m >= 0) m_from[m][mm]++; seen_other = 1; }
            if (!seen_game && mm == game) { add(h_game, stk[i]); seen_game = 1; if (si >= 0) s_game[si] = stk[i]; }
            for (int j = 0; j < 3; j++) if (!(seen_w & 1 << j) && mm == waitmod[j]) { add(h_wait[j], stk[i]); seen_w |= 1 << j; }
        }
        Sleep(1);
    }
    timeEndPeriod(1);
    g_pf_on = 0;
    g_tx_on = 0;                                    /* the hooks pass straight through from now; out at the next frame */
    InterlockedExchange(&g_unhook, 1);
    Sleep(20);                                      /* (a hook call under way finishes its sums) */
    double wall = (GetTickCount() - start) / 1000.0;
    fprintf(f, "xiperf profile: %d samples of thread %lu over %.1f s (%d failed)\n", n, (unsigned long)g_prof_tid, wall, nfail);
    fprintf(f, "asked for from thread %lu%s\n\nthreads, CPU over the run:\n", (unsigned long)g_prof_caller,
            g_prof_caller == g_prof_tid ? " (the one that draws)" : " (not the one that draws)");
    for (int i = 0; i < nt; i++) {
        double pc = (cpu(ths[i]) - t0[i]) / 1e7 / wall * 100;
        if (pc >= 1) fprintf(f, "  %6lu %5.1f%%%s\n", (unsigned long)tids[i], pc, tids[i] == g_prof_tid ? "  (game)" : "");
        CloseHandle(ths[i]);
    }
    /* frame times: how even, and the slow frames (over 1.5x the median and 4 ms more): what the game did in them */
    int nf = g_pf_n;
    if (nf > 10) {
        static double sorted[PFR_MAX];
        memcpy(sorted, g_pf_ms, nf * sizeof(double)); qsort(sorted, nf, sizeof(double), dcmp);
        double med = sorted[nf / 2], sum = 0; for (int i = 0; i < nf; i++) sum += sorted[i];
        int over20 = 0, over25 = 0, over33 = 0, over50 = 0;
        for (int i = 0; i < nf; i++) { double v = g_pf_ms[i]; over20 += v > 20; over25 += v > 25; over33 += v > 33.4; over50 += v > 50; }
        double slow = med * 1.5 > med + 4 ? med * 1.5 : med + 4;
        fprintf(f, "\nframes: %d, %.1f fps; median %.2f ms, 95%% %.2f, 99%% %.2f, max %.2f; over 20 ms %d, over 25 %d, over 33 %d, over 50 %d\n",
                nf, nf / (sum / 1000), med, sorted[nf * 95 / 100], sorted[nf * 99 / 100], sorted[nf - 1], over20, over25, over33, over50);
        static unsigned char isslow[PFR_MAX]; int nslow = 0; double tslow = 0;
        for (int i = 0; i < nf; i++) { isslow[i] = g_pf_ms[i] > slow; nslow += isslow[i]; tslow += isslow[i] ? g_pf_ms[i] : 0; }
        fprintf(f, "slow frames (over %.1f ms): %d, %.0f ms in all; at (seconds in) / ms:", slow, nslow, tslow);
        double at = 0; int listed = 0;
        for (int i = 0; i < nf; i++) { if (isslow[i] && listed++ < 60) fprintf(f, " %.1f/%.0f", at / 1000, g_pf_ms[i]); at += g_pf_ms[i]; }
        fputc('\n', f);
        if (nslow) {
            static int sm[512]; static Ent hs[HN], hsi[HN]; memset(sm, 0, sizeof sm); memset(hs, 0, sizeof hs); memset(hsi, 0, sizeof hsi);
            int ns = 0, lim = n < PS_MAX ? n : PS_MAX;
            for (int i = 0; i < lim; i++) {
                if (s_fr[i] >= nf || !isslow[s_fr[i]]) continue;
                ns++; if (s_mod[i] >= 0) sm[s_mod[i]]++;
                if (s_game[i]) add(hs, s_game[i]);
                add(hsi, s_ip[i]);
            }
            fprintf(f, "in the slow frames (%d samples), by module:", ns);
            for (int i = 0; i < p_nmods; i++) if (sm[i] * 50 >= ns && ns) fprintf(f, " %s %.0f%%", p_mods[i].name, sm[i] * 100.0 / ns);
            fputc('\n', f);
            char b2[96];
            qsort(hs, HN, sizeof hs[0], cmp); qsort(hsi, HN, sizeof hsi[0], cmp);
            fprintf(f, "  the game's code under them:\n");
            for (int i = 0; i < 20 && hs[i].n; i++) { name(b2, sizeof b2, hs[i].key); fprintf(f, "    %5d  %s\n", hs[i].n, b2); }
            fprintf(f, "  where the thread was:\n");
            for (int i = 0; i < 15 && hsi[i].n; i++) { name(b2, sizeof b2, hsi[i].key); fprintf(f, "    %5d  %s\n", hsi[i].n, b2); }
            /* code that turns up in more of the slow frames than of the others (its own code, and the game's under it):
             * the share of slow frames it is in, against the share of the rest */
            memset(k_own, 0, sizeof k_own); memset(k_game, 0, sizeof k_game);
            for (int i = 0; i < lim; i++) {
                if (s_fr[i] >= nf) continue;
                key_frame(k_own, s_own[i], s_fr[i], isslow[s_fr[i]]);
                key_frame(k_game, s_game[i], s_fr[i], isslow[s_fr[i]]);
            }
            g_ks_nslow = nslow; g_ks_nnorm = nf - nslow > 0 ? nf - nslow : 1;
            qsort(k_own, HN, sizeof k_own[0], kscmp); qsort(k_game, HN, sizeof k_game[0], kscmp);
            fprintf(f, "  code in more of the slow frames than of the others (whose code it was; %% of the slow frames it is in, %% of the others, samples in slow frames):\n");
            for (int i = 0, shown = 0; i < HN && shown < 15 && k_own[i].key; i++) {
                if (k_own[i].slow < 2) continue;
                name(b2, sizeof b2, k_own[i].key);
                fprintf(f, "    %-34s %3.0f%% vs %4.1f%%  %d\n", b2, k_own[i].slow * 100.0 / nslow, k_own[i].norm * 100.0 / g_ks_nnorm, k_own[i].samples);
                shown++;
            }
            /* for the top three: their commonest whole chain in the slow frames (where the thread was <- who called) */
            for (int i = 0, shown = 0; i < HN && shown < 3 && k_own[i].key; i++) {
                if (k_own[i].slow < 2) continue;
                shown++;
                static DWORD chs[256][CH_N]; static int chn[256]; int nch = 0;
                for (int j = 0; j < lim; j++) {
                    if (s_fr[j] >= nf || !isslow[s_fr[j]] || s_own[j] != k_own[i].key) continue;
                    int c = 0; while (c < nch && memcmp(chs[c], s_chain[j], sizeof chs[c])) c++;
                    if (c == nch && nch < 256) { memcpy(chs[nch], s_chain[j], sizeof chs[nch]); chn[nch++] = 0; }
                    if (c < nch) chn[c]++;
                }
                int best = 0; for (int c = 1; c < nch; c++) if (chn[c] > chn[best]) best = c;
                if (!nch) continue;
                name(b2, sizeof b2, k_own[i].key);
                fprintf(f, "    chain under %s (%d of its samples):", b2, chn[best]);
                for (int c = 0; c < CH_N && chs[best][c]; c++) { name(b2, sizeof b2, chs[best][c]); fprintf(f, "%s %s", c ? " <-" : "", b2); }
                fputc('\n', f);
            }
            fprintf(f, "  the game's code under them, the same way:\n");
            for (int i = 0, shown = 0; i < HN && shown < 12 && k_game[i].key; i++) {
                if (k_game[i].slow < 2) continue;
                name(b2, sizeof b2, k_game[i].key);
                fprintf(f, "    %-34s %3.0f%% vs %4.1f%%  %d\n", b2, k_game[i].slow * 100.0 / nslow, k_game[i].norm * 100.0 / g_ks_nnorm, k_game[i].samples);
                shown++;
            }
            /* each slow frame: its time, and its own code most sampled in it */
            fprintf(f, "  each slow frame (at s, ms: its own code most sampled in it, samples):\n");
            double at2 = 0; int shownf = 0, si2 = 0;
            for (int fr = 0; fr < nf && shownf < 30; fr++) {
                double fat = at2; at2 += g_pf_ms[fr];
                while (si2 < lim && s_fr[si2] < fr) si2++;
                if (!isslow[fr]) continue;
                DWORD keys[64]; int cnt[64], nk = 0, tot = 0;
                for (int i = si2; i < lim && s_fr[i] == fr; i++) {
                    tot++;
                    int k = 0; while (k < nk && keys[k] != s_own[i]) k++;
                    if (k == nk && nk < 64) { keys[nk] = s_own[i]; cnt[nk++] = 0; }
                    if (k < nk) cnt[k]++;
                }
                fprintf(f, "    %.1f s, %.0f ms (%d samples):", fat / 1000, g_pf_ms[fr], tot);
                for (int r = 0; r < 4; r++) {
                    int best = -1; for (int k = 0; k < nk; k++) if (cnt[k] > 0 && (best < 0 || cnt[k] > cnt[best])) best = k;
                    if (best < 0) break;
                    if (keys[best]) name(b2, sizeof b2, keys[best]); else snprintf(b2, sizeof b2, "(Windows only)");
                    fprintf(f, " %s %d;", b2, cnt[best]); cnt[best] = 0;
                }
                fputc('\n', f); shownf++;
            }
        }
    }
    /* the textures made over the run */
    if (nf > 10) {
        static unsigned char sl2[PFR_MAX];
        static double s2[PFR_MAX]; memcpy(s2, g_pf_ms, nf * sizeof(double)); qsort(s2, nf, sizeof(double), dcmp);
        double med = s2[nf / 2], slow = med * 1.5 > med + 4 ? med * 1.5 : med + 4;
        int nsl = 0, csl = 0, cfr = 0, cfrsl = 0; double ctsl = 0, ctot = 0, lksl = 0, lktot = 0;
        for (int i = 0; i < nf; i++) {
            sl2[i] = g_pf_ms[i] > slow; nsl += sl2[i];
            ctot += g_pf_ct[i]; lktot += g_pf_lk[i]; cfr += g_pf_cn[i] > 0;
            if (sl2[i]) { csl += g_pf_cn[i]; ctsl += g_pf_ct[i]; lksl += g_pf_lk[i]; cfrsl += g_pf_cn[i] > 0; }
        }
        fprintf(f, "\ntextures made: %d (%d failed) in %.1f ms, the longest %.2f ms; in %d of %d frames\n", g_ct_n, g_ct_fail, g_ct_ms, g_ct_max, cfr, nf);
        fprintf(f, "texture locks: %d in %.1f ms (longest %.2f), unlocks: %d in %.1f ms (longest %.2f)\n", g_lk_n, g_lk_ms, g_lk_max, g_ul_n, g_ul_ms, g_ul_max);
        fprintf(f, "in the %d slow frames: %d textures made (in %d of them) in %.1f ms, locks and unlocks %.1f ms; in the other %d: %d made in %.1f ms, locks %.1f ms\n",
                nsl, csl, cfrsl, ctsl, lksl, nf - nsl, g_ct_n - csl, ctot - ctsl, lktot - lksl);
        /* each slow frame: its time, and what making and filling textures took in it */
        fprintf(f, "slow frames, ms: total / textures made, ms making them / ms locking:");
        int shown = 0;
        for (int i = 0; i < nf && shown < 40; i++) if (sl2[i]) { fprintf(f, " %.0f/%d,%.1f/%.1f", g_pf_ms[i], g_pf_cn[i], g_pf_ct[i], g_pf_lk[i]); shown++; }
        fputc('\n', f);
        qsort(g_tk, g_ntk, sizeof g_tk[0], tkcmp);
        fprintf(f, "by kind (most time first): size, levels, format, pool, usage: made, ms in all, longest\n");
        for (int i = 0; i < g_ntk && i < 20; i++)
            fprintf(f, "  %4ux%-4u %2u %-9s %-8s %4lx: %4d, %7.1f ms, %.2f\n", g_tk[i].w, g_tk[i].h, g_tk[i].lv, fmtname(g_tk[i].fmt), poolname(g_tk[i].pool),
                    (unsigned long)g_tk[i].usage, g_tk[i].n, g_tk[i].ms, g_tk[i].max);
        double tp[10] = { 0 }; extern void xiperf_texpool_stats(double *); xiperf_texpool_stats(tp);
        fprintf(f, "texture reuse %s: %g made, %g handed back, %g kept, %g let go of, %g kept now (%.1f MB) (since it was turned on)\n",
                tp[0] ? "on" : "off", tp[1], tp[2], tp[3], tp[4], tp[5], tp[6]);
        /* each texture made in a frame that ran slow, in order: ms into the frame, size, ms (r: handed back by reuse) */
        fprintf(f, "textures made in the slow frames, in order (frame: at ms, size, ms; r = handed back by reuse):\n");
        int lastfr = -1, lines = 0;
        for (int i = 0; i < g_ntm && lines < 60; i++) {
            const TexMade *e = &g_tm[i];
            if (e->fr >= nf || !sl2[e->fr]) continue;
            if (e->fr != lastfr) { if (lastfr >= 0) fputc('\n', f); fprintf(f, "  frame %d (%.1f ms):", e->fr, g_pf_ms[e->fr]); lastfr = e->fr; lines++; }
            fprintf(f, " %.1f %ux%u %.2f%s;", e->at, e->w, e->h, e->ms, e->reused ? "r" : "");
        }
        if (lastfr >= 0) fputc('\n', f);
        /* the time one of them took, by its place in its frame's batch: is it the first that pays? */
        double byplace[4] = { 0 }; int nplace[4] = { 0 }, prevfr = -1, place = 0;
        for (int i = 0; i < g_ntm; i++) {
            place = g_tm[i].fr == prevfr ? place + 1 : 0; prevfr = g_tm[i].fr;
            int p = place < 3 ? place : 3; byplace[p] += g_tm[i].ms; nplace[p]++;
        }
        fprintf(f, "ms per texture by its place in its frame: 1st %.2f (%d), 2nd %.2f (%d), 3rd %.2f (%d), later %.2f (%d)\n",
                nplace[0] ? byplace[0] / nplace[0] : 0, nplace[0], nplace[1] ? byplace[1] / nplace[1] : 0, nplace[1],
                nplace[2] ? byplace[2] / nplace[2] : 0, nplace[2], nplace[3] ? byplace[3] / nplace[3] : 0, nplace[3]);
        if (g_ncr) {
            char b3[96];
            qsort(h_cr_ip, HN, sizeof h_cr_ip[0], cmp); qsort(h_cr8, HN, sizeof h_cr8[0], cmp); qsort(h_cr9, HN, sizeof h_cr9[0], cmp);
            fprintf(f, "while a texture was being made (%d samples), the thread was at:", g_ncr);
            for (int i = 0; i < 6 && h_cr_ip[i].n; i++) { name(b3, sizeof b3, h_cr_ip[i].key); fprintf(f, " %s %d;", b3, h_cr_ip[i].n); }
            fprintf(f, "\n  nearest d3d9.dll return:");
            for (int i = 0; i < 8 && h_cr9[i].n; i++) { name(b3, sizeof b3, h_cr9[i].key); fprintf(f, " %s %d;", b3, h_cr9[i].n); }
            fprintf(f, "\n  nearest d3d8.dll return:");
            for (int i = 0; i < 6 && h_cr8[i].n; i++) { name(b3, sizeof b3, h_cr8[i].key); fprintf(f, " %s %d;", b3, h_cr8[i].n); }
            fputc('\n', f);
        }
        /* vertex and index buffers */
        double bsl = 0, btot = 0;
        for (int i = 0; i < nf; i++) { btot += g_pf_bf[i]; if (sl2[i]) bsl += g_pf_bf[i]; }
        fprintf(f, "\nbuffers:");
        for (int k = 0; k < 4; k++) fprintf(f, " %s %d in %.1f ms (longest %.2f);", kBufKind[k], g_bk_n[k], g_bk_ms[k], g_bk_max[k]);
        fprintf(f, "\nin the slow frames: %.1f ms on buffers; in the others %.1f ms\n", bsl, btot - bsl);
        double vbs[5] = { 0 }; extern void xiperf_vb_stats(double *); xiperf_vb_stats(vbs);
        fprintf(f, "model buffer locks without waiting %s: %g asked, %g without waiting, %g another kind of buffer, %g not the game's count (since loaded)\n",
                vbs[0] ? "on" : "off", vbs[1], vbs[2], vbs[3], vbs[4]);
        fprintf(f, "buffer calls of 0.2 ms or more in the slow frames, in order (frame: at ms, what, bytes, usage/pool/flags, ms):\n");
        int lfr = -1, ln = 0;
        for (int i = 0; i < g_nbo && ln < 50; i++) {
            const BufOp *e = &g_bo[i];
            if (e->fr >= nf || !sl2[e->fr]) continue;
            if (e->fr != lfr) { if (lfr >= 0) fputc('\n', f); fprintf(f, "  frame %d (%.1f ms):", e->fr, g_pf_ms[e->fr]); lfr = e->fr; ln++; }
            fprintf(f, " %.1f %s %u @%u u%lx %s f%lx %.2f;", e->at, kBufKind[e->kind], e->size, e->off, (unsigned long)e->usage, poolname(e->pool), (unsigned long)e->flags, e->ms);
        }
        if (lfr >= 0) fputc('\n', f);
        int bo_all = 0; for (int i = 0; i < g_nbo; i++) bo_all++;
        fprintf(f, "(%d buffer calls of 0.2 ms or more in all)\n", bo_all);
        if (g_nbs) {
            char b4[96];
            qsort(hb_ip, HN, sizeof hb_ip[0], cmp); qsort(hb8, HN, sizeof hb8[0], cmp); qsort(hb9, HN, sizeof hb9[0], cmp);
            fprintf(f, "while a buffer was being made or locked (%d samples), the thread was at:", g_nbs);
            for (int i = 0; i < 6 && hb_ip[i].n; i++) { name(b4, sizeof b4, hb_ip[i].key); fprintf(f, " %s %d;", b4, hb_ip[i].n); }
            fprintf(f, "\n  nearest d3d9.dll return:");
            for (int i = 0; i < 8 && hb9[i].n; i++) { name(b4, sizeof b4, hb9[i].key); fprintf(f, " %s %d;", b4, hb9[i].n); }
            fprintf(f, "\n  nearest d3d8.dll return:");
            for (int i = 0; i < 6 && hb8[i].n; i++) { name(b4, sizeof b4, hb8[i].key); fprintf(f, " %s %d;", b4, hb8[i].n); }
            fputc('\n', f);
        }
    }
    /* the game's own functions: where its thread was (exclusive), and the functions on its stack (inclusive: it or
     * what it called), over all frames and over the slow ones; found by the padding between functions */
    if (game >= 0 && nf > 10) {
        memset(g_fn, 0, sizeof g_fn);
        static double sv[PFR_MAX]; memcpy(sv, g_pf_ms, nf * sizeof(double)); qsort(sv, nf, sizeof(double), dcmp);
        double med = sv[nf / 2], slowt = med * 1.5 > med + 4 ? med * 1.5 : med + 4;
        int lim = n < PS_MAX ? n : PS_MAX, nall = 0, nslow = 0;
        DWORD lo = p_mods[game].base;
        for (int i = 0; i < lim; i++) {
            if (s_fr[i] >= nf) continue;
            int slow = g_pf_ms[s_fr[i]] > slowt;
            nall++; nslow += slow;
            DWORD seen[GS_N + 1]; int ns = 0;
            if (s_mod[i] == game) {
                DWORD f0 = func_start(s_ip[i], lo);
                if (f0) { FnCount *c = fn_slot(f0); c->all++; c->slow += slow; c->iall++; c->islow += slow; seen[ns++] = f0; }
            }
            for (int g = 0; g < GS_N && s_gstk[i][g]; g++) {
                DWORD f = func_start(s_gstk[i][g], lo);
                int dup = 0; for (int k = 0; k < ns; k++) dup |= seen[k] == f;
                if (!f || dup) continue;
                FnCount *c = fn_slot(f); c->iall++; c->islow += slow; seen[ns++] = f;
            }
        }
        qsort(g_fn, HN, sizeof g_fn[0], fncmp_all);
        fprintf(f, "\nthe game's functions (by where they start: %% of all samples / of the slow frames' samples; in it, and in it or what it called):\n");
        char b6[96];
        for (int i = 0; i < 25 && g_fn[i].key; i++) {
            name(b6, sizeof b6, g_fn[i].key);
            fprintf(f, "  %-24s in it %5.1f%% / %5.1f%%   with what it called %5.1f%% / %5.1f%%\n", b6,
                    g_fn[i].all * 100.0 / (nall ? nall : 1), g_fn[i].slow * 100.0 / (nslow ? nslow : 1),
                    g_fn[i].iall * 100.0 / (nall ? nall : 1), g_fn[i].islow * 100.0 / (nslow ? nslow : 1));
        }
    }
    fprintf(f, "\nby module (where the thread was; who called into it):\n");
    int order[512]; for (int i = 0; i < p_nmods; i++) order[i] = i;
    for (int i = 0; i < p_nmods; i++) for (int j = i + 1; j < p_nmods; j++) if (m_n[order[j]] > m_n[order[i]]) { int x = order[i]; order[i] = order[j]; order[j] = x; }
    for (int k = 0; k < p_nmods; k++) {
        int i = order[k];
        if (m_n[i] * 200 < n) break;
        fprintf(f, "  %5.1f%%  %-24s from:", m_n[i] * 100.0 / n, p_mods[i].name);
        for (int j = 0; j < p_nmods; j++) if (m_from[i][j] * 20 >= m_n[i]) fprintf(f, " %s %d%%", p_mods[j].name, m_from[i][j] * 100 / m_n[i]);
        fputc('\n', f);
    }
    char b[96];
    qsort(h_ip, HN, sizeof h_ip[0], cmp); qsort(h_call, HN, sizeof h_call[0], cmp); qsort(h_game, HN, sizeof h_game[0], cmp);
    for (int j = 0; j < 3; j++) qsort(h_wait[j], HN, sizeof h_wait[j][0], cmp);
    double gs[10]; xiperf_glare_stats(gs);   /* (it writes 10) */
    fprintf(f, "\nlight glare: %s, %g read last frame, %g in all, %g new lights, last passed on: reason %g formats %g\n", gs[0] ? "on" : "off", gs[1], gs[2], gs[5], gs[3], gs[4]);
    for (int j = 0; j < 3; j++) {
        fprintf(f, "\nwhile waiting, the nearest return address in %s:\n", kWaitIn[j]);
        for (int i = 0; i < 12 && h_wait[j][i].n; i++) { name(b, sizeof b, h_wait[j][i].key); fprintf(f, "  %5d  %s\n", h_wait[j][i].n, b); }
    }
    fprintf(f, "\nbusiest addresses:\n");
    for (int i = 0; i < 40 && h_ip[i].n; i++) { name(b, sizeof b, h_ip[i].key); fprintf(f, "  %5d  %s\n", h_ip[i].n, b); }
    fprintf(f, "\ncalls into another module (return addresses):\n");
    for (int i = 0; i < 40 && h_call[i].n; i++) { name(b, sizeof b, h_call[i].key); fprintf(f, "  %5d  %s\n", h_call[i].n, b); }
    fprintf(f, "\nthe game's code under each sample (nearest return address in FFXiMain):\n");
    for (int i = 0; i < 40 && h_game[i].n; i++) { name(b, sizeof b, h_game[i].key); fprintf(f, "  %5d  %s\n", h_game[i].n, b); }
    fclose(f); CloseHandle(t);
    InterlockedExchange(&g_prof_busy, 0);
    return 0;
}

/* the calling thread's CPU time so far, in ms (user and kernel): from the game thread, what each frame costs it */
EXPORT double xiperf_thread_ms(void) {
    FILETIME c, e, k, u;
    if (!GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u)) return 0;
    return (double)(((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}
/* the profile's hooks out now (game thread: the addon unloading) */
EXPORT void xiperf_profile_unhook(void) { tex_hooks_off(); }
/* 1 while a profile runs (its report not yet written), else 0 */
EXPORT int xiperf_profile_busy(void) { return g_prof_busy != 0; }
/* 1 while a profile's run counts frames (from when its thread has started sampling: the tests wait for it) */
EXPORT int xiperf_profile_running(void) { return g_pf_on != 0; }
DWORD profile_tid(void) { return g_prof_busy ? g_prof_tid : 0; }   /* (xiperf_stats: the thread a profile running samples) */
/* starts a profile of the thread that draws for ms milliseconds, written to path when done. 0, or -1 (one already
 * running, or its thread could not start) */
EXPORT int xiperf_profile(const char *path, int ms, void *dev) {
    if (InterlockedExchange(&g_prof_busy, 1)) return -1;
    g_prof_tid = xp_game_tid();                    /* the thread that draws, not a command's (Ashita) */
    g_prof_caller = GetCurrentThreadId();
    tex_hooks_on(dev);                              /* (on the game thread: before any frame of the run) */
    strncpy(g_prof_path, path, MAX_PATH - 1); g_prof_ms = ms < 500 ? 500 : ms > 60000 ? 60000 : ms;
    HANDLE h = CreateThread(NULL, 0, prof_thread, NULL, 0, NULL);
    if (!h) { tex_hooks_off(); InterlockedExchange(&g_prof_busy, 0); return -1; }   /* (called on the game thread) */
    CloseHandle(h);
    return 0;
}
