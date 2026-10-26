// fastdxt: the game's light glare without waiting for the GPU.
//
// For each light it may draw a glare for (street lamps: Al Zahbi has fifty and more in view), FFXiMain (0x6c8b0)
// draws a 16x16 sample of the scene, copies it into a system-memory surface (CopyRects, 0x6c8fd), locks that
// straight away (LockRect, 0x6c91c) and counts its bright texels, then unlocks it (0x6c969). The lock waits for the GPU
// to finish everything queued before it: in Al Zahbi the game's thread spent about 60% of its time in that wait.
//
// The three calls go to fastdxt instead, each with the same arguments (stdcall, like the methods):
//   0x6c8f9  mov ecx,[eax]; push edx; push eax; call [ecx+70h]   ->  push edx; push eax; call fastdxt_glare_copy
//   0x6c918  mov edx,[edi]; push eax; push edi; call [edx+24h]   ->  push eax; push edi; call fastdxt_glare_lock
//   0x6c966  mov eax,[edi]; push edi; call [eax+28h]             ->  push edi; call fastdxt_glare_unlock
// glare_copy copies the sample into a surface of fastdxt's own (DXVK only queues that copy) and, for the game's
// surface, keeps that light's sample from GL_LAG frames before in memory of its own; glare_lock hands the game that
// memory, so the game's surface is not touched (and nothing waits). fastdxt's own surfaces are read GL_LAG frames
// later, when the GPU is long done with them. A glare's brightness follows a few frames late; nothing else changes.
// Lights are matched by their order in the frame. Until there is a sample for one, the game's own copy and lock are
// made, and waited for, as before.
#include <windows.h>
#include <d3d8.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define GL_LAG 3
#define GL_MAX 160
#define GL_SRV 256

typedef struct { uint32_t rva, n; uint8_t orig[8]; } Site;
static const Site kCopy = { 0x6c8f9, 7, { 0x8b, 0x08, 0x52, 0x50, 0xff, 0x51, 0x70 } };
static const Site kLock = { 0x6c918, 7, { 0x8b, 0x17, 0x50, 0x57, 0xff, 0x52, 0x24 } };
static const Site kUnlock = { 0x6c966, 6, { 0x8b, 0x07, 0x57, 0xff, 0x50, 0x28 } };
// more of the function's bytes, checked too (the rects' addresses at 0x6c8f5 and 0x6c914 are relocated: skipped)
static const uint8_t kBefore[16] = { 0x6a, 0x00, 0x52, 0x8b, 0x80, 0xbc, 0x0e, 0x00, 0x00, 0x8b, 0x54, 0x24, 0x14, 0x6a, 0x01, 0x68 };   // 0x6c8e5
static const uint8_t kRead[13] = { 0x85, 0xc0, 0x75, 0x4a, 0x8b, 0x4c, 0x24, 0x14, 0xc7, 0x44, 0x24, 0x0c, 0x08 };   // 0x6c91f

static IDirect3DSurface8* g_stage[GL_LAG + 1][GL_MAX];
static int g_n[GL_LAG + 1], g_slot, g_idx, g_last;
static uint8_t g_cache[GL_MAX][16 * 16 * 4];
static D3DFORMAT g_cfmt[GL_MAX];
// the game's surfaces given a sample: what glare_lock hands back for each
typedef struct { IDirect3DSurface8* s; int bpp, held; uint8_t d[16 * 16 * 4]; } Served;
static Served g_srv[GL_SRV];
static uint8_t* g_gbase;
static int g_on;
static double g_total, g_why_fmt;
static int g_why;                    // why the last call was passed on unchanged (0 none; see fastdxt_glare_copy)

static int Bpp(D3DFORMAT f) {
    if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) return 4;
    if (f == D3DFMT_R5G6B5 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A4R4G4B4) return 2;
    return 0;
}
static Served* Find(IDirect3DSurface8* s, int add) {
    unsigned h = ((uintptr_t)s >> 4) * 2654435761u % GL_SRV;
    for (int t = 0; t < GL_SRV; t++, h = (h + 1) % GL_SRV) {
        if (g_srv[h].s == s) return &g_srv[h];
        if (!g_srv[h].s) { if (!add) return NULL; g_srv[h].s = s; return &g_srv[h]; }
    }
    return NULL;
}

