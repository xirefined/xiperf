// xiperf's Present hook of its own, and the calls made on the thread that draws (the suite's render_call.h).
// - The unload, on either loader, made on the thread that draws. Ashita unloads an addon from the thread its command
//   came on, not the one drawing (a profile asked for from a command, 2026-11-30: thread 42716 asking, 35420 drawing);
//   Windower runs all of an addon's Lua on a thread of its own, and may hold the game while it unloads one. Unloading
//   puts back the game's code and takes hooks out of the device's vtables, which must not happen while the game draws.
//   The addon's Lua is gone once it has unloaded, but this DLL stays (pinned), so the unload is handed to it: the hook
//   runs every switch off at the next frame, with no one waiting (a wait could hold the thread that holds the addon's
//   Lua while Ashita's own Present waits for that Lua). A load that comes first (a reload) settles it at once, on the
//   thread that draws, before it switches anything on. No device found: made here, as before (Ashita's only: on
//   Windower nothing is switched on without a device).
// - Windower: the frame's own work (xiperf_frame: the glare read-back, the profile's end, the frame clock, which thread
//   draws) made by the hook at each Present, on the thread that draws (Windower's prerender event comes on its Lua
//   thread: the read-back locked the device's surfaces there, and the stall log and the profile sampled that thread).
//   And Windower's switches, each made at the next frame while its Lua waits (render_call); they come through this
//   hook while it is in, through render_call.h's own before.
// - The x87 conversion (x87.c), while it is asked for, on both loaders: its work at each Present, where the thread that
//   draws has its FPU as the game has it (inside Ashita's Lua callback it need not be).
// The hook is in the suite's chain (registered, placed by its rules), so another DLL's walk goes past it.
#include <windows.h>
#include <tlhelp32.h>
#include <string.h>
#include "render_call.h"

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
int xiperf_events(int on);
int xiperf_skin(void* base, int on);
int xiperf_shadows(void* base, int on);
int xiperf_loginwait(void* base, int on);
int xiperf_net(int on);
void xiperf_x87_frame(void);                                             // x87.c
void xp_x87_unload(void);
void xp_chain_register(void* hook, void** next);                         // chain.c
void xp_chain_place(void** vtbl, int slot, void* hook, void** next);
int xp_chain_unhook(void** vtbl, int slot, void* hook, void* next);

typedef HRESULT(__stdcall* Present_t)(void*, const RECT*, const RECT*, HWND, const void*);
#define V_PRESENT 15
void xiperf_frame(void);
static volatile LONG g_pending;      // 1: an unload waits for the next frame
static volatile LONG g_each;         // 1: the frame's own work made at each Present (Windower's, while loaded)
static volatile LONG g_x87;          // 1: the x87 conversion's work made at each Present
static void** g_vt; static void* g_orig;
static int g_in;                     // the hook is in (in the chain, or left under another's and passing through)
static rc_job_t g_each_job;          // (Windower's frame work started: below)
static volatile DWORD g_draw_tid;    // (the thread the frame work last ran on: the one that draws)

// every switch off, as the addon's unload did it on the caller's thread before
static void unload_now(void) {
    InterlockedExchange(&g_each, 0);   // (no frame work after the addon is gone)
    xp_x87_unload();                   // (first: the game's own code back before the fixes put theirs back)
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
    xiperf_events(0);
    xiperf_skin(NULL, 0);
    xiperf_shadows(NULL, 0);
    xiperf_loginwait(NULL, 0);
    xiperf_uninstall();
}

static HRESULT __stdcall later_present(void* self, const RECT* a, const RECT* b, HWND w, const void* r) {
    Present_t orig = (Present_t)g_orig;
    if (InterlockedExchange(&g_pending, 0)) unload_now();   // (first: a reload's switches come after its unload)
    render_run();                                           // (Windower's calls waiting for this frame)
    if (g_each) { g_draw_tid = GetCurrentThreadId(); xiperf_frame(); }
    if (g_x87) xiperf_x87_frame();
    // out again by the suite's chain when there is nothing more for it (put back when on top, spliced out from under a
    // hook of the suite above it); under another's hook that cannot be asked it stays, passing through, and is used
    // again rather than put in twice (it would call itself)
    if (!g_each && !g_pending && !g_x87 && xp_chain_unhook(g_vt, V_PRESENT, (void*)later_present, g_orig)) g_in = 0;
    return orig(self, a, b, w, r);
}
// the hook in (on the thread that draws, or Ashita's unload's caller): 1 if it is
static int hook_in(void* dev) {
    // (the hook calls into this DLL after the addon's Lua has let go of it: kept loaded for the life of the process,
    // whatever the fixes that pin it did)
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&later_present, &self);
    if (!g_in) {
        // in the suite's chain, so another DLL's walk goes past it (registered first: it may be placed under a hook
        // that is to be called first)
        g_vt = *(void***)dev;
        xp_chain_register((void*)later_present, &g_orig);
        xp_chain_place(g_vt, V_PRESENT, (void*)later_present, &g_orig);
        g_in = 1;
    }
    return 1;
}

