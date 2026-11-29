// xiperf: the 3D picture in the shape of the screen (2.36).
//
// The game's perspective projections do not always match the viewport they draw into. On a 2560x1440 (16:9) screen,
// the character creator's scene (about 1040 draws) is projected for 4:3 (m22/m11 = 1.333: everything a third too
// wide), and the world for 1.686 (about 5% too wide), measured in xihdui's captures (2026-11-28).
//
// So the device's SetTransform is hooked: a perspective projection (_34 not 0, _44 = 0; the game's 2D is drawn with
// an orthographic one, left alone) gets m11 = m22 * height / width of the viewport it draws into. m22, the vertical
// field of view, is kept: the picture keeps its height and shows what it should across. Only while the target is
// of the screen's shape with a depth buffer: the back buffer, or the surface the game draws the world into and copies
// to the screen (2.40; 2.37 took only the back buffer, and so corrected 4 of a frame's 476 world draws). Not the
// characters' shadows: the game draws them into a target the screen's size too, but with no depth buffer, and with a
// square projection whose stretch the shadows' sampling undoes (2.36 corrected it).
//
// The viewport can change after the projection is set (SetViewport, and SetRenderTarget, which sets the viewport to
// the whole target), so those are hooked too, and the projection set again for the new shape. GetTransform gives the
// game back its own projection while the device holds the corrected one. Reset makes the back buffer's shape known
// again. Off puts the game's own projection back.
//
// The game decides what to draw by its own field of view, so with a wider view across (the creator: about a third
// wider) things just past the edges it drew for may be missing at the sides of the screen.
#include <windows.h>
#include <d3d8.h>
#include <math.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
void chain_register(void* hook, void** next);                         // chain.c
int xi_place(void** vtbl, int slot, void* mine, void** my_next);
int xi_leave(void** vtbl, int slot, void* hook, void* next);
#define SLOT(name) ((int)(offsetof(IDirect3DDevice8Vtbl, name) / sizeof(void*)))

typedef HRESULT(__stdcall* SetXf_t)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, const D3DMATRIX*);
typedef HRESULT(__stdcall* GetXf_t)(IDirect3DDevice8*, D3DTRANSFORMSTATETYPE, D3DMATRIX*);
typedef HRESULT(__stdcall* SetVP_t)(IDirect3DDevice8*, const D3DVIEWPORT8*);
typedef HRESULT(__stdcall* SetRT_t)(IDirect3DDevice8*, IDirect3DSurface8*, IDirect3DSurface8*);
typedef HRESULT(__stdcall* Reset_t)(IDirect3DDevice8*, D3DPRESENT_PARAMETERS*);
enum { A_SETXF, A_GETXF, A_SETVP, A_SETRT, A_RESET, A_N };
static void* g_next[A_N];
static void* g_hook[A_N];
static int g_slot[A_N];
static void** g_dvt;
// each hook still in its chain (placed, and not taken out: a hook without the protocol above it keeps it in, passing
// straight through). Only one that is not is placed again (2.39): xi_place cannot see past such a hook to find it, and
// placed again on top it was in the chain twice, calling itself through the other forever (the game hung)
static int g_in[A_N];
static int g_on;
#define NEXT(t, i) ((t)g_next[i])

static D3DMATRIX g_game;          // the game's last perspective projection
static D3DMATRIX g_set;           // what was set for it (the corrected one, or the game's)
static int g_have;                // g_game holds one (the device's projection is perspective, from the game)
static float g_set_aspect;        // the viewport shape g_set was made for (0: the game's, unchanged)
static int g_rt_screen = 1;       // the render target is of the screen's shape, with a depth buffer
static double g_seen, g_fixed, g_asis, g_again, g_game_ratio, g_vp_ratio;

