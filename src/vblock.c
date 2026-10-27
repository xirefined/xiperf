// xiperf: the game's model vertex buffer locked without waiting for the GPU.
//
// FFXiMain 0x2ce20 builds a model's geometry into a dynamic vertex buffer (usage dynamic | write-only, default pool)
// that works as a vertex cache across calls: new vertices go in at a running index ([esi+0x60], wrapping at the
// buffer's count [esi+0x58]) and later triangles reuse ones written before. It locks the whole buffer from 0 with
// flags 0 (0x2cea5), so DXVK waits until the GPU has finished every draw from it: one such lock of 5-7.5 ms was in
// nearly every frame still dropped walking (/xiperf profile, 2.8). The game also writes every vertex, at the same
// index, into a copy in system memory ([esi+0x7a]), so the buffer's contents are always that copy's.
//
// The lock (mov edx,[eax]; shl ecx,3; push ecx; push ebx; push eax; call [edx+2Ch], 11 bytes at 0x2ce9d) becomes
// shl ecx,3; push ecx; push ebx; push eax; call xiperf_vb_lock (same arguments; an entry stub notes esi, the game's
// object). When the buffer is dynamic and in the default pool, and the lock is from 0 with flags 0 for the game's
// whole vertex count (the buffer itself may be larger: 2.9 asked for its exact size and so never applied; the game
// draws only vertices below its count, so what DISCARD drops past it is never used), it is locked with
// D3DLOCK_DISCARD instead (fresh memory: nothing waits) and the game's copy is copied into it before the game
// writes, so the vertices it reuses are there. Anything else is locked as the game asked.
#include <windows.h>
#include <d3d8.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define VB_RVA 0x2ce9d

static const uint8_t kOrig[11] = { 0x8b, 0x10, 0xc1, 0xe1, 0x03, 0x51, 0x53, 0x50, 0xff, 0x52, 0x2c };
// around it: mov eax,[esi+4Ch]; lea ecx,[esp+28h]; push ebx; push ecx; mov ecx,[esi+58h] / test eax,eax; jz; push ebx; call edi
static const uint8_t kBefore[12] = { 0x8b, 0x46, 0x4c, 0x8d, 0x4c, 0x24, 0x28, 0x53, 0x51, 0x8b, 0x4e, 0x58 };   // 0x2ce91
static const uint8_t kAfter[8] = { 0x85, 0xc0, 0x74, 0x05, 0x53, 0xff, 0xd7, 0xeb };                          // 0x2cea8

static uint8_t* g_vbase;
static int g_on;
static double g_fast, g_asked, g_skip_size, g_skip_kind;
const uint8_t* volatile g_vb_obj;            // esi at the game's lock (entry stub)

__attribute__((used)) static HRESULT __stdcall vb_lock(IDirect3DVertexBuffer8* vb, UINT off, UINT size, BYTE** pp, DWORD flags) {
    const uint8_t* obj = g_vb_obj;
    D3DVERTEXBUFFER_DESC d;
    g_asked++;
    if (!g_on || off || flags || !pp || !obj || FAILED(IDirect3DVertexBuffer8_GetDesc(vb, &d)) || !(d.Usage & D3DUSAGE_DYNAMIC) || d.Pool != D3DPOOL_DEFAULT) {
        g_skip_kind++;
        return IDirect3DVertexBuffer8_Lock(vb, off, size, pp, flags);
    }
    const void* copy = *(const void* const*)(obj + 0x7a);
    if (!size || size > d.Size || size != *(const uint32_t*)(obj + 0x58) * 8 || !copy || IsBadReadPtr(copy, size)) {
        g_skip_size++;
        return IDirect3DVertexBuffer8_Lock(vb, off, size, pp, flags);
    }
    HRESULT hr = IDirect3DVertexBuffer8_Lock(vb, 0, size, pp, D3DLOCK_DISCARD);
    if (FAILED(hr) || !*pp) return IDirect3DVertexBuffer8_Lock(vb, off, size, pp, flags);
    memcpy(*pp, copy, size);
    g_fast++;
    return hr;
}
// In place of IDirect3DVertexBuffer8::Lock at 0x2cea5: notes the game's object (esi), then the lock.
EXPORT __attribute__((naked)) void xiperf_vb_lock(void) {
    __asm__ volatile ("movl %%esi, %0\n\tjmp %P1" :: "m"(g_vb_obj), "i"(vb_lock));
}

static void Patch(uint8_t* at, const uint8_t* b, int n) {
    DWORD old;
    VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, b, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
}
// on 1 / off 0. Returns 1 done, 0 not this FFXiMain build (nothing changed). Called on the game thread, the only one
// that runs this function of the game's.
EXPORT int xiperf_vb(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_vbase) Patch(g_vbase + VB_RVA, kOrig, 11);
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    if (!b || memcmp(b + VB_RVA - 12, kBefore, 12) || memcmp(b + VB_RVA, kOrig, 11) || memcmp(b + VB_RVA + 11, kAfter, 8)) return 0;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_vb, &self);
    uint8_t c[11] = { 0xc1, 0xe1, 0x03, 0x51, 0x53, 0x50, 0xE8 };
    int32_t rel = (int32_t)((uint8_t*)xiperf_vb_lock - (b + VB_RVA + 11));
    memcpy(c + 7, &rel, 4);
    g_vbase = b;
    Patch(b + VB_RVA, c, 11);
    g_on = 1;
    return 1;
}
// out[0] on, [1] locks asked for, [2] made without waiting, [3] not (another kind of buffer), [4] not (not the game's
// whole vertex count, or no copy to fill it from) (pass at least 5 doubles)
EXPORT void xiperf_vb_stats(double* out) { out[0] = g_on; out[1] = g_asked; out[2] = g_fast; out[3] = g_skip_kind; out[4] = g_skip_size; }
