// xiperf.dll - performance fixes for FFXI's main thread, loaded by the Ashita addon
// addons/xiperf (LuaJIT FFI). Each fix is a byte-checked change to the game's own code or a hook on top of
// Direct3D's, made and undone on the game thread; each file is one fix:
//   xiperf.c    the faster DXT encoder and bump maps, no compression, the stall sampler (this file)
//   texpool.c   textures reused instead of made anew        glare.c     the light glare without waiting
//   vblock.c    the model vertex buffer without waiting     sse.c       the game's SSE skinning on AMD CPUs
//   netcache.c  the network adapters' table from a copy     profile.c   /xiperf profile
//   chain.c     leaving vtable chains cleanly               util.c      shared helpers
//
// This file. The software DXT (S3TC) block encoder FFXI's statically linked D3DX8 runs on its main thread
// whenever a texture loads (FFXiMain 0x2f2700-0x2f3800: x87 floats, error-diffusion dithering; 500-700 ms freezes
// in Jeuno) is replaced: the three per-format block encoders D3DX calls through its codec object jump here:
//   0x2f379c  DXT1 encode(out, in)   (in = 16 texels of RGBA floats; alpha < 0.5 = transparent)
//   0x2f37b4  DXT3 encode(out, in)   (DXT2's premultiplying wrapper calls this one)
//   0x2f38c8  DXT5 encode(out, in)   (DXT4's wrapper calls this one)
// Each returns 0 (S_OK). Same block format and memory use as before; only the encoder changes:
// principal-axis endpoints refined by least squares, nearest-palette indices, no dithering.
// Own implementation (written for this project; no third-party code). Also here: the bump-map generator
// (0x1e0a0) replaced by an exact faster copy, the switch that turns texture compression off, and the stall sampler.
//
// Exports (cdecl), from this file: xiperf_install(base) 1 = patched, 0 = not this FFXiMain build (nothing
// changed), -1 = could not write; xiperf_uninstall(); xiperf_uncompressed(base, on); xiperf_stats(double[13]);
// xiperf_frame() (at every Present); xiperf_sampler_start(log, ms), xiperf_sampler_stop(), xiperf_long_frames();
// xiperf_encode(fmt, out, in) for tests. The others: xiperf_glare*, xiperf_texpool*, xiperf_vb*, xiperf_sse*,
// xiperf_net*, xiperf_profile*, xiperf_thread_ms, xi_chain_next/xi_chain_relink (each in its file).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <tlhelp32.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)
#ifndef XN_ROUNDS
#define XN_ROUNDS 1   // least-squares refinement rounds per colour block (2: +1-2% quality, -15% speed)
#endif

// ---- encoder ----
static int To8(float f) {
    if (!(f > 0.0f)) return 0;           // also NaN
    if (f >= 1.0f) return 255;
    return (int)(f * 255.0f + 0.5f);
}
static int Q5(int v) { return (v * 31 + 127) / 255; }
static int Q6(int v) { return (v * 63 + 127) / 255; }
static uint16_t Pack565(const float* c) {   // c in 0..255 (float), rounded per channel
    int r = (int)(c[0] + 0.5f), g = (int)(c[1] + 0.5f), b = (int)(c[2] + 0.5f);
    r = r < 0 ? 0 : r > 255 ? 255 : r; g = g < 0 ? 0 : g > 255 ? 255 : g; b = b < 0 ? 0 : b > 255 ? 255 : b;
    return (uint16_t)((Q5(r) << 11) | (Q6(g) << 5) | Q5(b));
}
static void Unpack565(uint16_t c, int* o) {
    int r = c >> 11, g = (c >> 5) & 63, b = c & 31;
    o[0] = (r << 3) | (r >> 2); o[1] = (g << 2) | (g >> 4); o[2] = (b << 3) | (b >> 2);
}
// The decoder's palette for two packed endpoints. mode4: c0 > c1 rules are applied by the caller.
static void Palette(uint16_t c0, uint16_t c1, int four, int pal[4][3]) {
    Unpack565(c0, pal[0]); Unpack565(c1, pal[1]);
    for (int k = 0; k < 3; k++) {
        if (four) {
            pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3;
            pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3;
        } else {
            pal[2][k] = (pal[0][k] + pal[1][k]) / 2;
            pal[3][k] = 0;
        }
    }
}
// Indices for the opaque texels (use[i]) against a palette of `count` entries; returns the error.
static int Assign(const int px[16][3], const uint8_t* use, int pal[4][3], int count, uint8_t* idx) {
    int err = 0;
    for (int i = 0; i < 16; i++) {
        if (!use[i]) { idx[i] = 3; continue; }
        int best = 0x7fffffff, bi = 0;
        for (int j = 0; j < count; j++) {
            int dr = px[i][0] - pal[j][0], dg = px[i][1] - pal[j][1], db = px[i][2] - pal[j][2];
            int d = dr * dr + dg * dg + db * db;
            if (d < best) { best = d; bi = j; }
        }
        idx[i] = (uint8_t)bi;
        err += best;
    }
    return err;
}
// Endpoint weights per index: 4-colour 0,1,2,3 -> 1, 0, 2/3, 1/3; 3-colour 0,1,2 -> 1, 0, 1/2.
static int Refine(const int px[16][3], const uint8_t* use, const uint8_t* idx, int four, float e0[3], float e1[3]) {
    static const float w4[4] = { 1.0f, 0.0f, 2.0f / 3.0f, 1.0f / 3.0f }, w3[4] = { 1.0f, 0.0f, 0.5f, 0.0f };
    float aa = 0, ab = 0, bb = 0, ax[3] = { 0 }, bx[3] = { 0 };
    for (int i = 0; i < 16; i++) {
        if (!use[i]) continue;
        float a = four ? w4[idx[i]] : w3[idx[i]], b = 1.0f - a;
        aa += a * a; ab += a * b; bb += b * b;
        for (int k = 0; k < 3; k++) { ax[k] += a * px[i][k]; bx[k] += b * px[i][k]; }
    }
    float det = aa * bb - ab * ab;
    if (det < 1e-6f && det > -1e-6f) return 0;
    float inv = 1.0f / det;
    for (int k = 0; k < 3; k++) {
        e0[k] = (ax[k] * bb - bx[k] * ab) * inv;
        e1[k] = (bx[k] * aa - ax[k] * ab) * inv;
    }
    return 1;
}
static void EmitColor(uint8_t* out, uint16_t c0, uint16_t c1, const uint8_t* idx) {
    uint32_t bits = 0;
    for (int i = 0; i < 16; i++) bits |= (uint32_t)(idx[i] & 3) << (2 * i);
    out[0] = (uint8_t)c0; out[1] = (uint8_t)(c0 >> 8); out[2] = (uint8_t)c1; out[3] = (uint8_t)(c1 >> 8);
    out[4] = (uint8_t)bits; out[5] = (uint8_t)(bits >> 8); out[6] = (uint8_t)(bits >> 16); out[7] = (uint8_t)(bits >> 24);
}
// Encodes endpoints e0/e1 (0..255 floats) in the given mode; fixes endpoint order for that mode.
static int Try(const int px[16][3], const uint8_t* use, const float* e0, const float* e1, int four,
               uint16_t* oc0, uint16_t* oc1, uint8_t* oidx) {
    uint16_t c0 = Pack565(e0), c1 = Pack565(e1);
    if (four ? (c0 < c1) : (c0 > c1)) { uint16_t t = c0; c0 = c1; c1 = t; }
    int pal[4][3];
    int fourNow = four && c0 != c1;   // equal endpoints decode as 3-colour: only the endpoint colour is used
    Palette(c0, c1, fourNow, pal);
    int err = Assign(px, use, pal, fourNow ? 4 : 3, oidx);
    *oc0 = c0; *oc1 = c1;
    return err;
}
// One flat colour: the best pair of 5- or 6-bit endpoints whose 2/3 : 1/3 mix (palette entry 2)
// lands nearest each channel value, found once per channel width.
static uint8_t g_one5[256][2], g_one6[256][2];
static volatile LONG g_oneReady = 0;
static void BuildOneTables(void) {
    for (int bits = 5; bits <= 6; bits++) {
        int levels = 1 << bits;
        for (int v = 0; v < 256; v++) {
            int best = 1 << 30, b0 = 0, b1 = 0;
            for (int a = 0; a < levels; a++)
                for (int b = 0; b < levels; b++) {
                    int ea = bits == 5 ? (a << 3) | (a >> 2) : (a << 2) | (a >> 4);
                    int eb = bits == 5 ? (b << 3) | (b >> 2) : (b << 2) | (b >> 4);
                    int m = (2 * ea + eb) / 3, d = m - v;
                    d = d < 0 ? -d : d;
                    if (d < best) { best = d; b0 = a; b1 = b; }
                }
            uint8_t* t = bits == 5 ? g_one5[v] : g_one6[v];
            t[0] = (uint8_t)b0; t[1] = (uint8_t)b1;
        }
    }
    InterlockedExchange(&g_oneReady, 1);
}
static int FlatBlock(uint8_t* out, const int px[16][3], const uint8_t* use, int four) {
    int first = -1;
    for (int i = 0; i < 16; i++) {
        if (!use[i]) continue;
        if (first < 0) first = i;
        else if (px[i][0] != px[first][0] || px[i][1] != px[first][1] || px[i][2] != px[first][2]) return 0;
    }
    if (first < 0 || !four) return 0;   // 3-colour blocks keep the general path
    if (!g_oneReady) BuildOneTables();
    const int* c = px[first];
    uint16_t c0 = (uint16_t)((g_one5[c[0]][0] << 11) | (g_one6[c[1]][0] << 5) | g_one5[c[2]][0]);
    uint16_t c1 = (uint16_t)((g_one5[c[0]][1] << 11) | (g_one6[c[1]][1] << 5) | g_one5[c[2]][1]);
    uint8_t idx[16];
    int pick = 2;
    if (c0 < c1) { uint16_t t = c0; c0 = c1; c1 = t; pick = 3; }   // keep 4-colour order: the 2/3 entry is now index 3
    if (c0 == c1) pick = 0;
    for (int i = 0; i < 16; i++) idx[i] = (uint8_t)pick;
    EmitColor(out, c0, c1, idx);
    return 1;
}

