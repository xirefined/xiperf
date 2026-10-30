// xiperf: state blocks hold what they saved (2.28).
//
// A Direct3D 8 state block saves the textures, vertex buffers and index buffer bound when it is made (CreateStateBlock
// with D3DSBT_ALL), recaptured (CaptureStateBlock) or recorded (BeginStateBlock .. EndStateBlock), and binds them
// again when applied (ApplyStateBlock). Windows' Direct3D 8 holds a reference on each; DXVK's d3d8 keeps plain
// pointers. So on DXVK, a block applied after the game let go of what it saved binds freed memory: the game crashed in
// DXVK's SetIndices inside an ApplyStateBlock, the block's index buffer long freed (a test server, 2026-10-29).
//
// So xiperf holds a reference on each texture, vertex buffer and index buffer a block saves, swaps them when the block
// is recaptured, and lets go of them when it is deleted (or the guard is turned off). The game must see the counts it
// always saw: AddRef and Release of every such object's kind (its vtable, hooked the first time one is held) return
// the count less xiperf's holds, so the game's last Release says 0 as before (the object stays alive until the block
// lets go of it).
//
// What a block saves is known without asking the device: the device's setters (SetTexture, SetStreamSource,
// SetIndices) are hooked, and what each binds is mirrored (the draws with user pointers unbind stream 0, and the
// index buffer too, so they set the mirror to nothing; a Reset makes it unknown). Only what the mirror knows is held:
// what is bound is alive (the device keeps its own reference), so the AddRef is safe; a slot not known is not held.
// A block applied binds what it saved: the mirror takes that. A block whose content is not known (made before the
// guard was on, or recorded where xiperf's setters did not see the calls: Windows' d3d8 puts recorders in the setter
// slots while recording) has the mirror read back from the device after it is applied (GetTexture, GetStreamSource,
// GetIndices: right after the apply, as xihdui already does after each). Windows' d3d8 also puts its own setters back
// over the slots at EndStateBlock: xiperf's are put back after it.
#include <windows.h>
#include <d3d8.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
void chain_register(void* hook, void** next);                         // chain.c
int xi_leave(void** vtbl, int slot, void* hook, void* next);
int xi_write(void* at, const void* b, int n);                         // util.c

#define SB_TEX 8
#define SB_STREAMS 16
#define SB_IB (SB_TEX + SB_STREAMS)
#define SB_SLOTS (SB_IB + 1)              // textures 0-7, streams 0-15, the index buffer
#define SB_ALL ((1u << SB_SLOTS) - 1)
#define SB_BLOCKS 512
#define SB_KINDS 6                        // vtables of held objects (2D, cube and volume textures, vertex and index buffers)
#define SB_HELD 8192
#define UNKNOWN ((IUnknown*)1)            // a mirror slot not known
#define SLOT(name) ((int)(offsetof(IDirect3DDevice8Vtbl, name) / sizeof(void*)))

typedef struct { DWORD tok; int exact; uint32_t mask, unk; IUnknown* held[SB_SLOTS]; } Block;
static Block g_blocks[SB_BLOCKS];
static int g_nblocks;
static Block g_rec;                       // a block being recorded
static int g_recording, g_rec_blind;
static IUnknown* g_bound[SB_SLOTS];       // the mirror: what each slot binds (UNKNOWN if not known)
static int g_on;
static double g_taken, g_queried, g_unknown_slots;

// --- holds, and the counts the game sees ---
typedef ULONG(__stdcall* Ref_t)(IUnknown*);
typedef struct { void** vt; Ref_t addref, release; void *hadd, *hrel; } Kind;
static Kind g_kinds[SB_KINDS];
static int g_nkinds;
typedef struct { IUnknown* o; int n; } Held;
static Held g_held[SB_HELD];
static int g_nheld;

