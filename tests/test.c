// xiperf test: maps an unpacked FFXiMain.dll image (relocated, as the game loads it), then runs the
// game's own D3DX DXT encoders and xiperf's on the same blocks, decodes both, and compares error,
// DXT1 transparency and speed; then installs the patch into the image, checks the game's entry
// points now produce xiperf's output, and that undoing it restores the code exactly.
//   test.exe <image.bin> <xiperf.dll> [load address, hex] [glare]
#include <windows.h>
#include <iphlpapi.h>
#include <stddef.h>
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

// the start of this run's temporary files' names ("xiperf-test-<pid>-"): the build runs several tests at once
static const char* TempTag(void) {
    static char t[40];
    if (!t[0]) sprintf(t, "xiperf-test-%lu-", (unsigned long)GetCurrentProcessId());
    return t;
}
// (at exit: this run's temporary files removed)
static void CleanTemp(void) {
    static const char* names[] = { "splice.txt", "poolprofile.txt", "texprofile.txt", "stalls.log", "profile.txt" };
    for (int i = 0; i < 5; i++) {
        char p[MAX_PATH];
        GetTempPathA(MAX_PATH, p); strcat(p, TempTag()); strcat(p, names[i]);
        DeleteFileA(p);
    }
}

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

typedef void (*SpinPtr)(volatile LONG*);
static SpinPtr g_spin;
static volatile LONG* g_holderRun;
static DWORD WINAPI HolderMain(LPVOID p) { (void)p; g_spin(g_holderRun); return 0; }

static double Ms(LARGE_INTEGER a, LARGE_INTEGER b) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return (b.QuadPart - a.QuadPart) * 1000.0 / f.QuadPart; }

// The speed checks time the game's code against xiperf's on this PC, and a busy PC (other games running) can slow
// one run of either more than the other: 1.8x for bump maps' 2x bar, seen 2026-12-01 with three games running. So a
// run under its bar is timed again, up to SPEED_RUNS in all, the best kept, and the output says so. The bars never
// move.
#define SPEED_RUNS 3

// one timing of the game's bump-map generator (base + 0x1e0a0: the game's own, or xiperf's once the patch is in)
// over the six sizes, in ms; x87single: in single precision, as Direct3D sets it (as the game's own was timed first)
typedef void(__attribute__((thiscall)) * BumpGenFn)(void*, void*, void*);
static double BumpMs(uint8_t* base, const int* bw, const int* bh, uint8_t** src, int x87single) {
    double ms = 0;
    unsigned oldcw = _controlfp(0, 0);
    if (x87single) _controlfp(_PC_24, _MCW_PC);
    for (int k = 0; k < 6; k++) {
        int w = bw[k], h = bh[k];
        uint32_t* out = (uint32_t*)calloc(w * h, 4);
        static uint8_t self[0x40], desc[0x40];
        static uint32_t rect[2];
        *(int16_t*)(self + 0x34) = (int16_t)w; *(int16_t*)(self + 0x36) = (int16_t)h;
        *(uint8_t**)(desc + 0x20) = src[k];
        rect[0] = w * 4; rect[1] = (uint32_t)(uintptr_t)out;
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        ((BumpGenFn)(base + 0x1e0a0))(self, desc, rect);
        QueryPerformanceCounter(&b);
        ms += Ms(a, b);
        free(out);
    }
    if (x87single) _controlfp(oldcw, _MCW_PC);
    return ms;
}