// In place of IDirect3DDevice8::CopyRects at 0x6c8fd.
EXPORT HRESULT __stdcall fastdxt_glare_copy(IDirect3DDevice8* dev, IDirect3DSurface8* src, const RECT* r, UINT n, IDirect3DSurface8* dst, const POINT* pt) {
    D3DSURFACE_DESC sd = { 0 }, dd = { 0 };
    int bpp = 0;
    Served* sv = dst ? Find(dst, 0) : NULL;
    if (sv) sv->held = 0;                            // (a copy into it: the game's own data again, unless served below)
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
    if (g_cfmt[i] != dd.Format || !(sv = Find(dst, 1)))
        return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt);   // no sample yet: the game's own copy
    memcpy(sv->d, g_cache[i], 16 * 16 * bpp);
    sv->bpp = bpp; sv->held = 1;
    return D3D_OK;
}
// In place of IDirect3DSurface8::LockRect at 0x6c91c: a surface given a sample hands back fastdxt's copy of it.
EXPORT HRESULT __stdcall fastdxt_glare_lock(IDirect3DSurface8* s, D3DLOCKED_RECT* lr, const RECT* r, DWORD flags) {
    Served* sv = s ? Find(s, 0) : NULL;
    if (!sv || !sv->held || !lr || (r && (r->left || r->top || r->right > 16 || r->bottom > 16))) return IDirect3DSurface8_LockRect(s, lr, r, flags);
    lr->Pitch = 16 * sv->bpp;
    lr->pBits = sv->d + (r ? r->top * lr->Pitch + r->left * sv->bpp : 0);
    return D3D_OK;
}
// In place of IDirect3DSurface8::UnlockRect at 0x6c969.
EXPORT HRESULT __stdcall fastdxt_glare_unlock(IDirect3DSurface8* s) {
    Served* sv = s ? Find(s, 0) : NULL;
    return sv && sv->held ? D3D_OK : IDirect3DSurface8_UnlockRect(s);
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
// the call's pushes kept, the vtable load dropped, the indirect call made a direct one to fn
static void PatchCall(uint8_t* b, const Site* s, void* fn) {
    uint8_t c[8];
    int pushes = s->n - 2 - 3;                          // (2: mov reg,[obj]; 3: call [reg+x])
    memcpy(c, s->orig + 2, pushes);
    c[pushes] = 0xE8;
    int32_t rel = (int32_t)((uint8_t*)fn - (b + s->rva + s->n));
    memcpy(c + pushes + 1, &rel, 4);
    Patch(b + s->rva, c, s->n);
}

// on 1 / off 0. Returns 1 done, 0 not this FFXiMain build (nothing changed). Called on the game thread, the only
// one that runs this function of the game's, so no thread is inside the bytes while they change.
EXPORT int fastdxt_glare(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_gbase) {
            Patch(g_gbase + kCopy.rva, kCopy.orig, kCopy.n);
            Patch(g_gbase + kLock.rva, kLock.orig, kLock.n);
            Patch(g_gbase + kUnlock.rva, kUnlock.orig, kUnlock.n);
        }
        g_on = 0;
        memset(g_cfmt, 0, sizeof g_cfmt);
        for (int i = 0; i < GL_SRV; i++) g_srv[i].held = 0;
        return 1;
    }
    if (g_on) return 1;
    if (!b || memcmp(b + 0x6c8e5, kBefore, 16) || memcmp(b + kCopy.rva, kCopy.orig, kCopy.n) || memcmp(b + kLock.rva, kLock.orig, kLock.n) ||
        memcmp(b + 0x6c91f, kRead, 13) || memcmp(b + kUnlock.rva, kUnlock.orig, kUnlock.n)) return 0;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&fastdxt_glare, &self);
    g_gbase = b; g_idx = 0;
    memset(g_srv, 0, sizeof g_srv);
    PatchCall(b, &kCopy, (void*)fastdxt_glare_copy);
    PatchCall(b, &kLock, (void*)fastdxt_glare_lock);
    PatchCall(b, &kUnlock, (void*)fastdxt_glare_unlock);
    g_on = 1;
    return 1;
}
// out[0] on, out[1] samples last frame, out[2] samples in all, out[3] why the last one passed on was (0 none),
// out[4] its formats (source * 1000 + destination) (pass at least 5 doubles)
EXPORT void fastdxt_glare_stats(double* out) { out[0] = g_on; out[1] = g_last; out[2] = g_total; out[3] = g_why; out[4] = g_why_fmt; }
