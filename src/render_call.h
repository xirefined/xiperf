/* render_call.h: calls made on the game's render thread, for the suite's DLLs. Shared by the suite; the master copy is
 * xihdui's (dll/render_call.h, with its test dll/test_render_call.c), copied into the others by xihdui's
 * tools/suite.py sync: change it there. Include it in one source file (everything in it is static); <windows.h> before.
 * docs/PROTOCOL.md describes how these hooks meet the chain.
 *
 * Why: the game's Direct3D 8 device is not made for two threads, and the loaders run an addon's Lua elsewhere: Windower
 * all of it, on a thread of its own; Ashita its load, unload and commands, on the thread the command came on. A DLL call
 * from there that hooks the device, makes, fills or lets go of its things, or runs the game's code, races the game's
 * drawing (xihdui's textures made from Windower's thread broke DXVK's list of mapped textures, and the game crashed a
 * few frames later in D3D9DeviceEx::UnmapTextures). So such a call is handed to the render thread and made there:
 *
 *   render_call(dev, run, ctx, ms)  run(ctx) made at the next frame, the caller waiting: 1 once made; 0 if the game drew
 *                                   no frame in ms, and then it is never made (nothing is ever run on the caller's
 *                                   thread: the caller says so, or tries again at a frame). Made at once on the render
 *                                   thread itself.
 *   render_later(dev, &job)         job (a static rc_job_t, RC_JOB(run, ctx)) made at the next frame, no one waiting:
 *                                   Ashita's unload (its Present runs the addon's Lua, which a waiting thread would hold:
 *                                   the wait would never end), and work done once a frame. 1 once set (or already
 *                                   waiting: made once), 0 if it could not be.
 *   render_settle(&job)             job, if still waiting, made now (on the render thread: a load at its first frame
 *                                   settles its own unload first); 1 if it was.
 *   render_run()                    for the DLL's own Present hook, if it has one: what waits is made there, and no hook
 *                                   of ours goes in for a render_call while that one runs.
 *   render_thread()                 1 on the thread that draws (the last one seen making what waits).
 *
 * The frame: a Present hook of ours (rc_boot_present) goes on top of the device's Present, makes what waits, and takes
 * itself out again while it is still on top. When another hook went over it meanwhile (an addon loaded at the same time:
 * portfix), it cannot come out: that hook calls it. It then stays in that chain for good, passing calls through and
 * making what waits from there, and is never put on top again: it has one place to keep what it calls, so put in a
 * second time it would overwrite that with the top of the chain it is already in, and call round that chain for ever
 * (ximap 0.31.0.3: Windower crashed at boot, boot_present -> ximap -> portfix -> boot_present -> ..., a stack overflow).
 * The slot is changed by compare-and-swap (another addon's thread may write it at the same time), and the DLL is pinned
 * once the hook has gone in (left in a chain, its code is called for the life of the game). The hook does not speak
 * xi_chain.c's protocol: a walk of the chain stops at it.
 *
 * A call waits in one of RC_SLOTS slots. The render thread takes it out of its slot, then marks it running; a caller
 * whose time ran out takes it back only if it is still in its slot, and otherwise waits for it to be done (it is being
 * made, and the job is on the caller's stack: given up, the render thread would run what that stack holds next). */
#ifndef XI_RENDER_CALL_H
#define XI_RENDER_CALL_H
#ifndef RC_STATIC
#if defined(__GNUC__)
#define RC_STATIC static __attribute__((unused))   /* (a DLL need not use every one) */
#else
#define RC_STATIC static
#endif
#endif
#ifndef RC_TEST_TAKEN
#define RC_TEST_TAKEN()                           /* (the test: a pause between a job taken and marked running) */
#endif

enum { RC_WAITING, RC_RUNNING, RC_DONE };
typedef struct { void (*run)(void *); void *ctx; volatile LONG state; } rc_job_t;
#define RC_JOB(run, ctx) { (run), (ctx), RC_DONE }   /* (render_later's: not waiting yet) */
typedef HRESULT(__stdcall *rc_present_t)(void *, const RECT *, const RECT *, HWND, const void *);
#define RC_PRESENT 15                             /* (IDirect3DDevice8's Present) */
#define RC_SLOTS 8
#define RC_OWN_MS 250                             /* (the DLL's own hook not run for this long: ours goes in) */