static void ColorBlock(uint8_t* out, const int px[16][3], const uint8_t* use, int four) {
    int n = 0;
    float mean[3] = { 0, 0, 0 };
    for (int i = 0; i < 16; i++) if (use[i]) { n++; for (int k = 0; k < 3; k++) mean[k] += (float)px[i][k]; }
    uint8_t idx[16];
    if (n == 0) {   // all transparent
        for (int i = 0; i < 16; i++) idx[i] = 3;
        EmitColor(out, 0x0000, 0xFFFF, idx);
        return;
    }
    if (FlatBlock(out, px, use, four)) return;
    for (int k = 0; k < 3; k++) mean[k] /= (float)n;
    // principal axis by power iteration on the covariance
    float cov[6] = { 0 };
    for (int i = 0; i < 16; i++) {
        if (!use[i]) continue;
        float r = px[i][0] - mean[0], g = px[i][1] - mean[1], b = px[i][2] - mean[2];
        cov[0] += r * r; cov[1] += r * g; cov[2] += r * b; cov[3] += g * g; cov[4] += g * b; cov[5] += b * b;
    }
    float ax[3] = { 0.9f, 1.0f, 0.7f };
    for (int it = 0; it < 8; it++) {
        float x = cov[0] * ax[0] + cov[1] * ax[1] + cov[2] * ax[2];
        float y = cov[1] * ax[0] + cov[3] * ax[1] + cov[4] * ax[2];
        float z = cov[2] * ax[0] + cov[4] * ax[1] + cov[5] * ax[2];
        float m = x * x + y * y + z * z;
        if (m < 1e-12f) break;
        float s = 1.0f / __builtin_sqrtf(m);
        ax[0] = x * s; ax[1] = y * s; ax[2] = z * s;
    }
    float lo = 1e30f, hi = -1e30f;
    int ilo = 0, ihi = 0;
    for (int i = 0; i < 16; i++) {
        if (!use[i]) continue;
        float d = (px[i][0] - mean[0]) * ax[0] + (px[i][1] - mean[1]) * ax[1] + (px[i][2] - mean[2]) * ax[2];
        if (d < lo) { lo = d; ilo = i; }
        if (d > hi) { hi = d; ihi = i; }
    }
    float e0[3], e1[3];
    for (int k = 0; k < 3; k++) { e0[k] = (float)px[ihi][k]; e1[k] = (float)px[ilo][k]; }
    uint16_t bc0, bc1;
    uint8_t bidx[16];
    int best = Try(px, use, e0, e1, four, &bc0, &bc1, bidx);
    // least-squares refinement of the endpoints for the chosen indices (XN_ROUNDS rounds)
    for (int round = 0; round < XN_ROUNDS && best > 16 * 3 * 4; round++) {   // blocks already within ~2 levels per channel keep their fit
        uint16_t c0, c1;
        uint8_t tidx[16];
        // indices in the frame of the current best endpoints, mapped to "weight of e0"
        int fourNow = four && bc0 != bc1;
        float r0[3], r1[3];
        if (!Refine(px, use, bidx, fourNow, r0, r1)) break;
        int err = Try(px, use, r0, r1, four, &c0, &c1, tidx);
        if (err >= best) break;
        best = err; bc0 = c0; bc1 = c1; memcpy(bidx, tidx, 16);
    }
    if (four && bc0 == bc1) for (int i = 0; i < 16; i++) bidx[i] = 0;
    EmitColor(out, bc0, bc1, bidx);
}

