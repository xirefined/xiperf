// xiperf's unload on Ashita, made on the thread that draws. Ashita unloads an addon from the thread its command came
// on, not the one drawing (a profile asked for from a command, 2026-11-30: thread 42716 asking, 35420 drawing), and
// unloading puts back the game's code and takes hooks out of the device's vtables while the game draws. The addon's
// Lua is gone once it has unloaded, but this DLL stays (pinned), so the unload is handed to it: a Present hook of its
// own runs every switch off at the next frame, with no one waiting (a wait could hold the thread that holds the
// addon's Lua while Ashita's own Present waits for that Lua). A load that comes first (a reload) settles it at once,
// on the thread that draws, before it switches anything on. No device found: made here, as before.
// (Windower's build has its own: lua_module.c's render_call, which waits, since Windower's Lua is not in the way.)
#include <windows.h>
#include <tlhelp32.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

void* xiperf_device(void);
int xiperf_uninstall(void);
int xiperf_uncompressed(void* base, int on);
void xiperf_sampler_stop(void);
void xiperf_profile_unhook(void);
int xiperf_texpool(void* dev, int on);
int xiperf_sbguard(void* dev, int on);
int xiperf_priority(int level);
int xiperf_glare(void* base, int on);
int xiperf_vb(void* base, int on);
int xiperf_sse(void* base, int on);
int xiperf_pads(void* base, int on);
int xiperf_net(int on);
void xp_chain_register(void* hook, void** next);                         // chain.c
void xp_chain_place(void** vtbl, int slot, void* hook, void** next);
int xp_chain_unhook(void** vtbl, int slot, void* hook, void* next);

typedef HRESULT(__stdcall* Present_t)(void*, const RECT*, const RECT*, HWND, const void*);
#define V_PRESENT 15
static volatile LONG g_pending;      // 1: an unload waits for the next frame
static void** g_vt; static void* g_orig;
static int g_in;                     // the hook is in (in the chain, or left under another's and passing through)

// every switch off, as the addon's unload did it on the caller's thread before
static void unload_now(void) {
    xiperf_sampler_stop();
    xiperf_profile_unhook();
    xiperf_uncompressed(NULL, 0);
    xiperf_glare(NULL, 0);
    xiperf_texpool(NULL, 0);
    xiperf_sbguard(NULL, 0);   // (every reference held let go of)
    xiperf_priority(0);        // (the game's priority as it was before xiperf)
    xiperf_vb(NULL, 0);
    xiperf_net(0);
    xiperf_sse(NULL, 0);
    xiperf_pads(NULL, 0);
    xiperf_uninstall();
}

static HRESULT __stdcall later_present(void* self, const RECT* a, const RECT* b, HWND w, const void* r) {
    Present_t orig = (Present_t)g_orig;
    if (InterlockedExchange(&g_pending, 0)) unload_now();
    // out again by the suite's chain (put back when on top, spliced out from under a hook of the suite above it); under
    // another's hook that cannot be asked it stays, passing through, and is used again by the next unload rather than
    // put in twice (it would call itself)
    if (xp_chain_unhook(g_vt, V_PRESENT, (void*)later_present, g_orig)) g_in = 0;
    return orig(self, a, b, w, r);
}

// the addon unloading: 1 handed to the next frame, 0 made here (no device). dev: the device the game draws with
// (Ashita's), else the one found in the game's code
EXPORT int xiperf_unload_later(void* dev) {
    if (!dev) dev = xiperf_device();
    if (!dev) { unload_now(); return 0; }
    // (the hook calls into this DLL after the addon's Lua has let go of it: kept loaded for the life of the process,
    // whatever the fixes that pin it did)
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_unload_later, &self);
    void** vt = *(void***)dev;
    if (!g_in) {
        // in the suite's chain, so another DLL's walk goes past it (registered first: it may be placed under a hook
        // that is to be called first)
        g_vt = vt;
        xp_chain_register((void*)later_present, &g_orig);
        xp_chain_place(vt, V_PRESENT, (void*)later_present, &g_orig);
        g_in = 1;
    }
    InterlockedExchange(&g_pending, 1);
    return 1;
}
// every switch off now, in one call (for a loader whose unload can hand one call to the thread that draws, and wait)
EXPORT void xiperf_unload_now(void) {
    InterlockedExchange(&g_pending, 0);
    unload_now();
}
// this DLL's unload still waiting, made now (on the thread that draws)
EXPORT int xiperf_unload_settle_own(void) {
    if (!InterlockedExchange(&g_pending, 0)) return 0;
    unload_now();
    return 1;
}
// the addon loading, on the thread that draws: an unload still waiting is made now, before anything is switched on,
// this DLL's and any other xiperf DLL's in the game (a reload to another version loads a DLL of another name, and the
// old one's unload, made after the new one switched on, would put back the game's code under it). The number made.
EXPORT int xiperf_unload_settle(void) {
    int n = xiperf_unload_settle_own();
    HMODULE self = NULL;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&xiperf_unload_settle, &self);
    HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (sn == INVALID_HANDLE_VALUE) return n;
    MODULEENTRY32 me = { .dwSize = sizeof me };
    for (BOOL ok = Module32First(sn, &me); ok; ok = Module32Next(sn, &me)) {
        if (me.hModule == self || _strnicmp(me.szModule, "xiperf-", 7)) continue;
        int (*other)(void) = (int (*)(void))GetProcAddress(me.hModule, "xiperf_unload_settle_own");
        if (other) n += other();
    }
    CloseHandle(sn);
    return n;
}
// 1 while an unload waits for its frame (for the tests)
EXPORT int xiperf_unload_pending(void) { return g_pending != 0; }
