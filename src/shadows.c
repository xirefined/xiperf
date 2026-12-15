// xiperf: characters' round ground shadows, made only from the ground they fall on.
//
// The round shadow under each character (FFXiMain 0x1866a0, from its one caller at 0x33e76) is drawn onto the ground's
// own triangles: for every ground mesh in the 3x3 cells of 4 yalms around the character (the zone's grid), every
// triangle of it is projected with x87 code (each vertex three times: the shadow texture's u and v, and its height
// from the character), its darkness worked out from that height with the C library's float-to-int (which sets the
// FPU's control word twice), and the triangle kept unless all three vertices are too far above or below; then each
// mesh's kept triangles are drawn (DrawPrimitiveUP, up to 1,501 a mesh). Nothing is left out for being beside the
// shadow: on flat ground every triangle of the 12x12 yalms is made and drawn, though the shadow covers about a yalm,
// and the rest draws nothing: the shadow shows only where its texture's u and v are within 0 to 1 (with the game's
// own drawing, every one of those triangles is drawn on flat ground and only the round spot under each character
// darkens). With 100
// characters around in Al Zahbi this routine was 17% of the game's thread, and the frame was 11.17 ms with it, 8.98
// ms with it skipped entirely (xiperf's profile, Ashita on DXVK, 2026-12-12).
//
// So before each mesh's triangles, xiperf works out the box its triangles' vertices are in (their positions as the
// game keeps them) and, with the projection the game has just made for that mesh, where the box's corners fall in
// the shadow's texture: when all of them are beyond one edge of it (u or v below 0 or above 1, with a margin), every
// triangle of the mesh would be too, and the mesh is passed over as the game passes over a mesh with no triangles.
// Otherwise the game's own code makes it, unchanged. The patch: the two instructions at the mesh's start (mov edx,
// [esp+6Ch]; mov dword [esp+74h],0; 12 bytes at 0x186bc9) become a call of xiperf's stub through a pointer of xiperf's,
// and a jnz to the loop's end (0x18723d, where the game goes for a mesh with no triangles). The stub makes the two
// instructions and asks; its answer is in the flags. A call that comes back and a branch within the routine, not a jump
// out of it and back: the x87 conversion (x87.c) can follow that, and this is the routine that gains most from it.
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"

#define EXPORT __declspec(dllexport)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);

// a mesh's start: (the projection's last loop) mov eax,ebp; dec ecx; mov [esp+60h],ecx; jne; then the site: mov edx,
// [esp+6Ch] (the mesh's triangles); mov dword [esp+74h],0 (the triangle index); cmp word [edx+0Ch],0 (their count);
// jle <next mesh>; mov edx,<the game's vertices>
static const char* kSite = "8b c5 49 89 4c 24 60 75 ? 8b 54 24 6c c7 44 24 74 00 00 00 00 66 83 7a 0c 00 0f 8e ? ? ? ? ba";
#define SITE_AT 9
#define SITE_LEN 12
#define JLE_AT (SITE_AT + 17)
// the loop's end, where the jle goes: mov ecx,[esp+68h]; mov eax,[esp+88h]; add ecx,8
static const char* kEnd = "8b 4c 24 68 8b 84 24 88 00 00 00 83 c1 08";
// in the triangle loop, u and v, which say where the projection is: u = z*[esp+3Ch] + y*[esp+2Ch] + x*[esp+1Ch] +
// [esp+4Ch], to [esi+10h]; v = z*[esp+44h] + y*[esp+34h] + x*[esp+24h] + [esp+54h], to [esi+14h]
static const char* kU = "d9 44 24 3c 25 ff 7f 00 00 8d 04 40 d8 4c 83 08 d9 44 24 2c d8 4c 83 04 8d 04 83 de c1 d9 44 24 1c d8 08 de c1 d8 44 24 4c d9 5e 10";
static const char* kV = "d9 44 24 44 d8 48 08 d9 44 24 34 d8 48 04 de c1 d9 44 24 24 d8 08 de c1 d8 44 24 54 d9 5e 14";

