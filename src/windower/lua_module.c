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
#include <string.h>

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
extern int luaL_error(lua_State* L, const char* fmt, ...);
extern int lua_yield(lua_State* L, int nresults);
extern int lua_pushthread(lua_State* L);
extern void lua_settop(lua_State* L, int idx);
extern void lua_pushboolean(lua_State* L, int b);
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
int xiperf_events(int on);
int xiperf_vanacore(void);
int xiperf_skin(void* base, int on);
int xiperf_shadows(void* base, int on);
int xiperf_loginwait(void* base, int on);
void xiperf_loginwait_stats(double* out);
int xiperf_x87(void* dev, void* base, int mode);
int xiperf_x87_addon(const char* name);
void xiperf_x87_stats(double* out);
int xiperf_mac(void);
int xiperf_wine(void);
void xiperf_shadows_stats(double* out);
void xiperf_skin_stats(double* out);
void xiperf_events_stats(double* out);
int xiperf_net(int on);
int xiperf_env(char* out, int n);
void xiperf_net_stats(double* out);
double xiperf_thread_ms(void);
void* xiperf_device(void);
double xiperf_now(void);
int xiperf_draw_distance(double* out);

void* xp_post_new(size_t n);                                            // later.c (the suite's render_call.h)
void* xp_post_data(void* p);
int xp_post(void* dev, void* p, void (*run)(void*), int keep);
int xp_post_done(void* p);
void xp_post_free(void* p);
double xp_draw_thread_ms(void);
int xp_frames(void* dev);
int xp_unload_later_w(void* dev);

static int on_arg(lua_State* L) { return lua_toboolean(L, 1) ? 1 : 0; }
static int ret(lua_State* L, int v) { lua_pushinteger(L, v); return 1; }

// --- a call run on the game's render thread. Windower runs its addons' Lua on a thread of its own while the game
// draws, and the game's device is not made for two threads (xihdui's textures made from Windower's thread broke DXVK's
// state, and the game crashed a few frames later). Each switch below patches the game's code or the device's vtables,
// or lets go of device objects, so it is posted to the next Present and made there (xp_post, later.c: the suite's
// render_call.h, through xiperf's own Present hook once the frame work runs), never here. This thread never waits for
// it: Windower's render thread may be waiting, in Windower's own hook, for this thread to take an event, and a wait for
// the frame held both until it ran out (frames of exactly 5 s at zone changes, 2026-12-01). A switch's result is needed,
// so it suspends the coroutine that called it (lua_yield: windower/xiperf/xiperf.lua runs xiperf's work in coroutines),
// which goes on at a later prerender with the result (collect). With no device found, the Lua gets an error that
// starts "no device".
static void* g_await;                // the call the coroutine waits on
// op's call posted (s: a string it takes, copied); keep: its result waited on (the coroutine suspended)
static int post_op(lua_State* L, int op, int on, int ms, const char* s, int keep);

// a switch: the export called on the render thread, with on (true or false); the export's result
enum { OP_INSTALL, OP_UNINSTALL, OP_UNCOMPRESSED, OP_GLARE, OP_VB, OP_SSE, OP_NET, OP_TEXPOOL, OP_SBGUARD, OP_PROFILE,
       OP_PROFILE_UNHOOK, OP_PADS, OP_SAMPLER, OP_SKIN, OP_SHADOWS, OP_X87, OP_LOGINWAIT };
static const char* const OP_NAME[] = { "install", "uninstall", "uncompressed", "glare", "vb", "sse", "net", "texpool",
                                       "sbguard", "profile", "profile_unhook", "pads", "sampler_start", "skin", "shadows", "x87", "loginwait" };
