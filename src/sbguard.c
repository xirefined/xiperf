// xiperf: state blocks hold what they saved (2.28).
//
// A Direct3D 8 state block saves the textures, vertex buffers and index buffer bound when it is made (CreateStateBlock
// with D3DSBT_ALL), recaptured (CaptureStateBlock) or recorded (BeginStateBlock .. EndStateBlock), and binds them
// again when applied (ApplyStateBlock). Windows' Direct3D 8 holds a reference on each; DXVK's d3d8 keeps plain
// pointers. So on DXVK, a block applied after the game let go of what it saved binds freed memory: the game crashed in
// DXVK's SetIndices inside an ApplyStateBlock, the block's index buffer long freed (a test server, 2026-10-29).
//
// So xiperf holds a reference on each texture, vertex buffer and index buffer a block saves, swaps them when the block
// is recaptured, and lets go of them when it is deleted. The game must see the counts it
// always saw: AddRef and Release of every such object's kind (its vtable, hooked the first time one is held) return
// the count less xiperf's holds, so the game's last Release says 0 as before (the object stays alive until the block
// lets go of it).
//
// What a block saves is known mostly without asking the device: the device's setters (SetTexture, SetStreamSource,
// SetIndices) are hooked, and what each binds is mirrored (the draws with user pointers unbind stream 0, and the
// index buffer too, so they set the mirror to nothing; a Reset makes it unknown). What is bound is alive (the device
// keeps its own reference), so the AddRef is safe. A block applied binds what it saved: the mirror takes that. After
// a block whose content is not known is applied, the whole mirror is not known: blocks made before the guard was on
// (the game makes some before addons load, and applies them tens of thousands of times a second: 2.29's report), or
// recorded where xiperf's setters did not see the calls (Windows' d3d8 puts recorders in the setter slots while
// recording). A slot not known is read back from the device (GetTexture, GetStreamSource, GetIndices) only when a
// block saves it: a few hundred blocks a second, not every apply. Windows' d3d8 also puts its own setters back over
// the slots at EndStateBlock: xiperf's are put back after it.
//
// Turned off (or xiperf unloaded or reloaded: the DLL stays loaded), no block is held from then on, but what the blocks
// alive hold is not let go of at once: some of those objects the game has let go of already, and a block applied
// after they were freed is the crash this is for. Each block lets go of its own when it is deleted, as when on; the
// hooks that needs (DeleteStateBlock, Reset, the kinds' AddRef and Release) come out after the last one. Turned on
// again before that, the blocks still held go on as blocks whose content is not known (what was recaptured while off
// was not seen).
//
// Reset fails while a default-pool resource is alive, and a hold keeps one alive after the game's last Release. So
// before a Reset the holds on default-pool objects are let go of (the game must have let go of its own for the Reset
// to work), and those slots of their blocks are not known from then on.
#include <windows.h>
#include <d3d8.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
void xp_chain_register(void* hook, void** next);                         // chain.c
void xp_chain_place(void** vtbl, int slot, void* hook, void** next);
int xp_chain_unhook(void** vtbl, int slot, void* hook, void* next);
int xp_write(void* at, const void* b, int n);                         // util.c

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
static int g_drain;                       // off, with blocks still holding: each let go of at its delete
static double g_taken, g_queried, g_unknown_slots, g_made_all, g_made_other, g_recorded, g_deleted, g_unseen, g_inexact;
#define SB_UNSEEN 8                       // the tokens applied that were never seen made (for the report)
static struct { DWORD tok; double n; } g_unseen_tok[SB_UNSEEN];
static void Unseen(DWORD tok) {
    g_unseen++;
    for (int i = 0; i < SB_UNSEEN; i++) {
        if (g_unseen_tok[i].n && g_unseen_tok[i].tok == tok) { g_unseen_tok[i].n++; return; }
        if (!g_unseen_tok[i].n) { g_unseen_tok[i].tok = tok; g_unseen_tok[i].n = 1; return; }
    }
}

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
    if (!xp_write(&k->vt[1], &k->hadd, sizeof(void*))) return NULL;
    if (!xp_write(&k->vt[2], &k->hrel, sizeof(void*))) { xp_write(&k->vt[1], (void*)&k->addref, sizeof(void*)); return NULL; }
    xp_chain_register(k->hadd, (void**)&k->addref);
    xp_chain_register(k->hrel, (void**)&k->release);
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
// a slot of the mirror not known read back from the device (what it binds there; stays not known if it fails)
static void QuerySlot(IDirect3DDevice8* d, int s) {
    g_queried++;
    if (s < SB_TEX) {
        IDirect3DBaseTexture8* t = NULL;
        g_bound[s] = SUCCEEDED(IDirect3DDevice8_GetTexture(d, s, &t)) ? (IUnknown*)t : UNKNOWN;
        if (t) IDirect3DBaseTexture8_Release(t);
    } else if (s < SB_IB) {
        IDirect3DVertexBuffer8* vb = NULL; UINT stride = 0;
        g_bound[s] = SUCCEEDED(IDirect3DDevice8_GetStreamSource(d, s - SB_TEX, &vb, &stride)) ? (IUnknown*)vb : UNKNOWN;
        if (vb) IDirect3DVertexBuffer8_Release(vb);
    } else {
        IDirect3DIndexBuffer8* ib = NULL; UINT base = 0;
        g_bound[s] = SUCCEEDED(IDirect3DDevice8_GetIndices(d, &ib, &base)) ? (IUnknown*)ib : UNKNOWN;
        if (ib) IDirect3DIndexBuffer8_Release(ib);
    }
}
// the slots in mask saved from the mirror (what was held before let go of); a slot not known is read back first
static void Save(IDirect3DDevice8* d, Block* b, uint32_t mask) {
    for (int s = 0; s < SB_SLOTS; s++) {
        if (!(mask & 1u << s)) continue;
        IUnknown* old = b->held[s];
        if (g_bound[s] == UNKNOWN) QuerySlot(d, s);
        IUnknown* now = g_bound[s];
        b->held[s] = now == UNKNOWN ? NULL : Hold(now);
        if (now == UNKNOWN) { b->unk |= 1u << s; g_unknown_slots++; } else b->unk &= ~(1u << s);
        Unhold(old);
    }
    b->mask |= mask;
}