static uint8_t* g_site;
static uint8_t g_orig[SITE_LEN], g_mine[SITE_LEN];
static uint8_t* g_sh_end;    // the loop's end (the jle's target)
static int g_on;
static double g_meshes, g_passed, g_tris_passed;

#define MARGIN (1.0f / 64.0f)

// the box of a mesh's triangles' vertices
static void mesh_box(const float* vert, const uint16_t* idx, int n, float lo[3], float hi[3]) {
    for (int c = 0; c < 3; c++) { lo[c] = 1e30f; hi[c] = -1e30f; }
    for (int t = 0; t < n; t++, idx += 4) {
        unsigned ix[3] = { idx[0] & 0x7fffu, idx[1] & 0x3fffu, idx[2] & 0x3fffu };   // (the game's masks)
        for (int k = 0; k < 3; k++) {
            const float* p = vert + 3 * ix[k];
            for (int c = 0; c < 3; c++) { if (p[c] < lo[c]) lo[c] = p[c]; if (p[c] > hi[c]) hi[c] = p[c]; }
        }
    }
}
// Boxes kept from earlier frames: the ground's meshes are the same every frame, and working a box out again was most
// of this fix's own time (with 100 characters around, 1.9% of the game's thread; xiperf's profile, 2026-12-12). Kept
// by the mesh's address, its vertices', its indices' and its count, with its first and last triangle's indices, so
// a mesh made again in the same memory (another zone) is worked out again.
typedef struct { const void* tris; const float* vert; const uint16_t* idx; int n; uint32_t first, last; float lo[3], hi[3]; } Box;
#define BOXES 2048
static Box g_box[BOXES];
static int g_check;              // XIPERF_SHADOWS_CHECK: work every box out again and count those that differ
static double g_differ;
static const Box* box_of(const void* tris, const float* vert, const uint16_t* idx, int n) {
    uint32_t first = *(const uint32_t*)idx, last = *(const uint32_t*)(idx + 4 * (n - 1));
    Box* b = &g_box[((uintptr_t)tris >> 4 ^ (uintptr_t)tris >> 15) & (BOXES - 1)];
    if (b->tris == tris && b->vert == vert && b->idx == idx && b->n == n && b->first == first && b->last == last) {
        if (g_check) {
            float lo[3], hi[3];
            mesh_box(vert, idx, n, lo, hi);
            if (memcmp(lo, b->lo, sizeof lo) || memcmp(hi, b->hi, sizeof hi)) g_differ++;
        }
        return b;
    }
    b->tris = tris; b->vert = vert; b->idx = idx; b->n = n; b->first = first; b->last = last;
    mesh_box(vert, idx, n, b->lo, b->hi);
    return b;
}

// whether the mesh at this frame (the game's esp at the site) has no triangle within the shadow's texture
int __cdecl shadow_pass(uint8_t* frame) {
    uint8_t* tris = *(uint8_t**)(frame + 0x6c);
    if (!tris) return 0;
    int n = *(int16_t*)(tris + 0xc);
    const float* vert = *(const float**)tris;
    const uint16_t* idx = *(const uint16_t**)(tris + 8);
    g_meshes++;
    if (n <= 0 || !vert || !idx) return 0;
    const Box* b = box_of(tris, vert, idx, n);
    const float *lo = b->lo, *hi = b->hi;
    const float* m = (const float*)(frame + 0x1c);   // (the projection: column 0 u, column 2 v; rows of 16 bytes)
    float umin = 1e30f, umax = -1e30f, vmin = 1e30f, vmax = -1e30f;
    for (int c = 0; c < 8; c++) {
        float x = (c & 1) ? hi[0] : lo[0], y = (c & 2) ? hi[1] : lo[1], z = (c & 4) ? hi[2] : lo[2];
        float u = x * m[0] + y * m[4] + z * m[8] + m[12];
        float v = x * m[2] + y * m[6] + z * m[10] + m[14];
        umin = u < umin ? u : umin; umax = u > umax ? u : umax;
        vmin = v < vmin ? v : vmin; vmax = v > vmax ? v : vmax;
    }
    if (umax < -MARGIN || umin > 1.0f + MARGIN || vmax < -MARGIN || vmin > 1.0f + MARGIN) {
        g_passed++; g_tris_passed += n;
        return 1;
    }
    return 0;
}
// the stub: the site's two instructions, then the question (all registers kept: the game's loop goes on with them)
extern void shadow_stub(void);
__asm__(
    ".globl _shadow_stub\n_shadow_stub:\n"
    "movl 0x70(%esp), %edx\n"      // (the game's esp is 4 up: its call's return address)
    "movl $0, 0x78(%esp)\n"
    "pushal\n"
    "leal 36(%esp), %eax\n"
    "pushl %eax\n"
    "call _shadow_pass\n"
    "addl $4, %esp\n"
    "testl %eax, %eax\n"
    "popal\n"                      // (popal and ret leave the flags as the test set them)
    "ret\n");