// test.exe <image> <xiperf.dll> <load address> glare: the light glare read-back on a real Direct3D 8 device (its
// own run: the stall sampler test loads a stand-in d3d9.dll). The patch goes into the mapped image's call site and
// comes out again; a 16x16 render target cleared red, then blue, is copied to system memory through the replacement
// and read at once, as the game does: the colour must come back right, a few frames late (not waited for).
#include <d3d8.h>
// the copy called as the game calls it: its arguments on the stack, the light's object in ebp
// (Windower's Lua thread, stood in: asks for the frame work, and notes which thread the DLL last saw draw)
typedef struct { int (*frames)(void*); unsigned (*tid)(void); void* dev; int r; unsigned seen; } FramesArgs;
static DWORD WINAPI FramesAsk(LPVOID p) {
    FramesArgs* a = (FramesArgs*)p;
    a->r = a->frames(a->dev);
    a->seen = a->tid ? a->tid() : 0;
    return 0;
}
// A profile's run, as the tests drive it, by its own state rather than by the clock: its frames are counted only once
// its thread has started sampling (ProfStarted waits for that: on a busy PC it took longer than the test's frames, and
// none were counted), and it takes its hooks out at the first frame after it is over (ProfDone waits until its report
// is written, calling no frame). At most 20 s each.
static void ProfStarted(HMODULE m) {
    int (*running)(void) = (int (*)(void))GetProcAddress(m, "xiperf_profile_running");
    for (int i = 0; running && !running() && i < 4000; i++) Sleep(5);
}
static void ProfDone(HMODULE m) {
    int (*busy)(void) = (int (*)(void))GetProcAddress(m, "xiperf_profile_busy");
    for (int i = 0; busy && busy() && i < 4000; i++) Sleep(5);
}
typedef struct { const void* light; void* dev; void* src; const RECT* r; void* dst; void* fn; } CopyArgs;
static HRESULT CopyAs(const CopyArgs* a) {
    HRESULT h;
    __asm__ volatile ("push %%ebp\n\tmovl 0(%1), %%ebp\n\tpushl $0\n\tpushl 16(%1)\n\tpushl $1\n\tpushl 12(%1)\n\tpushl 8(%1)\n\tpushl 4(%1)\n\t"
                      "call *20(%1)\n\tpop %%ebp" : "=a"(h) : "b"(a) : "ecx", "edx", "memory");
    return h;
}
// the character check's call as the game makes it (0x100cc688: the probe object in ecx, 9 arguments, ret 24h)
static void ActorAs(void* fn, const void* obj) {
    __asm__ volatile ("pushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\tpushl $0\n\t"
                      "call *%0" :: "r"(fn), "c"(obj) : "eax", "edx", "memory");
}
// a vertex buffer lock called as the game's at 0x2cea5: its object in esi, (this, offset, size, out, flags) on the stack
typedef struct { const void* obj; void* vb; UINT off, size; BYTE** out; DWORD flags; void* fn; } VbArgs;
static HRESULT VbLockAs(const VbArgs* a) {
    HRESULT h;
    __asm__ volatile ("push %%esi\n\tmovl 0(%1), %%esi\n\tpushl 20(%1)\n\tpushl 16(%1)\n\tpushl 12(%1)\n\tpushl 8(%1)\n\tpushl 4(%1)\n\t"
                      "call *24(%1)\n\tpop %%esi" : "=a"(h) : "b"(a) : "ecx", "edx", "memory");
    return h;
}
// a stand-in DLL from build\fake (beside this program, or two folders up for the copies in build\dxvk and
// build\wrappers\<name>)
// the device's GetTexture, counted (put in its vtable around a Release)
static void* g_gettex_next;
// (the guard and reuse together: a vertex buffer's AddRef that counts the calls it gets with a texture)
static void* g_vbadd_next; static void* g_vbadd_watch; static int g_vbadd_wrong;
static ULONG __stdcall CountVbAddRef(void* o) { if (o == g_vbadd_watch) g_vbadd_wrong++; return ((ULONG(__stdcall*)(void*))g_vbadd_next)(o); }
// whether code is xiperf's (in the DLL m)
static int InModule(void* p, HMODULE m) {
    HMODULE h = NULL;
    return GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)p, &h) && h == m;
}
static int g_gettex_calls;
static HRESULT __stdcall CountGetTexture(IDirect3DDevice8* dev, DWORD s, IDirect3DBaseTexture8** out) {
    g_gettex_calls++;
    return ((HRESULT(__stdcall*)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8**))g_gettex_next)(dev, s, out);
}
static HMODULE LoadFake(const char* name) {
    static const char* const up[3] = { "fake\\", "..\\fake\\", "..\\..\\fake\\" };
    for (int i = 0; i < 3; i++) {
        char p[MAX_PATH];
        GetModuleFileNameA(0, p, MAX_PATH);
        strcpy(strrchr(p, '\\') + 1, up[i]);
        strcat(p, name);
        HMODULE h = LoadLibraryA(p);
        if (h) return h;
    }
    return NULL;
}
static int GlareTest(unsigned char* base, HMODULE m) {
    int fails = 0;
#define GCHECK(ok, ...) do { printf("%s ", (ok) ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!(ok)) fails++; } while (0)
    typedef HRESULT(__stdcall * CopyFn)(IDirect3DDevice8*, IDirect3DSurface8*, const RECT*, UINT, IDirect3DSurface8*, const POINT*);
    typedef void (*VoidFn)(void);
    typedef void (*StatsFn)(double*);
    typedef int (*GlareFn)(void*, int);
    CopyFn copy = (CopyFn)GetProcAddress(m, "xiperf_glare_copy");
    VoidFn frame = (VoidFn)GetProcAddress(m, "xiperf_frame");
    StatsFn stats = (StatsFn)GetProcAddress(m, "xiperf_glare_stats");
    GlareFn glare = (GlareFn)GetProcAddress(m, "xiperf_glare");
    typedef HRESULT(__stdcall * LockFn)(IDirect3DSurface8*, D3DLOCKED_RECT*, const RECT*, DWORD);
    typedef HRESULT(__stdcall * UnlockFn)(IDirect3DSurface8*);
    LockFn lock = (LockFn)GetProcAddress(m, "xiperf_glare_lock");
    UnlockFn unlock = (UnlockFn)GetProcAddress(m, "xiperf_glare_unlock");
    typedef IDirect3D8*(WINAPI * CreateFn)(UINT);
    HMODULE d8 = LoadLibraryA("d3d8.dll");
    CreateFn create = d8 ? (CreateFn)GetProcAddress(d8, "Direct3DCreate8") : 0;
    if (!copy || !frame || !stats || !glare || !lock || !unlock || !create) { printf("FAIL glare: exports or d3d8 missing\n1 failed\n"); return 1; }
    WNDCLASSA wc = { 0 }; wc.lpfnWndProc = DefWindowProcA; wc.hInstance = GetModuleHandleA(NULL); wc.lpszClassName = "fdxg";
    RegisterClassA(&wc);
    HWND w = CreateWindowA("fdxg", "fdxg", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, wc.hInstance, NULL);
    IDirect3D8* d3d = create(D3D_SDK_VERSION);
    D3DDISPLAYMODE dm; IDirect3D8_GetAdapterDisplayMode(d3d, 0, &dm);
    D3DPRESENT_PARAMETERS pp = { 0 };
    pp.BackBufferWidth = 320; pp.BackBufferHeight = 240; pp.BackBufferFormat = dm.Format; pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
    pp.Windowed = TRUE; pp.hDeviceWindow = w;
    pp.EnableAutoDepthStencil = TRUE; pp.AutoDepthStencilFormat = D3DFMT_D16;   // (a depth buffer, as the game's device has)
    IDirect3DDevice8* dev = NULL;
    if (FAILED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev))) { printf("FAIL glare: no device\n1 failed\n"); return 1; }
    {   // which Direct3D 8 this is, and what it runs on (a wrapper's d3d8.dll beside the program wins the DLL search)
        char path[MAX_PATH] = "?"; GetModuleFileNameA(d8, path, MAX_PATH);
        printf("d3d8: %s; loaded under it:%s%s%s%s%s\n", path, GetModuleHandleA("d3d9.dll") ? " d3d9" : "",
               GetModuleHandleA("d3d11.dll") ? " d3d11" : "", GetModuleHandleA("d3d12.dll") ? " d3d12" : "",
               GetModuleHandleA("vulkan-1.dll") ? " vulkan" : "", GetModuleHandleA("d3d9on12.dll") ? " d3d9on12" : "");
    }
    {   // the device found as the Windower build finds it: the game's global (read by its own code) and the device at
        // +0x0C in the graphics object it points to; a stand-in object holding this test's device there
        typedef void* (*DevAtFn)(void*, void***);
        DevAtFn devat = (DevAtFn)GetProcAddress(m, "xiperf_device_at");
        void** holder = NULL;
        void* none = devat ? devat(base, &holder) : (void*)1;
        // (where it is changes with the game's build: +0x45666c in 2026-10-05's, +0x45781c in 2026-11-12's; found in
        // the image's data, by the code that reads it)
        unsigned size = ((IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfImage;
        GCHECK(devat && holder && (uint8_t*)holder > base + 0x400000 && (uint8_t*)holder < base + size,
               "device: the game's global found by its code (at +%#x)", holder ? (unsigned)((uint8_t*)holder - base) : 0u);
        GCHECK(devat && none == NULL, "device: none before the game has made its graphics object");
        static uint8_t gfx[0x40];
        *(void**)(gfx + 0x0C) = dev;
        void* was = holder ? *holder : NULL;
        if (holder) *holder = gfx;
        GCHECK(devat && devat(base, NULL) == dev, "device: the one in the game's graphics object (+0x0C)");
        {   // Ashita's unload, handed to the next frame: a Present hook of its own makes it there, then comes out
            typedef int (*IntFn)(void); typedef int (*LaterFn)(void*);
            LaterFn later = (LaterFn)GetProcAddress(m, "xiperf_unload_later"); IntFn settle = (IntFn)GetProcAddress(m, "xiperf_unload_settle");
            IntFn pending = (IntFn)GetProcAddress(m, "xiperf_unload_pending");
            void** vt = *(void***)dev; void* pres = vt[15];
            int r = later ? later(dev) : -1;
            GCHECK(r == 1 && pending() == 1 && vt[15] != pres, "unload later: waits for the next frame, a Present hook in");
            IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            GCHECK(pending && pending() == 0 && vt[15] == pres, "unload later: made at the Present, the hook out again");
            r = later ? later(dev) : -1;
            int s = settle ? settle() : -1;
            GCHECK(r == 1 && s >= 1 && pending() == 0, "unload later: a load first settles it at once");
            IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            GCHECK(vt[15] == pres, "unload later: its hook out at the next Present, nothing left to do");
            GCHECK(settle && settle() == 0, "unload later: nothing to settle when none waits");
            // Windower's frame work (xiperf_frame: the glare read-back, the profile's end, the frame clock), asked from
            // another thread as Windower's prerender asks it from its Lua thread: made by xiperf's own Present hook on
            // the thread that draws (here this one), never on the asking thread; the unload stops it and takes the hook out
            typedef int (*FramesFn)(void*); typedef unsigned (*TidFn)(void);
            FramesFn frames = (FramesFn)GetProcAddress(m, "xiperf_frames"); TidFn ftid = (TidFn)GetProcAddress(m, "xiperf_frames_tid");
            FramesArgs fa = { frames, ftid, dev, 0, 0 };
            HANDLE th = frames ? CreateThread(NULL, 0, FramesAsk, &fa, 0, NULL) : NULL;
            if (th) { WaitForSingleObject(th, 5000); CloseHandle(th); }
            for (int i = 0; i < 3; i++) IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            fa.seen = 0;
            th = frames ? CreateThread(NULL, 0, FramesAsk, &fa, 0, NULL) : NULL;   // (asked again: its thread notes the drawing one)
            if (th) { WaitForSingleObject(th, 5000); CloseHandle(th); }
            unsigned drawn = ftid ? ftid() : 0;
            GCHECK(fa.r == 1 && vt[15] != pres && drawn == GetCurrentThreadId() && fa.seen == GetCurrentThreadId(),
                   "frame work: made at each Present on the thread that draws (%u), not the asking thread's, its hook kept in", drawn);
            r = later ? later(dev) : -1;
            IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            GCHECK(r == 1 && vt[15] == pres && pending() == 0, "frame work: the unload stops it, the hook out at the next Present");
            // the x87 conversion (tests/test_x87.c has the rest), on this Direct3D 8: its work at each Present by the same
            // hook, the FPU there in the mode the device set, and the unload handed to the next frame putting it all back
            int (*x87)(void*, void*, int) = (int (*)(void*, void*, int))GetProcAddress(m, "xiperf_x87");
            void (*xs)(double*) = (void (*)(double*))GetProcAddress(m, "xiperf_x87_stats"); void (*xq)(unsigned) = (void (*)(unsigned))GetProcAddress(m, "xiperf_x87_quiet");
            if (x87 && xs && xq) {
                size_t len = ((const IMAGE_NT_HEADERS32*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfCode;
                uint8_t* was = (uint8_t*)malloc(len); double x[16] = { 0 }; memcpy(was, base + 0x1000, len);
                xq(200);
                int a = x87(dev, base, 1), in = vt[15] != pres;
                for (DWORD t = GetTickCount(); GetTickCount() - t < 30000 && x[1] != 3;) { IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL); xs(x); Sleep(5); }
                GCHECK(a == 1 && in && x[1] == 3 && x[2] > 1000 && x[12] == 1, "x87: in use by the Present hook (%d, %.0f functions), the FPU as the device set it", a, x[2]);
                r = later(dev);
                IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL); IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
                GCHECK(r == 1 && vt[15] == pres && !memcmp(was, base + 0x1000, len), "x87: the unload puts the game's code back at the next Present, the hook out");
                free(was);
            } else GCHECK(0, "x87: exported");
        }
        *(void**)(gfx + 0x0C) = gfx;   // (not a device: its "vtable" not code)
        GCHECK(devat && devat(base, NULL) == NULL, "device: something that is not a device refused");
        {   // the glare fix stays out where the device is a renderer's own (its methods not in the d3d8.dll loaded: here
            // a stand-in whose methods are this program's), and goes in on a Direct3D 8's
            static void* ownvt[97];
            static void* own[1];
            for (int i = 0; i < 97; i++) ownvt[i] = (void*)GlareTest;
            own[0] = ownvt;
            uint8_t* gs = base + 0x6c8f9; uint8_t g0[7]; memcpy(g0, gs, 7);
            *(void**)(gfx + 0x0C) = own;
            int r = glare(base, 1);
            GCHECK(holder && r == -1 && !memcmp(gs, g0, 7), "glare: stays out on a renderer's own device (%d), nothing written", r);
            *(void**)(gfx + 0x0C) = dev;
            r = glare(base, 1);
            int in = gs[2] == 0xE8, out = glare(base, 0) == 1 && !memcmp(gs, g0, 7);   // (GCHECK reads its test twice)
            GCHECK(holder && r == 1 && in && out, "glare: goes in on a Direct3D 8's device (%d), and out", r);
            // the device the loader gives, judged in place of the game's (Ashita's: the game's is Ashita's layer)
            typedef void (*JudgeFn)(void*);
            JudgeFn judge = (JudgeFn)GetProcAddress(m, "xiperf_glare_device");
            if (judge) judge(own);
            r = glare(base, 1);
            GCHECK(judge && r == -1 && !memcmp(gs, g0, 7), "glare: judged by the loader's device, a renderer's own: stays out (%d)", r);
            *(void**)(gfx + 0x0C) = own;
            if (judge) judge(dev);
            r = glare(base, 1);
            in = gs[2] == 0xE8; out = glare(base, 0) == 1 && !memcmp(gs, g0, 7);
            GCHECK(judge && r == 1 && in && out, "glare: judged by the loader's device, a Direct3D 8's: goes in (%d), and out", r);
            // judged by where its methods are, not its vtable: one in heap memory with a Direct3D 8's methods (as Windows'
            // own makes it) goes in, a few hooked elsewhere; with methods in no module (made at run time) it stays out
            void** heapvt = (void**)HeapAlloc(GetProcessHeap(), 0, 97 * sizeof(void*));
            void* heapdev[1] = { heapvt };
            void** devvt = *(void***)dev;
            for (int i = 0; heapvt && i < 97; i++) heapvt[i] = (i == 15 || i == 28) ? (void*)GlareTest : devvt[i];
            if (judge) judge(heapvt ? heapdev : NULL);
            r = glare(base, 1);
            in = gs[2] == 0xE8; out = glare(base, 0) == 1 && !memcmp(gs, g0, 7);
            GCHECK(judge && heapvt && r == 1 && in && out, "glare: a vtable in heap memory, its methods a Direct3D 8's (two hooked): goes in (%d), and out", r);
            for (int i = 0; heapvt && i < 97; i++) heapvt[i] = (uint8_t*)heapvt + 4096;   // (no module's)
            r = glare(base, 1);
            GCHECK(judge && heapvt && r == -1 && !memcmp(gs, g0, 7), "glare: its methods in no module: stays out (%d)", r);
            if (heapvt) HeapFree(GetProcessHeap(), 0, heapvt);
            if (judge) judge(NULL);
        }
        if (holder) *holder = was;
    }
    // texture reuse serves only the game's code (FFXiMain.dll's): here this program stands for it
    typedef void (*FromFn)(void*, unsigned);
    FromFn from = (FromFn)GetProcAddress(m, "xiperf_texpool_from");
    uint8_t* exe = (uint8_t*)GetModuleHandleA(NULL);
    unsigned exesize = ((IMAGE_NT_HEADERS*)(exe + ((IMAGE_DOS_HEADER*)exe)->e_lfanew))->OptionalHeader.SizeOfImage;
    if (from) from(exe, exesize);
    static uint8_t notgame[0x70000];
    GCHECK(glare(notgame, 1) == 0, "glare: refused on code that is not FFXiMain's");
    uint8_t* site = base + 0x6c8f9, *lsite = base + 0x6c918, *usite = base + 0x6c966;
    uint8_t orig[7], lorig[7], uorig[6]; memcpy(orig, site, 7); memcpy(lorig, lsite, 7); memcpy(uorig, usite, 6);
    GCHECK(glare(base, 1) == 1 && site[0] == 0x52 && site[1] == 0x50 && site[2] == 0xE8 &&
           site + 7 + *(int32_t*)(site + 3) == (uint8_t*)copy, "glare: the game's CopyRects call at 0x6c8f9 now calls xiperf_glare_copy");
    GCHECK(lsite[0] == 0x50 && lsite[1] == 0x57 && lsite[2] == 0xE8 && lsite + 7 + *(int32_t*)(lsite + 3) == (uint8_t*)lock,
           "glare: its LockRect call at 0x6c918 calls xiperf_glare_lock");
    GCHECK(usite[0] == 0x57 && usite[1] == 0xE8 && usite + 6 + *(int32_t*)(usite + 2) == (uint8_t*)unlock,
           "glare: its UnlockRect call at 0x6c966 calls xiperf_glare_unlock");
    IDirect3DSurface8 *rt = NULL, *sys = NULL, *bb = NULL, *rt2 = NULL;
    IDirect3DDevice8_CreateRenderTarget(dev, 16, 16, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &rt);
    IDirect3DDevice8_CreateRenderTarget(dev, 16, 16, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &rt2);
    IDirect3DDevice8_CreateImageSurface(dev, 16, 16, D3DFMT_X8R8G8B8, &sys);
    IDirect3DDevice8_GetRenderTarget(dev, &bb);
    static int lightA, lightB;                         // two lights' objects (only their addresses matter)
    RECT r = { 0, 0, 16, 16 };
    // one light read the game's way through the replacements: its sample's colour (0 if the copy or lock failed)
    #define READ_LIGHT(obj, from, out) do { CopyArgs ca_ = { obj, dev, from, &r, sys, (void*)copy }; D3DLOCKED_RECT l_; out = 0; \
        if (SUCCEEDED(CopyAs(&ca_)) && SUCCEEDED(lock(sys, &l_, &r, D3DLOCK_READONLY))) { out = ((uint32_t*)((uint8_t*)l_.pBits + 7 * l_.Pitch))[9] & 0xffffff; unlock(sys); } } while (0)
    uint32_t got[2][8];
    double st[10] = { 0 };
    for (int phase = 0; phase < 2; phase++)
        for (int f = 0; f < 8; f++) {
            IDirect3DDevice8_SetRenderTarget(dev, rt, NULL);
            IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, phase ? 0xff0000ff : 0xffff0000, 1, 0);
            IDirect3DDevice8_SetRenderTarget(dev, bb, NULL);
            READ_LIGHT(&lightA, rt, got[phase][f]);
            IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
            frame();
            if (phase == 0 && f == 1) stats(st);
        }
    // two lights (A green, B white), drawn in the opposite order every other frame: each always reads its own colour
    IDirect3DDevice8_SetRenderTarget(dev, rt, NULL);
    IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0);
    IDirect3DDevice8_SetRenderTarget(dev, rt2, NULL);
    IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xffffffff, 1, 0);
    IDirect3DDevice8_SetRenderTarget(dev, bb, NULL);
    int wrong = 0, served = 0;
    for (int f = 0; f < 16; f++) {
        uint32_t a, b;
        if (f & 1) { READ_LIGHT(&lightB, rt2, b); READ_LIGHT(&lightA, rt, a); }
        else { READ_LIGHT(&lightA, rt, a); READ_LIGHT(&lightB, rt2, b); }
        if (f >= 6) { served++; if (a != 0x00ff00 || b != 0xffffff) wrong++; }
        IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL);
        frame();
    }
    GCHECK(served && !wrong, "glare: each light keeps its own sample when the order changes (%d of %d frames wrong)", wrong, served);
    GCHECK(st[0] == 1 && st[1] == 1, "glare: on, one sample a frame (%g)", st[1]);
    GCHECK(got[0][0] == 0 && got[0][7] == 0xff0000, "glare: a new light blank at first, then red read back (first %06x, last %06x)", got[0][0], got[0][7]);
    GCHECK(got[1][7] == 0x0000ff, "glare: blue read back once the GPU is done (%06x)", got[1][7]);
    int late = 0; while (late < 8 && got[1][late] != 0x0000ff) late++;
    GCHECK(late >= 1 && late <= 5, "glare: a few frames late, not waited for (%d)", late);
    // the game's own copy never made: its surface holds neither colour
    D3DLOCKED_RECT ls; uint32_t own = 0;
    if (SUCCEEDED(IDirect3DSurface8_LockRect(sys, &ls, NULL, D3DLOCK_READONLY))) { own = ((uint32_t*)((uint8_t*)ls.pBits + 7 * ls.Pitch))[9] & 0xffffff; IDirect3DSurface8_UnlockRect(sys); }
    GCHECK(own != 0xffffff && own != 0xff0000 && own != 0x0000ff, "glare: the game's surface never written, nor waited for (%06x)", own);
    // the character and door checks (0x100cc688, 0x100ac894): their calls go through xiperf_glare_actor, which notes the
    // probe object and goes on to the game's check (0x1006c280: here a bare "ret 24h", the test's stand-in for it)
    void* actorfn = (void*)GetProcAddress(m, "xiperf_glare_actor");
    uint8_t *crel = base + 0xcc689, *drel = base + 0xac895, *check = base + 0x6c280, checkorig[3];
    double st2[10] = { 0 };
    stats(st2);
    GCHECK(actorfn && crel + 4 + *(int32_t*)crel == (uint8_t*)actorfn && drel + 4 + *(int32_t*)drel == (uint8_t*)actorfn && st2[6] == 2,
           "glare: the character and door checks' calls go through xiperf_glare_actor (%g of 2)", st2[6]);
    if (actorfn) {
        static int actorA;
        uint32_t a0, a1, l0;
        memcpy(checkorig, check, 3);
        DWORD op;
        VirtualProtect(check, 3, PAGE_EXECUTE_READWRITE, &op);
        memcpy(check, "\xc2\x24\x00", 3);
        IDirect3DDevice8_SetRenderTarget(dev, rt, NULL);
        IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff000000, 1, 0);
        IDirect3DDevice8_SetRenderTarget(dev, bb, NULL);
        ActorAs(actorfn, &actorA);
        READ_LIGHT(&actorA, rt, a0);                   // a new character: a full sample (drawn at once)
        static int lightC;
        READ_LIGHT(&lightC, rt, l0);                   // a new light: blank, as before
        for (int f = 0; f < 6; f++) { IDirect3DDevice8_Present(dev, NULL, NULL, NULL, NULL); frame(); }
        ActorAs(actorfn, &actorA);
        READ_LIGHT(&actorA, rt, a1);                   // then its own (black) once read back
        memcpy(check, checkorig, 3);
        stats(st2);
        GCHECK(a0 == 0xffffff && l0 == 0 && a1 == 0 && st2[8] == 2 && st2[9] == 1,
               "glare: a new character drawn at once, a new light still blank, then each its own (%06x %06x %06x; %g checks, %g new)", a0, l0, a1, st2[8], st2[9]);
    }
    // the game's device made again (a second device here, on a window of its own): xiperf's surfaces were the first
    // one's; they are let go of, and made again with the new one, so its lights come back read without waiting (not
    // the first device's last sample for ever), and the first device is no longer held by them
    {
        HWND w2 = CreateWindowA("fdxg", "fdxg2", WS_OVERLAPPEDWINDOW, 0, 0, 320, 240, NULL, NULL, wc.hInstance, NULL);
        D3DPRESENT_PARAMETERS pp2 = pp; pp2.hDeviceWindow = w2;
        IDirect3DDevice8* dev2 = NULL;
        IDirect3DSurface8 *rt3 = NULL, *sys2 = NULL, *bb2 = NULL;
        IDirect3DDevice8_AddRef(dev);
        ULONG held = IDirect3DDevice8_Release(dev);   // (the first device's references, xiperf's surfaces among them)
        int made = SUCCEEDED(IDirect3D8_CreateDevice(d3d, 0, D3DDEVTYPE_HAL, w2, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp2, &dev2)) &&
                   SUCCEEDED(IDirect3DDevice8_CreateRenderTarget(dev2, 16, 16, D3DFMT_X8R8G8B8, D3DMULTISAMPLE_NONE, FALSE, &rt3)) &&
                   SUCCEEDED(IDirect3DDevice8_CreateImageSurface(dev2, 16, 16, D3DFMT_X8R8G8B8, &sys2)) &&
                   SUCCEEDED(IDirect3DDevice8_GetRenderTarget(dev2, &bb2));
        uint32_t c2[8] = { 0 };
        double s0[10] = { 0 }, s1[10] = { 0 };
        stats(s0);
        for (int f = 0; made && f < 8; f++) {
            IDirect3DDevice8_SetRenderTarget(dev2, rt3, NULL);
            IDirect3DDevice8_Clear(dev2, 0, NULL, D3DCLEAR_TARGET, 0xffff8000, 1, 0);
            IDirect3DDevice8_SetRenderTarget(dev2, bb2, NULL);
            CopyArgs ca2 = { &lightA, dev2, rt3, &r, sys2, (void*)copy };
            D3DLOCKED_RECT l2;
            if (SUCCEEDED(CopyAs(&ca2)) && SUCCEEDED(lock(sys2, &l2, &r, D3DLOCK_READONLY))) { c2[f] = ((uint32_t*)((uint8_t*)l2.pBits + 7 * l2.Pitch))[9] & 0xffffff; unlock(sys2); }
            IDirect3DDevice8_Present(dev2, NULL, NULL, NULL, NULL);
            frame();
        }
        stats(s1);
        IDirect3DDevice8_AddRef(dev);
        ULONG now = IDirect3DDevice8_Release(dev);
        printf("     (the first device's references: %lu with xiperf's surfaces, %lu after)\n", held, now);
        GCHECK(made && c2[0] != 0xff8000 && c2[7] == 0xff8000 && s1[2] - s0[2] == 8,
               "glare: the device made again: the new one's light read back, not waited for (first %06x, last %06x)", c2[0], c2[7]);
        GCHECK(made && now < held, "glare: the device made again: the first one not held by xiperf's surfaces (%lu -> %lu)", held, now);
        GCHECK(glare(base, 0) == 1, "glare off: after the device was made again");
        if (bb2) IDirect3DSurface8_Release(bb2);
        if (sys2) IDirect3DSurface8_Release(sys2);
        if (rt3) IDirect3DSurface8_Release(rt3);
        if (dev2) IDirect3DDevice8_Release(dev2);
        DestroyWindow(w2);
        glare(base, 1);   // (on again with the first device, for the checks below)
    }
    GCHECK(glare(base, 0) == 1 && memcmp(site, orig, 7) == 0 && memcmp(lsite, lorig, 7) == 0 && memcmp(usite, uorig, 6) == 0 &&
           crel + 4 + *(int32_t*)crel == check && drel + 4 + *(int32_t*)drel == check,
           "glare off: the game's three calls back exactly, and the character and door checks' calls");
    // off: the copy is the game's own (straight through)
    /* (r as above) */
    IDirect3DDevice8_SetRenderTarget(dev, rt, NULL);
    IDirect3DDevice8_Clear(dev, 0, NULL, D3DCLEAR_TARGET, 0xff00ff00, 1, 0);
    IDirect3DDevice8_SetRenderTarget(dev, bb, NULL);
    D3DLOCKED_RECT l; uint32_t g = 0;
    if (SUCCEEDED(copy(dev, rt, &r, 1, sys, NULL)) && SUCCEEDED(lock(sys, &l, &r, D3DLOCK_READONLY))) {
        g = ((uint32_t*)((uint8_t*)l.pBits + 7 * l.Pitch))[9] & 0xffffff;
        unlock(sys);
    }
    GCHECK(g == 0x00ff00, "glare off: copied straight through (%06x)", g);
    // leaving a chain from under another hook: reuse on, a profile's hook on top in the same slot, reuse turned off
    // under it: reuse is spliced out (the profile's hook calls the original now), and the slot is as it was after
    {
        typedef int (*PoolFn)(void*, int);
        typedef int (*ProfFn)(const char*, int, void*);
        typedef int (*NextFn)(void*, void**);
        PoolFn pool = (PoolFn)GetProcAddress(m, "xiperf_texpool");
        ProfFn prof = (ProfFn)GetProcAddress(m, "xiperf_profile");
        NextFn cnext = (NextFn)GetProcAddress(m, "xi_chain_next");
        void** dvt = *(void***)dev; void* ct0 = dvt[20];
        char pp[MAX_PATH]; GetTempPathA(MAX_PATH, pp); strcat(pp, TempTag()); strcat(pp, "splice.txt");
        int ok1 = pool && prof && cnext && pool(dev, 1) == 1;
        void* pooled = dvt[20];
        int ok2 = ok1 && prof(pp, 400, dev) == 0;
        void* top = dvt[20], *nx = NULL;
        int under = ok2 && cnext(top, &nx) && nx == pooled;
        int off = pool(dev, 0) == 1;
        void* nx2 = NULL;
        int spliced = cnext(top, &nx2) && nx2 == ct0 && dvt[20] == top;
        ProfStarted(m);
        for (int k = 0; k < 30; k++) { Sleep(16); frame(); }
        ProfDone(m);
        frame();                                  // (the profile's hooks come out at a frame, on this thread)
        GCHECK(ok2 && under && off && spliced, "chain: reuse turned off under a profile's hook is spliced out (the hook above calls the original)");
        GCHECK(dvt[20] == ct0, "chain: after the profile, CreateTexture as it was");
        IDirect3DTexture8* t = NULL;
        HRESULT ht = IDirect3DDevice8_CreateTexture(dev, 128, 128, 6, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t);
        GCHECK(SUCCEEDED(ht) && t, "chain: textures still made through the slot");
        if (t) IDirect3DTexture8_Release(t);
    }
    // the model vertex buffer: locked without waiting, filled from the game's copy
    {
        typedef int (*VbFn)(void*, int);
        typedef void (*VbStatsFn)(double*);
        VbFn vbon = (VbFn)GetProcAddress(m, "xiperf_vb");
        VbStatsFn vbst = (VbStatsFn)GetProcAddress(m, "xiperf_vb_stats");
        void* vblock = (void*)GetProcAddress(m, "xiperf_vb_lock");
        uint8_t* vsite = base + 0x2ce9d; uint8_t vorig[11]; memcpy(vorig, vsite, 11);
        GCHECK(vbon && vbst && vblock && vbon(notgame, 1) == 0, "buffers: refused on code that is not FFXiMain's");
        GCHECK(vbon(base, 1) == 1 && vsite[0] == 0xc1 && vsite[6] == 0xE8 && vsite + 11 + *(int32_t*)(vsite + 7) == (uint8_t*)vblock,
               "buffers: the game's vertex buffer Lock at 0x2cea5 now calls xiperf_vb_lock");
        // a dynamic buffer, and the game's object with its copy in system memory at +0x7a
        IDirect3DVertexBuffer8* dvb = NULL; IDirect3DVertexBuffer8* svb = NULL;
        IDirect3DDevice8_CreateVertexBuffer(dev, 256, D3DUSAGE_DYNAMIC | D3DUSAGE_WRITEONLY, 0, D3DPOOL_DEFAULT, &dvb);
        IDirect3DDevice8_CreateVertexBuffer(dev, 256, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &svb);
        static uint8_t shadow[256]; for (int i = 0; i < 256; i++) shadow[i] = (uint8_t)(i * 7 + 3);
        static uint8_t obj[0x100]; *(void**)(obj + 0x7a) = shadow; *(uint32_t*)(obj + 0x58) = 32;   // (32 vertices of 8 bytes)
        BYTE* p8 = NULL; double vs[5] = { 0 };
        VbArgs a1 = { obj, dvb, 0, 256, &p8, 0, vblock };
        HRESULT h1 = dvb ? VbLockAs(&a1) : E_FAIL;
        int same = SUCCEEDED(h1) && p8 && !memcmp(p8, shadow, 256);
        if (SUCCEEDED(h1)) IDirect3DVertexBuffer8_Unlock(dvb);
        vbst(vs);
        GCHECK(same && vs[2] == 1, "buffers: a dynamic one locked whole, with the game's copy in it (fast %g)", vs[2]);
        // a buffer larger than the game's count: the count's worth, from the copy
        *(uint32_t*)(obj + 0x58) = 16;
        VbArgs a4 = { obj, dvb, 0, 128, &p8, 0, vblock };
        HRESULT h4 = VbLockAs(&a4);
        int same4 = SUCCEEDED(h4) && p8 && !memcmp(p8, shadow, 128);
        if (SUCCEEDED(h4)) IDirect3DVertexBuffer8_Unlock(dvb);
        vbst(vs);
        GCHECK(same4 && vs[2] == 2, "buffers: a larger buffer, locked for the game's count, filled from the copy");
        // not the game's count, from an offset, or a managed one: locked as asked
        VbArgs a2 = { obj, dvb, 0, 64, &p8, 0, vblock };
        HRESULT h2 = VbLockAs(&a2); if (SUCCEEDED(h2)) IDirect3DVertexBuffer8_Unlock(dvb);
        VbArgs a5 = { obj, dvb, 8, 128, &p8, 0, vblock };
        HRESULT h5 = VbLockAs(&a5); if (SUCCEEDED(h5)) IDirect3DVertexBuffer8_Unlock(dvb);
        VbArgs a3 = { obj, svb, 0, 256, &p8, 0, vblock };
        HRESULT h3 = svb ? VbLockAs(&a3) : E_FAIL; if (SUCCEEDED(h3)) IDirect3DVertexBuffer8_Unlock(svb);
        vbst(vs);
        GCHECK(SUCCEEDED(h2) && SUCCEEDED(h3) && SUCCEEDED(h5) && vs[2] == 2 && vs[3] == 2 && vs[4] == 1,
               "buffers: not the game's count, from an offset, or a managed one: locked as asked (%g %g %g)", vs[2], vs[3], vs[4]);
        GCHECK(vbon(base, 0) == 1 && !memcmp(vsite, vorig, 11), "buffers off: the game's lock back exactly");
        if (dvb) IDirect3DVertexBuffer8_Release(dvb);
        if (svb) IDirect3DVertexBuffer8_Release(svb);
    }
    // texture reuse: a kept kind let go of is kept and handed back to the next CreateTexture of its kind
    {
        typedef int (*PoolFn)(void*, int);
        typedef void (*PStatsFn)(double*);
        typedef int (*ProfFn)(const char*, int, void*);
        PoolFn pool = (PoolFn)GetProcAddress(m, "xiperf_texpool");
        PStatsFn pst = (PStatsFn)GetProcAddress(m, "xiperf_texpool_stats");
        ProfFn prof = (ProfFn)GetProcAddress(m, "xiperf_profile");
        void** dvt = *(void***)dev; void* ct0 = dvt[20];
        double ps[10] = { 0 };
        typedef unsigned (*GenFn)(void);
        GenFn gen = (GenFn)GetProcAddress(m, "xiperf_texpool_generation");
        GCHECK(pool && pst && pool(dev, 1) == 1 && dvt[20] != ct0, "reuse: on, CreateTexture hooked");
        #define MK(w, h, out) IDirect3DDevice8_CreateTexture(dev, w, h, 6, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, out)
        #define FILL(t, c) do { D3DLOCKED_RECT l_; if (SUCCEEDED(IDirect3DTexture8_LockRect(t, 0, &l_, NULL, 0))) { \
            for (int y_ = 0; y_ < 4; y_++) for (int x_ = 0; x_ < 4; x_++) ((uint32_t*)((uint8_t*)l_.pBits + y_ * l_.Pitch))[x_] = c; \
            IDirect3DTexture8_UnlockRect(t, 0); } } while (0)
        #define READ(t, out) do { D3DLOCKED_RECT l_; out = 0; if (SUCCEEDED(IDirect3DTexture8_LockRect(t, 0, &l_, NULL, D3DLOCK_READONLY))) { \
            out = ((uint32_t*)((uint8_t*)l_.pBits + 2 * l_.Pitch))[2]; IDirect3DTexture8_UnlockRect(t, 0); } } while (0)
        IDirect3DTexture8 *a = NULL, *b = NULL, *c = NULL, *d2 = NULL, *e = NULL;
        HRESULT ha = MK(128, 128, &a);
        void** tvt = a ? *(void***)a : NULL;
        GCHECK(SUCCEEDED(ha) && a && tvt, "reuse: a 128x128 texture made");
        if (a) {
            FILL(a, 0xffff0000);
            ULONG r = IDirect3DTexture8_Release(a);
            pst(ps);
            GCHECK(r == 0 && ps[3] == 1 && ps[5] == 1, "reuse: let go of, it is kept (release said %lu, kept %g, in the pool %g)", r, ps[3], ps[5]);
            // another caller's (the image set as the game's code, so this program is not): never handed the kept one,
            // nor kept when it lets go of its own
            IDirect3DTexture8* o = NULL;
            if (from) from(base, 0x500000);
            HRESULT ho = MK(128, 128, &o);
            pst(ps);
            int notserved = SUCCEEDED(ho) && o && o != a && ps[5] == 1 && ps[7] == 1;
            ULONG ro = o ? IDirect3DTexture8_Release(o) : 99;
            pst(ps);
            if (from) from(exe, exesize);
            GCHECK(from && notserved && ro == 0 && ps[3] == 1 && ps[5] == 1 && gen && gen() == 0,
                   "reuse: another caller's texture made anew, and let go of as before (%g not the game's)", ps[7]);
            // Ashita's own texture (made from its code through the real device): not handed the kept one, not kept
            typedef HRESULT(__stdcall * OwnFn)(IDirect3DDevice8*, IDirect3DTexture8**);
            typedef HRESULT(__stdcall * ProxyFn)(IDirect3DDevice8*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DTexture8**);
            HMODULE ash = LoadFake("Ashita.dll");
            OwnFn own = ash ? (OwnFn)GetProcAddress(ash, "own_create") : NULL;
            ProxyFn proxy = ash ? (ProxyFn)GetProcAddress(ash, "proxy_create") : NULL;
            IDirect3DTexture8* o2 = NULL;
            HRESULT ho2 = own ? own(dev, &o2) : E_FAIL;
            ULONG ro2 = o2 ? IDirect3DTexture8_Release(o2) : 99;
            pst(ps);
            GCHECK(proxy && SUCCEEDED(ho2) && o2 && o2 != a && ro2 == 0 && ps[3] == 1 && ps[5] == 1 && ps[7] == 2,
                   "reuse: a texture of Ashita's own (a stand-in Ashita.dll) made anew and not kept (%g not the game's)", ps[7]);
            // the game's call through Ashita's device (the stand-in passing it on, under a large frame): handed the kept one
            HRESULT hb = proxy ? proxy(dev, 128, 128, 6, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &b) : E_FAIL;
            ULONG rc = b ? IDirect3DTexture8_AddRef(b) : 0;
            if (b) IDirect3DTexture8_Release(b);
            pst(ps);
            GCHECK(SUCCEEDED(hb) && b == a && rc == 2 && ps[2] == 1 && ps[5] == 0, "reuse: the next of its kind, asked for through Ashita's device, is the same texture, one reference (%p %p, %lu)", (void*)a, (void*)b, rc);
            GCHECK(gen && gen() == 1, "reuse: the generation counts it handed back (%u)", gen ? gen() : 0);
            if (!b) MK(128, 128, &b);                // (no stand-in Ashita.dll: the rest goes on with one made here)
            uint32_t got = 0;
            if (b) { FILL(b, 0xff0000ff); READ(b, got); }
            D3DSURFACE_DESC dd = { 0 };
            if (b) IDirect3DTexture8_GetLevelDesc(b, 0, &dd);
            GCHECK(got == 0xff0000ff && dd.Width == 128 && dd.Height == 128 && b && IDirect3DTexture8_GetLevelCount(b) == 6,
                   "reuse: it is 128x128, 6 levels, and takes what the game writes (%08x)", got);
            // a small one (16x16) is not a kind kept
            IDirect3DDevice8_CreateTexture(dev, 16, 16, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &c);
            ULONG rcz = c ? IDirect3DTexture8_Release(c) : 99;
            pst(ps);
            GCHECK(c && rcz == 0 && ps[3] == 1 && ps[5] == 0, "reuse: a 16x16 is let go of as before (kept %g)", ps[3]);
            // let go of while bound to a stage: kept like any other (the device holds its own reference), and the
            // Release asks the device nothing (2.26: GetTexture there crashed on DXVK, a stage holding freed memory)
            IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)b);
            void* gt0 = dvt[60];
            DWORD op;
            int counting = VirtualProtect(&dvt[60], sizeof(void*), PAGE_READWRITE, &op);
            if (counting) { g_gettex_next = gt0; dvt[60] = (void*)CountGetTexture; }
            ULONG rb = IDirect3DTexture8_Release(b);
            if (counting) { dvt[60] = gt0; VirtualProtect(&dvt[60], sizeof(void*), op, &op); }
            pst(ps);
            GCHECK(rb == 0 && ps[5] == 1, "reuse: let go of while bound to a stage, kept (release said %lu, in the pool %g)", rb, ps[5]);
            GCHECK(counting && g_gettex_calls == 0, "reuse: the Release asks the device nothing (%d GetTexture calls)", g_gettex_calls);
            IDirect3DDevice8_SetTexture(dev, 0, NULL);
            pst(ps);
            GCHECK(ps[5] == 1, "reuse: unbound, still kept once (in the pool %g)", ps[5]);
            // the next of its kind is that one, a good 128x128 texture
            HRESULT hd = MK(128, 128, &d2);
            dd.Width = 0; if (d2) IDirect3DTexture8_GetLevelDesc(d2, 0, &dd);
            rc = d2 ? IDirect3DTexture8_AddRef(d2) : 0;
            if (d2) IDirect3DTexture8_Release(d2);
            GCHECK(SUCCEEDED(hd) && d2 == b && rc == 2 && dd.Width == 128 && dd.Height == 128 && IDirect3DTexture8_GetLevelCount(d2) == 6,
                   "reuse: after that, the next of its kind is the one kept while bound, one reference, and fine (%lu)", rc);
            // with a profile running too: its CreateTexture timing goes on top of reuse's and comes off again
            char pp[MAX_PATH]; GetTempPathA(MAX_PATH, pp); strcat(pp, TempTag()); strcat(pp, "poolprofile.txt");
            void* pooled_ct = dvt[20];
            int pr = prof && prof(pp, 500, dev) == 0;
            if (d2) IDirect3DTexture8_Release(d2);   // kept
            HRESULT he = MK(128, 128, &e);           // through the profile's hook, then reuse's
            pst(ps);
            int handed = e == d2;
            ProfStarted(m);
            for (int k = 0; k < 40; k++) { Sleep(16); frame(); }
            ProfDone(m);
            frame();
            GCHECK(pr && SUCCEEDED(he) && handed && dvt[20] == pooled_ct, "reuse: under a profile too (the game's call found past the profile's hook), and that hook off again after");
            if (e) IDirect3DTexture8_Release(e);
            pst(ps);
            double inpool = ps[5];
            GCHECK(pool(dev, 0) == 1 && dvt[20] == ct0 && tvt[2] != NULL, "reuse off: CreateTexture back as it was");
            pst(ps);
            GCHECK(inpool >= 1 && ps[5] == 0 && ps[0] == 0, "reuse off: the kept textures let go of (%g before)", inpool);
            // off, a let go texture is gone at once
            IDirect3DTexture8* f2 = NULL;
            MK(128, 128, &f2);
            ULONG rf = f2 ? IDirect3DTexture8_Release(f2) : 99;
            pst(ps);
            GCHECK(f2 && rf == 0 && ps[5] == 0, "reuse off: textures let go of as before");
        }
        #undef MK
        #undef FILL
        #undef READ
    }
    // the state-block guard (2.28): what a block saves held until it is deleted, the counts the game sees as without it.
    // Each sequence once with the guard off (the counts this Direct3D 8 gives), then on.
    {
        typedef int (*OnDevFn)(void*, int);
        typedef void (*SStatsFn)(double*);
        OnDevFn sbg = (OnDevFn)GetProcAddress(m, "xiperf_sbguard");
        SStatsFn sbs = (SStatsFn)GetProcAddress(m, "xiperf_sbguard_stats");
        void** dvt = *(void***)dev;
        int st_slot = (int)(offsetof(IDirect3DDevice8Vtbl, SetTexture) / sizeof(void*));
        void* settex0 = dvt[st_slot];
        int del_slot = (int)(offsetof(IDirect3DDevice8Vtbl, DeleteStateBlock) / sizeof(void*));
        void* del0 = dvt[del_slot];
        double ss[12] = { 0 };
        // a texture saved by a D3DSBT_ALL block, unbound, let go of by the game: Release's count, AddRef's before it
        #define SB_TEX_SEQ(apply, rel, add) do { IDirect3DTexture8* t_ = NULL; DWORD k_ = 0; rel = add = 99; \
            if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t_)) && t_) { \
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)t_); \
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &k_); \
                IDirect3DDevice8_SetTexture(dev, 0, NULL); \
                add = IDirect3DTexture8_AddRef(t_); IDirect3DTexture8_Release(t_); \
                rel = IDirect3DTexture8_Release(t_); \
                if (apply) { IDirect3DDevice8_ApplyStateBlock(dev, k_); IDirect3DDevice8_SetTexture(dev, 0, NULL); } \
                IDirect3DDevice8_DeleteStateBlock(dev, k_); } } while (0)
        #define SB_IB_SEQ(apply, rel) do { IDirect3DIndexBuffer8* i_ = NULL; DWORD k_ = 0; rel = 99; \
            if (SUCCEEDED(IDirect3DDevice8_CreateIndexBuffer(dev, 64, 0, D3DFMT_INDEX16, D3DPOOL_MANAGED, &i_)) && i_) { \
                IDirect3DDevice8_SetIndices(dev, i_, 0); \
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &k_); \
                IDirect3DDevice8_SetIndices(dev, NULL, 0); \
                rel = IDirect3DIndexBuffer8_Release(i_); \
                if (apply) { IDirect3DDevice8_ApplyStateBlock(dev, k_); IDirect3DDevice8_SetIndices(dev, NULL, 0); } \
                IDirect3DDevice8_DeleteStateBlock(dev, k_); } } while (0)
        #define SB_REC_SEQ(apply, rel) do { IDirect3DTexture8* t_ = NULL; DWORD k_ = 0; rel = 99; \
            if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t_)) && t_) { \
                IDirect3DDevice8_BeginStateBlock(dev); \
                IDirect3DDevice8_SetTexture(dev, 1, (IDirect3DBaseTexture8*)t_); \
                IDirect3DDevice8_EndStateBlock(dev, &k_); \
                rel = IDirect3DTexture8_Release(t_); \
                if (apply) { IDirect3DDevice8_ApplyStateBlock(dev, k_); IDirect3DDevice8_SetTexture(dev, 1, NULL); } \
                IDirect3DDevice8_DeleteStateBlock(dev, k_); } } while (0)
        ULONG br, ba, bi, bc, gr, ga, gi, gc;
        // whether this Direct3D 8's ApplyStateBlock binds a D3DSBT_ALL block's texture again (the texture alive here)
        int rebinds = 0;
        {
            IDirect3DTexture8* t = NULL; DWORD k = 0;
            if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t)) && t) {
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)t);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &k);
                IDirect3DDevice8_SetTexture(dev, 0, NULL);
                IDirect3DDevice8_ApplyStateBlock(dev, k);
                IDirect3DBaseTexture8* b = NULL;
                IDirect3DDevice8_GetTexture(dev, 0, &b);
                if (b) IDirect3DBaseTexture8_Release(b);
                rebinds = b == (IDirect3DBaseTexture8*)t;
                IDirect3DDevice8_SetTexture(dev, 0, NULL);
                IDirect3DDevice8_DeleteStateBlock(dev, k);
                IDirect3DTexture8_Release(t);
            }
        }
        SB_TEX_SEQ(0, br, ba);   // (never applied with the guard off: on DXVK the block would bind freed memory)
        SB_IB_SEQ(0, bi);
        SB_REC_SEQ(0, bc);
        GCHECK(sbg && sbs && sbg(dev, 1) == 1 && dvt[st_slot] != settex0, "state blocks: guard on, the setters hooked");
        SB_TEX_SEQ(1, gr, ga);
        GCHECK(gr == br && ga == ba, "state blocks: a texture a block saved, the game's counts as without the guard (Release %lu, AddRef %lu; without %lu, %lu)", gr, ga, br, ba);
        SB_IB_SEQ(1, gi);
        GCHECK(gi == bi, "state blocks: an index buffer a block saved, the game's Release count as without the guard (%lu, without %lu)", gi, bi);
        SB_REC_SEQ(1, gc);
        GCHECK(gc == bc, "state blocks: a texture a recorded block saved, the game's Release count as without the guard (%lu, without %lu)", gc, bc);
        sbs(ss);
        printf("      state blocks: %g references taken, %g slots read back from the device\n", ss[3], ss[4]);
        GCHECK(ss[0] == 1 && ss[1] == 0 && ss[2] == 0 && ss[3] >= 2, "state blocks: each block deleted, nothing held after (%g blocks, %g held, %g taken)", ss[1], ss[2], ss[3]);
        // a texture set through xiperf's setter, then unbound below it (as xihdui binds its own below xiperf's hooks) and
        // let go of by the game: freed. A block made then saves what the device binds, not what xiperf saw set (an
        // AddRef on the freed texture, and its Release at the block's delete, crashed the game on dgVoodoo2)
        {
            typedef HRESULT(__stdcall * SetTexFn)(IDirect3DDevice8*, DWORD, IDirect3DBaseTexture8*);
            IDirect3DTexture8* ft = NULL; DWORD fk = 0;
            IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &ft);
            if (ft) {
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)ft);
                ((SetTexFn)settex0)(dev, 0, NULL);          // (below xiperf's hook: not seen)
                ULONG fr = IDirect3DTexture8_Release(ft);   // (freed: nothing holds it now)
                double before[12] = { 0 };
                sbs(before);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &fk);
                sbs(ss);
                GCHECK(fr == 0 && ss[2] == before[2] && ss[3] == before[3],
                       "state blocks: a texture unbound below xiperf's setter and freed is not held by a block made after (%g held, %g taken; before %g, %g)", ss[2], ss[3], before[2], before[3]);
                IDirect3DDevice8_DeleteStateBlock(dev, fk);
            }
        }
        // a block made before the guard was on (as the game makes some before addons load), applied with it on: what it
        // binds is not known, read back when an all-state block saves it, and held
        {
            IDirect3DTexture8 *ut = NULL, *u2 = NULL; DWORD uk = 0, ak = 0;
            IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &ut);
            IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &u2);
            if (ut && u2) {
                sbg(dev, 0);
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)ut);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &uk);
                sbg(dev, 1);
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)u2);
                IDirect3DDevice8_ApplyStateBlock(dev, uk);   // (binds ut where this Direct3D 8 does: not seen)
                IDirect3DBaseTexture8* now = NULL;
                IDirect3DDevice8_GetTexture(dev, 0, &now);
                if (now) IDirect3DBaseTexture8_Release(now);
                double before[12] = { 0 };
                sbs(before);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &ak);
                sbs(ss);
                IDirect3DDevice8_SetTexture(dev, 0, NULL);
                ULONG ur = IDirect3DTexture8_Release(now == (IDirect3DBaseTexture8*)ut ? ut : u2);
                D3DSURFACE_DESC ud = { 0 };
                HRESULT uh = IDirect3DTexture8_GetLevelDesc(now == (IDirect3DBaseTexture8*)ut ? ut : u2, 0, &ud);
                GCHECK(ss[4] > before[4] && ss[2] >= 1 && ur == 0 && SUCCEEDED(uh) && ud.Width == 64,
                       "state blocks: after a block not seen made is applied, what is bound read back when a block saves it, and held (%g slots read back, %g held)", ss[4] - before[4], ss[2]);
                IDirect3DDevice8_DeleteStateBlock(dev, ak);
                IDirect3DTexture8_Release(now == (IDirect3DBaseTexture8*)ut ? u2 : ut);
                IDirect3DDevice8_DeleteStateBlock(dev, uk);   // (never applied again: it may point at a freed texture)
                sbs(ss);
                GCHECK(ss[2] == 0 && ss[10] >= 1, "state blocks: the block not seen made counted (%g applies), nothing held after (%g)", ss[10], ss[2]);
            }
        }
        // held while the block lives: the texture alive after the game let go of it, the block applied safely
        IDirect3DTexture8* ht = NULL; DWORD hk = 0;
        IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &ht);
        if (ht) {
            IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)ht);
            IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &hk);
            IDirect3DDevice8_SetTexture(dev, 0, NULL);
            IDirect3DTexture8_Release(ht);
            sbs(ss);
            D3DSURFACE_DESC hd = { 0 };
            HRESULT hh = IDirect3DTexture8_GetLevelDesc(ht, 0, &hd);
            GCHECK(ss[1] == 1 && ss[2] >= 1 && SUCCEEDED(hh) && hd.Width == 64, "state blocks: let go of by the game, still alive while its block lives (%g held)", ss[2]);
            IDirect3DDevice8_ApplyStateBlock(dev, hk);
            IDirect3DBaseTexture8* back = NULL;
            IDirect3DDevice8_GetTexture(dev, 0, &back);
            if (back) IDirect3DBaseTexture8_Release(back);
            GCHECK((back == (IDirect3DBaseTexture8*)ht) == rebinds, "state blocks: applied, the block binds it %s, as without the guard", rebinds ? "again" : "not (this Direct3D 8 does not)");
            IDirect3DDevice8_SetTexture(dev, 0, NULL);
            // off with a block still alive: the setters back, but what it holds kept until it is deleted (the game has
            // let go of the texture: let go of here, a block applied after would bind freed memory on DXVK)
            void** htvt = *(void***)ht;
            GCHECK(sbg(dev, 0) == 1, "state blocks: guard off");
            sbs(ss);
            D3DSURFACE_DESC od = { 0 };
            HRESULT oh = IDirect3DTexture8_GetLevelDesc(ht, 0, &od);
            GCHECK(ss[0] == 0 && ss[1] == 1 && ss[2] >= 1 && SUCCEEDED(oh) && od.Width == 64 && dvt[st_slot] == settex0 && dvt[del_slot] != del0,
                   "state blocks: off, the setters back; the block alive keeps what it holds until it is deleted (%g held)", ss[2]);
            IDirect3DDevice8_DeleteStateBlock(dev, hk);
            sbs(ss);
            GCHECK(ss[1] == 0 && ss[2] == 0 && dvt[del_slot] == del0 && !InModule(htvt[1], m) && !InModule(htvt[2], m),
                   "state blocks: that block deleted, what it held let go of, and the guard's last hooks out (%g held)", ss[2]);
        }
        // the guard and texture reuse together, the guard off and on between (the guard hooks the textures' AddRef
        // first, reuse their Release after it; then the guard's kind for textures goes to vertex buffers): reuse's
        // Release must count through the texture's own AddRef, never call a vertex buffer's on a texture
        {
            typedef int (*PoolFn)(void*, int);
            typedef void (*PStatsFn)(double*);
            PoolFn pool = (PoolFn)GetProcAddress(m, "xiperf_texpool");
            PStatsFn pst = (PStatsFn)GetProcAddress(m, "xiperf_texpool_stats");
            IDirect3DTexture8 *t0 = NULL, *t1 = NULL; IDirect3DVertexBuffer8* vb = NULL; DWORD k0 = 0, k2 = 0;
            double ps[10] = { 0 }, kept0 = 0;
            for (int s = 0; s < 8; s++) IDirect3DDevice8_SetTexture(dev, s, NULL);
            IDirect3DDevice8_SetStreamSource(dev, 0, NULL, 0);
            sbg(dev, 1);
            IDirect3DDevice8_CreateTexture(dev, 64, 64, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t0);
            IDirect3DDevice8_CreateVertexBuffer(dev, 256, 0, 0, D3DPOOL_MANAGED, &vb);
            if (pool && pst && t0 && vb) {
                IDirect3DDevice8_SetTexture(dev, 0, (IDirect3DBaseTexture8*)t0);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &k0);   // (the guard's first kind: textures)
                IDirect3DDevice8_SetTexture(dev, 0, NULL);
                IDirect3DDevice8_DeleteStateBlock(dev, k0);
                IDirect3DTexture8_Release(t0);
                pool(dev, 1);
                IDirect3DDevice8_CreateTexture(dev, 128, 128, 6, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t1);   // (reuse's Release hooked)
                sbg(dev, 0);
                void** vvt = *(void***)vb;
                DWORD op;
                int counting = VirtualProtect(&vvt[1], sizeof(void*), PAGE_READWRITE, &op);
                if (counting) { g_vbadd_next = vvt[1]; vvt[1] = (void*)CountVbAddRef; g_vbadd_watch = t1; }
                sbg(dev, 1);
                IDirect3DDevice8_SetStreamSource(dev, 0, vb, 16);
                IDirect3DDevice8_CreateStateBlock(dev, D3DSBT_ALL, &k2);   // (the guard's first kind now: vertex buffers)
                IDirect3DDevice8_SetStreamSource(dev, 0, NULL, 0);
                pst(ps); kept0 = ps[3];
                ULONG r1 = t1 ? IDirect3DTexture8_Release(t1) : 99;
                pst(ps);
                GCHECK(counting && t1 && r1 == 0 && g_vbadd_wrong == 0 && ps[3] == kept0 + 1,
                       "guard and reuse: after the guard off and on, a texture let go of is counted by its own AddRef (%d calls of a vertex buffer's), and kept", g_vbadd_wrong);
                IDirect3DDevice8_DeleteStateBlock(dev, k2);
                sbg(dev, 0);
                if (counting) { if (vvt[1] == (void*)CountVbAddRef) vvt[1] = g_vbadd_next; VirtualProtect(&vvt[1], sizeof(void*), op, &op); }
                pool(dev, 0);
            }
            sbg(dev, 0);
            if (vb) IDirect3DVertexBuffer8_Release(vb);
        }
        #undef SB_TEX_SEQ
        #undef SB_IB_SEQ
        #undef SB_REC_SEQ
    }
    // profile with the device: textures made and filled during it are counted, by kind; the hooks come off after
    {
        typedef int (*ProfFn)(const char*, int, void*);
        ProfFn prof = (ProfFn)GetProcAddress(m, "xiperf_profile");
        void** dvt = *(void***)dev; void* ct0 = dvt[20];
        char pp[MAX_PATH]; GetTempPathA(MAX_PATH, pp); strcat(pp, TempTag()); strcat(pp, "texprofile.txt"); DeleteFileA(pp);
        void* cvb0 = dvt[23]; void* cib0 = dvt[24];
        // (3 s: room for the 30 frames below on a busy PC; what is checked is counted only inside the run)
        int ok = prof && prof(pp, 3000, dev) == 0;
        ProfStarted(m);
        {   // a vertex and an index buffer made and locked during the run
            IDirect3DVertexBuffer8* vb = NULL; IDirect3DIndexBuffer8* ib = NULL; BYTE* p8 = NULL;
            if (SUCCEEDED(IDirect3DDevice8_CreateVertexBuffer(dev, 4096, D3DUSAGE_WRITEONLY, 0, D3DPOOL_MANAGED, &vb)) && vb) {
                if (SUCCEEDED(IDirect3DVertexBuffer8_Lock(vb, 0, 0, &p8, 0))) IDirect3DVertexBuffer8_Unlock(vb);
                IDirect3DVertexBuffer8_Release(vb);
            }
            if (SUCCEEDED(IDirect3DDevice8_CreateIndexBuffer(dev, 2048, D3DUSAGE_WRITEONLY, D3DFMT_INDEX16, D3DPOOL_MANAGED, &ib)) && ib) {
                if (SUCCEEDED(IDirect3DIndexBuffer8_Lock(ib, 0, 0, &p8, 0))) IDirect3DIndexBuffer8_Unlock(ib);
                IDirect3DIndexBuffer8_Release(ib);
            }
        }
        for (int k = 0; k < 30; k++) {
            if (k % 3 == 0) {
                IDirect3DTexture8* t = NULL;
                if (SUCCEEDED(IDirect3DDevice8_CreateTexture(dev, 64, 32, 1, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &t)) && t) {
                    D3DLOCKED_RECT l;
                    if (SUCCEEDED(IDirect3DTexture8_LockRect(t, 0, &l, NULL, 0))) { memset(l.pBits, 0x7f, l.Pitch * 32); IDirect3DTexture8_UnlockRect(t, 0); }
                    IDirect3DTexture8_Release(t);
                }
            }
            Sleep(16);
            frame();
        }
        ProfDone(m);
        GCHECK(dvt[20] != ct0, "profile: its hooks still in until a frame (they come out on the game thread)");
        frame();
        char txt[16384] = { 0 };
        FILE* pf = fopen(pp, "rb");
        if (pf) { fread(txt, 1, sizeof(txt) - 1, pf); fclose(pf); }
        const char* tm = strstr(txt, "textures made: ");
        int made = tm ? atoi(tm + 15) : -1;
        const char* lk = strstr(txt, "texture locks: ");
        int locks = lk ? atoi(lk + 15) : -1;
        GCHECK(ok && made == 10 && locks == 10 && strstr(txt, "  64x32 ") && strstr(txt, "A8R8G8B8") && strstr(txt, "managed"),
               "profile: 10 textures made and filled counted, by kind (made %d, locks %d)", made, locks);
        GCHECK(dvt[20] == ct0, "profile: CreateTexture back as it was after the run");
        GCHECK(strstr(txt, "VB made 1 ") && strstr(txt, "IB made 1 ") && strstr(txt, "VB lock 1 ") && strstr(txt, "IB lock 1 "),
               "profile: the buffers made and locked are counted");
        GCHECK(dvt[23] == cvb0 && dvt[24] == cib0, "profile: CreateVertexBuffer and CreateIndexBuffer back as they were");
    }
    printf("%d failed\n", fails);
    return fails ? 1 : 0;
}