static rc_job_t *volatile g_rc_slot[RC_SLOTS];    /* what waits for the next frame */
static void **volatile g_rc_vt;                   /* the vtable our hook went into */
static void *volatile g_rc_orig;                  /* what it calls */
static volatile LONG g_rc_in;                     /* 1 while it is in the chain: on top, or left under another hook */
static volatile LONG g_rc_lock;                   /* (putting it in or taking it out from a caller: one at a time) */
static volatile LONG g_rc_depth;                  /* (calls of it under way: more than one is a loop) */
static volatile DWORD g_rc_tid;                   /* the render thread (the last that made what waits) */
static volatile DWORD g_rc_own_at;                /* when the DLL's own hook last ran render_run (0 never) */
static unsigned g_rc_loops;                       /* (for the test: loops found) */

/* the slot from expect to val, if it still holds expect */
static int rc_swap(void **vt, void *expect, void *val) {
    DWORD old;
    if (!VirtualProtect(&vt[RC_PRESENT], sizeof(void *), PAGE_EXECUTE_READWRITE, &old)) return 0;
    int ok = InterlockedCompareExchangePointer(&vt[RC_PRESENT], val, expect) == expect;
    VirtualProtect(&vt[RC_PRESENT], sizeof(void *), old, &old);
    return ok;
}
static void rc_lock(void) { while (InterlockedCompareExchange(&g_rc_lock, 1, 0)) Sleep(0); }
static void rc_unlock(void) { InterlockedExchange(&g_rc_lock, 0); }
static int rc_push(rc_job_t *j) {
    for (int i = 0; i < RC_SLOTS; i++)
        if (!InterlockedCompareExchangePointer((PVOID volatile *)&g_rc_slot[i], j, NULL)) return 1;
    return 0;
}
/* j back out of its slot: 1 if it was still there (never made), 0 if the render thread took it */
static int rc_cancel(rc_job_t *j) {
    for (int i = 0; i < RC_SLOTS; i++)
        if (InterlockedCompareExchangePointer((PVOID volatile *)&g_rc_slot[i], NULL, j) == j) return 1;
    return 0;
}
static int rc_waiting(void) {
    for (int i = 0; i < RC_SLOTS; i++) if (g_rc_slot[i]) return 1;
    return 0;
}
/* on the render thread: what waits, made */
static void rc_take(void) {
    g_rc_tid = GetCurrentThreadId();
    for (int i = 0; i < RC_SLOTS; i++) {
        rc_job_t *j = (rc_job_t *)InterlockedExchangePointer((PVOID volatile *)&g_rc_slot[i], NULL);
        if (!j) continue;
        RC_TEST_TAKEN();
        if (InterlockedCompareExchange(&j->state, RC_RUNNING, RC_WAITING) != RC_WAITING) continue;
        j->run(j->ctx);
        InterlockedExchange(&j->state, RC_DONE);   /* (j not touched after: a waiting caller returns, its stack reused) */
    }
}
static HRESULT __stdcall rc_boot_present(void *self, const RECT *a, const RECT *b, HWND w, const void *r) {
    rc_present_t orig = (rc_present_t)g_rc_orig;
    /* (entered again inside itself: the chain under it leads back to it. Never made by this code; if another hook made
     * it, nothing is run and the frame is not shown, rather than a stack overflow) */
    if (InterlockedIncrement(&g_rc_depth) > 1) { InterlockedDecrement(&g_rc_depth); g_rc_loops++; return 0; }
    /* (out of the slot first, while it is still on top: what runs now (an install) then sees the chain as it is, and puts
     * its hooks where they belong) */
    if (rc_swap((void **)g_rc_vt, (void *)rc_boot_present, (void *)orig)) InterlockedExchange(&g_rc_in, 0);
    rc_take();
    HRESULT hr = orig(self, a, b, w, r);
    InterlockedDecrement(&g_rc_depth);
    return hr;
}
/* our hook in vt's chain (put on top when in none): 1 if it is there */
static int rc_put_in(void **vt) {
    if (g_rc_in) return g_rc_vt == vt;           /* (left in another device's chain: not called by this one's frames) */
    rc_lock();
    static int pinned;
    if (!pinned) {                               /* (its code may be called for the life of the game: see above) */
        HMODULE m;
        pinned = GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)(void *)rc_boot_present, &m);
    }
    for (int tries = 0; pinned && tries < 100 && !g_rc_in; tries++) {
        void *top = vt[RC_PRESENT];
        if (top == (void *)rc_boot_present) { g_rc_vt = vt; InterlockedExchange(&g_rc_in, 1); break; }   /* (put back on
                                                  * top by a hook that kept it as what it calls, and took itself out) */
        g_rc_vt = vt; g_rc_orig = top;
        InterlockedExchange(&g_rc_in, 1);       /* (marked first: its first frame may take it out before this goes on) */
        if (!rc_swap(vt, top, (void *)rc_boot_present)) InterlockedExchange(&g_rc_in, 0);
    }
    int in = g_rc_in && g_rc_vt == vt;
    rc_unlock();
    return in;
}
/* our hook out, from a caller, if it is on top and nothing waits for it */
static void rc_take_out(void) {
    rc_lock();
    if (g_rc_in && !rc_waiting() && rc_swap((void **)g_rc_vt, (void *)rc_boot_present, g_rc_orig)) InterlockedExchange(&g_rc_in, 0);
    rc_unlock();
}
RC_STATIC int render_thread(void) { return g_rc_tid && GetCurrentThreadId() == g_rc_tid; }
RC_STATIC void render_run(void) { g_rc_own_at = GetTickCount() | 1; rc_take(); }