static void Load(const float* in, int px[16][3], int alpha[16]) {
    for (int i = 0; i < 16; i++) {
        px[i][0] = To8(in[4 * i + 0]); px[i][1] = To8(in[4 * i + 1]); px[i][2] = To8(in[4 * i + 2]);
        if (alpha) alpha[i] = To8(in[4 * i + 3]);
    }
}

static volatile LONG64 g_blocks[3], g_ticks;

static void Dxt1(uint8_t* out, const float* in) {
    int px[16][3];
    uint8_t use[16];
    int transparent = 0;
    Load(in, px, 0);
    for (int i = 0; i < 16; i++) { use[i] = !(in[4 * i + 3] < 0.5f); transparent += !use[i]; }
    ColorBlock(out, px, use, transparent == 0);
}
static void Dxt3(uint8_t* out, const float* in) {
    int px[16][3];
    static const uint8_t all[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    for (int i = 0; i < 8; i++) {
        float a0 = in[4 * (2 * i) + 3], a1 = in[4 * (2 * i + 1) + 3];
        int q0 = !(a0 > 0.0f) ? 0 : a0 >= 1.0f ? 15 : (int)(a0 * 15.0f + 0.5f);
        int q1 = !(a1 > 0.0f) ? 0 : a1 >= 1.0f ? 15 : (int)(a1 * 15.0f + 0.5f);
        out[i] = (uint8_t)(q0 | (q1 << 4));
    }
    Load(in, px, 0);
    ColorBlock(out + 8, px, all, 1);
}
static void Dxt5(uint8_t* out, const float* in) {
    int px[16][3], a[16];
    static const uint8_t all[16] = { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 };
    Load(in, px, a);
    int amax = 0, amin = 255;
    for (int i = 0; i < 16; i++) { if (a[i] > amax) amax = a[i]; if (a[i] < amin) amin = a[i]; }
    uint64_t bits = 0;
    int e0 = amax, e1 = amin;
    if (amax != amin) {
        // 8-value mode (a0 > a1) around the extremes, endpoints nudged inward by up to 3 for the
        // lowest error; and 6-value mode (a0 <= a1, plus exact 0 and 255) when the block has those.
        int bestErr = 1 << 30;
        const int reach = amax - amin > 8 ? 2 : 0;   // narrow ranges: the extremes are already best
        for (int d0 = 0; d0 <= reach; d0++)
            for (int d1 = 0; d1 <= reach; d1++) {
                int h = amax - d0, l = amin + d1;
                if (h <= l) continue;
                int pal[8], err = 0;
                uint64_t b = 0;
                pal[0] = h; pal[1] = l;
                for (int j = 1; j <= 6; j++) pal[j + 1] = ((7 - j) * h + j * l) / 7;
                // ramp position 0..7 from h to l (entry 0 = h, 7 = l, k in 1..6 = palette index k+1);
                // the decoder's integer rounding can move the nearest entry by one, so check both sides
                static const uint8_t rampIdx[8] = { 0, 2, 3, 4, 5, 6, 7, 1 };
                const int span = h - l;
                for (int i = 0; i < 16 && err < bestErr; i++) {
                    int v = a[i] < l ? l : a[i] > h ? h : a[i];
                    int t = ((h - v) * 7 + span / 2) / span;
                    int best = 1 << 30, bi = 0;
                    for (int u = t - 1; u <= t + 1; u++) {
                        if (u < 0 || u > 7) continue;
                        int d = a[i] - pal[rampIdx[u]];
                        d *= d;
                        if (d < best) { best = d; bi = rampIdx[u]; }
                    }
                    err += best;
                    b |= (uint64_t)bi << (3 * i);
                }
                if (err < bestErr) { bestErr = err; bits = b; e0 = h; e1 = l; }
            }
        int lo = 255, hi = 0, extremes = 0;
        for (int i = 0; i < 16; i++) {
            if (a[i] == 0 || a[i] == 255) { extremes = 1; continue; }
            if (a[i] < lo) lo = a[i];
            if (a[i] > hi) hi = a[i];
        }
        if (extremes) {
            if (lo > hi) { lo = 0; hi = 255; }
            int pal[8], err = 0;
            uint64_t b = 0;
            pal[0] = lo; pal[1] = hi;
            for (int j = 1; j <= 4; j++) pal[j + 1] = ((5 - j) * lo + j * hi) / 5;
            pal[6] = 0; pal[7] = 255;
            for (int i = 0; i < 16; i++) {
                int best = 1 << 30, bi = 0;
                for (int j = 0; j < 8; j++) { int d = a[i] - pal[j]; d *= d; if (d < best) { best = d; bi = j; } }
                err += best;
                b |= (uint64_t)bi << (3 * i);
            }
            if (err < bestErr) { bits = b; e0 = lo; e1 = hi; }
        }
    }
    out[0] = (uint8_t)e0; out[1] = (uint8_t)e1;
    for (int k = 0; k < 6; k++) out[2 + k] = (uint8_t)(bits >> (8 * k));
    ColorBlock(out + 8, px, all, 1);
}

static LONG64 Tick() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static int __cdecl Enc1(uint8_t* out, const float* in) { LONG64 t = Tick(); Dxt1(out, in); InterlockedAdd64(&g_ticks, Tick() - t); InterlockedIncrement64(&g_blocks[0]); return 0; }
static int __cdecl Enc3(uint8_t* out, const float* in) { LONG64 t = Tick(); Dxt3(out, in); InterlockedAdd64(&g_ticks, Tick() - t); InterlockedIncrement64(&g_blocks[1]); return 0; }
static int __cdecl Enc5(uint8_t* out, const float* in) { LONG64 t = Tick(); Dxt5(out, in); InterlockedAdd64(&g_ticks, Tick() - t); InterlockedIncrement64(&g_blocks[2]); return 0; }

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID reserved) {
    (void)inst; (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) BuildOneTables();   // ~1 ms, so no block pays for it
    return TRUE;
}

EXPORT int xiperf_encode(int fmt, uint8_t* out, const float* in) {
    if (fmt == 1) Dxt1(out, in); else if (fmt == 3) Dxt3(out, in); else if (fmt == 5) Dxt5(out, in); else return -1;
    return 0;
}