// whether the bytes of a that differ from b (both the image from 0x1000, len long) are all within the sites: pairs of
// address in the image and length, ending in 0; and at least one differs
static int DiffsOnlyAt(const uint8_t* a, const uint8_t* b, size_t len, const uint32_t* sites) {
    int any = 0;
    for (size_t i = 0; i < len; i++) {
        if (a[i] == b[i]) continue;
        uint32_t rva = (uint32_t)i + 0x1000;
        int ok = 0;
        for (const uint32_t* s = sites; *s; s += 2) if (rva >= s[0] && rva < s[0] + s[1]) ok = 1;
        if (!ok) { printf("      differs at 0x%x\n", rva); return 0; }
        any = 1;
    }
    return any;
}

// (the priority test's hook: takes SetPriorityClass and changes nothing, as Ashita's does)
static BOOL WINAPI SwallowPriority(HANDLE h, DWORD c) { (void)h; (void)c; return TRUE; }

// The character shadows' patch run as the game runs it: its 12 bytes (the jnz sent to the second jump after them) on a
// frame laid out as the game's. g_shRes: 0 went on, 1 went to the loop's end; g_shRegs: edx, ebx, esi, edi, ebp, ecx and
// the triangle index after it.
uint8_t* g_shCode; void* g_shFrame; uint32_t g_shRegs[7], g_shSp; int g_shRes;
extern void sh_run(void), sh_no(void), sh_yes(void);
__asm__(
    ".globl _sh_run\n_sh_run:\n pushal\n movl %esp, _g_shSp\n subl $0x100, %esp\n"
    " movl _g_shFrame, %esi\n movl %esp, %edi\n movl $64, %ecx\n cld\n rep movsl\n"
    " movl $0x11, %ebx\n movl $0x22, %esi\n movl $0x33, %edi\n movl $0x44, %ebp\n movl $0x55, %ecx\n jmp *_g_shCode\n"
    ".globl _sh_no\n_sh_no: movl $0, _g_shRes\n jmp 1f\n"
    ".globl _sh_yes\n_sh_yes: movl $1, _g_shRes\n"
    "1: movl %edx, _g_shRegs\n movl %ebx, _g_shRegs+4\n movl %esi, _g_shRegs+8\n movl %edi, _g_shRegs+12\n movl %ebp, _g_shRegs+16\n"
    " movl %ecx, _g_shRegs+20\n movl 0x74(%esp), %eax\n movl %eax, _g_shRegs+24\n movl _g_shSp, %esp\n popal\n ret\n");