static void (*g_sh_stub)(void) = shadow_stub;   // (what the site calls through)

// the site, when found with the loop's u and v after it and its jle going to the loop's end; else NULL (report.c)
uint8_t* xp_find_shadows(uint8_t* b) {
    uint8_t* t = b ? xi_find(b, kSite) : NULL;
    if (!t) return NULL;
    uint8_t* site = t + SITE_AT;
    if (site[0] == 0xFF) return site;   // (already xiperf's: its own checks were made when it went in)
    uint8_t* end = t + JLE_AT + 6 + *(int32_t*)(t + JLE_AT + 2);
    if (IsBadReadPtr(site, 0x300) || IsBadReadPtr(end, 16) || xi_find_in(end, 14, kEnd) != end) return NULL;
    uint8_t* u = xi_find_in(site, 0x300, kU);
    uint8_t* v = xi_find_in(site, 0x300, kV);
    return u && v && u < v ? site : NULL;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build (nothing changed).
EXPORT int xiperf_shadows(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (!g_on) return 1;
        xp_unpatch(g_site, g_orig, g_mine, SITE_LEN);   // (only while it is still xiperf's)
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    memset(g_box, 0, sizeof g_box);   // (boxes kept from before it went out may be another zone's)
    g_check = GetEnvironmentVariableA("XIPERF_SHADOWS_CHECK", NULL, 0) > 0;
    uint8_t* site = xp_find_shadows(b);
    if (!site || site[0] == 0xFF) return 0;
    uint8_t* t = site - SITE_AT;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_shadows, &self);
    g_site = site;
    g_sh_end = t + JLE_AT + 6 + *(int32_t*)(t + JLE_AT + 2);
    memcpy(g_orig, site, SITE_LEN);
    g_mine[0] = 0xFF; g_mine[1] = 0x15;                  // call [g_sh_stub]
    void* through = (void*)&g_sh_stub;
    memcpy(g_mine + 2, &through, 4);
    g_mine[6] = 0x0F; g_mine[7] = 0x85;                  // jnz <the loop's end>
    int32_t rel = (int32_t)(g_sh_end - (site + SITE_LEN));
    memcpy(g_mine + 8, &rel, 4);
    if (!xp_write(site, g_mine, SITE_LEN)) return 0;
    g_on = 1;
    return 1;
}
// out[0] on, [1] meshes looked at, [2] meshes passed over (beside the shadow), [3] their triangles (at least 4); with
// XIPERF_SHADOWS_CHECK set when it went in, [3] is instead the kept boxes that differed from one worked out again
EXPORT void xiperf_shadows_stats(double* out) { out[0] = g_on; out[1] = g_meshes; out[2] = g_passed; out[3] = g_check ? g_differ : g_tris_passed; }
// for the tests: where the site is in the image at base (an offset; -1 not found)
EXPORT int xiperf_shadows_site(void* base) { uint8_t* s = xp_find_shadows((uint8_t*)base); return s ? (int)(s - (uint8_t*)base) : -1; }
// for the tests: the question for a frame laid out as the game's (1: passed over), with no box kept from before (the
// tests change a mesh's vertices in place)
EXPORT int xiperf_shadows_ask(void* frame) { memset(g_box, 0, sizeof g_box); return shadow_pass((uint8_t*)frame); }
