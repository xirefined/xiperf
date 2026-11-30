// xiperf for Windower 4: the DLL as a Lua C module. Windower's Lua is plain Lua 5.1 (no LuaJIT, no ffi): its addons
// load native code with package.loadlib, and the module calls Lua through Windower's LuaCore.dll (an import library
// made from luacore.def at build time; nothing of Windower's is in the repository). Built only into
// xiperf-<version>-windower.dll (build.sh); the Ashita DLL has none of this.
//
// The functions have the names and results the addon's Lua uses on both loaders (addon/xiperf_native.lua makes the
// same out of the ffi exports on Ashita): a fix's switch takes on (true or false) and returns what the export does;
// a *_stats(n) returns a table of n numbers indexed from 0, as the ffi buffers were; strings come back as strings.
// The device each fix that needs one is given is found here (xiperf_device, device.c).
#include <windows.h>
#include <stddef.h>
#include <stdint.h>

// --- the Lua 5.1 API this uses (lua.h and lauxlib.h's declarations, as LuaCore.dll exports them)
typedef struct lua_State lua_State;
typedef double lua_Number;
typedef ptrdiff_t lua_Integer;
typedef int (*lua_CFunction)(lua_State* L);
typedef struct { const char* name; lua_CFunction func; } luaL_Reg;
extern lua_Number lua_tonumber(lua_State* L, int idx);
extern int lua_toboolean(lua_State* L, int idx);
extern const char* lua_tolstring(lua_State* L, int idx, size_t* len);
extern int lua_type(lua_State* L, int idx);
extern void lua_pushnumber(lua_State* L, lua_Number n);
extern void lua_pushinteger(lua_State* L, lua_Integer n);
extern void lua_pushstring(lua_State* L, const char* s);
extern void lua_pushnil(lua_State* L);
extern void lua_pushlightuserdata(lua_State* L, void* p);
extern void lua_createtable(lua_State* L, int narr, int nrec);
extern void lua_rawseti(lua_State* L, int idx, int n);
extern void luaL_register(lua_State* L, const char* libname, const luaL_Reg* l);
extern lua_Integer luaL_optinteger(lua_State* L, int narg, lua_Integer def);
extern const char* luaL_checklstring(lua_State* L, int narg, size_t* l);
#define LUA_TNONE (-1)
#define LUA_TNIL 0

// --- the DLL's exports (the other files)
int xiperf_install(void* base);
int xiperf_uninstall(void);
int xiperf_uncompressed(void* base, int on);
void xiperf_stats(double* out);
void xiperf_frame(void);
int xiperf_sampler_start(const char* logPath, int thresholdMs);
void xiperf_sampler_stop(void);
int xiperf_long_frames(void);
int xiperf_glare(void* base, int on);
void xiperf_glare_stats(double* out);
int xiperf_profile(const char* path, int ms, void* dev);
int xiperf_profile_busy(void);
void xiperf_profile_unhook(void);
int xiperf_texpool(void* dev, int on);
void xiperf_texpool_stats(double* out);
int xiperf_sbguard(void* dev, int on);
void xiperf_sbguard_stats(double* out);
int xiperf_sbguard_unseen(char* out, int n);
int xiperf_priority(int level);
int xiperf_priority_now(void);
int xiperf_priority_held(void);
int xiperf_priority_hook(char* out, int n);
int xiperf_vb(void* base, int on);
void xiperf_vb_stats(double* out);
int xiperf_sse(void* base, int on);
void xiperf_sse_stats(double* out);
int xiperf_pads(void* base, int on);
void xiperf_pads_stats(double* out);
int xiperf_net(int on);
int xiperf_env(char* out, int n);
void xiperf_net_stats(double* out);
double xiperf_thread_ms(void);
void* xiperf_device(void);
double xiperf_now(void);
int xiperf_draw_distance(double* out);

static int on_arg(lua_State* L) { return lua_toboolean(L, 1) ? 1 : 0; }
static int ret(lua_State* L, int v) { lua_pushinteger(L, v); return 1; }