// ---- bump maps ----
// FFXiMain 0x1e0a0 (thiscall, ret 8; this+0x34/+0x36 = width/height, arg1+0x20 = 8-bit heights, arg2 =
// the locked texture: pitch, bits) turns a height map into a normal map when a texture is flagged so
// (0x39f14). Per texel, with rows and columns wrapping (masks W-1 and W*H-1, as the game does):
//   gy = 2(up - down) + up-left + up-right - down-left - down-right
//   gx = 2(left - right) + up-left + down-left - up-right - down-right
//   s  = 127 / sqrt(gx^2 + gy^2 + 255^2)
//   texel = (trunc(gy s) + 128) << 16 | (trunc(gx s) + 128) << 8 | (128 - trunc(-255 s))
// The game does this in x87 with three calls of the CRT's __ftol per texel (each saves and reloads the
// FPU control word). Direct3D runs the x87 in single precision, and SSE single-precision arithmetic
// rounds identically, so this gives the same texels bit for bit (checked against the game's code).
static volatile LONG64 g_bumpTexels = 0, g_bumpTicks = 0;
static void __attribute__((thiscall)) BumpFast(const uint8_t* self, const uint8_t* desc, const uint32_t* rect) {
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    const uint32_t W = (uint32_t)(int32_t)*(const int16_t*)(self + 0x34), H = (uint32_t)(int32_t)*(const int16_t*)(self + 0x36);
    const uint8_t* src = *(const uint8_t* const*)(desc + 0x20);
    uint32_t* dst = (uint32_t*)(uintptr_t)rect[1];
    const uint32_t mask = W * H - 1, xmask = W - 1;
    uint32_t rowOff = 0;
    for (uint32_t r = 0; r < H; r++, rowOff += W) {
        const uint8_t* up = src + ((rowOff - W) & mask);
        const uint8_t* down = src + ((rowOff + W) & mask);
        const uint8_t* cur = src + rowOff;
        for (uint32_t x = 0; x < W; x++) {
            const uint32_t xm = (x - 1) & xmask, xp = (x + 1) & xmask;
            const int32_t gy = 2 * ((int32_t)up[x] - (int32_t)down[x]) - down[xp] - down[xm] + up[xp] + up[xm];
            const int32_t gx = 2 * ((int32_t)cur[xm] - (int32_t)cur[xp]) - up[xp] - down[xp] + up[xm] + down[xm];
            const float s = 127.0f / __builtin_sqrtf((float)(gx * gx + gy * gy + 0xfe01));
            const uint32_t rr = (uint32_t)((int32_t)((float)gy * s) + 0x80);
            const uint32_t gg = (uint32_t)((int32_t)((float)gx * s) + 0x80);
            const uint32_t bb = (uint32_t)(0x80 - (int32_t)(s * -255.0f));
            *dst++ = (((rr << 8) | gg) << 8) | bb;
        }
    }
    QueryPerformanceCounter(&t1);
    InterlockedAdd64(&g_bumpTexels, (LONG64)W * H);
    InterlockedAdd64(&g_bumpTicks, t1.QuadPart - t0.QuadPart);
}

// ---- patching FFXiMain ----
// Each replaced function, found by its first 24 bytes (in FFXiMain.dll 2026-10-05 at 0x2f379c, 0x2f37b4, 0x2f38c8 and
// 0x1e0a0; "?": a call out of it, which moves with the code). orig: its first 5 bytes, put back when off.
#define XN_SITES 4
static const struct { const char* pat; uint8_t orig[5]; void* fn; } kSites[XN_SITES] = {
    { "8b 44 24 08 6a 01 ff 74 24 08 e8 ? ? ? ? 85 c0 59 59 7c 02 33 c0 c3", { 0x8b, 0x44, 0x24, 0x08, 0x6a }, (void*)&Enc1 },
    { "55 8b ec 83 ec 50 53 8b 5d 08 56 57 6a 10 33 d2 59 33 c0 8d 7d b0 89 13", { 0x55, 0x8b, 0xec, 0x83, 0xec }, (void*)&Enc3 },
    { "55 8d 6c 24 90 81 ec a0 00 00 00 53 8b 5d 7c 56 57 83 c3 0c 8b 03 89 45", { 0x55, 0x8d, 0x6c, 0x24, 0x90 }, (void*)&Enc5 },
    { "83 ec 44 0f bf 41 34 8b 54 24 4c 55 57 89 44 24 38 0f bf 79 36 8b 4c 24", { 0x83, 0xec, 0x44, 0x0f, 0xbf }, (void*)&BumpFast },
};
// the bump generator's two constants (-255 and 127, which BumpFast assumes), through the instructions that read them
static const char* kBumpK[2] = { "d8 0d ? ? ? ? 8b f8 81 c7 80 00 00 00", "d8 3d ? ? ? ? db 44 24 3c d8 c9 e8" };
static const float kBumpV[2] = { -255.0f, 127.0f };
static uint8_t* g_at[XN_SITES];   // where each is (found by xiperf_install)
// every site found, and the bump constants as expected: 1 (at filled), else 0
static int FindSites(uint8_t* b, uint8_t** at) {
    for (int i = 0; i < XN_SITES; i++) if (!(at[i] = xi_find(b, kSites[i].pat))) return 0;
    for (int k = 0; k < 2; k++) {   // (within the bump generator)
        const uint8_t* ins = xi_find_in(at[3], 0x200, kBumpK[k]);
        const float* v = ins ? *(const float* const*)(ins + 2) : NULL;
        if (!v || IsBadReadPtr(v, 4) || *v != kBumpV[k]) return 0;
    }
    return 1;
}
// (report.c: where the first encoder entry is, or NULL)
uint8_t* xp_find_encoder(uint8_t* b) { uint8_t* at[XN_SITES]; return FindSites(b, at) ? at[0] : NULL; }
static int g_installed = 0;

// Suspends every other thread; fails (and resumes) if one is executing inside any [lo[i], hi[i]).
static HANDLE g_susp[2048];
static int g_nsusp = 0;
static int SuspendOthersIn(const uintptr_t* lo, const uintptr_t* hi, int n) {
    g_nsusp = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    DWORD pid = GetCurrentProcessId(), self = GetCurrentThreadId();
    int clear = 1;
    for (BOOL ok = Thread32First(snap, &te); ok && clear; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == self || g_nsusp >= 2048) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, te.th32ThreadID);
        if (!h) continue;
        if (SuspendThread(h) == (DWORD)-1) { CloseHandle(h); continue; }
        g_susp[g_nsusp++] = h;
        CONTEXT c;
        memset(&c, 0, sizeof(c));
        c.ContextFlags = CONTEXT_CONTROL;
        if (GetThreadContext(h, &c))
            for (int i = 0; i < n; i++) if (c.Eip >= lo[i] && c.Eip < hi[i]) clear = 0;
    }
    CloseHandle(snap);
    return clear;
}
// the first 5 bytes of every replaced function
static int SuspendOthersSites(void) {
    uintptr_t lo[XN_SITES], hi[XN_SITES];
    for (int i = 0; i < XN_SITES; i++) { lo[i] = (uintptr_t)g_at[i]; hi[i] = lo[i] + 5; }
    return SuspendOthersIn(lo, hi, XN_SITES);
}
static void ResumeOthers(void) {
    for (int i = 0; i < g_nsusp; i++) { ResumeThread(g_susp[i]); CloseHandle(g_susp[i]); }
    g_nsusp = 0;
}
int xp_write(void* at, const void* b, int n);   // util.c
int xp_looks_like_return(uint32_t v);
uint32_t xp_game_code(uint32_t a);   // x87.c: a place in a converted copy as the game's it stands for
#define Write xp_write