// --- the device's hooks ---
static void Finish(void);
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
static int g_hooked;                      // any of them in
static char g_in[H_N];                    // each of them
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
// the thread last seen setting a texture: the one that draws (for /xp status: is that the thread the stall log and
// the profile watch?)
static volatile DWORD g_draw_tid;
DWORD sb_draw_tid(void) { return g_draw_tid; }
static HRESULT __stdcall sb_settex(IDirect3DDevice8* d, DWORD st, IDirect3DBaseTexture8* t) {
    g_draw_tid = GetCurrentThreadId();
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
// the whole mirror not known (after a block whose content is not known was applied: the game applies its own blocks,
// made before xiperf loaded, tens of thousands of times a second, so nothing is asked of the device here; a slot is
// read back only when a block saves it)
static void Forget(void) {
    for (int s = 0; s < SB_SLOTS; s++) g_bound[s] = UNKNOWN;
}
static void* g_snap[H_N];   // xiperf's slots as they were before a recording
static int g_snapped;
static void PutBack(void) {
    for (int i = 0; i < H_N; i++) if (g_dvt[g_slot[i]] != g_snap[i]) xp_write(&g_dvt[g_slot[i]], &g_snap[i], sizeof(void*));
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
        g_recorded++;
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
    } else {
        if (b) g_inexact++; else Unseen(tok);
        Forget();
    }
    return hr;
}
static HRESULT __stdcall sb_capture(IDirect3DDevice8* d, DWORD tok) {
    HRESULT hr = NEXT(Tok_t, H_CAPTURE)(d, tok);
    if (!g_on || FAILED(hr)) return hr;
    Block* b = FindBlock(tok);
    if (!b && (b = NewBlock(tok)) != NULL) { Save(d, b, SB_ALL); b->exact = 0; }   // (made before: its slots not known, all held)
    else if (b) Save(d, b, b->mask);
    return hr;
}
static HRESULT __stdcall sb_delete(IDirect3DDevice8* d, DWORD tok) {
    HRESULT hr = NEXT(Tok_t, H_DELETE)(d, tok);
    Block* b = FindBlock(tok);
    if (b && SUCCEEDED(hr)) { Remove(b); g_deleted++; }
    if (g_drain && !g_nheld) Finish();   // (off, and the last block that held anything gone)
    return hr;
}
static HRESULT __stdcall sb_create(IDirect3DDevice8* d, D3DSTATEBLOCKTYPE type, DWORD* tok) {
    HRESULT hr = NEXT(Create_t, H_CREATE)(d, type, tok);
    if (!g_on || FAILED(hr) || !tok) return hr;
    Block* b = NewBlock(*tok);
    if (b) { b->exact = 1; if (type == D3DSBT_ALL) Save(d, b, SB_ALL); }   // (the other kinds save no resources)
    if (type == D3DSBT_ALL) g_made_all++; else g_made_other++;
    return hr;
}
// o (a texture, vertex or index buffer) is in the default pool
static int DefaultPool(IUnknown* o) {
    switch (IDirect3DResource8_GetType((IDirect3DResource8*)o)) {
    case D3DRTYPE_TEXTURE: { D3DSURFACE_DESC d; return SUCCEEDED(IDirect3DTexture8_GetLevelDesc((IDirect3DTexture8*)o, 0, &d)) && d.Pool == D3DPOOL_DEFAULT; }
    case D3DRTYPE_CUBETEXTURE: { D3DSURFACE_DESC d; return SUCCEEDED(IDirect3DCubeTexture8_GetLevelDesc((IDirect3DCubeTexture8*)o, 0, &d)) && d.Pool == D3DPOOL_DEFAULT; }
    case D3DRTYPE_VOLUMETEXTURE: { D3DVOLUME_DESC d; return SUCCEEDED(IDirect3DVolumeTexture8_GetLevelDesc((IDirect3DVolumeTexture8*)o, 0, &d)) && d.Pool == D3DPOOL_DEFAULT; }
    case D3DRTYPE_VERTEXBUFFER: { D3DVERTEXBUFFER_DESC d; return SUCCEEDED(IDirect3DVertexBuffer8_GetDesc((IDirect3DVertexBuffer8*)o, &d)) && d.Pool == D3DPOOL_DEFAULT; }
    case D3DRTYPE_INDEXBUFFER: { D3DINDEXBUFFER_DESC d; return SUCCEEDED(IDirect3DIndexBuffer8_GetDesc((IDirect3DIndexBuffer8*)o, &d)) && d.Pool == D3DPOOL_DEFAULT; }
    default: return 0;
    }
}
// the holds on default-pool objects let go of, those slots not known from now on
static void LetGoDefault(Block* b) {
    for (int s = 0; s < SB_SLOTS; s++)
        if (b->held[s] && DefaultPool(b->held[s])) { Unhold(b->held[s]); b->held[s] = NULL; b->unk |= 1u << s; }
}
static HRESULT __stdcall sb_reset(IDirect3DDevice8* d, D3DPRESENT_PARAMETERS* pp) {
    if (g_nheld) {   // (a hold on one would make the Reset fail)
        for (int i = 0; i < g_nblocks; i++) LetGoDefault(&g_blocks[i]);
        LetGoDefault(&g_rec);
    }
    HRESULT hr = NEXT(Reset_t, H_RESET)(d, pp);
    if (g_on) Forget();
    if (g_drain && !g_nheld) Finish();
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
        if (g_in[i]) continue;            // (still in: left under another's hook, or kept for blocks still held)
        // (by the suite's rules: under the hooks there that are to be called first, such as ximap's draws)
        xp_chain_register(g_hook[i], &g_next[i]);
        xp_chain_place(g_dvt, g_slot[i], g_hook[i], &g_next[i]);
        g_in[i] = 1;
    }
    g_hooked = 1;
}
// the device's hooks out of their chains (put back, or spliced out from under a later hook; else left in, passing
// straight through), but for DeleteStateBlock and Reset while blocks still hold (drain); with them, the kinds' AddRef
// and Release (the kinds stay known while a hook left in still calls through them)
static void Unhook(int drain) {
    int left = 0;
    for (int i = 0; i < H_N; i++) {
        if (g_in[i] && !(drain && (i == H_DELETE || i == H_RESET)) && xp_chain_unhook(g_dvt, g_slot[i], g_hook[i], g_next[i])) g_in[i] = 0;
        left += g_in[i];
    }
    g_hooked = left != 0;
    if (drain) return;
    for (int i = 0; i < g_nkinds; i++) {
        Kind* k = &g_kinds[i];
        if (k->vt && xp_chain_unhook(k->vt, 1, k->hadd, (void*)k->addref) & xp_chain_unhook(k->vt, 2, k->hrel, (void*)k->release)) k->vt = NULL;
    }
}
// off, and nothing held any more: the blocks left (holding nothing) forgotten, the rest of the hooks out
static void Finish(void) {
    g_drain = 0;
    while (g_nblocks) Remove(&g_blocks[g_nblocks - 1]);
    Unhook(0);
}

