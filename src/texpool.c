// xiperf: textures reused instead of made anew.
//
// Walking into new areas, the game makes textures as models and gear load (D3DX's CreateTexture), and lets go of
// others. DXVK makes each one anew, and for the 128-wide ones that took about 1 ms each, up to 7 (fresh GPU memory):
// batches of 5-11 in one frame were half the remaining dropped frames (/xiperf profile, 2.4). Nearly all are a few
// kinds (A8R8G8B8, managed, 6 levels, 32x32 to 128x256). 2.6's log showed what the cost is: DXVK waits about 6 ms
// once a frame, on the first texture made anew in it (the game thread in a kernel wait under d3d9.dll), whatever its
// size; the rest made in that frame take 0.03 ms. With only 128x64 and up kept (2.5), the first one made anew was a
// 64x64 and paid it. So every size from 32x32 is kept: past the first minutes nearly none is made anew.
//
// So: the device's CreateTexture and textures' Release are hooked (a vtable entry each, on top of what is there).
// A texture made through the hook, of a kind worth keeping (managed, no usage flags, at least 32x32, at most 512 a
// side), is noted. When the game lets go of its last reference to one, it is kept instead (the game is told 0), in a
// pool by kind (at most TP_PER_KIND of a kind, TP_BYTES in all; past that it is let go of as before). The next
// CreateTexture of that kind gets it back: same size, levels, format and pool, its level of detail and priority set
// back to 0. The game, and D3DX for it, writes every level of a new texture before using it, so what it held before
// never shows. Everything else, and every call while off, goes straight through.
//
// A texture is only pooled or handed out after its description is checked against its kind again (an address noted
// once may be another texture's later, if one was freed without going through the hooked Release). The table of noted
// textures is cleared when it fills (such textures leave stale addresses in it): a texture no longer noted is just let
// go of as before.
//
// A texture still bound to a stage is kept like any other (2.26). Binding takes a reference of the device's own, not
// one the game sees (Windows' Direct3D 8 and DXVK's alike: the game's last Release says 0 while it is bound, and the
// device lets go of its own later without the hooked Release), so the one the pool holds keeps it alive either way.
// Up to 2.25 a bound one was not kept, found by asking the device what each stage holds (GetTexture) inside this
// Release: but DXVK's state blocks hold plain pointers, so a block applied after its texture was freed leaves the
// stage holding freed memory, and GetTexture's reference on it crashed the game (2026-10-29). Nothing here calls into
// the device from a Release. A texture a state block holds (sbguard.c, 2.28) is neither kept nor handed back: the
// block may bind it again, and it must still be what the block saved.
//
// Only the game's own textures (2.23). The hooked CreateTexture serves every caller in the process: Ashita's fonts
// and primitives and other addons (xihdui, ximap) make textures through the same device, and may not write every level
// of a new one. So a texture is handed back, or noted (so kept when let go of), only when the game asked for it: the
// call came from FFXiMain.dll's code (xiperf_texpool_from sets other code, for the tests). The return address of the
// call that reached the hook says so; while that is in code that only passes the call on (xiperf's own profile hook
// above this one, Ashita's device, which the game's calls go through before the real one, or a DLL of the chain
// protocol: xihdui, ximap), the return address of the call that reached that is looked for up the stack: a return
// address after a call, with the request's own arguments (size, levels, usage, format, pool: all six) above it, as a
// hook passing the call on gives them. (All six: the argument slots a caller pushed for an earlier call stay on the
// stack, and a call with fewer arguments made from the same place sits under most of them.) Any other caller's calls
// go straight through. Ashita's device is a stand-in in the tests (tests/fake_ashita.c).
//
// The pool's budget is TP_BYTES with compression on, TP_BYTES_PLAIN with it off (uncompressed textures are 4x the
// size, in a 32-bit process; a managed texture also keeps a copy in system memory), and nothing is kept while the
// process's address space is more than TP_AS_FULL used (what is kept is let go of then).
//
// xiperf_texpool_generation() counts the textures handed back out: an addon that keeps texture pointers (a cache
// by address) can clear it when the count moves, since one it knew may now be another texture at the same address.
#include <windows.h>
#include <d3d8.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
void xp_chain_register(void* hook, void** next);                         // chain.c
void xp_chain_place(void** vtbl, int slot, void* hook, void** next);
int xp_chain_unhook(void** vtbl, int slot, void* hook, void* next);
int xp_write(void* at, const void* b, int n);                         // util.c
int xp_looks_like_return(uint32_t v);
uint32_t xp_game_code(uint32_t a);   // x87.c: a place in a converted copy as the game's it stands for
int uncompressed_on(void);                                            // xiperf.c
int sb_holds(void* o);                                                // sbguard.c
#define TP_KINDS 32
#define TP_PER_KIND 48
#define TP_BYTES (48u << 20)
#define TP_BYTES_PLAIN (24u << 20)
#define TP_AS_FULL 0.80
#define TP_NOTED 8192
#define TP_SCAN 4096   // stack words looked through for the call a hook passed on