// the x87 conversion's work at each Present, on or off (x87.c; on the thread that draws): 1, or 0 without a device
int xp_x87_frames(void* dev, int on) {
    InterlockedExchange(&g_x87, 0);
    if (!on) return 1;                 // (the hook takes itself out at the next frame)
    if (!dev || !hook_in(dev)) return 0;
    InterlockedExchange(&g_x87, 1);
    return 1;
}

// the addon unloading: 1 handed to the next frame, 0 made here (no device). dev: the device the game draws with
// (Ashita's), else the one found in the game's code
EXPORT int xiperf_unload_later(void* dev) {
    if (!dev) dev = xiperf_device();
    if (!dev) { unload_now(); return 0; }
    InterlockedExchange(&g_each, 0);   // (no frame work after the addon is gone, nor a start of it still waiting)
    if (rc_cancel(&g_each_job)) InterlockedExchange(&g_each_job.state, RC_DONE);
    hook_in(dev);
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
        int (*posts)(void) = (int (*)(void))GetProcAddress(me.hModule, "xiperf_posts_settle");   // (Windower's unload: posted)
        if (posts) n += posts();
    }
    CloseHandle(sn);
    return n;
}
// 1 while an unload waits for its frame (for the tests)
EXPORT int xiperf_unload_pending(void) { return g_pending != 0; }

// --- Windower's (src/windower/lua_module.c)
// Its Lua thread never waits for a frame: Windower's render thread may be waiting, in Windower's own hook, for that
// thread to take an event, and a wait for the frame held both until it ran out (frames of exactly 5 s at zone changes,
// 2026-12-01). So its calls are posted (render_post): made at the next frame after every call posted before it, the
// caller polling (keep) or not. The first one made in this DLL settles any other xiperf DLL's unload still waiting (a
// reload to another version), so the old one's unload never comes after the new one's switches.
typedef struct { void (*run)(void*); double data[1]; } Posted;
static void posted_run(void* p) {
    static int others;
    if (!others) { others = 1; xiperf_unload_settle(); }
    Posted* q = (Posted*)p;
    q->run(q->data);
}
void* xp_post_new(size_t n) { return render_post_new(offsetof(Posted, data) + n); }
void* xp_post_data(void* p) { return ((Posted*)render_post_data((rc_post_t*)p))->data; }
int xp_post(void* dev, void* p, void (*run)(void*), int keep) {
    ((Posted*)render_post_data((rc_post_t*)p))->run = run;
    return render_post(dev, (rc_post_t*)p, posted_run, keep);
}
int xp_post_done(void* p) { return render_post_done((rc_post_t*)p); }
void xp_post_free(void* p) { render_post_free((rc_post_t*)p); }
// this DLL's posted calls made now, on the thread that draws (asked by another xiperf DLL's first: see above)
EXPORT int xiperf_posts_settle(void) { rc_take(); return 1; }
// the CPU time of the thread that draws, ms (the benchmark's and the addon test's): read here, nothing posted; 0 until
// the frame work has run on it once
double xp_draw_thread_ms(void) {
    static HANDLE h; static DWORD of;
    DWORD tid = g_draw_tid;
    if (!tid) return 0;
    if (tid != of) { if (h) CloseHandle(h); h = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, tid); of = tid; }
    FILETIME c, e, k, u;
    if (!h || !GetThreadTimes(h, &c, &e, &k, &u)) return 0;
    return (double)(((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime)) / 1e4;
}
// the frame's own work made by the hook at each Present from now on (asked at each of Windower's frames; the first
// puts the hook in, at the next frame, no one waiting): 1 once asked, 0 if it could not be
static void each_run(void* dev) { if (!g_pending) { hook_in(dev); InterlockedExchange(&g_each, 1); } }
static rc_job_t g_each_job = RC_JOB(each_run, NULL);
int xp_frames(void* dev) {
    if (g_each) return 1;
    if (!dev) return 0;
    g_each_job.ctx = dev;
    return render_later(dev, &g_each_job);
}
// Windower's unload: every switch off at the next frame, no one waiting (Windower may hold the game while it unloads
// an addon), posted after every call the addon posted before it. 1 once asked; 0 with no device (on Windower nothing
// was switched on then: every switch needs a frame)
static void unload_run(void* unused) { (void)unused; unload_now(); }
int xp_unload_later_w(void* dev) {
    if (!dev) return 0;
    if (rc_cancel(&g_each_job)) InterlockedExchange(&g_each_job.state, RC_DONE);   // (a start of the frame work waiting)
    rc_post_t* p = render_post_new(1);
    return p && render_post(dev, p, unload_run, 0);
}
// (for the tests: Windower's frame work asked from another thread, and the thread it last ran on)
DWORD xp_game_tid(void);   // xiperf.c
EXPORT int xiperf_frames(void* dev) { return xp_frames(dev); }
EXPORT unsigned xiperf_frames_tid(void) { return (unsigned)xp_game_tid(); }
