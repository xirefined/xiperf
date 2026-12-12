// xiperf: characters' skinned vertices made in ordinary memory, then copied into the game's vertex buffers in one pass.
//
// For each character the game draws, FFXiMain 0x2dc10 locks the model's vertex buffers with D3DLOCK_DISCARD, two
// (positions and normals: [ebp+44h] and [ebp+48h], their pointers at [ebp+8Eh] and [ebp+92h]) or four for a model with
// two bones a vertex ([obj+34h] bit 0: also [ebp+50h], [ebp+54h], pointers at [ebp+96h], [ebp+9Ah]), each for its
// vertex count [ebp+58h] times 12 bytes (ebp = the model, [obj+5Eh]), and then calls the skinning (the dispatcher
// 0x2f1d0, at 0x2ddf4), which writes each vertex straight into those buffers, 4 and 8 bytes at a time, four
// streams at once. Memory locked from a dynamic buffer is usually write-combined (DXVK maps it so), where writes
// like these are slow: on the 2026-12-03 game's own skinning code, mapped in a test program, 39-41 ns a vertex into
// write-combined memory against 7 ns into ordinary memory. With 100 characters around, skinning was about 22% of
// the game's thread (xiperf's profile, Ashita on DXVK, 2026-12-12).
//
// So that call goes to xiperf, which points the locked pointers at buffers of its own in ordinary memory, calls the
// game's skinning, puts the pointers back and copies each locked range into its buffer in one pass (8.3-8.8 ns a
// vertex in all, in the same test, the output byte for byte the game's). The skinning is the game's own, unchanged;
// only where it writes first is. The lock and unlock are the game's.
//
// Another plugin may already have the call. portfix (an Ashita plugin) puts its own function there, which reads the
// character and then calls the game's dispatcher through a pointer it kept (portfix.dll 1.50, its hook at +0xcd50,
// the call [0x1004206c]): the skinning still writes through the model's pointers, so xiperf wraps portfix's
// function the same way. A function of any other module there is not taken over: it might draw the characters
// another way and never write, and then what xiperf copied back would be its own stale buffers.
//
// A renderer's own Direct3D 8 (VanaCore's D3D11 and D3D12, judged as the glare fix judges it) hands the game ordinary
// memory at the lock already (VanaCore's Buffer_Lock: _aligned_malloc), so the copy would only cost: under VanaCore
// 0.9.52's D3D12, 100 NPCs, 59.3 against 56.7 FPS with it on. There it stays off. On VanaCore's renderer=d3d8 with
// DXVK it gains as on Ashita (/vana stats: 116-121 FPS off, 155-158 on).
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"

#define EXPORT __declspec(dllexport)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);
int xp_own_renderer(uint8_t* image);                   // glare.c

// the call: mov ecx,ebx; call <skinning>; mov edx,[esp+68h]; mov esi,[<Sleep>]; mov byte [edx+0B8h],1
static const char* kCall = "8b cb e8 ? ? ? ? 8b 54 24 68 8b 35 ? ? ? ? c6 82 b8 00 00 00 01";
#define CALL_AT 2
// the dispatcher it goes to: push esi; mov esi,ecx; call <SSE?>; test al,al; jne; call <SSE2?>; test al,al; jne;
// mov ecx,esi; pop esi; jmp <x87>
static const char* kSkin = "56 8b f1 e8 ? ? ? ? 84 c0 75 ? e8 ? ? ? ? 84 c0 75 ? 8b ce 5e e9";
// the locks before it (in the 0x120 bytes before the call), which set what is copied back: lea esi,[ebp+8Eh / 92h /
// 96h / 9Ah]; ...; mov ecx,[ebp+58h]; mov eax,[ebp+44h / 48h / 50h / 54h]; push 2000h (DISCARD); push esi
static const char* kLocks[4] = {
    "8d b5 8e 00 00 00 8b 4d 58 8b 45 44 68 00 20 00 00 56",
    "8d b5 92 00 00 00 c7 06 00 00 00 00 8b 4d 58 8b 45 48 68 00 20 00 00 56",
    "8d b5 96 00 00 00 8b 4d 58 8b 45 50 68 00 20 00 00 56",
    "8d b5 9a 00 00 00 c7 06 00 00 00 00 8b 4d 58 8b 45 54 68 00 20 00 00 56" };
// the two-bone check between them: test byte [ebx+34h],1; je
static const char* kTwo = "f6 43 34 01 0f 84";
// the model, at the function's start: mov eax,[ebx+48h]; mov ebp,[ebx+5Eh]
static const char* kModel = "8b 43 48 8b 6b 5e";

typedef void(__fastcall* Skin_t)(void* obj, void* edx);
static uint8_t* g_call;     // the call instruction, while xiperf's
static int32_t g_rel;       // its rel32 as the game had it
static Skin_t g_skin;
static int g_on;
static uint8_t* g_buf;      // xiperf's buffers: four of g_cap bytes (16-aligned)
static size_t g_cap;
static double g_calls, g_vertices, g_passed, g_ms;
static LARGE_INTEGER g_fq;