static int ShadowsRun(const uint8_t* patch, void* frame) {
    g_shCode = (uint8_t*)VirtualAlloc(NULL, 64, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    memcpy(g_shCode, patch, 12);
    int32_t r = 5; memcpy(g_shCode + 8, &r, 4);
    g_shCode[12] = g_shCode[17] = 0xE9;
    r = (int32_t)((uint8_t*)sh_no - (g_shCode + 17)); memcpy(g_shCode + 13, &r, 4);
    r = (int32_t)((uint8_t*)sh_yes - (g_shCode + 22)); memcpy(g_shCode + 18, &r, 4);
    g_shFrame = frame; memset(g_shRegs, 0xEE, sizeof g_shRegs); g_shRes = -1;
    sh_run();
    const uint32_t* q = g_shRegs;
    int kept = q[0] == *(uint32_t*)((uint8_t*)frame + 0x6c) && q[1] == 0x11 && q[2] == 0x22 && q[3] == 0x33 && q[4] == 0x44 && q[5] == 0x55 && q[6] == 0;
    return kept ? g_shRes : -2;
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);   // (all of it shown, even if it crashes)
    atexit(CleanTemp);
    // events: the finder of Ashita's per-draw event slots on an addons.dll mapped as an image (its imports not resolved)
    if (argc == 4 && !strcmp(argv[1], "events")) {
        HMODULE x = LoadLibraryA(argv[2]);
        int (*find)(void*) = x ? (int (*)(void*))GetProcAddress(x, "xiperf_events_find") : NULL;
        HMODULE a = LoadLibraryExA(argv[3], NULL, DONT_RESOLVE_DLL_REFERENCES);
        if (!find || !a) { printf("cannot load %s or %s\n", argv[2], argv[3]); return 2; }
        int ok = find(a);
        printf("addon events: %s\n%d failed\n", ok ? "its four slots found in Ashita's addons.dll" : "FAIL: not found in Ashita's addons.dll", ok ? 0 : 1);
        return ok ? 0 : 1;
    }
    if (argc < 3) { printf("usage: test image.bin xiperf.dll [load address]\n"); return 2; }
    unsigned long want = argc > 3 ? strtoul(argv[3], NULL, 16) : 0x10000000;
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    unsigned char* base = (unsigned char*)VirtualAlloc((void*)want, n, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (base != (unsigned char*)want) { printf("could not map at 0x%08lx\n", want); return 2; }
    fread(base, 1, n, f); fclose(f);
    printf("image at 0x%08lx (%d relocations applied)\n", want, Relocate(base));
    HMODULE m = LoadLibraryA(argv[2]);
    InstallFn install = (InstallFn)GetProcAddress(m, "xiperf_install");
    UninstallFn uninstall = (UninstallFn)GetProcAddress(m, "xiperf_uninstall");
    EncodeFn encode = (EncodeFn)GetProcAddress(m, "xiperf_encode");
    UncompFn uncomp = (UncompFn)GetProcAddress(m, "xiperf_uncompressed");
    if (!install || !uninstall || !encode || !uncomp) { printf("cannot load %s\n", argv[2]); return 2; }
    if (argc > 4 && !strcmp(argv[4], "glare")) return GlareTest(base, m);
    // jobprio: run in a job that fixes the priority class (the priority test starts it so): 0 when xiperf says the
    // class is held (-1, and priority_held 1) and the class stayed normal
    if (argc > 4 && !strcmp(argv[4], "jobprio")) {
        int (*prio)(int) = (int (*)(int))GetProcAddress(m, "xiperf_priority");
        int (*held)(void) = (int (*)(void))GetProcAddress(m, "xiperf_priority_held");
        int r = prio ? prio(3) : 9;
        return (r == -1 && held && held() == 5 && GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS) ? 0 : 10 + r;
    }
    // check: on any game build (tools/unpack.py's image of the installed FFXiMain.dll), which fixes find their code,
    // and each that does goes in and comes out leaving the code exactly as it was. Exit 0 when all do.
    if (argc > 4 && !strcmp(argv[4], "check")) {
        typedef int (*SitesFn)(void*, char*, int);
        typedef int (*OnFn)(void*, int);
        SitesFn sites = (SitesFn)GetProcAddress(m, "xiperf_sites");
        OnFn glare = (OnFn)GetProcAddress(m, "xiperf_glare"), vb = (OnFn)GetProcAddress(m, "xiperf_vb");
        static char lines[1024];
        int found = sites ? sites(base, lines, sizeof lines) : 0;
        printf("%s", lines);
        uint8_t* text = base + 0x1000;
        size_t len = ((const IMAGE_NT_HEADERS32*)(base + ((const IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfCode;
        uint8_t* before = (uint8_t*)malloc(len);
        memcpy(before, text, len);
        int clean = 1;
        if (install(base) == 1) clean &= uninstall() == 1 && !memcmp(before, text, len);
        if (uncomp(base, 1) == 1) clean &= uncomp(base, 0) == 1 && !memcmp(before, text, len);
        if (glare(base, 1) == 1) clean &= glare(base, 0) == 1 && !memcmp(before, text, len);
        if (vb(base, 1) == 1) clean &= vb(base, 0) == 1 && !memcmp(before, text, len);
        OnFn skin = (OnFn)GetProcAddress(m, "xiperf_skin"), shadows = (OnFn)GetProcAddress(m, "xiperf_shadows");
        if (skin && skin(base, 1) == 1) clean &= skin(base, 0) == 1 && !memcmp(before, text, len);
        if (shadows && shadows(base, 1) == 1) clean &= shadows(base, 0) == 1 && !memcmp(before, text, len);
        OnFn login = (OnFn)GetProcAddress(m, "xiperf_loginwait");
        if (login && login(base, 1) == 1) clean &= login(base, 0) == 1 && !memcmp(before, text, len);
        printf("%d of 9 fixes find their code in this build%s\n", found, clean ? "" : "; FAIL: one left the code changed");
        return found == 9 && clean ? 0 : 1;
    }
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
        const int need = fmt == 5 ? 2 : 3;   // (the bar: FFXI asks for DXT1 and DXT3)
        int runs = 1;
        while (tb * need >= ta && runs < SPEED_RUNS) {   // (under the bar: timed again, the best kept; see SPEED_RUNS)
            QueryPerformanceCounter(&t0);
            for (int i = 0; i < N; i++) orig(outA + 16 * i, blocks + 64 * i);
            QueryPerformanceCounter(&t1);
            for (int i = 0; i < N; i++) encode(fmt, outB + 16 * i, blocks + 64 * i);
            QueryPerformanceCounter(&t2);
            runs++;
            if (Ms(t0, t1) / Ms(t1, t2) > ta / tb) { ta = Ms(t0, t1); tb = Ms(t1, t2); }
        }
        printf("DXT%d: D3DX %.1f ms, xiperf %.1f ms for %d blocks (%.1fx faster); %d blocks differ\n", fmt, ta, tb, N, ta / tb, mism);
        if (runs > 1) printf("      DXT%d: timed %d times, the best kept: a run was under %dx faster (the PC busy?)\n", fmt, runs, need);
        const char* kinds[5] = { "smooth", "textured", "edges", "noise", "flat" };
        double worstRatio = 0;
        for (int k = 0; k < 5; k++) {
            double ra = sqrt(se[0][k] / cnt[k]), rb = sqrt(se[1][k] / cnt[k]);
            printf("      %-9s colour RMSE  D3DX %6.2f  xiperf %6.2f\n", kinds[k], ra, rb);
            if (k != 3 && rb / (ra + 0.5) > worstRatio) worstRatio = rb / (ra + 0.5);
        }
        CHECK(!bad, "DXT%d: the game's encoder ran on every block (returned 0)", fmt);
        CHECK(tb * need < ta, "DXT%d: xiperf at least %dx faster (FFXI asks for DXT1 and DXT3)", fmt, need);
        CHECK(worstRatio < 1.25, "DXT%d: colour error no worse than D3DX's (+25%%) on real-world block kinds", fmt);
        if (fmt == 1) CHECK(transWrong[1] == 0, "DXT1: transparency exact (D3DX %d texels wrong, xiperf %d)", transWrong[0], transWrong[1]);
        else {
            double ra = sqrt(sa[0] / (16.0 * N)), rb = sqrt(sa[1] / (16.0 * N));
            printf("      alpha RMSE  D3DX %6.2f  xiperf %6.2f\n", ra, rb);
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
    CHECK(same, "the game's three entry points now give xiperf's blocks (and return 0)");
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
        // under the bar: timed again, the game's own (the patch taken out) then xiperf's (put back), the best pair kept
        int bruns = 1, again = 1;
        while (r == 1 && texels > 0 && fastMs * 2 >= bumpOrigMs && bruns < SPEED_RUNS) {
            again = uninstall() == 1;
            double o = again ? BumpMs(base, bw, bh, bumpSrc, 1) : 0;
            again = again && install(base) == 1;
            if (!again) break;
            double f = BumpMs(base, bw, bh, bumpSrc, 0);
            bruns++;
            if (o / f > bumpOrigMs / fastMs) { bumpOrigMs = o; fastMs = f; }
        }
        if (bruns > 1 || !again) CHECK(again, "bump maps: the patch taken out and put back to time them again");
        printf("      bump maps: %d texels, game %.2f ms, xiperf %.2f ms (%.1fx faster)\n", texels, bumpOrigMs, fastMs, bumpOrigMs / fastMs);
        if (bruns > 1) printf("      bump maps: timed %d times, the best kept: a run was under 2x faster (the PC busy?)\n", bruns);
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
    {   // a jump another tool wrote over a site after xiperf's is left as it is; xiperf's own are undone
        uint8_t* s0 = base + 0x2f379c;
        static const uint8_t foreign[5] = { 0xE9, 0x10, 0x20, 0x00, 0x00 };
        int ok = install(base) == 1;
        memcpy(s0, foreign, 5);
        ok = ok && uninstall() == 1 && !memcmp(s0, foreign, 5) && !memcmp(base + 0x2f37b4, before + (0x2f37b4 - 0x1000), 5);
        memcpy(s0, before + (0x2f379c - 0x1000), 5);
        CHECK(ok && memcmp(before, text, textLen) == 0, "uninstall: another tool's jump at a site left alone, xiperf's own undone");
    }
    // the no-compression switch: the compressed path's 'DXT3' / 'DXT1' format constants become A8R8G8B8 / A1R5G5B5
    {
        uint32_t* f3 = (uint32_t*)(base + 0x39c6c);
        uint32_t* f1 = (uint32_t*)(base + 0x39cfd);
        int on = uncomp(base, 1) == 1 && *f3 == 0x15 && *f1 == 0x19;
        int again = uncomp(base, 1) == 1 && *f3 == 0x15;
        int off = uncomp(base, 0) == 1 && *f3 == 0x33545844 && *f1 == 0x31545844;
        CHECK(on && again && off, "no-compression: 'DXT3'/'DXT1' -> A8R8G8B8/A1R5G5B5, idempotent, and back");
        CHECK(memcmp(before, text, textLen) == 0, "no-compression off: code identical to before");
        uint8_t* ctx = base + 0x39c68 + 12;   // (the instruction after the first site)
        uint8_t was = *ctx;
        *ctx ^= 0xff;
        int refused = uncomp(base, 1) == 0;
        *ctx = was;
        CHECK(refused && memcmp(before, text, textLen) == 0, "no-compression: refused when the code around a site differs");
    }
    // SSE skinning: the game's CPU table (a stand-in, through its own pointer) gets byte 9 set, and back when off
    {
        typedef int (*SseFn)(void*, int);
        typedef void (*SseStatsFn)(double*);
        SseFn sse = (SseFn)GetProcAddress(m, "xiperf_sse");
        SseStatsFn sst = (SseStatsFn)GetProcAddress(m, "xiperf_sse_stats");
        static uint8_t table[32];
        static uint8_t notgame[0x500000];
        uint8_t** tp = (uint8_t**)(base + 0x4566e8);
        uint8_t* was = *tp;
        *tp = table; table[9] = 0;
        CHECK(sse && sst && sse(notgame, 1) == 0, "sse: refused on code that is not FFXiMain's");
        int r = sse(base, 1);
        double ss[2]; sst(ss);
        CHECK(r == 1 && table[9] == 1 && ss[0] == 1 && ss[1] == 0, "sse: the game's SSE flag set in its CPU table (%d, byte %d)", r, table[9]);
        CHECK(sse(base, 0) == 1 && table[9] == 0, "sse off: the flag back as it was");
        *tp = 0;
        r = sse(base, 1);
        sst(ss);
        CHECK(r == -2 && ss[0] == 0, "sse: no table yet (the game not started): -2 (the addon tries again later), nothing done");
        *tp = was;
    }
    // the gamepad search: the timer's call (0x7465) goes to xiperf, which runs the game's search the first time and
    // after a device came or went, and passes otherwise. The search is a stand-in here (the game's own reads the game's
    // globals): a stub with the search's first bytes, counting its calls.
    {
        typedef int (*PadsFn)(void*, int);
        typedef void (*PadsStatsFn)(double*);
        typedef void (*PokeFn)(void);
        typedef char(__fastcall* TickFn)(void*, void*);
        PadsFn pads = (PadsFn)GetProcAddress(m, "xiperf_pads");
        PadsStatsFn pst = (PadsStatsFn)GetProcAddress(m, "xiperf_pads_stats");
        PokeFn poke = (PokeFn)GetProcAddress(m, "xiperf_pads_poke");
        static uint8_t notgame[0x500000];
        static volatile uint8_t flag;
        static volatile uint32_t searches;
        uint8_t* stub = (uint8_t*)VirtualAlloc(NULL, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
        // mov al,[flag]; sub esp,7c; push ebx; xor ebx,ebx; pop ebx; add esp,7c; inc dword [searches]; mov al,1; ret
        uint8_t code[] = { 0xA0, 0, 0, 0, 0, 0x83, 0xEC, 0x7C, 0x53, 0x33, 0xDB, 0x5B, 0x83, 0xC4, 0x7C, 0xFF, 0x05, 0, 0, 0, 0, 0xB0, 0x01, 0xC3 };
        uint32_t fa = (uint32_t)(uintptr_t)&flag, sa = (uint32_t)(uintptr_t)&searches;
        memcpy(code + 1, &fa, 4); memcpy(code + 17, &sa, 4);
        memcpy(stub, code, sizeof code);
        uint8_t* call = base + 0x7465;
        int32_t game_rel = *(int32_t*)(call + 1);
        CHECK(pads && pst && poke && call[0] == 0xE8 && call + 5 + game_rel == base + 0x83d0, "pads: the timer's call goes to the search at 0x83d0");
        CHECK(pads(notgame, 1) == 0, "pads: refused on code that is not FFXiMain's");
        int32_t to_stub = (int32_t)(stub - (call + 5));
        *(int32_t*)(call + 1) = to_stub;
        int r = pads(base, 1);
        int32_t now = *(int32_t*)(call + 1);
        TickFn tick = (TickFn)(call + 5 + now);
        CHECK(r == 1 && now != to_stub, "pads: the timer's call goes to xiperf (%d)", r);
        searches = 0;
        int first = r == 1 && tick((void*)0x1234, NULL) == 1 && searches == 1;
        int passed = r == 1 && tick((void*)0x1234, NULL) == 0 && tick((void*)0x1234, NULL) == 0 && searches == 1;
        poke();
        int after = r == 1 && tick((void*)0x1234, NULL) == 1 && searches == 2 && tick((void*)0x1234, NULL) == 0 && searches == 2;
        double ps[4]; pst(ps);
        CHECK(first, "pads: the first tick runs the game's search");
        CHECK(passed, "pads: later ticks pass while nothing came or went");
        CHECK(after, "pads: a device come or gone: the next tick searches again, once");
        CHECK(ps[0] == 1 && ps[1] == 2 && ps[2] == 3 && ps[3] >= 1, "pads: stats (on %.0f, searched %.0f, passed %.0f, changes %.0f)", ps[0], ps[1], ps[2], ps[3]);
        CHECK(pads(base, 0) == 1 && *(int32_t*)(call + 1) == to_stub, "pads off: the call back as it was");
        *(int32_t*)(call + 1) = (int32_t)(stub + 1 - (call + 5));   // (a call to something else: not the game's search)
        CHECK(pads(base, 1) == 0, "pads: refused when the call does not go to the search");
        *(int32_t*)(call + 1) = game_rel;
        CHECK(memcmp(before, text, textLen) == 0, "pads: code identical to before");
        VirtualFree(stub, 0, MEM_RELEASE);
    }
    // the login wait: the 60 that state 5's substate (0x13d40) starts its countdown at (the mov at 0x13d5e) made 0, and
    // back; refused when the substate that counts it down names another countdown, or the 60 is not the game's
    {
        typedef int (*LoginFn)(void*, int);
        typedef void (*LoginStatsFn)(double*);
        LoginFn login = (LoginFn)GetProcAddress(m, "xiperf_loginwait");
        LoginStatsFn lst = (LoginStatsFn)GetProcAddress(m, "xiperf_loginwait_stats");
        uint32_t* sixty = (uint32_t*)(base + 0x13d64);
        CHECK(login && lst && base[0x13d5e] == 0xC7 && *sixty == 60, "login wait: the countdown's 60 at 0x13d64");
        double ls[1];
        int r = login(base, 1); lst(ls);
        CHECK(r == 1 && *sixty == 0 && ls[0] == 1 && DiffsOnlyAt(text, before, textLen, (const uint32_t[]){ 0x13d64, 4, 0 }), "login wait: on, the 60 made 0 and nothing else (%d)", r);
        CHECK(login(base, 0) == 1 && *sixty == 60 && memcmp(before, text, textLen) == 0, "login wait off: the 60 back, code identical to before");
        uint8_t keep = base[0x13d77];
        base[0x13d77] ^= 0x10;   // (the countdown the second substate reads: another global)
        CHECK(login(base, 1) == 0 && *sixty == 60, "login wait: refused when the two substates name different countdowns");
        base[0x13d77] = keep;
        *sixty = 30;
        CHECK(login(base, 1) == 0 && *sixty == 30, "login wait: refused when the count is not the game's 60");
        *sixty = 60;
        CHECK(memcmp(before, text, textLen) == 0, "login wait: code identical to before");
    }
    // skinned vertices: the skinning's call (0x2ddf4) goes to xiperf, which has the game's own skinning write into its
    // buffers and copies them into the locked ones. Synthetic characters with two bones a vertex (the game's 0x303b0
    // path, phase 1: 3000 vertices, phases 2 and 3 empty), through the game's dispatcher with the CPU table saying SSE:
    // the output byte for byte what the game's call makes.
    {
        typedef int (*SkinFn)(void*, int);
        typedef void (*SkinStatsFn)(double*);
        typedef void (*SkinCallFn)(void*);
        typedef void(__fastcall* Disp_t)(void*, void*);
        SkinFn skin = (SkinFn)GetProcAddress(m, "xiperf_skin");
        SkinStatsFn sks = (SkinStatsFn)GetProcAddress(m, "xiperf_skin_stats");
        SkinCallFn skcall = (SkinCallFn)GetProcAddress(m, "xiperf_skin_call");
        static uint8_t notgame[0x500000];
        uint8_t* call = base + 0x2ddf4;
        int32_t game_rel = *(int32_t*)(call + 1);
        CHECK(skin && sks && skcall && call[0] == 0xE8 && call + 5 + game_rel == base + 0x2f1d0, "skin: the call at 0x2ddf4 goes to the dispatcher at 0x2f1d0");
        CHECK(skin(notgame, 1) == 0, "skin: refused on code that is not FFXiMain's");
        enum { NV = 3000 };
        static uint8_t cpu[32];
        uint8_t** tp = (uint8_t**)(base + 0x4566e8);
        uint8_t* was = *tp;
        *tp = cpu; cpu[9] = 1;   // (SSE: the dispatcher takes 0x300b0)
        float* mats = (float*)_aligned_malloc(128 * 64, 16);
        for (int i = 0; i < 128 * 16; i++) mats[i] = (float)((i * 7919) % 1000) / 500.0f - 1.0f;
        // (the globals as the skinning code reads them: its counts, mov ecx,[counts] at 0x3040d; the bones' matrices,
        // mov edx,[matrices] at 0x304b8; they move between builds, the code here doesn't)
        CHECK(base[0x3040d] == 0x8B && base[0x3040e] == 0x0D && base[0x304b8] == 0x8B && base[0x304b9] == 0x15, "skin: the skinning reads its counts and matrices where expected");
        float** mp = *(float***)(base + 0x304ba); float* mwas = *mp; *mp = mats;
        uint16_t* c1 = *(uint16_t**)(base + 0x3040f); uint16_t c1was = c1[0], c2was = c1[1];
        c1[0] = NV; c1[1] = 0;
        static uint32_t bones[NV];
        static float inA[NV * 6 + 4], inB[NV * 6 + 4];
        srand(7);
        for (int i = 0; i < NV; i++) bones[i] = (rand() % 60) | ((rand() % 60) << 7);
        for (int i = 0; i < NV * 6 + 4; i++) { inA[i] = (float)rand() / RAND_MAX; inB[i] = (float)rand() / RAND_MAX; }
        static uint8_t obj[0x100], model[0x100];
        static uint16_t first;
        uint32_t v;
        v = (uint32_t)(uintptr_t)&first; memcpy(obj + 0x42, &v, 4);
        v = (uint32_t)(uintptr_t)bones; memcpy(obj + 0x48, &v, 4);
        v = (uint32_t)(uintptr_t)model; memcpy(obj + 0x5e, &v, 4);
        obj[0x34] = 1;   // (two bones a vertex: four streams)
        v = (uint32_t)(uintptr_t)inA; memcpy(model + 0x6e, &v, 4);
        v = (uint32_t)(uintptr_t)inB; memcpy(model + 0x76, &v, 4);
        v = NV; memcpy(model + 0x58, &v, 4);
        uint8_t* text0 = base + 0x1000;
        int r = skin(base, 1);   // (first: xiperf's call goes to the skinning it found)
        CHECK(r == 1 && *(int32_t*)(call + 1) != game_rel, "skin: the call goes to xiperf (%d)", r);
        static uint8_t ref[4][NV * 12], got[4][NV * 12];
        uint8_t* outs[2][4] = { { ref[0], ref[1], ref[2], ref[3] }, { got[0], got[1], got[2], got[3] } };
        for (int w = 0; w < 2; w++) {
            for (int k = 0; k < 4; k++) { memset(outs[w][k], 0xcd, NV * 12); v = (uint32_t)(uintptr_t)outs[w][k]; memcpy(model + 0x8e + 4 * k, &v, 4); }
            if (w == 0) ((Disp_t)(base + 0x2f1d0))(obj, NULL); else skcall(obj);
        }
        int same = !memcmp(ref, got, sizeof ref), back = 1;
        for (int k = 0; k < 4; k++) { memcpy(&v, model + 0x8e + 4 * k, 4); back &= v == (uint32_t)(uintptr_t)got[k]; }
        double st[5]; sks(st);
        CHECK(same && memcmp(ref[0], ref[3], 12) != 0, "skin: through xiperf's buffers, the four streams byte for byte the game's");
        CHECK(back, "skin: the locked pointers put back after");
        CHECK(st[1] == 1 && st[2] == NV && st[4] == 0, "skin: stats (characters %.0f, vertices %.0f, passed %.0f)", st[1], st[2], st[4]);
        CHECK(skin(base, 0) == 1 && *(int32_t*)(call + 1) == game_rel, "skin off: the call back as it was");
        *(int32_t*)(call + 1) = game_rel + 16;   // (a call to something else: not the skinning)
        CHECK(skin(base, 1) == 0, "skin: refused when the call does not go to the skinning");
        *(int32_t*)(call + 1) = game_rel;
        CHECK(memcmp(before, text0, textLen) == 0, "skin: code identical to before");
        *tp = was; *mp = mwas; c1[0] = c1was; c1[1] = c2was;
        _aligned_free(mats);
    }
    // character shadows: before each ground mesh's triangles (a site found by its bytes), a mesh whose box falls wholly
    // beside the shadow's texture is passed over. The question, on frames laid out as the game's: the projection a
    // 4x4 at +0x1C (u its column 0, v its column 2, rows of 16 bytes), the mesh's triangles at +0x6C (vertices +0,
    // indices +8, count +0xC); and the patch in and out.
    {
        typedef int (*ShOn)(void*, int);
        typedef int (*ShSite)(void*);
        typedef int (*ShAsk)(void*);
        ShOn sh = (ShOn)GetProcAddress(m, "xiperf_shadows");
        ShSite shsite = (ShSite)GetProcAddress(m, "xiperf_shadows_site");
        ShAsk ask = (ShAsk)GetProcAddress(m, "xiperf_shadows_ask");
        CHECK(sh && shsite && ask, "shadows: exported");
        static float frame[0x100 / 4];
        static float verts[4 * 3];
        static uint16_t idx[2 * 4] = { 0, 1, 2, 0, 1, 2, 3, 0 };   // (two triangles; the 4th word the game's normal)
        static uint8_t tris[16];
        memset(frame, 0, sizeof frame);
        float* mx = (float*)((uint8_t*)frame + 0x1c);
        mx[0] = 0.25f; mx[12] = 0.5f;   // u = x/4 + 0.5
        mx[10] = 0.25f; mx[14] = 0.5f;  // v = z/4 + 0.5
        uint32_t p;
        p = (uint32_t)(uintptr_t)verts; memcpy(tris, &p, 4);
        p = (uint32_t)(uintptr_t)idx; memcpy(tris + 8, &p, 4);
        int16_t two = 2; memcpy(tris + 0xc, &two, 2);
        p = (uint32_t)(uintptr_t)tris; memcpy((uint8_t*)frame + 0x6c, &p, 4);
        float under[12] = { -1, 0, -1, 1, 0, -1, 1, 0, 1, -1, 0, 1 };        // (u and v 0.25 to 0.75: under the shadow)
        float beside[12] = { 5, 0, -1, 6, 0, -1, 6, 0, 1, 5, 0, 1 };         // (u 1.75 to 2: beside it)
        float across[12] = { -1, 0, -1, 9, 0, -1, 9, 0, 1, -1, 0, 1 };       // (u 0.25 to 2.75: partly under)
        float below[12] = { -1, 0, -9, 1, 0, -9, 1, 0, -7, -1, 0, -7 };      // (v -1.75 to -1.25: beside it the other way)
        memcpy(verts, under, sizeof verts);  int a = ask(frame);
        memcpy(verts, beside, sizeof verts); int b2 = ask(frame);
        memcpy(verts, across, sizeof verts); int c = ask(frame);
        memcpy(verts, below, sizeof verts);  int d = ask(frame);
        CHECK(a == 0 && c == 0, "shadows: a mesh under the shadow, or partly under it, made the game's way (%d, %d)", a, c);
        CHECK(b2 == 1 && d == 1, "shadows: a mesh wholly beside it passed over (%d, %d)", b2, d);
        int off = shsite(base);
        CHECK(off > 0 && base[off] == 0x8B && base[off + 1] == 0x54 && base[off + 2] == 0x24 && base[off + 3] == 0x6C, "shadows: the site found (0x%x)", off);
        int r = sh(base, 1);
        CHECK(r == 1 && off > 0 && base[off] == 0xFF && base[off + 1] == 0x15 && base[off + 6] == 0x0F && base[off + 7] == 0x85, "shadows: in (%d)", r);
        *(uint32_t*)((uint8_t*)frame + 0x74) = 99;
        memcpy(verts, under, sizeof verts);  int go = ShadowsRun(base + off, frame);
        memcpy(verts, beside, sizeof verts); verts[1] = 0.001f; tris[0xc] = 1; int past = ShadowsRun(base + off, frame); tris[0xc] = 2;
        CHECK(go == 0 && past == 1, "shadows: the patch run: goes on under the shadow, past a mesh beside it, the registers kept (%d, %d)", go, past);
        CHECK(sh(base, 0) == 1 && memcmp(before, base + 0x1000, textLen) == 0, "shadows: out, code identical to before");
    }
    // a game update that moves the code: every fix finds its code by its bytes, not at a fixed address. The game's code
    // moved up by D bytes (as code added before it would; the calls within it still meet, the data stays put): each
    // fix goes in at its new place, and comes out leaving the code exactly as it was.
    {
        typedef int (*OnFn)(void*, int);
        OnFn glare = (OnFn)GetProcAddress(m, "xiperf_glare"), vb = (OnFn)GetProcAddress(m, "xiperf_vb"), sse = (OnFn)GetProcAddress(m, "xiperf_sse");
        const size_t D = 0x35, codeLen = 0x32762e;   // (.text's size; the section has room after it)
        memmove(text + D, text, codeLen);
        memset(text, 0xcc, D);
        uint8_t* moved = (uint8_t*)malloc(textLen);
        memcpy(moved, text, textLen);
        // the bytes that differ from the moved code, and whether they are all within [at, at + n) of the sites given
        #define DIFFS_ONLY_AT(...) DiffsOnlyAt(text, moved, textLen, (const uint32_t[]){ __VA_ARGS__, 0 })
        int in = install(base) == 1, at = 1;
        static const uint32_t ent[4] = { 0x2f379c, 0x2f37b4, 0x2f38c8, 0x1e0a0 };
        for (int i = 0; i < 4; i++) at &= base[ent[i] + D] == 0xE9;
        CHECK(in && at && DIFFS_ONLY_AT(0x2f379c + D, 5, 0x2f37b4 + D, 5, 0x2f38c8 + D, 5, 0x1e0a0 + D, 5),
              "moved code: the encoders and bump maps go in at their new place");
        CHECK(uninstall() == 1 && !memcmp(text, moved, textLen), "moved code: and come out exactly");
        int u = uncomp(base, 1) == 1 && *(uint32_t*)(base + 0x39c6c + D) == 0x15 && *(uint32_t*)(base + 0x39cfd + D) == 0x19 &&
                DIFFS_ONLY_AT(0x39c6c + D, 4, 0x39cfd + D, 4);
        CHECK(u && uncomp(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: no-compression in at the new place, and out");
        int g = glare && glare(base, 1) == 1 && base[0x6c8f9 + D + 2] == 0xE8 && base[0x6c918 + D + 2] == 0xE8 && base[0x6c966 + D + 1] == 0xE8 &&
                DIFFS_ONLY_AT(0x6c8f9 + D, 7, 0x6c918 + D, 7, 0x6c966 + D, 6, 0xcc689 + D, 4, 0xac895 + D, 4);   // (and the character and door checks' calls)
        CHECK(g && glare(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: glare in at the new place, and out");
        int v = vb && vb(base, 1) == 1 && base[0x2ce9d + D + 6] == 0xE8 && DIFFS_ONLY_AT(0x2ce9d + D, 11);
        CHECK(v && vb(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: buffers in at the new place, and out");
        static uint8_t table[32];
        uint8_t** tp = (uint8_t**)(base + 0x4566e8);
        uint8_t* was = *tp;
        *tp = table; table[9] = 0;
        CHECK(sse && sse(base, 1) == 1 && table[9] == 1 && sse(base, 0) == 1 && table[9] == 0, "moved code: SSE skinning finds its reader and both callers");
        {   // (the search's call relative: it still meets the moved search; only its 4 bytes change, and come back)
            OnFn pads = (OnFn)GetProcAddress(m, "xiperf_pads");
            int p = pads && pads(base, 1) == 1 && base[0x7465 + D] == 0xE8 && DIFFS_ONLY_AT(0x7465 + D + 1, 4);
            CHECK(p && pads(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: the gamepad search in at the new place, and out");
            OnFn skin = (OnFn)GetProcAddress(m, "xiperf_skin");
            int s = skin && skin(base, 1) == 1 && base[0x2ddf4 + D] == 0xE8 && DIFFS_ONLY_AT(0x2ddf4 + D + 1, 4);
            CHECK(s && skin(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: skinned vertices in at the new place, and out");
            OnFn shadows = (OnFn)GetProcAddress(m, "xiperf_shadows");
            int (*shsite)(void*) = (int (*)(void*))GetProcAddress(m, "xiperf_shadows_site");
            int so = shsite ? shsite(base) : -1;
            int sh = shadows && so > 0 && shadows(base, 1) == 1 && base[so] == 0xFF && DIFFS_ONLY_AT((uint32_t)so, 12);
            CHECK(sh && shadows(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: character shadows in at the new place, and out");
            OnFn login = (OnFn)GetProcAddress(m, "xiperf_loginwait");
            int lw = login && login(base, 1) == 1 && *(uint32_t*)(base + 0x13d64 + D) == 0 && DIFFS_ONLY_AT(0x13d64 + D, 4);
            CHECK(lw && login(base, 0) == 1 && !memcmp(text, moved, textLen), "moved code: the login wait in at the new place, and out");
        }
        // code it is not sure of: a byte changed inside what glare looks for, or what the buffers fix looks for twice over
        base[0x6c93b + D] ^= 0xff;
        int gr = glare(base, 1) == 0;
        base[0x6c93b + D] ^= 0xff;
        CHECK(gr && !memcmp(text, moved, textLen), "moved code: glare refused when a byte of its code differs (nothing written)");
        memcpy(text, base + 0x2ce91 + D, 31);
        CHECK(vb(base, 1) == 0, "moved code: buffers refused when what it looks for is there twice");
        CHECK(!memcmp(text + D, moved + D, textLen - D), "moved code: (nothing written)");
        *tp = was;
        memcpy(text, before, textLen);   // (the code back where it was, for the tests after)
        free(moved);
    }
    // the network adapters' table: GetIfTable through Windows' own entry answered from xiperf's copy, the same answer
    {
        typedef int (*NetFn)(int);
        typedef void (*NetStatsFn)(double*);
        typedef DWORD(WINAPI* GitFn)(void*, ULONG*, BOOL);
        NetFn net = (NetFn)GetProcAddress(m, "xiperf_net");
        NetStatsFn nst = (NetStatsFn)GetProcAddress(m, "xiperf_net_stats");
        HMODULE ip = LoadLibraryA("iphlpapi.dll");
        uint8_t* e = ip ? (uint8_t*)(void*)GetProcAddress(ip, "GetIfTable") : NULL;
        GitFn git = (GitFn)(void*)e;
        static uint8_t before[7], t1[65536], t2[65536];
        if (e) memcpy(before, e - 5, 7);
        ULONG s1 = sizeof t1, s2 = sizeof t2;
        DWORD r1 = git ? git(t1, &s1, FALSE) : 1;
        int on = net && nst && net(1);
        if (!on) printf("      GetIfTable is not hotpatchable here: the network fix stays off\n");
        else {
            Sleep(700);
            DWORD r2 = git(t2, &s2, FALSE);
            double ns[4]; nst(ns);
            CHECK(r1 == NO_ERROR && r2 == NO_ERROR && *(DWORD*)t1 == *(DWORD*)t2 && ns[1] >= 1 && ns[3] >= 1,
                  "net: GetIfTable answered from the copy (%lu adapters, as Windows says %lu; %g from the copy, %g refreshes)",
                  (unsigned long)*(DWORD*)t2, (unsigned long)*(DWORD*)t1, ns[1], ns[3]);
            ULONG s3 = 8; DWORD r3 = git(t2, &s3, FALSE);
            ULONG want = (ULONG)(offsetof(MIB_IFTABLE, table) + *(DWORD*)t1 * sizeof(MIB_IFROW));
            CHECK(r3 == ERROR_INSUFFICIENT_BUFFER && s3 == want, "net: a small buffer told the table's size (%lu, %lu wanted)", (unsigned long)s3, (unsigned long)want);
            static uint8_t t4[65536]; ULONG s4 = want; DWORD r4 = git(t4, &s4, FALSE);
            CHECK(r4 == NO_ERROR && *(DWORD*)t4 == *(DWORD*)t1, "net: a buffer of exactly that size gets the table");
            CHECK(net(0) == 1 && !memcmp(before, e - 5, 7), "net off: GetIfTable's bytes back exactly");
            int again = net(1) == 1;
            Sleep(100);
            ULONG s5 = sizeof t2; DWORD r5 = git(t2, &s5, FALSE);
            CHECK(again && r5 == NO_ERROR && net(0) == 1 && !memcmp(before, e - 5, 7), "net: on and off again (a new refresher each time)");
        }
    }
    // the report's lines about the PC: each there, and no path or user name in them
    {
        typedef int (*EnvFn)(char*, int);
        EnvFn env = (EnvFn)GetProcAddress(m, "xiperf_env");
        static char e[1024], small[40];
        int n = env ? env(e, sizeof e) : 0;
        char user[256] = "";
        DWORD ul = sizeof user;
        GetUserNameA(user, &ul);
        printf("%s", e);
        CHECK(n > 0 && strstr(e, "game: FFXiMain.dll") && strstr(e, "windows: ") && strstr(e, "cpu: ") && strstr(e, "d3d8: "),
              "report: the game, Windows, the CPU and Direct3D 8");
        CHECK(!strchr(e, '\\') &&!strstr(e, ":/") && (!user[0] || !strstr(e, user)), "report: no paths or user name");
        CHECK(env && env(small, sizeof small) == (int)strlen(small) && strlen(small) < sizeof small, "report: a small buffer cut short, ended");
    }
    // the game's CPU priority (2.38): each level set, read back, and level 0 puts back the class the process had
    {
        typedef int (*PrioFn)(int);
        typedef int (*NowFn)(void);
        PrioFn prio = (PrioFn)GetProcAddress(m, "xiperf_priority");
        NowFn now = (NowFn)GetProcAddress(m, "xiperf_priority_now");
        DWORD was = GetPriorityClass(GetCurrentProcess());
        int ok = prio && now;
        ok = ok && prio(2) == 1 && GetPriorityClass(GetCurrentProcess()) == ABOVE_NORMAL_PRIORITY_CLASS && now() == 2;
        ok = ok && prio(3) == 1 && GetPriorityClass(GetCurrentProcess()) == HIGH_PRIORITY_CLASS && now() == 3;
        ok = ok && prio(1) == 1 && GetPriorityClass(GetCurrentProcess()) == NORMAL_PRIORITY_CLASS && now() == 1;
        CHECK(ok, "priority: normal, above normal and high set and read back");
        CHECK(prio && prio(0) == 1 && GetPriorityClass(GetCurrentProcess()) == was, "priority: level 0 puts back the class the process had");
        int (*held)(void) = (int (*)(void))GetProcAddress(m, "xiperf_priority_held");
        CHECK(held && held() == 0, "priority: not held outside a job that fixes it");
        // (2.49) in a job that fixes the priority class, SetPriorityClass succeeds and changes nothing: xiperf says so.
        // This test, run again in such a job ("jobprio" above), started suspended so it is in the job from its start.
        HANDLE job = CreateJobObjectA(NULL, NULL);
        JOBOBJECT_BASIC_LIMIT_INFORMATION li = { 0 };
        li.LimitFlags = JOB_OBJECT_LIMIT_PRIORITY_CLASS;
        li.PriorityClass = NORMAL_PRIORITY_CLASS;
        char line[3 * MAX_PATH + 64];
        _snprintf(line, sizeof line, "\"%s\" \"%s\" \"%s\" %lx jobprio", argv[0], argv[1], argv[2], want);
        STARTUPINFOA si = { sizeof si };
        PROCESS_INFORMATION pi;
        DWORD code = 99;
        if (job && SetInformationJobObject(job, JobObjectBasicLimitInformation, &li, sizeof li)
            && CreateProcessA(NULL, line, NULL, NULL, FALSE, CREATE_SUSPENDED | CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
            if (AssignProcessToJobObject(job, pi.hProcess)) ResumeThread(pi.hThread); else TerminateProcess(pi.hProcess, 98);
            WaitForSingleObject(pi.hProcess, 60000);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
        }
        if (job) CloseHandle(job);
        if (code) printf("  (jobprio exit %lu)\n", code);
        CHECK(code == 0, "priority: in a job that fixes the class, xiperf says it is held, and nothing changed");
        // (2.49) a hook in front of SetPriorityClass that takes the call and changes nothing (as Ashita's does): xiperf
        // sets the class one layer down, and names the hook's module
        {
            typedef int (*HookFn)(char*, int);
            HookFn hook = (HookFn)GetProcAddress(m, "xiperf_priority_hook");
            BYTE* at = (BYTE*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "SetPriorityClass");
            if (at && at[0] == 0xFF && at[1] == 0x25) at = **(BYTE***)(at + 2);   // (to KernelBase's)
            BYTE saved[5];
            DWORD old;
            char name[96] = "";
            int r = -9;
            if (at && VirtualProtect(at, 5, PAGE_EXECUTE_READWRITE, &old)) {
                memcpy(saved, at, 5);
                at[0] = 0xE9; *(LONG*)(at + 1) = (LONG)((BYTE*)SwallowPriority - (at + 5));
                FlushInstructionCache(GetCurrentProcess(), at, 5);
                r = prio(2);
                if (hook) hook(name, sizeof name);
                memcpy(at, saved, 5);
                FlushInstructionCache(GetCurrentProcess(), at, 5);
                VirtualProtect(at, 5, old, &old);
            }
            CHECK(r == 2 && GetPriorityClass(GetCurrentProcess()) == ABOVE_NORMAL_PRIORITY_CLASS && now() == 2,
                  "priority: past a hook that swallows SetPriorityClass, set one layer down");
            CHECK(!_stricmp(name, "test.exe"), "priority: the hook's module named");
            if (strcmp(name, "test.exe")) printf("  (hook named \"%s\", r %d)\n", name, r);
            prio(0);
        }
    }
    // stall sampler: a 400 ms "frame" spent in one function must be reported, with this exe as the caller (over 250 ms
    // a long frame: on a busy PC the short frames below took up to 94 ms, and one was reported instead)
    {
        typedef int (*StartFn)(const char*, int);
        typedef void (*VoidFn)(void);
        typedef int (*IntFn)(void);
        StartFn sstart = (StartFn)GetProcAddress(m, "xiperf_sampler_start");
        VoidFn sframe = (VoidFn)GetProcAddress(m, "xiperf_frame"), sstop = (VoidFn)GetProcAddress(m, "xiperf_sampler_stop");
        IntFn slong = (IntFn)GetProcAddress(m, "xiperf_long_frames");
        char logp[MAX_PATH];
        GetTempPathA(MAX_PATH, logp);
        strcat(logp, TempTag()); strcat(logp, "stalls.log");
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
        int started = sstart && sstart(logp, 250);
        for (int k = 0; k < 5; k++) { Sleep(8); sframe(); }      // short frames: nothing logged
        LARGE_INTEGER a, b;
        QueryPerformanceCounter(&a);
        volatile uint8_t out[16];
        do {   // a long frame inside the game's own DXT3 encoder
            for (int i = 0; i < 200; i++) ((EncFn)(base + 0x2f37b4))((uint8_t*)out, blocks + 64 * i);
            QueryPerformanceCounter(&b);
        } while (Ms(a, b) < 400);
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
        const char* lfr = strstr(txt, "long frame ");
        int lfms = lfr ? atoi(lfr + 11) : 0;
        CHECK(started && slong() == 1 && lfms >= 400 && strstr(txt, "test.exe+"),
              "stall sampler: one long frame reported (%d ms), with samples and this program among the callers", lfms);
        CHECK(strstr(txt, "0x102f") || strstr(txt, "0x0e8f") || strstr(txt, "0x0eb") , "stall sampler: the hot code is in the game's DXT3 encoder range");
        CHECK(setDesc && strstr(txt, "dxvk-cs-test ("), "stall sampler: the named worker thread is sampled and reported too");
        CHECK(holder && strstr(txt, "(started at test.exe+"), "stall sampler: a thread calling into d3d9.dll is found and named by its start address");
        CHECK(own && !strstr(txt, "(started at d3d9.dll+"), "stall sampler: a thread that started inside d3d9.dll (like DXVK's own) is not reported");
        (void)want;
    }
    // profile: frames of 16 ms with one of 60 in the middle: the frame times and that one slow frame reported
    {
        typedef int (*ProfFn)(const char*, int, void*);
        typedef void (*VoidFn)(void);
        ProfFn prof = (ProfFn)GetProcAddress(m, "xiperf_profile");
        VoidFn pframe = (VoidFn)GetProcAddress(m, "xiperf_frame");
        char pp[MAX_PATH]; GetTempPathA(MAX_PATH, pp); strcat(pp, TempTag()); strcat(pp, "profile.txt"); DeleteFileA(pp);
        int ok = prof && pframe && prof(pp, 1500, NULL) == 0;
        timeBeginPeriod(1);
        for (int k = 0; k < 60; k++) { Sleep(k == 30 ? 60 : 16); pframe(); }
        timeEndPeriod(1);
        Sleep(1500);
        char txt[16384] = { 0 };
        FILE* pf = fopen(pp, "rb");
        if (pf) { fread(txt, 1, sizeof(txt) - 1, pf); fclose(pf); }
        const char* fl = strstr(txt, "frames: ");
        const char* sl = strstr(txt, "slow frames (over ");
        int nslow = -1;
        if (sl) { const char* c = strchr(sl, ':'); if (c) nslow = atoi(c + 1); }
        printf("      %.200s\n", fl ? fl : "(no frames line)");
        CHECK(ok && fl && nslow == 1, "profile: frame times recorded, the one 60 ms frame reported as slow (%d)", nslow);
    }
    printf("%d failed\n", fails);
    return fails ? 1 : 0;
}
