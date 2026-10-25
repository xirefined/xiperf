// fastdxt test: maps an unpacked FFXiMain.dll image (relocated, as the game loads it), then runs the
// game's own D3DX DXT encoders and fastdxt's on the same blocks, decodes both, and compares error,
// DXT1 transparency and speed; then installs the patch into the image, checks the game's entry
// points now produce fastdxt's output, and that undoing it restores the code exactly.
//   test.exe <image.bin> <fastdxt.dll> [load address, hex]
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <stdint.h>

typedef int(__cdecl* EncFn)(uint8_t*, const float*);
typedef int (*InstallFn)(void*);
typedef int (*UninstallFn)(void);
typedef int (*EncodeFn)(int, uint8_t*, const float*);
typedef int (*UncompFn)(void*, int);

static int Relocate(unsigned char* base) {
    IMAGE_NT_HEADERS* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    DWORD delta = (DWORD)(base - (unsigned char*)nt->OptionalHeader.ImageBase);
    IMAGE_DATA_DIRECTORY dd = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    DWORD from = dd.VirtualAddress;
    int n = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (memcmp(sec[i].Name, ".reloc", 6) == 0) from = sec[i].VirtualAddress;
    if (!delta || !dd.VirtualAddress) return 0;
    for (DWORD off = 0; from + off < dd.VirtualAddress + dd.Size;) {
        IMAGE_BASE_RELOCATION* blk = (IMAGE_BASE_RELOCATION*)(base + from + off);
        if (!blk->SizeOfBlock) break;
        WORD* e = (WORD*)(blk + 1);
        DWORD count = (blk->SizeOfBlock - sizeof(*blk)) / 2;
        for (DWORD i = 0; i < count; i++)
            if ((e[i] >> 12) == IMAGE_REL_BASED_HIGHLOW) { *(DWORD*)(base + blk->VirtualAddress + (e[i] & 0xFFF)) += delta; n++; }
        off += blk->SizeOfBlock;
    }
    return n;
}

// ---- reference decoder ----
static void C565(uint16_t c, int* o) { int r = c >> 11, g = (c >> 5) & 63, b = c & 31; o[0] = (r << 3) | (r >> 2); o[1] = (g << 2) | (g >> 4); o[2] = (b << 3) | (b >> 2); }
static void DecodeColor(const uint8_t* p, int four, int out[16][4]) {
    uint16_t c0 = p[0] | (p[1] << 8), c1 = p[2] | (p[3] << 8);
    uint32_t bits = p[4] | (p[5] << 8) | (p[6] << 16) | ((uint32_t)p[7] << 24);
    int pal[4][4];
    C565(c0, pal[0]); C565(c1, pal[1]);
    pal[0][3] = pal[1][3] = 255;
    int fourMode = four || c0 > c1;
    for (int k = 0; k < 3; k++) {
        if (fourMode) { pal[2][k] = (2 * pal[0][k] + pal[1][k]) / 3; pal[3][k] = (pal[0][k] + 2 * pal[1][k]) / 3; }
        else { pal[2][k] = (pal[0][k] + pal[1][k]) / 2; pal[3][k] = 0; }
    }
    pal[2][3] = 255; pal[3][3] = fourMode ? 255 : 0;
    for (int i = 0; i < 16; i++) memcpy(out[i], pal[(bits >> (2 * i)) & 3], sizeof(int) * 4);
}
static void Decode(int fmt, const uint8_t* p, int out[16][4]) {
    if (fmt == 1) { DecodeColor(p, 0, out); return; }
    DecodeColor(p + 8, 1, out);
    if (fmt == 3) {
        for (int i = 0; i < 16; i++) { int a = (p[i / 2] >> (4 * (i & 1))) & 15; out[i][3] = a * 17; }
    } else {
        int a0 = p[0], a1 = p[1], pal[8];
        pal[0] = a0; pal[1] = a1;
        if (a0 > a1) for (int j = 1; j <= 6; j++) pal[j + 1] = ((7 - j) * a0 + j * a1) / 7;
        else { for (int j = 1; j <= 4; j++) pal[j + 1] = ((5 - j) * a0 + j * a1) / 5; pal[6] = 0; pal[7] = 255; }
        uint64_t bits = 0;
        for (int k = 0; k < 6; k++) bits |= (uint64_t)p[2 + k] << (8 * k);
        for (int i = 0; i < 16; i++) out[i][3] = pal[(bits >> (3 * i)) & 7];
    }
}