typedef struct { int op, on, ms, r; char s[1]; } Call;   // s: its string, copied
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
    case OP_SKIN: c->r = xiperf_skin(NULL, c->on); break;
    case OP_SHADOWS: c->r = xiperf_shadows(NULL, c->on); break;
    case OP_LOGINWAIT: c->r = xiperf_loginwait(NULL, c->on); break;
    case OP_X87: c->r = xiperf_x87(c->on > 0 ? xiperf_device() : NULL, NULL, c->on); break;   // (on: the mode, 0 to 2)
    case OP_NET: c->r = xiperf_net(c->on); break;
    case OP_TEXPOOL: c->r = xiperf_texpool(c->on ? xiperf_device() : NULL, c->on); break;
    case OP_SBGUARD: c->r = xiperf_sbguard(c->on ? xiperf_device() : NULL, c->on); break;
    case OP_PROFILE: c->r = xiperf_profile(c->s, c->ms, xiperf_device()); break;
    case OP_PROFILE_UNHOOK: xiperf_profile_unhook(); break;
    case OP_SAMPLER: c->r = xiperf_sampler_start(c->s, c->ms); break;   // (on the thread that draws: the one it samples)
    }
}
static int post_op(lua_State* L, int op, int on, int ms, const char* s, int keep) {
    void* dev = xiperf_device();
    if (!dev) return luaL_error(L, "no device: %s not made (the game's graphics device was not found)", OP_NAME[op]);
    if (keep) {                      // (the main thread cannot be suspended)
        int main = lua_pushthread(L); lua_settop(L, -2);
        if (main) return luaL_error(L, "%s: called outside a coroutine (windower/xiperf/xiperf.lua's tasks)", OP_NAME[op]);
    }
    size_t sl = s ? strlen(s) + 1 : 1;
    void* p = xp_post_new(offsetof(Call, s) + sl);
    if (!p) return luaL_error(L, "out of memory");
    Call* c = (Call*)xp_post_data(p);
    c->op = op; c->on = on; c->ms = ms; c->r = 0;
    memcpy(c->s, s ? s : "", sl);
    if (!xp_post(dev, p, run_op, keep)) {
        if (keep) { xp_post_free(p); xp_post_free(p); }   // (keep's holds two: the caller's and the render thread's)
        return luaL_error(L, "no device: %s not made (the game's graphics device was not found)", OP_NAME[op]);
    }
    if (!keep) return 0;
    if (g_await) xp_post_free(g_await);   // (one left by a coroutine that is gone)
    g_await = p;
    return lua_yield(L, 0);
}
// false while the call the coroutine waits on is not made; then true and its result
static int l_collect(lua_State* L) {
    if (!g_await || !xp_post_done(g_await)) { lua_pushboolean(L, 0); return 1; }
    void* p = g_await; g_await = NULL;
    lua_pushboolean(L, 1);
    lua_pushinteger(L, ((Call*)xp_post_data(p))->r);
    xp_post_free(p);
    return 2;
}
#define RSWITCH(name, op) static int l_##name(lua_State* L) { return post_op(L, op, on_arg(L), 0, NULL, 1); }
RSWITCH(install, OP_INSTALL)
RSWITCH(uninstall, OP_UNINSTALL)
RSWITCH(uncompressed, OP_UNCOMPRESSED)
RSWITCH(glare, OP_GLARE)
RSWITCH(vb, OP_VB)
RSWITCH(sse, OP_SSE)
RSWITCH(pads, OP_PADS)
RSWITCH(skin, OP_SKIN)
RSWITCH(shadows, OP_SHADOWS)
RSWITCH(loginwait, OP_LOGINWAIT)
RSWITCH(net, OP_NET)
static int l_x87(lua_State* L) { return post_op(L, OP_X87, (int)luaL_optinteger(L, 1, 0), 0, NULL, 1); }
RSWITCH(texpool, OP_TEXPOOL)
RSWITCH(sbguard, OP_SBGUARD)
// a plain call, on the caller's thread
#define SWITCH(name, call) static int l_##name(lua_State* L) { return ret(L, call); }
static int l_priority(lua_State* L) { lua_pushinteger(L, xiperf_priority((int)luaL_optinteger(L, 1, 0))); return 1; }
static int l_priority_now(lua_State* L) { lua_pushinteger(L, xiperf_priority_now()); return 1; }
static int l_priority_held(lua_State* L) { lua_pushinteger(L, xiperf_priority_held()); return 1; }
static int l_priority_hook(lua_State* L) { char b[96] = { 0 }; xiperf_priority_hook(b, sizeof b); lua_pushstring(L, b); return 1; }
SWITCH(long_frames, xiperf_long_frames())
SWITCH(vanacore, xiperf_vanacore())
SWITCH(mac, xiperf_mac())
SWITCH(wine, xiperf_wine())
SWITCH(x87_addon, xiperf_x87_addon(luaL_checklstring(L, 1, NULL)))   // (Windower's addons have no pattern search: unused)
SWITCH(profile_busy, xiperf_profile_busy())
SWITCH(events, xiperf_events(on_arg(L)))   // (Windower has no Ashita addons plugin: -1 at once, nothing posted)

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
STATS(stats) STATS(glare_stats) STATS(texpool_stats) STATS(sbguard_stats) STATS(vb_stats) STATS(sse_stats) STATS(net_stats) STATS(pads_stats) STATS(events_stats) STATS(skin_stats) STATS(shadows_stats) STATS(loginwait_stats) STATS(x87_stats)