#define MOST (65536u * 12u)   // (a model's vertex count is a 16-bit count in the game)

static int room(size_t bytes) {
    if (bytes <= g_cap) return 1;
    size_t cap = (bytes + 0xffff) & ~(size_t)0xffff;
    uint8_t* b = (uint8_t*)VirtualAlloc(NULL, 4 * (cap + 64), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!b) return 0;
    if (g_buf) VirtualFree(g_buf, 0, MEM_RELEASE);
    g_buf = b; g_cap = cap;
    return 1;
}
static uint8_t** at_ptr(uint8_t* model, int k) { return (uint8_t**)(model + 0x8e + 4 * k); }   // (unaligned: x86 reads it)

// the game's call, made here
static void __fastcall skin_call(uint8_t* obj, void* edx) {
    uint8_t* model = *(uint8_t**)(obj + 0x5e);
    uint32_t n = model ? *(uint32_t*)(model + 0x58) : 0;
    int streams = (obj[0x34] & 1) ? 4 : 2;
    size_t bytes = (size_t)n * 12;
    uint8_t* real[4] = { 0 };
    int ok = n && bytes <= MOST && room(bytes);
    for (int k = 0; k < streams && ok; k++) ok = (real[k] = *at_ptr(model, k)) != NULL;
    if (!ok) { g_passed++; g_skin(obj, edx); return; }
    LARGE_INTEGER t0, t1;
    QueryPerformanceCounter(&t0);
    for (int k = 0; k < streams; k++) *at_ptr(model, k) = g_buf + k * (g_cap + 64);
    g_skin(obj, edx);
    for (int k = 0; k < streams; k++) { *at_ptr(model, k) = real[k]; memcpy(real[k], g_buf + k * (g_cap + 64), bytes); }
    QueryPerformanceCounter(&t1);
    g_calls++; g_vertices += n;
    g_ms += (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)g_fq.QuadPart;
}

// a module that passes the call on to the game's skinning (see above), by its file name
static int passes_on(uint8_t* target) {
    HMODULE m = NULL;
    char path[MAX_PATH];
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)target, &m) || !m) return 0;
    if (!GetModuleFileNameA(m, path, sizeof path)) return 0;
    const char* name = strrchr(path, '\\');
    return !lstrcmpiA(name ? name + 1 : path, "portfix.dll");
}
// the call, when found with its locks and going to the skinning dispatcher (or to a plugin that passes it on); else
// NULL (also used by report.c)
uint8_t* xp_find_skin(uint8_t* b) {
    uint8_t* t = b ? xi_find(b, kCall) : NULL;
    if (!t) return NULL;
    uint8_t* call = t + CALL_AT;
    uint8_t* target = call + 5 + *(int32_t*)(call + 1);
    if (target != (uint8_t*)skin_call && (IsBadReadPtr(target, 32) || xi_find_in(target, 32, kSkin) != target) && !passes_on(target)) return NULL;
    uint8_t* from = t - 0x120;
    if (IsBadReadPtr(from, 0x120)) return NULL;
    for (int k = 0; k < 4; k++) if (!xi_find_in(from, 0x120, kLocks[k])) return NULL;
    if (!xi_find_in(from, 0x120, kTwo) || !xi_find_in(t - 0x200, 0x200, kModel)) return NULL;
    return call;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build, -1 a renderer's own Direct3D 8
// (nothing changed for 0 and -1).
EXPORT int xiperf_skin(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (!g_on) return 1;
        int32_t mine = (int32_t)((uint8_t*)skin_call - (g_call + 5));
        xp_unpatch(g_call + 1, &g_rel, &mine, 4);   // (only while the call is still xiperf's)
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    uint8_t* call = xp_find_skin(b);
    if (!call) return 0;
    if (xp_own_renderer(b)) return -1;
    int32_t rel = *(int32_t*)(call + 1);
    if (call + 5 + rel == (uint8_t*)skin_call) return 0;   // (another copy of xiperf's: not taken over)
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_skin, &self);
    QueryPerformanceFrequency(&g_fq);
    g_call = call; g_rel = rel; g_skin = (Skin_t)(call + 5 + rel);
    int32_t mine = (int32_t)((uint8_t*)skin_call - (call + 5));
    if (!xp_write(call + 1, &mine, 4)) return 0;
    g_on = 1;
    return 1;
}
// out[0] on, [1] characters skinned through xiperf's buffers, [2] their vertices, [3] ms in all (skinning and copy),
// [4] passed to the game's way (no buffer to be had) (at least 5 doubles)
EXPORT void xiperf_skin_stats(double* out) { out[0] = g_on; out[1] = g_calls; out[2] = g_vertices; out[3] = g_ms; out[4] = g_passed; }
// for the tests: the game's call as xiperf makes it (obj: the game's object)
EXPORT void xiperf_skin_call(void* obj) { skin_call((uint8_t*)obj, NULL); }