// --- a call run on the game's render thread. Windower runs its addons' Lua on a thread of its own while the game
// draws, and the game's device is not made for two threads (xihdui's textures made from Windower's thread broke DXVK's
// state, and the game crashed a few frames later). Each switch below patches the game's code or the device's vtables,
// or lets go of device objects, so it is handed to the next Present and run there while the caller waits. A Present
// hook of its own is put on top for the call, and taken off after it when still on top (else left passing through).
// No frame in 300 ms: then nothing is drawing (Windower holds the game while it loads or unloads an addon), and the
// call is made here.
typedef HRESULT(__stdcall* Present_t)(void*, const RECT*, const RECT*, HWND, const void*);
#define V_PRESENT 15
typedef struct { void (*run)(void*); void* ctx; volatile LONG state; } Job;   // state: 0 waiting, 1 running, 2 done, 3 taken back
static Job* volatile g_job;
static volatile DWORD g_render_tid;
static void** g_vt; static void* g_orig;
static int g_left;   // 1: another hook went over it, so it stays in, passing through
static void put(void* fn) {
    DWORD old;
    VirtualProtect(&g_vt[V_PRESENT], sizeof(void*), PAGE_EXECUTE_READWRITE, &old);
    g_vt[V_PRESENT] = fn;
    VirtualProtect(&g_vt[V_PRESENT], sizeof(void*), old, &old);
}
static HRESULT __stdcall rc_present(void* self, const RECT* a, const RECT* b, HWND w, const void* r) {
    Present_t orig = (Present_t)g_orig;
    g_render_tid = GetCurrentThreadId();
    Job* j = (Job*)InterlockedExchangePointer((PVOID volatile*)&g_job, NULL);
    if (j && InterlockedCompareExchange(&j->state, 1, 0) == 0) { j->run(j->ctx); InterlockedExchange(&j->state, 2); }
    return orig(self, a, b, w, r);
}
static void render_call(void (*run)(void*), void* ctx) {
    void* dev = xiperf_device();
    if (!dev || GetCurrentThreadId() == g_render_tid) { run(ctx); return; }
    void** vt = *(void***)dev;
    // (left in under another's hook from an earlier call: it is still called, and must not go in twice, or it would
    // call itself)
    int mine = 0;
    if (!g_left && vt[V_PRESENT] != (void*)rc_present) { g_vt = vt; g_orig = vt[V_PRESENT]; put((void*)rc_present); mine = 1; }
    Job j = { run, ctx, 0 };
    InterlockedExchangePointer((PVOID volatile*)&g_job, &j);
    DWORD t0 = GetTickCount();
    while (j.state != 2) {
        if (GetTickCount() - t0 > 300 && InterlockedCompareExchange(&j.state, 3, 0) == 0) {
            InterlockedCompareExchangePointer((PVOID volatile*)&g_job, NULL, &j);
            run(ctx);   // (nothing is drawing)
            break;
        }
        Sleep(1);
    }
    if (mine) { if (g_vt[V_PRESENT] == (void*)rc_present) put(g_orig); else g_left = 1; }
}

// a switch: the export called on the render thread, with on (true or false); the export's result
enum { OP_INSTALL, OP_UNINSTALL, OP_UNCOMPRESSED, OP_GLARE, OP_VB, OP_SSE, OP_NET, OP_TEXPOOL, OP_SBGUARD, OP_PROFILE,
       OP_PROFILE_UNHOOK, OP_THREAD_MS, OP_PADS };
typedef struct { int op, on, ms, r; const char* s; double d; } Call;
static void run_op(void* p) {
    Call* c = (Call*)p;
    switch (c->op) {
    case OP_INSTALL: c->r = xiperf_install(NULL); break;
    case OP_UNINSTALL: c->r = xiperf_uninstall(); break;
    case OP_UNCOMPRESSED: c->r = xiperf_uncompressed(NULL, c->on); break;
    case OP_GLARE: c->r = xiperf_glare(NULL, c->on); break;
    case OP_VB: c->r = xiperf_vb(NULL, c->on); break;
    case OP_SSE: c->r = xiperf_sse(NULL, c->on); break;
    case OP_PADS: c->r = xiperf_pads(NULL, c->on); break;
    case OP_NET: c->r = xiperf_net(c->on); break;
    case OP_TEXPOOL: c->r = xiperf_texpool(c->on ? xiperf_device() : NULL, c->on); break;
    case OP_SBGUARD: c->r = xiperf_sbguard(c->on ? xiperf_device() : NULL, c->on); break;
    case OP_PROFILE: c->r = xiperf_profile(c->s, c->ms, xiperf_device()); break;
    case OP_PROFILE_UNHOOK: xiperf_profile_unhook(); break;
    case OP_THREAD_MS: c->d = xiperf_thread_ms(); break;   // (the render thread's CPU time: the game thread's)
    }
}
static Call on_render(int op, int on) { Call c = { op, on, 0, 0, NULL, 0 }; render_call(run_op, &c); return c; }
#define RSWITCH(name, op) static int l_##name(lua_State* L) { return ret(L, on_render(op, on_arg(L)).r); }
RSWITCH(install, OP_INSTALL)
RSWITCH(uninstall, OP_UNINSTALL)
RSWITCH(uncompressed, OP_UNCOMPRESSED)
RSWITCH(glare, OP_GLARE)
RSWITCH(vb, OP_VB)
RSWITCH(sse, OP_SSE)
RSWITCH(pads, OP_PADS)
RSWITCH(net, OP_NET)
RSWITCH(texpool, OP_TEXPOOL)
RSWITCH(sbguard, OP_SBGUARD)
// a plain call, on the caller's thread
#define SWITCH(name, call) static int l_##name(lua_State* L) { return ret(L, call); }
static int l_priority(lua_State* L) { lua_pushinteger(L, xiperf_priority((int)luaL_optinteger(L, 1, 0))); return 1; }
static int l_priority_now(lua_State* L) { lua_pushinteger(L, xiperf_priority_now()); return 1; }
static int l_priority_held(lua_State* L) { lua_pushinteger(L, xiperf_priority_held()); return 1; }
static int l_priority_hook(lua_State* L) { char b[96] = { 0 }; xiperf_priority_hook(b, sizeof b); lua_pushstring(L, b); return 1; }
SWITCH(long_frames, xiperf_long_frames())
SWITCH(profile_busy, xiperf_profile_busy())