static unsigned HSlot(IUnknown* o) { return (unsigned)(((uintptr_t)o >> 3) * 2654435761u) % SB_HELD; }
static Held* FindHeld(IUnknown* o) {
    unsigned h = HSlot(o);
    for (int i = 0; i < SB_HELD; i++, h = (h + 1) % SB_HELD) {
        if (g_held[h].o == o) return &g_held[h];
        if (!g_held[h].o) return NULL;
    }
    return NULL;
}
// how many references xiperf's blocks hold on o (0 for any other object)
int sb_holds(void* o) {
    if (!g_nheld) return 0;
    Held* e = FindHeld((IUnknown*)o);
    return e ? e->n : 0;
}
static void HeldRemove(Held* e) {   // (open addressing: the run after it put back in place)
    unsigned h = (unsigned)(e - g_held);
    e->o = NULL; e->n = 0; g_nheld--;
    for (unsigned j = (h + 1) % SB_HELD; g_held[j].o; j = (j + 1) % SB_HELD) {
        Held x = g_held[j]; g_held[j].o = NULL; g_held[j].n = 0;
        unsigned k = HSlot(x.o);
        while (g_held[k].o) k = (k + 1) % SB_HELD;
        g_held[k] = x;
    }
}
static Kind* KindOf(IUnknown* o) {
    void** vt = *(void***)o;
    for (int i = 0; i < g_nkinds; i++) if (g_kinds[i].vt == vt) return &g_kinds[i];
    return NULL;
}

// AddRef and Release of each kind: the count less xiperf's holds (one pair of functions per kind, for the chain)
#define KIND_HOOKS(k) \
    static ULONG __stdcall sb_addref##k(IUnknown* o) { ULONG r = g_kinds[k].addref(o); int h = sb_holds(o); return r > (ULONG)h ? r - h : 0; } \
    static ULONG __stdcall sb_release##k(IUnknown* o) { int h = sb_holds(o); ULONG r = g_kinds[k].release(o); return r > (ULONG)h ? r - h : 0; }
KIND_HOOKS(0) KIND_HOOKS(1) KIND_HOOKS(2) KIND_HOOKS(3) KIND_HOOKS(4) KIND_HOOKS(5)
static void* const kAddRef[SB_KINDS] = { (void*)sb_addref0, (void*)sb_addref1, (void*)sb_addref2, (void*)sb_addref3, (void*)sb_addref4, (void*)sb_addref5 };
static void* const kRelease[SB_KINDS] = { (void*)sb_release0, (void*)sb_release1, (void*)sb_release2, (void*)sb_release3, (void*)sb_release4, (void*)sb_release5 };

// o's kind, its AddRef and Release hooked the first time (NULL if there is no room for another kind)
static Kind* Hooked(IUnknown* o) {
    Kind* k = KindOf(o);
    if (k) return k;
    int i = 0;
    while (i < g_nkinds && g_kinds[i].vt) i++;   // (one let go of when the guard was off, reused)
    if (i >= SB_KINDS) return NULL;
    k = &g_kinds[i];
    k->vt = *(void***)o;
    k->addref = (Ref_t)k->vt[1];
    k->release = (Ref_t)k->vt[2];
    k->hadd = kAddRef[i]; k->hrel = kRelease[i];
    if (!xi_write(&k->vt[1], &k->hadd, sizeof(void*))) return NULL;
    if (!xi_write(&k->vt[2], &k->hrel, sizeof(void*))) { xi_write(&k->vt[1], (void*)&k->addref, sizeof(void*)); return NULL; }
    chain_register(k->hadd, (void**)&k->addref);
    chain_register(k->hrel, (void**)&k->release);
    if (i == g_nkinds) g_nkinds++;
    return k;
}
// a reference held on o (alive: bound, or held already); o, or NULL when it could not be held
static IUnknown* Hold(IUnknown* o) {
    if (!o || o == UNKNOWN) return NULL;
    Kind* k = Hooked(o);
    if (!k) return NULL;
    Held* e = FindHeld(o);
    if (!e) {
        if (g_nheld >= SB_HELD * 3 / 4) return NULL;
        unsigned h = HSlot(o);
        while (g_held[h].o) h = (h + 1) % SB_HELD;
        e = &g_held[h]; e->o = o; e->n = 0; g_nheld++;
    }
    k->addref(o);                         // (below the kind's hook: the count the game sees does not move)
    e->n++;
    g_taken++;
    return o;
}
static void Unhold(IUnknown* o) {
    if (!o) return;
    Held* e = FindHeld(o);
    Kind* k = KindOf(o);
    if (!e || !k) return;
    if (--e->n == 0) HeldRemove(e);       // (first: below, xiperf's texture reuse sees it no longer held)
    k->release(o);
}