RC_STATIC int render_call(void *dev, void (*run)(void *), void *ctx, int timeout_ms) {
    if (render_thread()) { run(ctx); return 1; }
    if (!dev) return 0;
    void **vt = *(void ***)dev;
    rc_job_t j = { run, ctx, RC_WAITING };
    if (!rc_push(&j)) return 0;
    DWORD t0 = GetTickCount();
    while (j.state != RC_DONE) {
        if (j.state == RC_WAITING) {
            /* (a frame comes through the DLL's own hook while it runs; else through ours, put in again whenever it is out:
             * it came out at a frame that took nothing of this call's) */
            int own = g_rc_own_at && GetTickCount() - g_rc_own_at < RC_OWN_MS;
            if ((!own && !rc_put_in(vt)) || GetTickCount() - t0 > (DWORD)timeout_ms) {
                if (rc_cancel(&j)) { rc_take_out(); return 0; }
                /* (taken just now: being made, so waited for) */
            }
        }
        Sleep(1);
    }
    return 1;
}
RC_STATIC int render_later(void *dev, rc_job_t *job) {
    if (!dev) return 0;
    LONG s;
    while ((s = InterlockedCompareExchange(&job->state, RC_WAITING, RC_DONE)) == RC_RUNNING && !render_thread()) Sleep(0);
    if (s == RC_WAITING) return 1;               /* (one already waiting: made once) */
    if (s != RC_DONE) return 0;                  /* (asked from inside its own run) */
    if (!rc_push(job)) { InterlockedExchange(&job->state, RC_DONE); return 0; }   /* (every slot taken) */
    if (rc_put_in(*(void ***)dev)) return 1;
    if (!rc_cancel(job)) return 1;               /* (taken meanwhile, at a frame of our hook left in a chain) */
    InterlockedExchange(&job->state, RC_DONE);
    return 0;
}
RC_STATIC int render_settle(rc_job_t *job) {
    if (!rc_cancel(job)) return 0;
    if (InterlockedCompareExchange(&job->state, RC_RUNNING, RC_WAITING) != RC_WAITING) return 0;
    job->run(job->ctx);
    InterlockedExchange(&job->state, RC_DONE);
    return 1;
}
#endif