// --- at the source (2.41) ---
// Correcting the projection only as it reaches the device leaves the game's own copy as it was: the game places some
// things itself, by its copy (the lamps' glow, drawn as 2D sprites where it projects each lamp), so they stayed where
// the old shape put them, about 5% further out than the lamps (seen in Port Jeuno, 2026-11-29). So the game's
// perspective builder itself is given the screen's aspect: D3DX's right-handed PerspectiveFov, linked into
// FFXiMain.dll (__stdcall: out, fovy, aspect, zn, zf; _34 = -1). The game's camera builds its projection with it from
// fields of its own (aspect = 1 / (camera+0x2e8 * camera+0x2f0)) and keeps the result (camera+0x154): that copy is
// then right too. Its 6 calls are pointed at xiperf's, which passes the screen's aspect instead, except for an aspect
// of 1 (the shadows' square projection, fovy pi/16). Off points them back.
static const char kPersp[] =
    "55 8b ec 83 ec 10 d9 45 0c 8d 45 0c d8 0d ? ? ? ? 89 45 f4 8d 45 fc 89 45 f0 d9 5d f8 8b 45 f0 8b 55 f4 d9 45 f8 "
    "d9 fb d9 1a d9 18 d9 45 0c 8b 45 08 d8 75 fc c7 40 2c 00 00 80 bf";
uint8_t* xi_find(uint8_t* b, const char* pat);                        // util.c
int xi_write(void* at, const void* b, int n);
typedef D3DMATRIX*(__stdcall* Persp_t)(D3DMATRIX*, float, float, float, float);
#define AS_CALLS 16
static uint8_t* g_image;          // the game's image (FFXiMain.dll, or what xiperf_aspect_image set: the tests)
static Persp_t g_persp;           // its builder
static uint8_t* g_call[AS_CALLS]; // the calls to it, pointed at xiperf's
static int32_t g_call_rel[AS_CALLS];
static int g_ncall;
static float g_bb_aspect;         // the back buffer's width / height
static double g_built, g_built_fixed;
static D3DMATRIX* __stdcall as_persp(D3DMATRIX* out, float fovy, float aspect, float zn, float zf) {
    g_built++;
    if (g_on && g_bb_aspect > 0 && fabsf(aspect - 1.0f) > 0.01f && fabsf(aspect - g_bb_aspect) > 0.001f * g_bb_aspect) {
        aspect = g_bb_aspect; g_built_fixed++;
    }
    return g_persp(out, fovy, aspect, zn, zf);
}
// the builder found and its calls pointed at xiperf's (1), or put back (0)
static void Source(int on) {
    if (!on) {
        for (int i = 0; i < g_ncall; i++) xi_write(g_call[i] + 1, &g_call_rel[i], 4);
        g_ncall = 0;
        return;
    }
    if (g_ncall) return;
    if (!g_image) g_image = (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!g_image) return;
    uint8_t* fn = xi_find(g_image, kPersp);
    if (!fn) return;
    g_persp = (Persp_t)fn;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(g_image + *(const uint32_t*)(g_image + 0x3c));
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int s = 0; s < nt->FileHeader.NumberOfSections; s++) {
        if (!(sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE) || sec[s].Misc.VirtualSize < 5) continue;
        uint8_t *p = g_image + sec[s].VirtualAddress, *end = p + sec[s].Misc.VirtualSize - 5;
        for (; p <= end && g_ncall < AS_CALLS; p++) {
            if (*p != 0xE8 || p + 5 + *(int32_t*)(p + 1) != fn) continue;
            int32_t rel = (int32_t)((uint8_t*)as_persp - (p + 5));
            g_call_rel[g_ncall] = *(int32_t*)(p + 1);
            if (xi_write(p + 1, &rel, 4)) g_call[g_ncall++] = p;
        }
    }
}
// (for the tests: the image the builder is found in, instead of FFXiMain.dll)
EXPORT void xiperf_aspect_image(void* base) { g_image = (uint8_t*)base; }
EXPORT void* xiperf_aspect_builder(void) { return (void*)as_persp; }   // (the tests: what the calls are pointed at)