EXPORT int xiperf_install(void* base) {
    if (g_installed) return 1;
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!b) return 0;
    uint8_t* at[XN_SITES];
    if (!FindSites(b, at)) return 0;
    memcpy(g_at, at, sizeof(at));
    // the jumps point into this DLL: keep it loaded for the life of the process
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_install, &self);
    for (int attempt = 0; attempt < 50; attempt++) {
        if (SuspendOthersSites()) {
            for (int i = 0; i < XN_SITES; i++) {
                uint8_t j[5] = { 0xE9 };
                int32_t rel = (int32_t)((uint8_t*)kSites[i].fn - (g_at[i] + 5));
                memcpy(j + 1, &rel, 4);
                Write(g_at[i], j, 5);
            }
            ResumeOthers();
            g_installed = 1;
            return 1;
        }
        ResumeOthers();
        Sleep(1);
    }
    return -1;
}

EXPORT int xiperf_uninstall(void) {
    if (!g_installed) return 1;
    for (int attempt = 0; attempt < 50; attempt++) {
        if (SuspendOthersSites()) {
            for (int i = 0; i < XN_SITES; i++) {   // (only xiperf's own jump: another tool's is left as it is)
                uint8_t* at = g_at[i];
                if (at[0] == 0xE9 && at + 5 + *(const int32_t*)(at + 1) == (uint8_t*)kSites[i].fn) Write(at, kSites[i].orig, 5);
            }
            ResumeOthers();
            g_installed = 0;
            return 1;
        }
        ResumeOthers();
        Sleep(1);
    }
    return 0;
}

// ---- no compression at all (optional) ----
// FFXiMain's texture creation (0x39a80) sends a texture to compression by category (0x39b4e: not for
// category 9, nor 10 when [0x10456ab0] != 0, nor 1..15 up to [0x10456ad0]) and ALWAYS when it is a
// palette texture with a palette (0x39b5e) - which most of FFXI's textures are. That compressed path
// asks D3DX for a 'DXT3' (24/32-bit, 0x39c68) or 'DXT1' (16-bit, 0x39cf9) texture; D3DX then converts
// the palette and encodes in software. Replacing those two format constants with the formats the
// uncompressed path uses (A8R8G8B8 = 0x15, A1R5G5B5 = 0x19) makes D3DX convert straight to plain
// texels: no encoding at all, for every path. Fastest and sharpest, but 4x the memory per texture
// (2x for 16-bit), and FFXI is a 32-bit process (about 4 GB of address space; managed textures keep a
// system-memory copy), so watch xiperf_stats out[5] in crowded zones. Only textures created after the
// switch change. Code, so the game never rewrites it (unlike its compression settings).
// Each found with the code around it: before, `xor eax,eax; mov al,[esi+2Ah]; mov [esp+..],ecx; mov ecx,` (then an
// address: "?"); after, `mov [esp+..],eax; lea edx,[esp+..]; mov eax,[ecx+0Ch]; push 1; push edx`. The constant is at
// +19 (in FFXiMain.dll 2026-10-05: 0x39c6c and 0x39cfd).
static const struct { const char* pat; uint32_t orig, plain; } kFormatSites[2] = {
    { "33 c0 8a 46 2a 89 4c 24 14 8b 0d ? ? ? ? c7 44 24 1c 44 58 54 33 89 44 24 18 8d 54 24 1c 8b 41 0c 6a 01 52",
      0x33545844, 0x15 },   // mov [esp+1Ch],'DXT3' -> A8R8G8B8
    { "33 c0 8a 46 2a 89 4c 24 18 8b 0d ? ? ? ? c7 44 24 20 44 58 54 31 89 44 24 1c 8d 54 24 20 8b 41 0c 6a 01 52",
      0x31545844, 0x19 },   // mov [esp+20h],'DXT1' -> A1R5G5B5
};
static int g_uncompressed = 0;
static uint8_t* g_fmt[2];   // the two constants (when on)
// (report.c: where the first constant is when both are found, or NULL)
uint8_t* xp_find_formats(uint8_t* b) {
    uint8_t* a = xi_find(b, kFormatSites[0].pat), *c = xi_find(b, kFormatSites[1].pat);
    return a && c ? a + 19 : NULL;
}
int uncompressed_on(void) { return g_uncompressed; }   // (texpool.c: its budget)
EXPORT int xiperf_uncompressed(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!b) return 0;
    if (!!on == g_uncompressed) return 1;
    if (on) {
        for (int i = 0; i < 2; i++) {   // (not found: not this build)
            uint8_t* at = xi_find(b, kFormatSites[i].pat);
            if (!at) return 0;
            g_fmt[i] = at + 19;
        }
        HMODULE self;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_uncompressed, &self);
    }
    uintptr_t lo[2] = { (uintptr_t)g_fmt[0] - 4, (uintptr_t)g_fmt[1] - 4 }, hi[2] = { lo[0] + 8, lo[1] + 8 };   // the two instructions
    for (int attempt = 0; attempt < 50; attempt++) {
        if (SuspendOthersIn(lo, hi, 2)) {
            for (int i = 0; i < 2; i++) {
                uint8_t* imm = g_fmt[i];
                if (on) Write(imm, &kFormatSites[i].plain, 4);
                else if (memcmp(imm, &kFormatSites[i].plain, 4) == 0) Write(imm, &kFormatSites[i].orig, 4);
            }
            ResumeOthers();
            g_uncompressed = !!on;
            return 1;
        }
        ResumeOthers();
        Sleep(1);
    }
    return -1;
}

// out[0..2] blocks DXT1/DXT3/DXT5, out[3] total ms spent encoding, out[4] encoder installed,
// out[5] MB of the process's address space in use, out[6] MB total, out[7] uncompressed mode,
// out[8] bump-map texels made, out[9] ms spent on them; out[10] the thread the stall log samples (0: off), out[11] the
// one a profile running samples (0: none), out[12] the one last seen setting a texture, the one that draws (0: not
// seen: the state-block guard's hook sees it) (pass at least 13 doubles).
DWORD profile_tid(void);   // profile.c
DWORD sampler_tid(void);   // (below)
DWORD sb_draw_tid(void);   // sbguard.c
EXPORT void xiperf_stats(double* out) {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    out[0] = (double)g_blocks[0]; out[1] = (double)g_blocks[1]; out[2] = (double)g_blocks[2];
    out[3] = (double)g_ticks * 1000.0 / (double)f.QuadPart;
    out[4] = g_installed;
    MEMORYSTATUSEX m;
    m.dwLength = sizeof(m);
    GlobalMemoryStatusEx(&m);
    out[5] = (double)(m.ullTotalVirtual - m.ullAvailVirtual) / (1024.0 * 1024.0);
    out[6] = (double)m.ullTotalVirtual / (1024.0 * 1024.0);
    out[7] = g_uncompressed;
    out[8] = (double)g_bumpTexels;
    out[9] = (double)g_bumpTicks * 1000.0 / (double)f.QuadPart;
    out[10] = (double)sampler_tid();
    out[11] = (double)profile_tid();
    out[12] = (double)sb_draw_tid();
}

