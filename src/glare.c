// fastdxt: the game's light glare without waiting for the GPU.
//
// For each light it may draw a glare for (street lamps: Al Zahbi has fifty and more in view), FFXiMain (0x6c8b0)
// draws a 16x16 sample of the scene, copies it into a system-memory surface (CopyRects, 0x6c8fd) and locks that
// straight away (0x6c91c) to sum its brightness. Each lock waits for the GPU to finish everything queued before it:
// in Al Zahbi the game's thread spent about 60% of its time in that wait (/fastdxt profile).
//
// The CopyRects call (mov ecx,[eax]; push edx; push eax; call [ecx+70h], 7 bytes) becomes push edx; push eax;
// call glare_copy: the same arguments, stdcall like the method. glare_copy copies the sample into a surface of its
// own instead and writes into the game's surface, by the CPU, that light's sample from GL_LAG frames before, so the
// game's lock does not wait; its own surfaces are read GL_LAG frames later, when the GPU is long done with them.
// A glare's brightness follows a few frames late; nothing else changes. Lights are matched by their order in the
// frame. Until there is a sample for one, the game's own copy is made (and waited for) as before.
#include <windows.h>
#include <d3d8.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define GL_RVA 0x6c8f9
#define GL_LAG 3
#define GL_MAX 160

// the bytes around the call (the rect's address at 0x6c8f5 is relocated, so not compared)
static const uint8_t kBefore[16] = { 0x6a, 0x00, 0x52, 0x8b, 0x80, 0xbc, 0x0e, 0x00, 0x00, 0x8b, 0x54, 0x24, 0x14, 0x6a, 0x01, 0x68 };
static const uint8_t kSite[11] = { 0x8b, 0x08, 0x52, 0x50, 0xff, 0x51, 0x70, 0x8b, 0x44, 0x24, 0x0c };

static IDirect3DSurface8* g_stage[GL_LAG + 1][GL_MAX];
static int g_n[GL_LAG + 1], g_slot, g_idx, g_last;
static uint8_t g_cache[GL_MAX][16 * 16 * 4];
static D3DFORMAT g_cfmt[GL_MAX];
static uint8_t* g_gbase;
static int g_on;
static double g_total, g_why_fmt;
static int g_why;                    // why the last call was passed on unchanged (0 none; see fastdxt_glare_copy)

static int Bpp(D3DFORMAT f) {
    if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) return 4;
    if (f == D3DFMT_R5G6B5 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A4R4G4B4) return 2;
    return 0;
}

// Called by the game in place of IDirect3DDevice8::CopyRects at 0x6c8fd.
EXPORT HRESULT __stdcall fastdxt_glare_copy(IDirect3DDevice8* dev, IDirect3DSurface8* src, const RECT* r, UINT n, IDirect3DSurface8* dst, const POINT* pt) {
    D3DSURFACE_DESC sd = { 0 }, dd = { 0 };
    int bpp = 0;
    int why = !g_on ? 1 : (n != 1 || !r || pt || !src || !dst) ? 2 : (r->left || r->top || r->right != 16 || r->bottom != 16) ? 3 :
              (FAILED(IDirect3DSurface8_GetDesc(src, &sd)) || FAILED(IDirect3DSurface8_GetDesc(dst, &dd))) ? 4 :
              (dd.Width != 16 || dd.Height != 16) ? 5 : dd.Format != sd.Format ? 6 : !(bpp = Bpp(dd.Format)) ? 7 : g_idx >= GL_MAX ? 8 : 0;
    if (why) { g_why = why; g_why_fmt = (double)sd.Format * 1000 + dd.Format; return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt); }
    int i = g_idx++;
    g_total++;
    IDirect3DSurface8** st = &g_stage[g_slot][i];
    D3DSURFACE_DESC td;
    if (*st && (FAILED(IDirect3DSurface8_GetDesc(*st, &td)) || td.Format != dd.Format)) { IDirect3DSurface8_Release(*st); *st = NULL; }
    if (!*st && FAILED(IDirect3DDevice8_CreateImageSurface(dev, 16, 16, dd.Format, st))) *st = NULL;
    if (*st && SUCCEEDED(IDirect3DDevice8_CopyRects(dev, src, r, 1, *st, NULL))) g_n[g_slot] = i + 1;
    if (g_cfmt[i] != dd.Format) return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt);   // no sample yet
    D3DLOCKED_RECT lr;
    if (FAILED(IDirect3DSurface8_LockRect(dst, &lr, NULL, 0))) return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt);
    for (int y = 0; y < 16; y++) memcpy((uint8_t*)lr.pBits + y * lr.Pitch, g_cache[i] + y * 16 * bpp, 16 * bpp);
    IDirect3DSurface8_UnlockRect(dst);
    return D3D_OK;
}

// Each frame (game thread): the samples copied GL_LAG frames ago into the cache; their surfaces reused for this one's.
void glare_frame(void) {
    if (!g_on) return;
    g_last = g_idx;
    int k = (g_slot + 1) % (GL_LAG + 1);
    for (int i = 0; i < g_n[k]; i++) {
        IDirect3DSurface8* st = g_stage[k][i];
        D3DSURFACE_DESC d;
        D3DLOCKED_RECT lr;
        g_cfmt[i] = 0;
        if (!st || FAILED(IDirect3DSurface8_GetDesc(st, &d)) || FAILED(IDirect3DSurface8_LockRect(st, &lr, NULL, D3DLOCK_READONLY))) continue;
        int bpp = Bpp(d.Format);
        for (int y = 0; y < 16; y++) memcpy(g_cache[i] + y * 16 * bpp, (const uint8_t*)lr.pBits + y * lr.Pitch, 16 * bpp);
        IDirect3DSurface8_UnlockRect(st);
        g_cfmt[i] = d.Format;
    }
    g_n[k] = 0; g_slot = k; g_idx = 0;
}

static void Patch(uint8_t* at, const uint8_t* b, int n) {
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, b, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
}

// on 1 / off 0. Returns 1 done, 0 not this FFXiMain build (nothing changed). The 7 bytes are written in one go
// while the game thread (the only caller) is the one calling this, so no thread is inside them.
EXPORT int fastdxt_glare(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_gbase) Patch(g_gbase + GL_RVA, kSite, 7);
        g_on = 0;
        memset(g_cfmt, 0, sizeof g_cfmt);
        return 1;
    }
    if (g_on) return 1;
    if (!b || memcmp(b + GL_RVA - 20, kBefore, 16) != 0 || memcmp(b + GL_RVA, kSite, 11) != 0) return 0;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&fastdxt_glare, &self);
    uint8_t c[7] = { 0x52, 0x50, 0xE8 };
    int32_t rel = (int32_t)((uint8_t*)fastdxt_glare_copy - (b + GL_RVA + 7));
    memcpy(c + 3, &rel, 4);
    g_gbase = b; g_idx = 0;
    Patch(b + GL_RVA, c, 7);
    g_on = 1;
    return 1;
}
// out[0] on, out[1] samples last frame, out[2] samples in all, out[3] why the last one passed on was (0 none),
// out[4] its formats (source * 1000 + destination) (pass at least 5 doubles)
EXPORT void fastdxt_glare_stats(double* out) { out[0] = g_on; out[1] = g_last; out[2] = g_total; out[3] = g_why; out[4] = g_why_fmt; }