// --- the blocks ---
static Block* FindBlock(DWORD tok) {
    for (int i = 0; i < g_nblocks; i++) if (g_blocks[i].tok == tok) return &g_blocks[i];
    return NULL;
}
static void Drop(Block* b) {
    for (int s = 0; s < SB_SLOTS; s++) { Unhold(b->held[s]); b->held[s] = NULL; }
    b->mask = b->unk = 0;
}
static void Remove(Block* b) {
    Drop(b);
    *b = g_blocks[--g_nblocks];
}
static Block* NewBlock(DWORD tok) {
    Block* b = FindBlock(tok);
    if (b) { Drop(b); return b; }
    if (g_nblocks >= SB_BLOCKS) return NULL;
    b = &g_blocks[g_nblocks++];
    memset(b, 0, sizeof *b);
    b->tok = tok;
    return b;
}
// the slots in mask saved from the mirror (what was held before let go of)
static void Save(Block* b, uint32_t mask) {
    for (int s = 0; s < SB_SLOTS; s++) {
        if (!(mask & 1u << s)) continue;
        IUnknown* old = b->held[s];
        IUnknown* now = g_bound[s];
        b->held[s] = now == UNKNOWN ? NULL : Hold(now);
        if (now == UNKNOWN) { b->unk |= 1u << s; g_unknown_slots++; } else b->unk &= ~(1u << s);
        Unhold(old);
    }
    b->mask |= mask;
}

// --- the device's hooks ---
typedef HRESULT(__stdcall* SetTex_t)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8*);
typedef HRESULT(__stdcall* GetTex_t)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8**);
typedef HRESULT(__stdcall* SetSS_t)(IDirect3DDevice8*, UINT, IDirect3DVertexBuffer8*, UINT);
typedef HRESULT(__stdcall* GetSS_t)(IDirect3DDevice8*, UINT, IDirect3DVertexBuffer8**, UINT*);
typedef HRESULT(__stdcall* SetIdx_t)(IDirect3DDevice8*, IDirect3DIndexBuffer8*, UINT);
typedef HRESULT(__stdcall* GetIdx_t)(IDirect3DDevice8*, IDirect3DIndexBuffer8**, UINT*);
typedef HRESULT(__stdcall* DPUP_t)(IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
typedef HRESULT(__stdcall* DIPUP_t)(IDirect3DDevice8*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT, const void*, UINT);
typedef HRESULT(__stdcall* Begin_t)(IDirect3DDevice8*);
typedef HRESULT(__stdcall* End_t)(IDirect3DDevice8*, DWORD*);
typedef HRESULT(__stdcall* Tok_t)(IDirect3DDevice8*, DWORD);
typedef HRESULT(__stdcall* Create_t)(IDirect3DDevice8*, D3DSTATEBLOCKTYPE, DWORD*);
typedef HRESULT(__stdcall* Reset_t)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);

enum { H_SETTEX, H_SETSS, H_SETIDX, H_DPUP, H_DIPUP, H_BEGIN, H_END, H_APPLY, H_CAPTURE, H_DELETE, H_CREATE, H_RESET, H_N };
static void* g_next[H_N];
static int g_slot[H_N];
static void* g_hook[H_N];
static void** g_dvt;
static int g_hooked;
#define NEXT(t, i) ((t)g_next[i])