// ---- stall sampler ----
// Names what the game thread is doing during a long frame, and what DXVK's own threads are doing at the
// same time (the game sometimes waits for them: DXVK makes a D3D call wait when its worker thread has
// too much queued). The addon calls xiperf_frame() at every Present, which measures each frame; a background
// thread, once a frame has run longer than half the threshold, pauses each watched thread about once a millisecond,
// copies its instruction pointer and the top of its stack, and lets it go. While a thread is paused only kernel
// calls are made (no allocation, no locks), so it cannot deadlock on a lock that thread holds. When the frame
// ends and was over the threshold, the samples are written to the log per thread: where the code was
// (module+offset, 16-byte buckets) and the commonest return addresses on the stack (the callers).
// What it costs when nothing is long: the thread wakes at the system's timer tick (about 15.6 ms) to look at the
// frame; only while it samples does it ask Windows for 1 ms ticks (timeBeginPeriod), and only until the frame ends.
// At most one report every XS_REPORT_GAP ms (a zone load is a run of long frames: the next report says how many
// were not written); past XS_LOG_MAX the log is moved to stalls.old.log (replacing the one before) and begun anew.
#define XS_MAX_SAMPLES 2048
#define XS_RETS 6
#define XS_THREADS 16
#define XS_REPORT_GAP 2000
#define XS_LOG_MAX (1u << 20)
#define XS_MODS_EVERY 5000   // an address in no known module: the module list taken again at most this often (ms)
typedef struct { uint32_t eip; uint32_t ret[XS_RETS]; } StallSample;
typedef struct { uint32_t base, size; char name[32]; } ModRange;
typedef struct { HANDLE h; DWORD id; char name[64]; int n; StallSample s[XS_MAX_SAMPLES]; } Watched;
static Watched g_watch[XS_THREADS];   // [0] = the game thread, then DXVK's named threads, then this frame's D3D callers
static int g_nwatch = 0, g_nfixed = 0;
static uint32_t g_d3d8Lo, g_d3d8Hi, g_d3d9Lo, g_d3d9Hi;
static uint32_t g_stack[512];
static ModRange g_mods[512];          // by base, for a binary search
static int g_nmods = 0;
static DWORD g_modsAt = 0;            // when they were taken (GetTickCount)
static HANDLE g_samplerThread = 0;
static volatile LONG g_samplerRun = 0;
static volatile LONG64 g_frameStart = 0;
static volatile LONG g_frameId = 0;
/* The thread that draws: the one xiperf_frame is called from (the addon's Present callback). On Ashita a command can
 * come on another thread, so what samples "the game thread" asks for this one, not the caller's. */
static volatile DWORD g_frameTid = 0;
DWORD xp_game_tid(void) { return g_frameTid ? g_frameTid : GetCurrentThreadId(); }
static volatile LONG64 g_frameLen[16];   // each frame's length (counter ticks) as the game thread measured it, by id
static double g_thresholdMs = 50.0;
static char g_logPath[MAX_PATH];
static volatile LONG g_longFrames = 0;

static void Name(uint32_t a, char* out);
static int CmpMod(const void* a, const void* b) {
    uint32_t x = ((const ModRange*)a)->base, y = ((const ModRange*)b)->base;
    return x < y ? -1 : x > y;
}
static void LoadModules(void) {
    g_modsAt = GetTickCount();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32, GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    g_nmods = 0;
    MODULEENTRY32 me;
    me.dwSize = sizeof(me);
    for (BOOL ok = Module32First(snap, &me); ok && g_nmods < 512; ok = Module32Next(snap, &me)) {
        ModRange* m = &g_mods[g_nmods++];
        m->base = (uint32_t)(uintptr_t)me.modBaseAddr;
        m->size = me.modBaseSize;
        lstrcpynA(m->name, me.szModule, sizeof(m->name));
    }
    CloseHandle(snap);
    qsort(g_mods, g_nmods, sizeof(ModRange), CmpMod);
    g_d3d8Lo = g_d3d8Hi = g_d3d9Lo = g_d3d9Hi = 0;
    for (int i = 0; i < g_nmods; i++) {
        if (!lstrcmpiA(g_mods[i].name, "d3d8.dll")) { g_d3d8Lo = g_mods[i].base; g_d3d8Hi = g_mods[i].base + g_mods[i].size; }
        if (!lstrcmpiA(g_mods[i].name, "d3d9.dll")) { g_d3d9Lo = g_mods[i].base; g_d3d9Hi = g_mods[i].base + g_mods[i].size; }
    }
}
static const ModRange* ModOf(uint32_t a) {
    int lo = 0, hi = g_nmods - 1;
    while (lo <= hi) {   // the last module starting at or below a
        int mid = (lo + hi) / 2;
        if (g_mods[mid].base <= a) lo = mid + 1; else hi = mid - 1;
    }
    return hi >= 0 && a - g_mods[hi].base < g_mods[hi].size ? &g_mods[hi] : 0;
}
// A value on the stack that points just past a call instruction in a loaded module.
static int LooksLikeReturn(uint32_t v) {
    const ModRange* m = ModOf(v);
    return m && v - m->base >= 7 && xp_looks_like_return(v);
}

// DXVK names its threads ("dxvk-cs", "dxvk-submit", ...): watch those besides the game thread.
typedef HRESULT(WINAPI* GetDescFn)(HANDLE, PWSTR*);
static void FindDxvkThreads(void) {
    static GetDescFn getDesc = 0;
    if (!getDesc) getDesc = (GetDescFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetThreadDescription");
    if (!getDesc) getDesc = (GetDescFn)GetProcAddress(GetModuleHandleA("kernelbase.dll"), "GetThreadDescription");
    if (!getDesc) return;
    for (int i = 1; i < g_nwatch; i++) CloseHandle(g_watch[i].h);
    g_nwatch = g_nfixed = 1;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    DWORD pid = GetCurrentProcessId();
    for (BOOL ok = Thread32First(snap, &te); ok && g_nwatch < XS_THREADS; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == g_watch[0].id) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_LIMITED_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        PWSTR desc = 0;
        char name[24] = { 0 };
        if (SUCCEEDED(getDesc(h, &desc)) && desc) {
            WideCharToMultiByte(CP_ACP, 0, desc, -1, name, sizeof(name) - 1, 0, 0);
            LocalFree(desc);
        }
        // the compiler threads ("dxvk-shader-*") only matter as a group; keep the named workers
        if (strncmp(name, "dxvk", 4) != 0 || strstr(name, "shader")) { CloseHandle(h); continue; }
        Watched* w = &g_watch[g_nwatch++];
        w->h = h; w->id = te.th32ThreadID; w->n = 0;
        lstrcpynA(w->name, name, sizeof(w->name));
    }
    CloseHandle(snap);
    g_nfixed = g_nwatch;
}