// on 1 / off 0, for the game's device. Off: no block held from now on; each block alive lets go of what it holds when
// it is deleted, and the hooks come out after the last (above). Returns 1, or 0 without a device.
EXPORT int xiperf_sbguard(void* dev, int on) {
    if (on) {
        if (g_on) return 1;
        if (!dev) return 0;
        HMODULE self;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_sbguard, &self);
        if (!g_hooked) g_dvt = *(void***)dev;
        Hook();
        g_on = 1;
        g_drain = 0;
        for (int i = 0; i < g_nblocks; i++) g_blocks[i].exact = 0;   // (held through an off: recaptures not seen)
        Forget();                         // (what is bound now not known: read back when a block saves it)
        return 1;
    }
    if (!g_on) return 1;
    g_on = 0;
    Drop(&g_rec);
    g_recording = 0;
    for (int i = g_nblocks - 1; i >= 0; i--) {   // (a block holding nothing has nothing to let go of)
        int holds = 0;
        for (int s = 0; s < SB_SLOTS; s++) holds |= g_blocks[i].held[s] != NULL;
        if (!holds) Remove(&g_blocks[i]);
    }
    g_drain = g_nheld != 0;
    Unhook(g_drain);
    return 1;
}
// out[0] on, [1] blocks known (off: those still holding), [2] objects held now, [3] references taken in all, [4] slots read back from the device,
// [5] slots saved while not known even so (not held), [6] blocks made with D3DSBT_ALL,
// [7] made of another kind, [8] recorded, [9] deleted, [10] applies of a block never seen made, [11] applies of one
// seen but whose content is not known (pass at least 12 doubles)
EXPORT void xiperf_sbguard_stats(double* out) {
    out[0] = g_on; out[1] = g_nblocks; out[2] = g_nheld; out[3] = g_taken; out[4] = g_queried; out[5] = g_unknown_slots;
    out[6] = g_made_all; out[7] = g_made_other; out[8] = g_recorded; out[9] = g_deleted; out[10] = g_unseen; out[11] = g_inexact;
}
// the tokens applied that were never seen made, and how often each (up to 8: "2x5 4x5"), for the report
EXPORT int xiperf_sbguard_unseen(char* out, int n) {
    int at = 0;
    if (n > 0) out[0] = 0;
    for (int i = 0; i < SB_UNSEEN && g_unseen_tok[i].n && at < n - 1; i++)
        at += snprintf(out + at, n - at, "%s%lux%.0f", at ? " " : "", (unsigned long)g_unseen_tok[i].tok, g_unseen_tok[i].n);
    if (at >= n) at = n - 1;
    return at;
}