static void Bind(int s, IUnknown* o) {
    if (g_recording) {                    // recorded, not bound: the block being recorded holds it
        IUnknown* old = g_rec.held[s];
        g_rec.held[s] = Hold(o);
        g_rec.mask |= 1u << s;
        Unhold(old);
        return;
    }
    g_bound[s] = o;
}
static HRESULT __stdcall sb_settex(IDirect3DDevice8* d, DWORD st, IDirect3DBaseTexture8* t) {
    HRESULT hr = NEXT(SetTex_t, H_SETTEX)(d, st, t);
    if (g_on && SUCCEEDED(hr) && st < SB_TEX) Bind(st, (IUnknown*)t);
    return hr;
}
static HRESULT __stdcall sb_setss(IDirect3DDevice8* d, UINT n, IDirect3DVertexBuffer8* vb, UINT stride) {
    HRESULT hr = NEXT(SetSS_t, H_SETSS)(d, n, vb, stride);
    if (g_on && SUCCEEDED(hr) && n < SB_STREAMS) Bind(SB_TEX + n, (IUnknown*)vb);
    return hr;
}
static HRESULT __stdcall sb_setidx(IDirect3DDevice8* d, IDirect3DIndexBuffer8* ib, UINT base) {
    HRESULT hr = NEXT(SetIdx_t, H_SETIDX)(d, ib, base);
    if (g_on && SUCCEEDED(hr)) Bind(SB_IB, (IUnknown*)ib);
    return hr;
}
// the draws from user pointers leave stream 0 (and the index buffer) unbound
static HRESULT __stdcall sb_dpup(IDirect3DDevice8* d, D3DPRIMITIVETYPE pt, UINT n, const void* v, UINT stride) {
    HRESULT hr = NEXT(DPUP_t, H_DPUP)(d, pt, n, v, stride);
    if (g_on && !g_recording) g_bound[SB_TEX] = NULL;
    return hr;
}
static HRESULT __stdcall sb_dipup(IDirect3DDevice8* d, D3DPRIMITIVETYPE pt, UINT lo, UINT nv, UINT n, const void* ix, D3DFORMAT f, const void* v, UINT stride) {
    HRESULT hr = NEXT(DIPUP_t, H_DIPUP)(d, pt, lo, nv, n, ix, f, v, stride);
    if (g_on && !g_recording) { g_bound[SB_TEX] = NULL; g_bound[SB_IB] = NULL; }
    return hr;
}
// the mirror read back from the device (after a block whose content is not known was applied)
static void Query(IDirect3DDevice8* d) {
    g_queried++;
    for (DWORD s = 0; s < SB_TEX; s++) {
        IDirect3DBaseTexture8* t = NULL;
        g_bound[s] = SUCCEEDED(IDirect3DDevice8_GetTexture(d, s, &t)) ? (IUnknown*)t : UNKNOWN;
        if (t) IDirect3DBaseTexture8_Release(t);
    }
    for (UINT n = 0; n < SB_STREAMS; n++) {
        IDirect3DVertexBuffer8* vb = NULL; UINT stride = 0;
        g_bound[SB_TEX + n] = SUCCEEDED(IDirect3DDevice8_GetStreamSource(d, n, &vb, &stride)) ? (IUnknown*)vb : UNKNOWN;
        if (vb) IDirect3DVertexBuffer8_Release(vb);
    }
    IDirect3DIndexBuffer8* ib = NULL; UINT base = 0;
    g_bound[SB_IB] = SUCCEEDED(IDirect3DDevice8_GetIndices(d, &ib, &base)) ? (IUnknown*)ib : UNKNOWN;
    if (ib) IDirect3DIndexBuffer8_Release(ib);
}
static void* g_snap[H_N];   // xiperf's slots as they were before a recording
static int g_snapped;
static void PutBack(void) {
    for (int i = 0; i < H_N; i++) if (g_dvt[g_slot[i]] != g_snap[i]) xi_write(&g_dvt[g_slot[i]], &g_snap[i], sizeof(void*));
}
static HRESULT __stdcall sb_begin(IDirect3DDevice8* d) {
    if (g_hooked) { for (int i = 0; i < H_N; i++) g_snap[i] = g_dvt[g_slot[i]]; g_snapped = 1; }
    HRESULT hr = NEXT(Begin_t, H_BEGIN)(d);
    if (g_on && SUCCEEDED(hr)) {
        Drop(&g_rec);
        g_recording = 1;
        // recorders put in the setter slots (Windows' d3d8): the calls recorded are not seen, the block not known
        g_rec_blind = g_dvt[g_slot[H_SETTEX]] != g_snap[H_SETTEX] || g_dvt[g_slot[H_SETSS]] != g_snap[H_SETSS] ||
                      g_dvt[g_slot[H_SETIDX]] != g_snap[H_SETIDX];
    }
    return hr;
}
static HRESULT __stdcall sb_end(IDirect3DDevice8* d, DWORD* tok) {
    HRESULT hr = NEXT(End_t, H_END)(d, tok);
    if (g_hooked && g_snapped) PutBack(); // (Windows' d3d8 put its own setters back over the slots)
    g_snapped = 0;
    if (!g_recording) return hr;
    g_recording = 0;
    Block* b = SUCCEEDED(hr) && tok ? NewBlock(*tok) : NULL;
    if (b) {
        memcpy(b->held, g_rec.held, sizeof b->held);
        b->mask = g_rec.mask; b->unk = 0; b->exact = !g_rec_blind;
        memset(&g_rec, 0, sizeof g_rec);
    } else Drop(&g_rec);
    return hr;
}
static HRESULT __stdcall sb_apply(IDirect3DDevice8* d, DWORD tok) {
    HRESULT hr = NEXT(Tok_t, H_APPLY)(d, tok);
    if (!g_on || FAILED(hr) || g_recording) return hr;
    Block* b = FindBlock(tok);
    if (b && b->exact) {
        for (int s = 0; s < SB_SLOTS; s++) if (b->mask & 1u << s) g_bound[s] = (b->unk & 1u << s) ? UNKNOWN : b->held[s];
    } else Query(d);
    return hr;
}
static HRESULT __stdcall sb_capture(IDirect3DDevice8* d, DWORD tok) {
    HRESULT hr = NEXT(Tok_t, H_CAPTURE)(d, tok);
    if (!g_on || FAILED(hr)) return hr;
    Block* b = FindBlock(tok);
    if (!b && (b = NewBlock(tok)) != NULL) { Save(b, SB_ALL); b->exact = 0; }   // (made before: its slots not known, all held)
    else if (b) Save(b, b->mask);
    return hr;
}
static HRESULT __stdcall sb_delete(IDirect3DDevice8* d, DWORD tok) {
    HRESULT hr = NEXT(Tok_t, H_DELETE)(d, tok);
    Block* b = FindBlock(tok);
    if (b && SUCCEEDED(hr)) Remove(b);
    return hr;
}
static HRESULT __stdcall sb_create(IDirect3DDevice8* d, D3DSTATEBLOCKTYPE type, DWORD* tok) {
    HRESULT hr = NEXT(Create_t, H_CREATE)(d, type, tok);
    if (!g_on || FAILED(hr) || !tok) return hr;
    Block* b = NewBlock(*tok);
    if (b) { b->exact = 1; if (type == D3DSBT_ALL) Save(b, SB_ALL); }   // (the other kinds save no resources)
    return hr;
}
static HRESULT __stdcall sb_reset(IDirect3DDevice8* d, D3DPRESENT_PARAMETERS* pp) {
    HRESULT hr = NEXT(Reset_t, H_RESET)(d, pp);
    if (g_on) for (int s = 0; s < SB_SLOTS; s++) g_bound[s] = UNKNOWN;
    return hr;
}