// Another thread inside Direct3D holds the device lock the game thread may be waiting for (DXVK 3.1.1:
// ScopedDeviceLock::lockContested). Once per long frame: sample every other thread once and watch, for the
// rest of the frame, those with d3d8/d3d9 on their stack. Named by the module of their start address.
typedef LONG(WINAPI* NtQitFn)(HANDLE, int, PVOID, ULONG, PULONG);
static int InD3D(const StallSample* s) {
    uint32_t a[XS_RETS + 1];
    a[0] = s->eip;
    for (int k = 0; k < XS_RETS; k++) a[k + 1] = s->ret[k];
    for (int k = 0; k <= XS_RETS; k++)
        if ((a[k] >= g_d3d8Lo && a[k] < g_d3d8Hi) || (a[k] >= g_d3d9Lo && a[k] < g_d3d9Hi)) return 1;
    return 0;
}
static void TakeSample(Watched* w);
static void FindD3dCallers(void) {
    static NtQitFn qit = 0;
    if (!qit) qit = (NtQitFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread");
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    DWORD pid = GetCurrentProcessId(), me = GetCurrentThreadId();
    for (BOOL ok = Thread32First(snap, &te); ok && g_nwatch < XS_THREADS; ok = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != pid || te.th32ThreadID == me) continue;
        int known = 0;
        for (int i = 0; i < g_nwatch; i++) known |= g_watch[i].id == te.th32ThreadID;
        if (known) continue;
        HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        Watched* w = &g_watch[g_nwatch];
        w->h = h; w->id = te.th32ThreadID; w->n = 0;
        TakeSample(w);
        uint32_t start = 0;
        if (qit) qit(h, 9, &start, sizeof(start), 0);   // ThreadQuerySetWin32StartAddress
        // DXVK's own threads start inside d3d9.dll (and always have it on the stack): only threads that
        // started elsewhere and are calling into Direct3D now count
        const int ownThread = (start >= g_d3d8Lo && start < g_d3d8Hi) || (start >= g_d3d9Lo && start < g_d3d9Hi);
        if (w->n && !ownThread && InD3D(&w->s[0])) {
            char nm[96], full[160];
            Name(start, nm);
            // (made whole, then cut to the name's room: a long module name ran past it into the sample count)
            wsprintfA(full, "thread %lu (started at %s)", (unsigned long)te.th32ThreadID, nm);
            lstrcpynA(w->name, full, sizeof w->name);
            g_nwatch++;
        } else {
            CloseHandle(h);
        }
    }
    CloseHandle(snap);
}
static void DropD3dCallers(void) {
    for (int i = g_nfixed; i < g_nwatch; i++) CloseHandle(g_watch[i].h);
    g_nwatch = g_nfixed;
}

static void TakeSample(Watched* w) {
    if (w->n >= XS_MAX_SAMPLES) return;
    CONTEXT c;
    memset(&c, 0, sizeof(c));
    c.ContextFlags = CONTEXT_CONTROL;
    SIZE_T got = 0;
    if (SuspendThread(w->h) == (DWORD)-1) return;
    int ok = GetThreadContext(w->h, &c);
    if (ok) ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)c.Esp, g_stack, sizeof(g_stack), &got);
    ResumeThread(w->h);
    if (!ok) return;
    StallSample* s = &w->s[w->n++];
    memset(s, 0, sizeof(*s));
    s->eip = xp_game_code(c.Eip);
    int k = 0;
    for (size_t i = 0; i < got / 4 && k < XS_RETS; i++)
        if (LooksLikeReturn(g_stack[i] = xp_game_code(g_stack[i]))) s->ret[k++] = g_stack[i];
}

typedef struct { uint32_t key; int count; } Count;
static int AddCount(Count* t, int n, int cap, uint32_t key) {
    for (int i = 0; i < n; i++) if (t[i].key == key) { t[i].count++; return n; }
    if (n < cap) { t[n].key = key; t[n].count = 1; n++; }
    return n;
}
static int CmpCount(const void* a, const void* b) { return ((const Count*)b)->count - ((const Count*)a)->count; }
static void Name(uint32_t a, char* out) {
    const ModRange* m = ModOf(a);
    if (!m && GetTickCount() - g_modsAt >= XS_MODS_EVERY) { LoadModules(); m = ModOf(a); }   // (loaded since?)
    if (m) wsprintfA(out, "%s+0x%x", m->name, a - m->base);
    else wsprintfA(out, "0x%08x", a);
}
static void WriteThread(HANDLE f, const Watched* w, const char* label, int codes, int callers) {
    static Count eips[1024], rets[1024];
    int ne = 0, nr = 0;
    for (int i = 0; i < w->n; i++) {
        ne = AddCount(eips, ne, 1024, w->s[i].eip & ~0xFu);
        for (int k = 0; k < XS_RETS && w->s[i].ret[k]; k++) {
            int dup = 0;   // count each caller once per sample
            for (int j = 0; j < k; j++) dup |= w->s[i].ret[j] == w->s[i].ret[k];
            if (!dup) nr = AddCount(rets, nr, 1024, w->s[i].ret[k]);
        }
    }
    qsort(eips, ne, sizeof(Count), CmpCount);
    qsort(rets, nr, sizeof(Count), CmpCount);
    char line[256], nm[96];
    DWORD wr;
    int len = wsprintfA(line, "%s (%d samples) code:", label, w->n);
    WriteFile(f, line, len, &wr, 0);
    for (int i = 0; i < ne && i < codes; i++) {
        Name(eips[i].key, nm);
        len = wsprintfA(line, " %s %d%%", nm, eips[i].count * 100 / w->n);
        WriteFile(f, line, len, &wr, 0);
    }
    WriteFile(f, "\r\n      callers:", 16, &wr, 0);
    for (int i = 0; i < nr && i < callers; i++) {
        Name(rets[i].key, nm);
        len = wsprintfA(line, " %s %d%%", nm, rets[i].count * 100 / w->n);
        WriteFile(f, line, len, &wr, 0);
    }
    WriteFile(f, "\r\n", 2, &wr, 0);
}
// skipped: long frames since the last report that were not written (XS_REPORT_GAP)
static void Report(double ms, int skipped) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (GetFileAttributesExA(g_logPath, GetFileExInfoStandard, &fa) && (fa.nFileSizeHigh || fa.nFileSizeLow > XS_LOG_MAX)) {
        char old[MAX_PATH + 8];
        lstrcpynA(old, g_logPath, MAX_PATH);
        int n = lstrlenA(old);
        if (n > 4 && !lstrcmpiA(old + n - 4, ".log")) old[n - 4] = 0;
        lstrcatA(old, ".old.log");
        MoveFileExA(g_logPath, old, MOVEFILE_REPLACE_EXISTING);
    }
    HANDLE f = CreateFileA(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_ALWAYS, 0, 0);
    if (f == INVALID_HANDLE_VALUE) return;
    char line[160], label[96];
    SYSTEMTIME st;
    GetLocalTime(&st);
    DWORD wr;
    int len = skipped ? wsprintfA(line, "[%02d:%02d:%02d] long frame %d ms (%d more since the last one written, not written)\r\n",
                                  st.wHour, st.wMinute, st.wSecond, (int)ms, skipped)
                      : wsprintfA(line, "[%02d:%02d:%02d] long frame %d ms\r\n", st.wHour, st.wMinute, st.wSecond, (int)ms);
    WriteFile(f, line, len, &wr, 0);
    WriteThread(f, &g_watch[0], "  game thread", 8, 10);
    for (int i = 1; i < g_nwatch; i++) {
        if (!g_watch[i].n) continue;
        wsprintfA(label, "  %s", g_watch[i].name);   // label is 96 chars: names are at most 63
        WriteThread(f, &g_watch[i], label, 5, 6);
    }
    CloseHandle(f);
}