typedef HRESULT(__stdcall* CreateTex_t)(IDirect3DDevice8*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture8**);
typedef ULONG(__stdcall* Ref_t)(IDirect3DTexture8*);

typedef struct { UINT w, h, lv_req, lv; D3DFORMAT fmt; uint32_t bytes; int n; IDirect3DTexture8* t[TP_PER_KIND]; } Kind;
static Kind g_kinds[TP_KINDS];
static int g_nkinds;
typedef struct { IDirect3DTexture8* t; int kind; } Noted;   // textures made through the hook, of a kind kept
static Noted g_noted[TP_NOTED];
static int g_nnoted;
static void** g_dvt;   // the device's vtable, and the textures'
static void** g_tvt;
static CreateTex_t g_create_orig;
static Ref_t g_release_orig;
static IDirect3DDevice8* g_pool_dev;   // the device the kept textures were made by
static int g_on;
static uint32_t g_bytes;
static double g_made, g_reused, g_kept, g_let_go, g_others;
static volatile LONG g_generation;
static uintptr_t g_from_lo, g_from_hi;   // the game's code: FFXiMain.dll's image (or what xiperf_texpool_from set)

// 2 the game's code, 1 code that passes the call on (a hook), 0 any other (by its module; the last few remembered)
static int CodeKind(uint32_t a) {
    static uint32_t ca[16]; static uint8_t ck[16];
    a = xp_game_code(a);
    if (a - g_from_lo < g_from_hi - g_from_lo) return 2;
    unsigned i = (a >> 2) & 15;
    if (ca[i] == a) return ck[i];
    int k = 0;
    HMODULE m = NULL, self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&CodeKind, &self);
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)(uintptr_t)a, &m) && m) {
        char p[MAX_PATH];
        DWORD n = GetModuleFileNameA(m, p, MAX_PATH);
        const char* b = p + n;
        while (b > p && b[-1] != '\\' && b[-1] != '/') b--;
        // (the loaders' own layers pass the game's calls on: Ashita's, and Windower's Hook.dll)
        k = m == self || GetProcAddress(m, "xi_chain_next") || (n && (!lstrcmpiA(b, "Ashita.dll") || !lstrcmpiA(b, "Hook.dll")));
    }
    ca[i] = a; ck[i] = (uint8_t)k;
    return k;
}
// Did the game ask for this texture? args: the hook's own arguments (dev, w, h, levels, usage, format, pool, out),
// its return address just below them.
static __attribute__((noinline)) int FromGame(const uint32_t* args) {
    int k = CodeKind(args[-1]);
    if (k != 1) return k == 2;
    uintptr_t top;
    __asm__ ("movl %%fs:4, %0" : "=r"(top));   // (the thread's stack base, from its TEB)
    const uint32_t* p = args + 8;
    const uint32_t* end = (uintptr_t)(p + TP_SCAN) < top - 32 ? p + TP_SCAN : (const uint32_t*)(top - 32);
    for (; p < end; p++) {   // p[0] a return address, p[1] the object called, p[2..7] the request
        int same = 0;
        for (int i = 1; i <= 6; i++) same += p[i + 1] == args[i];
        if (same < 6 || !xp_looks_like_return(p[0])) continue;
        if ((k = CodeKind(p[0])) != 1) return k == 2;
        p += 8;
    }
    return 0;
}
static uint32_t Budget(void) { return uncompressed_on() ? TP_BYTES_PLAIN : TP_BYTES; }
// the process's address space more than TP_AS_FULL used (asked of Windows at most once a second)
static int SpaceLow(void) {
    static DWORD at; static int low;
    DWORD now = GetTickCount();
    if (!at || now - at >= 1000) {
        MEMORYSTATUSEX m;
        m.dwLength = sizeof m;
        at = now | 1;
        if (GlobalMemoryStatusEx(&m) && m.ullTotalVirtual) low = (double)(m.ullTotalVirtual - m.ullAvailVirtual) > TP_AS_FULL * (double)m.ullTotalVirtual;
    }
    return low;
}