static void Hook(void) {
    g_slot[H_SETTEX] = SLOT(SetTexture);          g_hook[H_SETTEX] = (void*)sb_settex;
    g_slot[H_SETSS] = SLOT(SetStreamSource);      g_hook[H_SETSS] = (void*)sb_setss;
    g_slot[H_SETIDX] = SLOT(SetIndices);          g_hook[H_SETIDX] = (void*)sb_setidx;
    g_slot[H_DPUP] = SLOT(DrawPrimitiveUP);       g_hook[H_DPUP] = (void*)sb_dpup;
    g_slot[H_DIPUP] = SLOT(DrawIndexedPrimitiveUP); g_hook[H_DIPUP] = (void*)sb_dipup;
    g_slot[H_BEGIN] = SLOT(BeginStateBlock);      g_hook[H_BEGIN] = (void*)sb_begin;
    g_slot[H_END] = SLOT(EndStateBlock);          g_hook[H_END] = (void*)sb_end;
    g_slot[H_APPLY] = SLOT(ApplyStateBlock);      g_hook[H_APPLY] = (void*)sb_apply;
    g_slot[H_CAPTURE] = SLOT(CaptureStateBlock);  g_hook[H_CAPTURE] = (void*)sb_capture;
    g_slot[H_DELETE] = SLOT(DeleteStateBlock);    g_hook[H_DELETE] = (void*)sb_delete;
    g_slot[H_CREATE] = SLOT(CreateStateBlock);    g_hook[H_CREATE] = (void*)sb_create;
    g_slot[H_RESET] = SLOT(Reset);                g_hook[H_RESET] = (void*)sb_reset;
    for (int i = 0; i < H_N; i++) {
        g_next[i] = g_dvt[g_slot[i]];
        xi_write(&g_dvt[g_slot[i]], &g_hook[i], sizeof(void*));
        chain_register(g_hook[i], &g_next[i]);
    }
    g_hooked = 1;
}