static DWORD WINAPI SamplerMain(LPVOID p) {
    (void)p;
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    const double perMs = (double)fq.QuadPart / 1000.0;
    LONG cur = g_frameId;
    LONG64 curStart = g_frameStart;
    DWORD lastScan = GetTickCount(), lastReport = 0;
    int scanned = 0, fine = 0, skipped = 0;   // (fine: 1 ms timer ticks asked for, while sampling)
    while (g_samplerRun) {
        Sleep(1);
        LONG id = g_frameId;
        LONG64 start = g_frameStart;
        if (id != cur) {   // that frame ended
            if (fine) { timeEndPeriod(1); fine = 0; }
            // its length as the game thread measured it (this thread may have been held up, and seen several
            // frames end at once: their sum is not one long frame, and the longest of them is the one to judge, as
            // the samples taken meanwhile are mostly its; judging only the first missed a long frame behind a short
            // one when the PC was busy)
            double ms = 0;
            for (LONG k = cur; id - cur <= 15 && k != id; k++) { double l = (double)g_frameLen[k & 15] / perMs; if (l > ms) ms = l; }
            if (ms >= g_thresholdMs && g_watch[0].n > 0) {
                InterlockedIncrement(&g_longFrames);
                if (!lastReport || GetTickCount() - lastReport >= XS_REPORT_GAP) { Report(ms, skipped); skipped = 0; lastReport = GetTickCount(); }
                else skipped++;
            }
            DropD3dCallers();
            for (int i = 0; i < g_nwatch; i++) g_watch[i].n = 0;
            scanned = 0;
            cur = id;
            curStart = start;
            if (GetTickCount() - lastScan > 10000) { FindDxvkThreads(); lastScan = GetTickCount(); }   // threads come and go (device resets)
        }
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        if ((double)(now.QuadPart - curStart) / perMs >= g_thresholdMs * 0.5) {
            if (!fine) { timeBeginPeriod(1); fine = 1; }
            if (!scanned) { scanned = 1; FindD3dCallers(); }
            for (int i = 0; i < g_nwatch; i++) TakeSample(&g_watch[i]);
        }
    }
    if (fine) timeEndPeriod(1);
    return 0;
}

void glare_frame(void);   // glare.c
void profile_frame(void); // profile.c
// Call from the game thread (the addon's Present callback).
EXPORT void xiperf_frame(void) {
    g_frameTid = GetCurrentThreadId();
    glare_frame();
    profile_frame();
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    if (g_frameStart) g_frameLen[g_frameId & 15] = t.QuadPart - g_frameStart;   // (before the id moves on)
    g_frameStart = t.QuadPart;
    InterlockedIncrement(&g_frameId);
}
// The sampler's thread and the threads it watched let go of (once the thread has ended).
static void SamplerClose(void) {
    if (g_samplerThread) CloseHandle(g_samplerThread);
    g_samplerThread = 0;
    for (int i = 0; i < g_nwatch; i++) CloseHandle(g_watch[i].h);
    g_nwatch = g_nfixed = 0;
}
// Call from the game thread: it is the one sampled. threshold in ms; log appended to logPath. 0: not started (also
// while a sampler stopped before is still finishing).
EXPORT int xiperf_sampler_start(const char* logPath, int thresholdMs) {
    if (g_samplerRun) return 1;
    if (g_samplerThread) {   // its stop's wait ran out: its handles are its own until it has ended
        if (WaitForSingleObject(g_samplerThread, 0) != WAIT_OBJECT_0) return 0;
        SamplerClose();
    }
    lstrcpynA(g_logPath, logPath, MAX_PATH);
    g_thresholdMs = thresholdMs >= 5 ? thresholdMs : 50;   // (5 is the least /xp sample takes)
    g_watch[0].id = xp_game_tid();
    g_watch[0].h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_watch[0].id);
    if (!g_watch[0].h) return 0;
    g_watch[0].n = 0;
    lstrcpynA(g_watch[0].name, "game", sizeof(g_watch[0].name));
    g_nwatch = g_nfixed = 1;
    LoadModules();
    FindDxvkThreads();
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_sampler_start, &self);
    // the frame under way measured from now (not xiperf_frame: a second glare read-back in this frame, and a frame of
    // nearly 0 ms logged)
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    g_frameStart = t.QuadPart;
    g_samplerRun = 1;
    g_samplerThread = CreateThread(0, 0, SamplerMain, 0, 0, 0);
    if (!g_samplerThread) { g_samplerRun = 0; SamplerClose(); return 0; }
    return 1;
}
EXPORT void xiperf_sampler_stop(void) {
    if (!g_samplerRun) return;
    g_samplerRun = 0;
    // Not ended within 2 s (writing a report to a slow disk, say): its thread and the watched threads' handles are
    // left to it, closed by the next start once it has ended (which refuses until then).
    if (WaitForSingleObject(g_samplerThread, 2000) == WAIT_OBJECT_0) SamplerClose();
}
EXPORT int xiperf_long_frames(void) { return g_longFrames; }
DWORD sampler_tid(void) { return g_samplerRun ? g_watch[0].id : 0; }   // (xiperf_stats: the thread the stall log samples)