static int Perspective(const D3DMATRIX* m) { return m->_34 != 0.0f && m->_44 == 0.0f && m->_11 != 0.0f && m->_22 != 0.0f; }
static float AspectOf(IDirect3DSurface8* s) {
    D3DSURFACE_DESC d;
    return s && SUCCEEDED(IDirect3DSurface8_GetDesc(s, &d)) && d.Height ? (float)d.Width / (float)d.Height : 0.0f;
}
// whether the target now is of the screen's shape with a depth buffer bound (the back buffer's shape; the shadows'
// target has no depth buffer)
static void ReadScreen(IDirect3DDevice8* d) {
    IDirect3DSurface8 *bb = NULL, *rt = NULL, *z = NULL;
    IDirect3DDevice8_GetBackBuffer(d, 0, D3DBACKBUFFER_TYPE_MONO, &bb);
    IDirect3DDevice8_GetRenderTarget(d, &rt);
    if (FAILED(IDirect3DDevice8_GetDepthStencilSurface(d, &z))) z = NULL;
    float a = AspectOf(bb), b = AspectOf(rt);
    if (a > 0) g_bb_aspect = a;
    g_rt_screen = rt && z && a && b && (rt == bb || fabsf(a - b) < 0.01f * a);
    if (bb) IDirect3DSurface8_Release(bb);
    if (rt) IDirect3DSurface8_Release(rt);
    if (z) IDirect3DSurface8_Release(z);
}
// the projection for the viewport now: g_game, its m11 made m22 * height / width where it should be. *aspect: the
// viewport's shape it was made for, 0 when it is the game's as it was.
static D3DMATRIX Corrected(IDirect3DDevice8* d, float* aspect) {
    D3DMATRIX m = g_game;
    D3DVIEWPORT8 vp;
    *aspect = 0;
    if (!g_rt_screen || FAILED(IDirect3DDevice8_GetViewport(d, &vp)) || !vp.Width || !vp.Height) return m;
    float a = (float)vp.Width / (float)vp.Height;
    float want = g_game._22 / a;
    g_vp_ratio = a; g_game_ratio = g_game._22 / g_game._11;
    if (fabsf(want - g_game._11) <= 0.001f * fabsf(want)) return m;   // (the game's is right already)
    m._11 = g_game._11 < 0 ? -fabsf(want) : fabsf(want);
    *aspect = a;
    return m;
}

static HRESULT __stdcall as_setxf(IDirect3DDevice8* d, D3DTRANSFORMSTATETYPE t, const D3DMATRIX* m) {
    if (!g_on || t != D3DTS_PROJECTION || !m) return NEXT(SetXf_t, A_SETXF)(d, t, m);
    if (!Perspective(m)) { g_have = 0; return NEXT(SetXf_t, A_SETXF)(d, t, m); }
    g_seen++;
    g_game = *m; g_have = 1;
    g_set = Corrected(d, &g_set_aspect);
    if (g_set_aspect) g_fixed++; else g_asis++;
    return NEXT(SetXf_t, A_SETXF)(d, t, &g_set);
}
static HRESULT __stdcall as_getxf(IDirect3DDevice8* d, D3DTRANSFORMSTATETYPE t, D3DMATRIX* m) {
    HRESULT hr = NEXT(GetXf_t, A_GETXF)(d, t, m);
    // (the game's own back while the device holds what xiperf made of it)
    if (g_on && g_have && t == D3DTS_PROJECTION && m && SUCCEEDED(hr) && !memcmp(m, &g_set, sizeof *m)) *m = g_game;
    return hr;
}
// the viewport changed: the projection set again for its shape, when that changes what it should be
static void Again(IDirect3DDevice8* d) {
    if (!g_have) return;
    float a;
    D3DMATRIX m = Corrected(d, &a);
    if (a == g_set_aspect) return;
    g_set = m; g_set_aspect = a; g_again++;
    NEXT(SetXf_t, A_SETXF)(d, D3DTS_PROJECTION, &g_set);
}
static HRESULT __stdcall as_setvp(IDirect3DDevice8* d, const D3DVIEWPORT8* vp) {
    HRESULT hr = NEXT(SetVP_t, A_SETVP)(d, vp);
    if (g_on && SUCCEEDED(hr)) Again(d);
    return hr;
}
static HRESULT __stdcall as_setrt(IDirect3DDevice8* d, IDirect3DSurface8* rt, IDirect3DSurface8* z) {
    HRESULT hr = NEXT(SetRT_t, A_SETRT)(d, rt, z);
    if (g_on && SUCCEEDED(hr)) { ReadScreen(d); Again(d); }
    return hr;
}
static HRESULT __stdcall as_reset(IDirect3DDevice8* d, D3DPRESENT_PARAMETERS* pp) {
    HRESULT hr = NEXT(Reset_t, A_RESET)(d, pp);
    if (g_on) { g_have = 0; if (SUCCEEDED(hr)) ReadScreen(d); }   // (the device's projection is its default again)
    return hr;
}