// ---- test data: blocks cut from synthetic textures ----
static uint32_t g_rng = 12345;
static float Rnd(void) { g_rng = g_rng * 1664525u + 1013904223u; return (float)(g_rng >> 8) / 16777216.0f; }
static void MakeBlock(int kind, int n, float* in) {
    float ox = Rnd() * 100, oy = Rnd() * 100, fx = 0.02f + Rnd() * 0.3f, fy = 0.02f + Rnd() * 0.3f;
    float base[3] = { Rnd(), Rnd(), Rnd() }, tint[3] = { Rnd() - 0.5f, Rnd() - 0.5f, Rnd() - 0.5f };
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            float* t = in + 4 * (y * 4 + x);
            float s = 0.5f + 0.5f * sinf((ox + x) * fx * 6.28f) * cosf((oy + y) * fy * 6.28f);
            for (int k = 0; k < 3; k++) {
                float v;
                switch (kind) {
                case 0: v = base[k] + tint[k] * s; break;                                   // smooth shading
                case 1: v = base[k] + tint[k] * s + (Rnd() - 0.5f) * 0.15f; break;          // textured / noisy
                case 2: v = (x + y * 0.7f + Rnd() * 0.5f > 2.2f) ? base[k] : 1.0f - base[k]; break;   // hard edge
                case 3: v = Rnd(); break;                                                    // worst case: noise
                default: v = base[k]; break;                                                 // flat colour
                }
                t[k] = v < 0 ? 0 : v > 1 ? 1 : v;
            }
            // alpha: opaque, punch-through mask, gradient, all transparent
            int am = n % 5;
            t[3] = am == 0 ? 1.0f : am == 1 ? ((Rnd() < 0.3f) ? 0.0f : 1.0f) : am == 2 ? s : am == 3 ? 0.0f : (x + y) / 6.0f;
        }
}

static volatile LONG g_workRun = 0;
static unsigned char* g_workBase;
static float* g_workBlocks;
static DWORD WINAPI Worker(LPVOID p) {
    (void)p;
    uint8_t out[16];
    while (g_workRun) for (int i = 0; i < 100; i++) ((EncFn)(g_workBase + 0x2f379c))(out, g_workBlocks + 64 * i);
    return 0;
}