static unsigned Slot(IDirect3DTexture8* t) { return (unsigned)(((uintptr_t)t >> 4) * 2654435761u) % TP_NOTED; }
static Noted* FindNoted(IDirect3DTexture8* t, int add) {
    unsigned h = Slot(t);
    for (int i = 0; i < TP_NOTED; i++, h = (h + 1) % TP_NOTED) {
        if (g_noted[h].t == t) return &g_noted[h];
        if (!g_noted[h].t) {
            if (!add) return NULL;
            if (g_nnoted >= TP_NOTED * 3 / 4) { memset(g_noted, 0, sizeof g_noted); g_nnoted = 0; return FindNoted(t, 1); }
            g_noted[h].t = t; g_nnoted++;
            return &g_noted[h];
        }
    }
    return NULL;
}
static void Forget(IDirect3DTexture8* t) {   // (open addressing: the run after it put back in place)
    unsigned h = Slot(t);
    int i;
    for (i = 0; i < TP_NOTED && g_noted[h].t != t; i++, h = (h + 1) % TP_NOTED) if (!g_noted[h].t) return;
    if (i == TP_NOTED) return;
    g_noted[h].t = NULL; g_nnoted--;
    for (unsigned j = (h + 1) % TP_NOTED; g_noted[j].t; j = (j + 1) % TP_NOTED) {
        Noted e = g_noted[j]; g_noted[j].t = NULL; g_nnoted--;
        Noted* n = FindNoted(e.t, 1); n->kind = e.kind;
    }
}
static uint32_t Bytes(UINT w, UINT h, UINT lv, D3DFORMAT f) {
    uint32_t bpp8 = f == D3DFMT_DXT1 ? 4 : (f == D3DFMT_DXT2 || f == D3DFMT_DXT3 || f == D3DFMT_DXT4 || f == D3DFMT_DXT5) ? 8 :
                    (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) ? 32 : 16;
    uint64_t b = 0;
    for (UINT i = 0; i < lv && (w || h); i++) { b += (uint64_t)(w ? w : 1) * (h ? h : 1) * bpp8 / 8; w >>= 1; h >>= 1; }
    return (uint32_t)b;
}
// the kind a request (or a texture) is; -1 if not one yet (or no room for another), -2 if never one kept
static int KindOf(UINT w, UINT h, UINT lv_req, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, int add) {
    if (pool != D3DPOOL_MANAGED || usage || w < 32 || h < 32 || w > 512 || h > 512) return -2;
    for (int i = 0; i < g_nkinds; i++)
        if (g_kinds[i].w == w && g_kinds[i].h == h && g_kinds[i].lv_req == lv_req && g_kinds[i].fmt == fmt) return i;
    if (!add || g_nkinds >= TP_KINDS) return -1;
    Kind* k = &g_kinds[g_nkinds];
    memset(k, 0, sizeof *k);
    k->w = w; k->h = h; k->lv_req = lv_req; k->fmt = fmt; k->lv = 0;
    return g_nkinds++;
}
// is t still the texture its kind says (size, levels, format, pool)?
static int Matches(IDirect3DTexture8* t, const Kind* k) {
    D3DSURFACE_DESC d;
    if (FAILED(IDirect3DTexture8_GetLevelDesc(t, 0, &d))) return 0;
    return d.Width == k->w && d.Height == k->h && d.Format == k->fmt && d.Pool == D3DPOOL_MANAGED && !d.Usage &&
           IDirect3DTexture8_GetLevelCount(t) == k->lv;
}