// stats: n numbers (at most 16) into a table indexed from 0
typedef void (*Stats)(double*);
static int stats(lua_State* L, Stats f) {
    double v[16] = { 0 };
    int n = (int)luaL_optinteger(L, 1, 10);
    if (n < 1) n = 1;
    if (n > 16) n = 16;
    f(v);
    lua_createtable(L, n, 1);
    for (int i = 0; i < n; i++) { lua_pushnumber(L, v[i]); lua_rawseti(L, -2, i); }
    return 1;
}
#define STATS(name) static int l_##name(lua_State* L) { return stats(L, xiperf_##name); }
STATS(stats) STATS(glare_stats) STATS(texpool_stats) STATS(sbguard_stats) STATS(vb_stats) STATS(sse_stats) STATS(net_stats) STATS(pads_stats)

static int l_sbguard_unseen(lua_State* L) { char b[160] = { 0 }; xiperf_sbguard_unseen(b, sizeof b); lua_pushstring(L, b); return 1; }
static int l_env(lua_State* L) { char b[1024] = { 0 }; xiperf_env(b, sizeof b); lua_pushstring(L, b); return 1; }
static int l_frame(lua_State* L) { (void)L; xiperf_frame(); return 0; }
static int l_sampler_start(lua_State* L) { return ret(L, xiperf_sampler_start(luaL_checklstring(L, 1, NULL), (int)luaL_optinteger(L, 2, 50))); }
static int l_sampler_stop(lua_State* L) { (void)L; xiperf_sampler_stop(); return 0; }
static int l_profile(lua_State* L) {
    Call c = { OP_PROFILE, 0, (int)luaL_optinteger(L, 2, 30000), 0, luaL_checklstring(L, 1, NULL), 0 };
    render_call(run_op, &c);
    return ret(L, c.r);
}
static int l_profile_unhook(lua_State* L) { (void)L; on_render(OP_PROFILE_UNHOOK, 0); return 0; }
static int l_thread_ms(lua_State* L) { lua_pushnumber(L, on_render(OP_THREAD_MS, 0).d); return 1; }
static int l_now(lua_State* L) { lua_pushnumber(L, xiperf_now()); return 1; }
static int l_device(lua_State* L) { void* d = xiperf_device(); if (d) lua_pushlightuserdata(L, d); else lua_pushnil(L); return 1; }
static int l_draw_distance(lua_State* L) {
    double o[2];
    if (!xiperf_draw_distance(o)) { lua_pushnil(L); lua_pushnil(L); return 2; }
    lua_pushnumber(L, o[0]); lua_pushnumber(L, o[1]);
    return 2;
}

static const luaL_Reg FUNCS[] = {
    { "install", l_install }, { "uninstall", l_uninstall }, { "uncompressed", l_uncompressed }, { "glare", l_glare },
    { "vb", l_vb }, { "sse", l_sse }, { "net", l_net }, { "texpool", l_texpool }, { "sbguard", l_sbguard }, { "pads", l_pads }, { "priority", l_priority }, { "priority_now", l_priority_now }, { "priority_held", l_priority_held }, { "priority_hook", l_priority_hook },
    { "long_frames", l_long_frames }, { "profile_busy", l_profile_busy },
    { "stats", l_stats }, { "glare_stats", l_glare_stats }, { "texpool_stats", l_texpool_stats }, { "sbguard_stats", l_sbguard_stats },
    { "vb_stats", l_vb_stats }, { "sse_stats", l_sse_stats }, { "pads_stats", l_pads_stats }, { "net_stats", l_net_stats },
    { "sbguard_unseen", l_sbguard_unseen }, { "env", l_env }, { "frame", l_frame },
    { "sampler_start", l_sampler_start }, { "sampler_stop", l_sampler_stop },
    { "profile", l_profile }, { "profile_unhook", l_profile_unhook }, { "thread_ms", l_thread_ms },
    { "now", l_now }, { "device", l_device }, { "draw_distance", l_draw_distance },
    { NULL, NULL },
};

// package.loadlib(<this DLL>, 'luaopen_xiperf')(): the functions, as a table
__declspec(dllexport) int luaopen_xiperf(lua_State* L) {
    lua_createtable(L, 0, (int)(sizeof FUNCS / sizeof FUNCS[0]));
    luaL_register(L, NULL, FUNCS);
    return 1;
}