// __ftol through the image: ST0 = an 80-bit value, control word cw; returns edx:eax, the control word
// and the status word (TOP) after the call, and the status word before the load.
static uint8_t g_ext[10];
static uint16_t g_cwIn, g_cwOut, g_swBefore, g_swAfter, g_cwSave;
static uint32_t g_lo, g_hi;
static void* g_ftolFn;
static void CallFtol(void) {
    __asm__ volatile(
        "fnstcw %[sv]\n\t" "fldcw %[ci]\n\t" "fnstsw %[sb]\n\t"
        "fldt %[x]\n\t" "call *%[f]\n\t"
        "movl %%eax, %[lo]\n\t" "movl %%edx, %[hi]\n\t"
        "fnstcw %[co]\n\t" "fnstsw %[sa]\n\t" "fnclex\n\t" "fldcw %[sv]\n\t"
        : [lo] "=m"(g_lo), [hi] "=m"(g_hi), [co] "=m"(g_cwOut), [sa] "=m"(g_swAfter), [sb] "=m"(g_swBefore), [sv] "+m"(g_cwSave)
        : [ci] "m"(g_cwIn), [x] "m"(g_ext), [f] "m"(g_ftolFn)
        : "eax", "ecx", "edx", "memory", "cc");
}
// 1,000,000 __ftol calls, each right after a few dependent x87 operations (as in game code), ms
static double FtolLoopMs(void* fn) {
    static void* f;
    static const double v = 1234.5678;
    f = fn;
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    __asm__ volatile(
        "pushl %%ebx\n\t" "movl $1000000, %%ebx\n\t"
        "1: fldl %[v]\n\t" "fmull %[v]\n\t" "faddl %[v]\n\t" "fsqrt\n\t" "call *%[f]\n\t" "decl %%ebx\n\t" "jnz 1b\n\t" "popl %%ebx\n\t"
        : : [v] "m"(v), [f] "m"(f) : "eax", "ecx", "edx", "memory", "cc");
    QueryPerformanceCounter(&b);
    LARGE_INTEGER fq;
    QueryPerformanceFrequency(&fq);
    return (b.QuadPart - a.QuadPart) * 1000.0 / fq.QuadPart;
}
static void ToExt(double d, uint8_t* out) { __asm__ volatile("fldl %1\n\t" "fstpt %0\n\t" : "=m"(*(uint8_t(*)[10])out) : "m"(d)); }

static const uint8_t kFtolGame[39] = { 0x55, 0x8B, 0xEC, 0x83, 0xC4, 0xF4, 0x9B, 0xD9, 0x7D, 0xFE, 0x9B, 0x66, 0x8B, 0x45, 0xFE, 0x80, 0xCC, 0x0C, 0x66, 0x89,
                                       0x45, 0xFC, 0xD9, 0x6D, 0xFC, 0xDF, 0x7D, 0xF4, 0xD9, 0x6D, 0xFE, 0x8B, 0x45, 0xF4, 0x8B, 0x55, 0xF8, 0xC9, 0xC3 };
typedef void (*SpinPtr)(volatile LONG*);
static SpinPtr g_spin;
static volatile LONG* g_holderRun;
static DWORD WINAPI HolderMain(LPVOID p) { (void)p; g_spin(g_holderRun); return 0; }

static double Ms(LARGE_INTEGER a, LARGE_INTEGER b) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; }