static ULONG __stdcall tp_release(IDirect3DTexture8* t) {
    Noted* n;
    if (g_on && t && (n = FindNoted(t, 0)) != NULL) {
        // (the count after: 2 when this Release is the last). Through the texture's own vtable, not a copy of its
        // AddRef taken when the hook went in: that may be the state-block guard's hook for a kind it has since let go
        // of, and given to vertex buffers after /xp blocks off and on.
        ULONG c = IDirect3DTexture8_AddRef(t);
        g_release_orig(t);
        if (c == 2) {
            Kind* k = &g_kinds[n->kind];
            if (!sb_holds(t) && Matches(t, k) && k->n < TP_PER_KIND && g_bytes + k->bytes <= Budget() && !SpaceLow()) {
                k->t[k->n++] = t;                   // kept: still alive, the reference the game let go of ours now
                g_bytes += k->bytes;
                g_kept++;
                return 0;
            }
            Forget(t);                              // let go of for good: its address may be another's next
            g_let_go++;
        }
    }
    return g_release_orig(t);
}

// kept textures let go of until the pool is down to limit bytes
static void LetGoTo(uint32_t limit) {
    for (int i = 0; i < g_nkinds && g_bytes > limit; i++) {
        Kind* k = &g_kinds[i];
        while (k->n > 0 && g_bytes > limit) { IDirect3DTexture8* t = k->t[--k->n]; g_bytes -= k->bytes; Forget(t); g_release_orig(t); g_let_go++; }
    }
}

static HRESULT __stdcall tp_create(IDirect3DDevice8* dev, UINT w, UINT h, UINT lv, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture8** out) {
    if (!g_on || !out) return g_create_orig(dev, w, h, lv, usage, fmt, pool, out);
    int ki = -1;
    if (KindOf(w, h, lv, usage, fmt, pool, 0) != -2) {   // a kind kept: the game's call, or straight through
        if (FromGame((const uint32_t*)__builtin_frame_address(0) + 2)) ki = KindOf(w, h, lv, usage, fmt, pool, 1); else g_others++;
    }
    if (ki >= 0) {
        // another device than the one the kept textures were made by (the game made its device again): they are the
        // old device's, let go of, never handed to this one
        if (dev != g_pool_dev) { LetGoTo(0); g_pool_dev = dev; }
        // the pool trimmed only on the game's own calls: on its thread, as the pops below and tp_release are (there
        // is no lock, and another caller may be on another thread)
        if (g_bytes && (SpaceLow() || g_bytes > Budget())) LetGoTo(SpaceLow() ? 0 : Budget());
        Kind* k = &g_kinds[ki];
        while (k->n > 0) {
            IDirect3DTexture8* t = k->t[--k->n];
            g_bytes -= k->bytes;
            if (sb_holds(t) || !Matches(t, k)) { Forget(t); g_release_orig(t); continue; }
            IDirect3DTexture8_SetLOD(t, 0);
            IDirect3DTexture8_SetPriority(t, 0);
            Noted* n = FindNoted(t, 1);             // (noted again: the table may have been cleared since)
            if (n) n->kind = ki;
            *out = t;                               // its one reference the game's again
            g_reused++;
            InterlockedIncrement(&g_generation);
            return D3D_OK;
        }
    }
    HRESULT hr = g_create_orig(dev, w, h, lv, usage, fmt, pool, out);
    if (FAILED(hr) || !*out) return hr;
    g_made++;
    if (!g_tvt) {                                    // the textures' Release: hooked once the first is seen
        g_tvt = *(void***)*out;
        g_release_orig = (Ref_t)g_tvt[2];
        void* fn = (void*)tp_release;
        if (xp_write(&g_tvt[2], &fn, sizeof fn)) xp_chain_register((void*)tp_release, (void**)&g_release_orig);
    }
    if (ki >= 0 && *(void***)*out == g_tvt) {
        Kind* k = &g_kinds[ki];
        if (!k->lv) { k->lv = IDirect3DTexture8_GetLevelCount(*out); k->bytes = Bytes(w, h, k->lv, fmt); }
        Noted* n = FindNoted(*out, 1);
        if (n) n->kind = ki;
    }
    return hr;
}