// on 1 / off 0, for the game's device. Off lets go of every reference held (the blocks hold plain pointers again on
// DXVK); the hooks come out of the vtables when still on top (else they stay, passing straight through; the kinds'
// AddRef and Release then take nothing off). Returns 1, or 0 without a device.
EXPORT int xiperf_sbguard(void* dev, int on) {
    if (on) {
        if (g_on) return 1;
        if (!dev) return 0;
        HMODULE self;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_sbguard, &self);
        if (!g_hooked) { g_dvt = *(void***)dev; Hook(); }
        g_on = 1;
        Query((IDirect3DDevice8*)dev);    // (what is bound now: the mirror's start)
        return 1;
    }
    if (!g_on) return 1;
    g_on = 0;
    while (g_nblocks) Remove(&g_blocks[g_nblocks - 1]);
    Drop(&g_rec);
    g_recording = 0;
    if (g_hooked) {
        int out = 1;
        for (int i = 0; i < H_N; i++) out &= xi_leave(g_dvt, g_slot[i], g_hook[i], g_next[i]);
        if (out) g_hooked = 0;
    }
    for (int i = 0; i < g_nkinds; i++) {   // (the kinds stay known: a hook left in still calls through them)
        Kind* k = &g_kinds[i];
        if (k->vt && xi_leave(k->vt, 1, k->hadd, (void*)k->addref) & xi_leave(k->vt, 2, k->hrel, (void*)k->release)) k->vt = NULL;
    }
    return 1;
}
// out[0] on, [1] blocks known, [2] objects held now, [3] references taken in all, [4] blocks applied whose content was
// not known (the mirror read back), [5] slots saved while not known (not held) (pass at least 6 doubles)
EXPORT void xiperf_sbguard_stats(double* out) {
    out[0] = g_on; out[1] = g_nblocks; out[2] = g_nheld; out[3] = g_taken; out[4] = g_queried; out[5] = g_unknown_slots;
}