static int l_sbguard_unseen(lua_State* L) { char b[160] = { 0 }; xiperf_sbguard_unseen(b, sizeof b); lua_pushstring(L, b); return 1; }
static int l_env(lua_State* L) { char b[1024] = { 0 }; xiperf_env(b, sizeof b); lua_pushstring(L, b); return 1; }
// each of Windower's frames (prerender, on its Lua thread): the frame's own work (xiperf_frame: the glare read-back,
// the profile's end, the frame clock) is made by xiperf's Present hook at each Present, on the thread that draws; the
// first asks for it (later.c: put in at the next frame, no one waiting)
static int l_frame(lua_State* L) { (void)L; xp_frames(xiperf_device()); return 0; }
static int l_sampler_start(lua_State* L) { return post_op(L, OP_SAMPLER, 0, (int)luaL_optinteger(L, 2, 50), luaL_checklstring(L, 1, NULL), 1); }
// the unload: every switch off at the next frame, no one waiting (later.c); 0 with no device (nothing was on)
static int l_unload_now(lua_State* L) { return ret(L, xp_unload_later_w(xiperf_device())); }
static int l_sampler_stop(lua_State* L) { (void)L; xiperf_sampler_stop(); return 0; }
static int l_profile(lua_State* L) { return post_op(L, OP_PROFILE, 0, (int)luaL_optinteger(L, 2, 30000), luaL_checklstring(L, 1, NULL), 1); }
static int l_profile_unhook(lua_State* L) { return post_op(L, OP_PROFILE_UNHOOK, 0, 0, NULL, 0); }   // (nothing to give back)
// the CPU time of the thread that draws (the benchmark's and the addon test's): read from here, nothing waits
static int l_thread_ms(lua_State* L) { lua_pushnumber(L, xp_draw_thread_ms()); return 1; }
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
    { "vb", l_vb }, { "sse", l_sse }, { "net", l_net }, { "texpool", l_texpool }, { "sbguard", l_sbguard }, { "pads", l_pads }, { "skin", l_skin }, { "shadows", l_shadows }, { "loginwait", l_loginwait }, { "x87", l_x87 }, { "x87_addon", l_x87_addon }, { "mac", l_mac }, { "wine", l_wine }, { "events", l_events }, { "vanacore", l_vanacore }, { "priority", l_priority }, { "priority_now", l_priority_now }, { "priority_held", l_priority_held }, { "priority_hook", l_priority_hook },
    { "long_frames", l_long_frames }, { "profile_busy", l_profile_busy },
    { "stats", l_stats }, { "glare_stats", l_glare_stats }, { "texpool_stats", l_texpool_stats }, { "sbguard_stats", l_sbguard_stats },
    { "vb_stats", l_vb_stats }, { "sse_stats", l_sse_stats }, { "pads_stats", l_pads_stats }, { "events_stats", l_events_stats }, { "skin_stats", l_skin_stats }, { "shadows_stats", l_shadows_stats }, { "loginwait_stats", l_loginwait_stats }, { "x87_stats", l_x87_stats }, { "net_stats", l_net_stats },
    { "sbguard_unseen", l_sbguard_unseen }, { "env", l_env }, { "frame", l_frame },
    { "sampler_start", l_sampler_start }, { "sampler_stop", l_sampler_stop }, { "unload_now", l_unload_now },
    { "profile", l_profile }, { "profile_unhook", l_profile_unhook }, { "thread_ms", l_thread_ms },
    { "now", l_now }, { "device", l_device }, { "draw_distance", l_draw_distance }, { "collect", l_collect },
    { NULL, NULL },
};

// package.loadlib(<this DLL>, 'luaopen_xiperf')(): the functions, as a table
__declspec(dllexport) int luaopen_xiperf(lua_State* L) {
    lua_createtable(L, 0, (int)(sizeof FUNCS / sizeof FUNCS[0]));
    luaL_register(L, NULL, FUNCS);
    return 1;
}