// on 1 / off 0, for the game's device (its IDirect3DDevice8). Off lets go of every texture kept; the hooks come out
// of the vtables when still on top (else they stay, passing straight through). Returns 1, or 0 without a device.
EXPORT int xiperf_texpool(void* dev, int on) {
    if (on) {
        if (g_on) return 1;
        if (!dev) return 0;
        HMODULE self;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_texpool, &self);
        if (!g_from_hi) {   // the game's code: FFXiMain.dll's image
            const uint8_t* g = (const uint8_t*)GetModuleHandleA("FFXiMain.dll");
            if (g) { g_from_lo = (uintptr_t)g; g_from_hi = g_from_lo + ((const IMAGE_NT_HEADERS*)(g + ((const IMAGE_DOS_HEADER*)g)->e_lfanew))->OptionalHeader.SizeOfImage; }
        }
        if (!g_dvt) {
            g_dvt = *(void***)dev;
            // (by the suite's rules: under the hooks there that are to be called first)
            xp_chain_register((void*)tp_create, (void**)&g_create_orig);
            xp_chain_place(g_dvt, 20, (void*)tp_create, (void**)&g_create_orig);
        }
        g_on = 1;
        return 1;
    }
    if (!g_on) return 1;
    g_on = 0;
    for (int i = 0; i < g_nkinds; i++) {
        Kind* k = &g_kinds[i];
        while (k->n > 0) { IDirect3DTexture8* t = k->t[--k->n]; Forget(t); g_release_orig(t); }
    }
    g_bytes = 0;
    g_pool_dev = NULL;
    memset(g_noted, 0, sizeof g_noted); g_nnoted = 0;
    // (out of each chain: put back, or spliced out from under a later hook; else left in, passing straight through)
    if (g_dvt && xp_chain_unhook(g_dvt, 20, (void*)tp_create, (void*)g_create_orig)) g_dvt = NULL;
    if (g_tvt && xp_chain_unhook(g_tvt, 2, (void*)tp_release, (void*)g_release_orig)) g_tvt = NULL;
    return 1;
}
double texpool_reused(void) { return g_reused; }   // (profile.c: was a CreateTexture handed one back?)
// The code whose CreateTexture calls are the game's, served from the pool: [lo, lo + size). FFXiMain.dll's image
// unless set (the tests set their own program's).
EXPORT void xiperf_texpool_from(void* lo, unsigned size) { g_from_lo = (uintptr_t)lo; g_from_hi = g_from_lo + size; }
// How many textures have been handed back out of the pool so far: when it moves, a texture address seen before may
// now be another texture (for an addon's cache of textures by address).
EXPORT unsigned xiperf_texpool_generation(void) { return (unsigned)g_generation; }
// out[0] on, [1] textures made, [2] handed back from the pool, [3] kept for later, [4] let go of (pool full, not
// matching, or the address space low), [5] in the pool now, [6] its MB, [7] calls of a kind kept that were not the
// game's (passed straight through), [8] the pool's budget in MB, [9] 1 while nothing is kept because the address
// space is low (pass at least 10 doubles)
EXPORT void xiperf_texpool_stats(double* out) {
    int n = 0;
    for (int i = 0; i < g_nkinds; i++) n += g_kinds[i].n;
    out[0] = g_on; out[1] = g_made; out[2] = g_reused; out[3] = g_kept; out[4] = g_let_go; out[5] = n; out[6] = g_bytes / 1048576.0;
    out[7] = g_others; out[8] = Budget() / 1048576.0; out[9] = SpaceLow();
}