// on 1 / off 0, for the game's device. Off sets the game's own projection back (if the device holds one xiperf made)
// and takes the hooks out of the chains where it can (else they stay, passing everything straight through).
// Returns 1, or 0 without a device.
EXPORT int xiperf_aspect(void* dev, int on) {
    IDirect3DDevice8* d = (IDirect3DDevice8*)dev;
    if (on) {
        if (g_on) return 1;
        if (!d) return 0;
        HMODULE self;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_aspect, &self);
        g_dvt = *(void***)d;
        g_slot[A_SETXF] = SLOT(SetTransform);    g_hook[A_SETXF] = (void*)as_setxf;
        g_slot[A_GETXF] = SLOT(GetTransform);    g_hook[A_GETXF] = (void*)as_getxf;
        g_slot[A_SETVP] = SLOT(SetViewport);     g_hook[A_SETVP] = (void*)as_setvp;
        g_slot[A_SETRT] = SLOT(SetRenderTarget); g_hook[A_SETRT] = (void*)as_setrt;
        g_slot[A_RESET] = SLOT(Reset);           g_hook[A_RESET] = (void*)as_reset;
        for (int i = 0; i < A_N; i++) {          // (a hook still in its chain from before stays where it is)
            if (!g_in[i] && xi_place(g_dvt, g_slot[i], g_hook[i], &g_next[i]) != 0) g_in[i] = 1;
            chain_register(g_hook[i], &g_next[i]);
        }
        ReadScreen(d);
        g_have = 0;
        g_on = 1;
        Source(1);                               // (the game's builder given the screen's aspect)
        return 1;
    }
    if (!g_on) return 1;
    g_on = 0;
    Source(0);
    if (d && g_have && g_set_aspect) {           // (the device holds a projection xiperf made: the game's back)
        D3DMATRIX cur;
        if (SUCCEEDED(NEXT(GetXf_t, A_GETXF)(d, D3DTS_PROJECTION, &cur)) && !memcmp(&cur, &g_set, sizeof cur))
            NEXT(SetXf_t, A_SETXF)(d, D3DTS_PROJECTION, &g_game);
    }
    g_have = 0;
    for (int i = 0; i < A_N; i++) if (g_in[i] && xi_leave(g_dvt, g_slot[i], g_hook[i], g_next[i])) g_in[i] = 0;
    return 1;
}
// out[0] on, [1] perspective projections the game set, [2] of them corrected, [3] passed as they were (right already,
// or a target not of the screen's shape), [4] set again after the viewport or target changed, [5] the game's last
// m22 / m11 (the shape it projected for), [6] the viewport's last width / height, [7] the game's builder's calls
// pointed at xiperf's (0: it was not found), [8] projections it built, [9] of them given the screen's aspect (pass at
// least 10 doubles)
EXPORT void xiperf_aspect_stats(double* out) {
    out[0] = g_on; out[1] = g_seen; out[2] = g_fixed; out[3] = g_asis; out[4] = g_again; out[5] = g_game_ratio; out[6] = g_vp_ratio;
    out[7] = g_ncall; out[8] = g_built; out[9] = g_built_fixed;
}