int main(int argc, char** argv) {
    if (argc < 3) { printf("usage: test image.bin fastdxt.dll [load address]\n"); return 2; }
    unsigned long want = argc > 3 ? strtoul(argv[3], NULL, 16) : 0x10000000;
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char* base = (unsigned char*)VirtualAlloc((void*)want, n, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (base != (unsigned char*)want) { printf("could not map at 0x%08lx\n", want); return 2; }
    fread(base, 1, n, f); fclose(f);
    printf("image at 0x%08lx (%d relocations applied)\n", want, Relocate(base));
    HMODULE m = LoadLibraryA(argv[2]);
    InstallFn install = (InstallFn)GetProcAddress(m, "fastdxt_install");
    UninstallFn uninstall = (UninstallFn)GetProcAddress(m, "fastdxt_uninstall");
    EncodeFn encode = (EncodeFn)GetProcAddress(m, "fastdxt_encode");
    UncompFn uncomp = (UncompFn)GetProcAddress(m, "fastdxt_uncompressed");
    if (!install || !uninstall || !encode || !uncomp) { printf("cannot load %s\n", argv[2]); return 2; }
    int fails = 0;
#define CHECK(ok, ...) do { printf("%s ", (ok) ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!(ok)) fails++; } while (0)

    const int N = 20000;
    float* blocks = (float*)malloc(sizeof(float) * 64 * N);
    for (int i = 0; i < N; i++) MakeBlock(i % 5, i / 5, blocks + 64 * i);
    const uint32_t rva[3] = { 0x2f379c, 0x2f37b4, 0x2f38c8 };
    const int fmts[3] = { 1, 3, 5 }, bsz[3] = { 8, 16, 16 };
    uint8_t* outA = (uint8_t*)malloc(16 * N);
    uint8_t* outB = (uint8_t*)malloc(16 * N);
    for (int fi = 0; fi < 3; fi++) {
        int fmt = fmts[fi];
        EncFn orig = (EncFn)(base + rva[fi]);
        LARGE_INTEGER t0, t1, t2;
        QueryPerformanceCounter(&t0);
        int bad = 0;
        for (int i = 0; i < N; i++) bad |= orig(outA + 16 * i, blocks + 64 * i) != 0;
        QueryPerformanceCounter(&t1);
        for (int i = 0; i < N; i++) encode(fmt, outB + 16 * i, blocks + 64 * i);
        QueryPerformanceCounter(&t2);
        double se[2][5] = { { 0 } }, sa[2] = { 0 };
        long cnt[5] = { 0 };
        int transWrong[2] = { 0, 0 }, mism = 0;
        for (int i = 0; i < N; i++) {
            int da[16][4], db[16][4];
            Decode(fmt, outA + 16 * i, da);
            Decode(fmt, outB + 16 * i, db);
            const float* in = blocks + 64 * i;
            for (int t = 0; t < 16; t++) {
                int opaque = !(in[4 * t + 3] < 0.5f);
                if (fmt == 1) {
                    transWrong[0] += (da[t][3] == 0) == opaque;
                    transWrong[1] += (db[t][3] == 0) == opaque;
                    if (!opaque) continue;
                }
                for (int k = 0; k < 3; k++) {
                    int ref = (int)(in[4 * t + k] * 255.0f + 0.5f);
                    se[0][i % 5] += (da[t][k] - ref) * (da[t][k] - ref);
                    se[1][i % 5] += (db[t][k] - ref) * (db[t][k] - ref);
                }
                cnt[i % 5] += 3;
                if (fmt != 1) {
                    int ref = (int)(in[4 * t + 3] * 255.0f + 0.5f);
                    sa[0] += (da[t][3] - ref) * (da[t][3] - ref);
                    sa[1] += (db[t][3] - ref) * (db[t][3] - ref);
                }
            }
            mism += memcmp(outA + 16 * i, outB + 16 * i, bsz[fi]) != 0;
        }
        double ta = Ms(t0, t1), tb = Ms(t1, t2);
        printf("DXT%d: D3DX %.1f ms, fastdxt %.1f ms for %d blocks (%.1fx faster); %d blocks differ\n", fmt, ta, tb, N, ta / tb, mism);
        const char* kinds[5] = { "smooth", "textured", "edges", "noise", "flat" };
        double worstRatio = 0;
        for (int k = 0; k < 5; k++) {
            double ra = sqrt(se[0][k] / cnt[k]), rb = sqrt(se[1][k] / cnt[k]);
            printf("      %-9s colour RMSE  D3DX %6.2f  fastdxt %6.2f\n", kinds[k], ra, rb);
            if (k != 3 && rb / (ra + 0.5) > worstRatio) worstRatio = rb / (ra + 0.5);
        }
        CHECK(!bad, "DXT%d: the game's encoder ran on every block (returned 0)", fmt);
        CHECK(tb * (fmt == 5 ? 2 : 3) < ta, "DXT%d: fastdxt at least %dx faster (FFXI asks for DXT1 and DXT3)", fmt, fmt == 5 ? 2 : 3);
        CHECK(worstRatio < 1.25, "DXT%d: colour error no worse than D3DX's (+25%%) on real-world block kinds", fmt);
        if (fmt == 1) CHECK(transWrong[1] == 0, "DXT1: transparency exact (D3DX %d texels wrong, fastdxt %d)", transWrong[0], transWrong[1]);
        else {
            double ra = sqrt(sa[0] / (16.0 * N)), rb = sqrt(sa[1] / (16.0 * N));
            printf("      alpha RMSE  D3DX %6.2f  fastdxt %6.2f\n", ra, rb);
            CHECK(rb <= ra * 1.25 + 0.5, "DXT%d: alpha error no worse than D3DX's", fmt);
        }
    }

    // bump maps: the game's own normal-map generator (0x1e0a0) on random heights, x87 in single precision
    // as Direct3D sets it; kept for comparison after the patch is in
    typedef void(__attribute__((thiscall)) * BumpFn)(void*, void*, void*);
    static const int bw[6] = { 4, 8, 16, 64, 128, 256 }, bh[6] = { 4, 8, 16, 32, 64, 256 };
    uint32_t* bumpRef[6];
    uint8_t* bumpSrc[6];
    double bumpOrigMs = 0;
    unsigned oldcw = _controlfp(0, 0);
    _controlfp(_PC_24, _MCW_PC);
    for (int k = 0; k < 6; k++) {
        int w = bw[k], h = bh[k];
        bumpSrc[k] = (uint8_t*)malloc(w * h);
        for (int i = 0; i < w * h; i++) bumpSrc[k][i] = (uint8_t)(Rnd() * 256.0f);
        if (k == 5) for (int i = 0; i < w * h; i++) bumpSrc[k][i] = (uint8_t)(128 + 100 * sinf(i * 0.05f) * cosf((i / w) * 0.07f));   // a smooth one
        bumpRef[k] = (uint32_t*)calloc(w * h, 4);
        static uint8_t self[0x40], desc[0x40];
        static uint32_t rect[2];
        *(int16_t*)(self + 0x34) = (int16_t)w; *(int16_t*)(self + 0x36) = (int16_t)h;
        *(uint8_t**)(desc + 0x20) = bumpSrc[k];
        rect[0] = w * 4; rect[1] = (uint32_t)(uintptr_t)bumpRef[k];
        LARGE_INTEGER a, b2;
        QueryPerformanceCounter(&a);
        ((BumpFn)(base + 0x1e0a0))(self, desc, rect);
        QueryPerformanceCounter(&b2);
        bumpOrigMs += Ms(a, b2);
    }
    _controlfp(oldcw, _MCW_PC);

    // the patch itself
    uint8_t* text = base + 0x1000;
    size_t textLen = 0x330000;
    uint8_t* before = (uint8_t*)malloc(textLen);
    memcpy(before, text, textLen);
    int r = install(base);
    CHECK(r == 1, "install into the image");
    int same = 1;
    for (int fi = 0; fi < 3 && r == 1; fi++) {
        EncFn entry = (EncFn)(base + rva[fi]);
        for (int i = 0; i < 2000; i++) {
            uint8_t a[16], b[16];
            int ret = entry(a, blocks + 64 * i);
            encode(fmts[fi], b, blocks + 64 * i);
            same &= ret == 0 && memcmp(a, b, bsz[fi]) == 0;
        }
    }
    CHECK(same, "the game's three entry points now give fastdxt's blocks (and return 0)");
    {
        int exact = 1, texels = 0;
        double fastMs = 0;
        for (int k = 0; k < 6 && r == 1; k++) {
            int w = bw[k], h = bh[k];
            uint32_t* out = (uint32_t*)calloc(w * h, 4);
            static uint8_t self[0x40], desc[0x40];
            static uint32_t rect[2];
            *(int16_t*)(self + 0x34) = (int16_t)w; *(int16_t*)(self + 0x36) = (int16_t)h;
            *(uint8_t**)(desc + 0x20) = bumpSrc[k];
            rect[0] = w * 4; rect[1] = (uint32_t)(uintptr_t)out;
            LARGE_INTEGER a, b2;
            QueryPerformanceCounter(&a);
            ((BumpFn)(base + 0x1e0a0))(self, desc, rect);   // now our code
            QueryPerformanceCounter(&b2);
            fastMs += Ms(a, b2);
            for (int i = 0; i < w * h; i++) if (out[i] != bumpRef[k][i]) { if (exact) printf("      bump %dx%d texel %d: game %08x ours %08x\n", w, h, i, bumpRef[k][i], out[i]); exact = 0; }
            texels += w * h;
            free(out);
        }
        printf("      bump maps: %d texels, game %.2f ms, fastdxt %.2f ms (%.1fx faster)\n", texels, bumpOrigMs, fastMs, bumpOrigMs / fastMs);
        CHECK(texels > 0 && exact, "bump maps: every texel identical to the game's own generator (6 sizes, 4x4 to 256x256)");
        CHECK(texels > 0 && fastMs * 2 < bumpOrigMs, "bump maps: at least 2x faster");
    }
    // DXT2/DXT4 wrappers (premultiply, then the DXT3/DXT5 entry) go through it too
    {
        uint8_t a[16];
        int ret = ((EncFn)(base + 0x2f3d60))(a, blocks);
        CHECK(ret == 0, "DXT2 wrapper runs through the patched DXT3 entry");
    }
    CHECK(uninstall() == 1 && memcmp(before, text, textLen) == 0, "uninstall: code identical to before");
    // the no-compression switch: the compressed path's 'DXT3' / 'DXT1' format constants become A8R8G8B8 / A1R5G5B5
    {
        uint32_t* f3 = (uint32_t*)(base + 0x39c6c);
        uint32_t* f1 = (uint32_t*)(base + 0x39cfd);
        int on = uncomp(base, 1) == 1 && *f3 == 0x15 && *f1 == 0x19;
        int again = uncomp(base, 1) == 1 && *f3 == 0x15;
        int off = uncomp(base, 0) == 1 && *f3 == 0x33545844 && *f1 == 0x31545844;
        CHECK(on && again && off, "no-compression: 'DXT3'/'DXT1' -> A8R8G8B8/A1R5G5B5, idempotent, and back");
        CHECK(memcmp(before, text, textLen) == 0, "no-compression off: code identical to before");
    }
    // __ftol: the game's own vs fisttp in place, on awkward values under every rounding/precision mode
    {
        typedef int (*FtolOnFn)(void*, int);
        FtolOnFn ftolOn = (FtolOnFn)GetProcAddress(m, "fastdxt_ftol");
        static uint8_t vals[20000][10];
        int nv = 0;
        const double special[] = { 0.0, -0.0, 0.5, -0.5, 0.49999999999, 1.5, -1.5, 2.5, -2.5, 123456.789, -123456.789, 2147483647.5, 2147483648.0,
                                   -2147483648.5, -2147483649.0, 4294967296.75, 4611686018427387904.5, 9223372036854774784.0, 9223372036854775808.0,
                                   -9223372036854775808.0, -9223372036854777856.0, 1e30, -1e30, 1e-310, -1e-310, 1.0 / 0.0, -1.0 / 0.0, 0.0 / 0.0, 255.999, -0.9999 };
        for (size_t i = 0; i < sizeof(special) / sizeof(special[0]); i++) ToExt(special[i], vals[nv++]);
        // values with more fraction bits than a double: 64-bit mantissa just above/below integers
        for (int e = 0; e < 63 && nv < 400; e++) {
            uint8_t* v = vals[nv++];
            uint64_t man = 0xC000000000000001ull;   // 1.5 + 2^-63 of the top bit
            memcpy(v, &man, 8);
            uint16_t se = (uint16_t)(16383 + e);
            memcpy(v + 8, &se, 2);
            v = vals[nv++];
            memcpy(v, &man, 8);
            se |= 0x8000;
            memcpy(v + 8, &se, 2);
        }
        while (nv < 20000) {   // wide random range, both signs
            double mag = pow(2.0, Rnd() * 70.0 - 4.0);
            ToExt((Rnd() < 0.5 ? -1 : 1) * mag * (1.0 + Rnd()), vals[nv++]);
        }
        static const uint16_t rcs[4] = { 0x0000, 0x0400, 0x0800, 0x0C00 }, pcs[3] = { 0x0000, 0x0200, 0x0300 };
        static uint32_t ref[12][20000][2];
        static uint16_t refCw[12][20000];
        g_ftolFn = base + 0x311c6c;
        for (int c = 0; c < 12; c++)
            for (int i = 0; i < nv; i++) {
                g_cwIn = 0x003F | rcs[c % 4] | pcs[c / 4];
                memcpy(g_ext, vals[i], 10);
                CallFtol();
                ref[c][i][0] = g_lo; ref[c][i][1] = g_hi; refCw[c][i] = g_cwOut;
            }
        LARGE_INTEGER a, b2;
        QueryPerformanceCounter(&a);
        for (int k = 0; k < 20; k++) for (int i = 0; i < nv; i++) { g_cwIn = 0x003F; memcpy(g_ext, vals[i], 10); CallFtol(); }
        QueryPerformanceCounter(&b2);
        double origMs = FtolLoopMs(base + 0x311c6c);
        int r1 = ftolOn ? ftolOn(base, 1) : 0;
        CHECK(r1 == 1 && memcmp(base + 0x311c6c, "\x83\xEC\x08\xDD\x0C\x24", 6) == 0, "__ftol: fisttp version written in place");
        int same = 1, cwKept = 1, popped = 1, shown = 0;
        for (int c = 0; c < 12 && r1 == 1; c++)
            for (int i = 0; i < nv; i++) {
                g_cwIn = 0x003F | rcs[c % 4] | pcs[c / 4];
                memcpy(g_ext, vals[i], 10);
                CallFtol();
                if (g_lo != ref[c][i][0] || g_hi != ref[c][i][1]) {
                    if (shown++ < 3) printf("      ftol mismatch cw %04x value %d: game %08x%08x ours %08x%08x\n", g_cwIn, i, ref[c][i][1], ref[c][i][0], g_hi, g_lo);
                    same = 0;
                }
                cwKept &= g_cwOut == refCw[c][i];   // as the original leaves it (the x87 reads one reserved bit back as 1)
                popped &= ((g_swAfter >> 11) & 7) == ((g_swBefore >> 11) & 7);
            }
        QueryPerformanceCounter(&a);
        for (int k = 0; k < 20; k++) for (int i = 0; i < nv; i++) { g_cwIn = 0x003F; memcpy(g_ext, vals[i], 10); CallFtol(); }
        QueryPerformanceCounter(&b2);
        double fastMs = FtolLoopMs(base + 0x311c6c);
        printf("      __ftol: 1,000,000 calls after x87 work: game %.2f ms, fisttp %.2f ms (%.1fx faster)\n", origMs, fastMs, origMs / fastMs);
        CHECK(r1 == 1 && same, "__ftol: identical int64 for 20000 values x 4 rounding modes x 3 precisions (NaN, inf, +-2^63, 80-bit fractions)");
        CHECK(r1 == 1 && cwKept && popped, "__ftol: control word unchanged and the x87 stack popped once, as before");
        int r0 = ftolOn ? ftolOn(base, 0) : 0;
        CHECK(r0 == 1 && memcmp(base + 0x311c6c, kFtolGame, 39) == 0, "__ftol: undo restores the original 39 bytes");
    }
    // stall sampler: a 150 ms "frame" spent in one function must be reported, with this exe as the caller
    {
        typedef int (*StartFn)(const char*, int);
        typedef void (*VoidFn)(void);
        typedef int (*IntFn)(void);
        StartFn sstart = (StartFn)GetProcAddress(m, "fastdxt_sampler_start");
        VoidFn sframe = (VoidFn)GetProcAddress(m, "fastdxt_frame"), sstop = (VoidFn)GetProcAddress(m, "fastdxt_sampler_stop");
        IntFn slong = (IntFn)GetProcAddress(m, "fastdxt_long_frames");
        char logp[MAX_PATH];
        GetTempPathA(MAX_PATH, logp);
        strcat(logp, "fastdxt-test-stalls.log");
        DeleteFileA(logp);
        // a named worker like DXVK's, busy in the game's DXT1 encoder while the "game" frame runs long
        g_workBase = base; g_workBlocks = blocks; g_workRun = 1;
        HANDLE worker = CreateThread(0, 0, Worker, 0, 0, 0);
        typedef HRESULT(WINAPI * SetDescFn)(HANDLE, PCWSTR);
        SetDescFn setDesc = (SetDescFn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetThreadDescription");
        if (setDesc) setDesc(worker, L"dxvk-cs-test");
        // a thread "inside Direct3D" (the stand-in d3d9.dll), as a device-lock holder would be
        char fake[MAX_PATH];
        GetModuleFileNameA(0, fake, MAX_PATH);
        strcpy(strrchr(fake, '\\') + 1, "fake\\d3d9.dll");
        HMODULE fd3d = LoadLibraryA(fake);
        typedef void (*SpinFn)(volatile LONG*);
        SpinFn spin = fd3d ? (SpinFn)GetProcAddress(fd3d, "spin") : 0;
        static volatile LONG holderRun = 1;
        g_spin = spin; g_holderRun = &holderRun;
        HANDLE holder = spin ? CreateThread(0, 0, HolderMain, 0, 0, 0) : 0;   // started here, calling into "d3d9": counts
        HANDLE own = spin ? CreateThread(0, 0, (LPTHREAD_START_ROUTINE)(void*)spin, (LPVOID)&holderRun, 0, 0) : 0;   // started in "d3d9": does not
        int started = sstart && sstart(logp, 50);
        for (int k = 0; k < 5; k++) { Sleep(8); sframe(); }      // short frames: nothing logged
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        volatile uint8_t out[16];
        do {   // a long frame inside the game's own DXT3 encoder
            for (int i = 0; i < 200; i++) ((EncFn)(base + 0x2f37b4))((uint8_t*)out, blocks + 64 * i);
            QueryPerformanceCounter(&b);
        } while (Ms(a, b) < 150);
        sframe();
        Sleep(30);
        sframe();
        Sleep(20);
        // several short frames while the sampler cannot look: not a long frame
        for (int k = 0; k < 12; k++) { Sleep(6); sframe(); }
        Sleep(20);
        sstop();
        g_workRun = 0;
        WaitForSingleObject(worker, 2000);
        holderRun = 0;
        if (holder) WaitForSingleObject(holder, 2000);
        if (own) WaitForSingleObject(own, 2000);
        char txt[8192] = { 0 };
        FILE* lf = fopen(logp, "rb");
        if (lf) { fread(txt, 1, sizeof(txt) - 1, lf); fclose(lf); }
        printf("      %s", txt);
        char want[32];
        sprintf(want, "0x%08x", (unsigned)(uintptr_t)(base + 0x2f3000));   // the image is not a loaded module: raw addresses
        CHECK(started && slong() == 1 && strstr(txt, "long frame 1") && strstr(txt, "test.exe+"),
              "stall sampler: one long frame reported, with samples and this program among the callers");
        CHECK(strstr(txt, "0x102f") || strstr(txt, "0x0e8f") || strstr(txt, "0x0eb") , "stall sampler: the hot code is in the game's DXT3 encoder range");
        CHECK(setDesc && strstr(txt, "dxvk-cs-test ("), "stall sampler: the named worker thread is sampled and reported too");
        CHECK(holder && strstr(txt, "(started at test.exe+"), "stall sampler: a thread calling into d3d9.dll is found and named by its start address");
        CHECK(own && !strstr(txt, "(started at d3d9.dll+"), "stall sampler: a thread that started inside d3d9.dll (like DXVK's own) is not reported");
        (void)want;
    }
    printf("%d failed\n", fails);
    return fails ? 1 : 0;
}
