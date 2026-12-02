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
 *   render_post(dev, p, run, keep)  run(p's data) made at the next frame, after every call posted before it, no one
 *                                   waiting: Windower's. Its Lua thread must never wait for a frame: the render thread
 *                                   may itself be waiting for that thread, in Windower's own hook, to take an event (a
 *                                   packet, a key), and then neither moves (2026-12-01: frames of exactly the wait's 5 s
 *                                   at zone changes, the call not made). keep: the caller asks render_post_done(p)
 *                                   (polled at a later frame of its own) and lets go with render_post_free(p); else let
 *                                   go of once made. p from render_post_new(size). 1 once posted, 0 if it could not be.
 *   render_call(dev, run, ctx, ms)  run(ctx) made at the next frame, the caller waiting: 1 once made; 0 if the game drew
 *                                   no frame in ms, and then it is never made. Only from a thread the render thread
 *                                   never waits for (a test's; not Windower's Lua thread: render_post). Made at once on
 *                                   the render thread itself.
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
 * The frame: a Present hook of ours goes on top of the device's Present, makes what waits, and takes itself out again
 * while it is still on top. When another hook went over it meanwhile (an addon loaded at the same time: portfix), it
 * cannot come out: that hook calls it. It then stays in that chain for good, passing calls through and making what
 * waits from there, and is never put on top again: it has one place to keep what it calls, so put in a second time it
 * would overwrite that with the top of the chain it is already in, and call round that chain for ever (ximap 0.31.0.3:
 * Windower crashed at boot, boot_present -> ximap -> portfix -> boot_present -> ..., a stack overflow).
 * But a hook of ours can also leave the chain without knowing it: a hook placed without compare-and-swap (one that read
 * the slot before ours went in and wrote it after; another program's), or one over ours that stops calling down,
 * leaves ours marked in and never called, and every call after would wait out its time (possible by the code; not what
 * failed in game on 2026-12-01: that was the standoff above). So there are RC_HOOKS of them, each its own function with its
 * own place for what it calls: a call not taken in RC_LOST_MS while the top of the slot is not one of ours puts a fresh
 * one on top (one a call). One placed fresh calls the chain as it is, ours left in it included, which only pass calls
 * through; none is ever put in twice. One that was cut out stays marked in: a lost one, of RC_HOOKS.
 * The slot is changed by compare-and-swap (another addon's thread may write it at the same time), and the DLL is pinned
 * once a hook has gone in (left in a chain, its code is called for the life of the game). The hooks do not speak
 * xi_chain.c's protocol: a walk of the chain stops at them.
 *
 * A call waits in one of RC_SLOTS slots. The render thread takes it out of its slot, then marks it running; a caller
 * whose time ran out takes it back only if it is still in its slot, and otherwise waits for it to be done (it is being
 * made, and the job is on the caller's stack: given up, the render thread would run what that stack holds next). */
#ifndef XI_RENDER_CALL_H
#define XI_RENDER_CALL_H
#include <stddef.h>
#include <stdlib.h>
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
typedef struct { void (*run)(void *); void *ctx; volatile LONG state; DWORD at; } rc_job_t;   /* at: when set waiting */
#define RC_JOB(run, ctx) { (run), (ctx), RC_DONE, 0 }   /* (render_later's: not waiting yet) */
typedef HRESULT(__stdcall *rc_present_t)(void *, const RECT *, const RECT *, HWND, const void *);
#define RC_PRESENT 15                             /* (IDirect3DDevice8's Present) */
#define RC_SLOTS 8
#define RC_OWN_MS 250                             /* (the DLL's own hook not run for this long: ours goes in) */
#define RC_HOOKS 32                               /* (our Present hooks: one more each time one is lost) */
#define RC_LOST_MS 500                            /* (a call not taken this long with ours not on top: a fresh one) */

static rc_job_t *volatile g_rc_slot[RC_SLOTS];    /* what waits for the next frame */
static void **volatile g_rc_vt;                   /* the vtable our hooks went into */
static void *volatile g_rc_orig[RC_HOOKS];        /* what each calls */
static volatile LONG g_rc_in[RC_HOOKS];           /* 1 while it is in the chain (on top, or left under another hook), or lost */
static volatile LONG g_rc_lost[RC_HOOKS];         /* 1: in, but a call waited on it in vain (cut out, or under a hook that does
                                                  * not call down): not counted on, until it runs again */
static volatile LONG g_rc_depth[RC_HOOKS];        /* (calls of it under way: more than one is a loop) */
static volatile LONG g_rc_lock;                   /* (putting them in or taking them out from a caller: one at a time) */
static volatile DWORD g_rc_tid;                   /* the render thread (the last that made what waits) */
static volatile DWORD g_rc_own_at;                /* when the DLL's own hook last ran render_run (0 never) */
typedef struct rc_post {                          /* (render_post's: a call and its data, made in the order posted) */
    struct rc_post *next; void (*run)(void *); volatile LONG state, refs; DWORD at; void **vt; LONG fresh;
    double data[1];                               /* (the caller's: what the call takes and gives back) */
} rc_post_t;
static rc_post_t *g_rc_head, *g_rc_tail;          /* posted, not made yet */
static volatile LONG g_rc_qlock;                  /* (the posted list: held only to add or take, never across a wait) */
static unsigned g_rc_loops, g_rc_fresh;           /* (loops found; fresh hooks put in over one lost: for the test and status) */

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
static int rc_any_in(void) {
    for (int k = 0; k < RC_HOOKS; k++) if (g_rc_in[k]) return 1;
    return 0;
}
static int rc_alive(void) {                       /* (one in that is counted on) */
    for (int k = 0; k < RC_HOOKS; k++) if (g_rc_in[k] && !g_rc_lost[k]) return 1;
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
    /* what was posted, in its order */
    while (InterlockedCompareExchange(&g_rc_qlock, 1, 0)) Sleep(0);
    rc_post_t *p = g_rc_head; g_rc_head = g_rc_tail = NULL;
    InterlockedExchange(&g_rc_qlock, 0);
    while (p) {
        rc_post_t *n = p->next;
        p->run(p->data);
        InterlockedExchange(&p->state, RC_DONE);
        if (!InterlockedDecrement(&p->refs)) free(p);
        p = n;
    }
}
static HRESULT rc_boot(int k, void *self, const RECT *a, const RECT *b, HWND w, const void *r);
#define RC_HOOK(k) static HRESULT __stdcall rc_boot_##k(void *s, const RECT *a, const RECT *b, HWND w, const void *r) { return rc_boot(k, s, a, b, w, r); }
RC_HOOK(0) RC_HOOK(1) RC_HOOK(2) RC_HOOK(3) RC_HOOK(4) RC_HOOK(5) RC_HOOK(6) RC_HOOK(7) RC_HOOK(8) RC_HOOK(9) RC_HOOK(10)
RC_HOOK(11) RC_HOOK(12) RC_HOOK(13) RC_HOOK(14) RC_HOOK(15) RC_HOOK(16) RC_HOOK(17) RC_HOOK(18) RC_HOOK(19) RC_HOOK(20)
RC_HOOK(21) RC_HOOK(22) RC_HOOK(23) RC_HOOK(24) RC_HOOK(25) RC_HOOK(26) RC_HOOK(27) RC_HOOK(28) RC_HOOK(29) RC_HOOK(30)
RC_HOOK(31)
#define RC_H(k) (void *)rc_boot_##k
static void *const g_rc_hook[RC_HOOKS] = { RC_H(0), RC_H(1), RC_H(2), RC_H(3), RC_H(4), RC_H(5), RC_H(6), RC_H(7), RC_H(8),
    RC_H(9), RC_H(10), RC_H(11), RC_H(12), RC_H(13), RC_H(14), RC_H(15), RC_H(16), RC_H(17), RC_H(18), RC_H(19), RC_H(20),
    RC_H(21), RC_H(22), RC_H(23), RC_H(24), RC_H(25), RC_H(26), RC_H(27), RC_H(28), RC_H(29), RC_H(30), RC_H(31) };
static int rc_ours(void *fn) {
    for (int k = 0; k < RC_HOOKS; k++) if (g_rc_hook[k] == fn) return 1;
    return 0;
}
static HRESULT rc_boot(int k, void *self, const RECT *a, const RECT *b, HWND w, const void *r) {
    rc_present_t orig = (rc_present_t)g_rc_orig[k];
    /* (entered again inside itself: the chain under it leads back to it. Never made by this code; if another hook made
     * it, nothing is run and the frame is not shown, rather than a stack overflow) */
    if (InterlockedIncrement(&g_rc_depth[k]) > 1) { InterlockedDecrement(&g_rc_depth[k]); g_rc_loops++; return 0; }
    g_rc_lost[k] = 0;                            /* (called: in the chain after all) */
    /* (out of the slot first, while it is still on top: what runs now (an install) then sees the chain as it is, and puts
     * its hooks where they belong) */
    if (rc_swap((void **)g_rc_vt, g_rc_hook[k], (void *)orig)) InterlockedExchange(&g_rc_in[k], 0);
    rc_take();
    HRESULT hr = orig(self, a, b, w, r);
    InterlockedDecrement(&g_rc_depth[k]);
    return hr;
}
/* one of ours in vt's chain (fresh: a new one on top, unless one of ours is on top already): 1 if one is there */
static int rc_put_in(void **vt, int fresh) {
    if (!fresh && rc_alive()) return g_rc_vt == vt;    /* (left in another device's chain: not called by this one's frames) */
    rc_lock();
    static int pinned;
    if (!pinned) {                               /* (its code may be called for the life of the game: see above) */
        HMODULE m;
        pinned = GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)g_rc_hook[0], &m);
    }
    int in = 0;
    if (rc_any_in() && g_rc_vt != vt) in = 0;   /* (another device's chain) */
    else if (!fresh && rc_alive()) in = 1;
    else for (int tries = 0; pinned && tries < 100 && !in; tries++) {
        void *top = vt[RC_PRESENT];
        if (rc_ours(top)) { in = 1; break; }     /* (one of ours on top: its frame has not come yet) */
        if (fresh) for (int i = 0; i < RC_HOOKS; i++) if (g_rc_in[i]) g_rc_lost[i] = 1;   /* (waited on in vain) */
        int k = 0;
        while (k < RC_HOOKS && g_rc_in[k]) k++;
        if (k == RC_HOOKS) break;                /* (every one in, or lost) */
        g_rc_vt = vt; g_rc_orig[k] = top; g_rc_lost[k] = 0;
        InterlockedExchange(&g_rc_in[k], 1);    /* (marked first: its first frame may take it out before this goes on) */
        if (rc_swap(vt, top, g_rc_hook[k])) { in = 1; if (fresh) g_rc_fresh++; }
        else InterlockedExchange(&g_rc_in[k], 0);
    }
    rc_unlock();
    return in;
}
/* ours out, from a caller, where one is on top and nothing waits for it */
static void rc_take_out(void) {
    rc_lock();
    for (int k = 0; k < RC_HOOKS && !rc_waiting(); k++)
        if (g_rc_in[k] && rc_swap((void **)g_rc_vt, g_rc_hook[k], g_rc_orig[k])) InterlockedExchange(&g_rc_in[k], 0);
    rc_unlock();
}
RC_STATIC int render_thread(void) { return g_rc_tid && GetCurrentThreadId() == g_rc_tid; }
RC_STATIC void render_run(void) { g_rc_own_at = GetTickCount() | 1; rc_take(); }

RC_STATIC int render_call(void *dev, void (*run)(void *), void *ctx, int timeout_ms) {
    if (render_thread()) { run(ctx); return 1; }
    if (!dev) return 0;
    void **vt = *(void ***)dev;
    rc_job_t j = { run, ctx, RC_WAITING, 0 };
    if (!rc_push(&j)) return 0;
    DWORD t0 = GetTickCount();
    int fresh = 0;
    while (j.state != RC_DONE) {
        if (j.state == RC_WAITING) {
            /* (a frame comes through the DLL's own hook while it runs; else through ours, put in again whenever none is
             * in: one came out at a frame that took nothing of this call's; and a fresh one over the top when the call
             * waits on with none of ours on top: ours was cut out of the chain, or is under a hook that does not call
             * down) */
            DWORD now = GetTickCount();
            int own = g_rc_own_at && now - g_rc_own_at < RC_OWN_MS;
            int in = own || rc_put_in(vt, 0);
            if (in && !own && !fresh && now - t0 >= RC_LOST_MS) { unsigned f0 = g_rc_fresh; rc_put_in(vt, 1); fresh = g_rc_fresh != f0; }
            if (!in || now - t0 > (DWORD)timeout_ms) {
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
    if (s == RC_WAITING) {                       /* (one already waiting: made once; asked again long after, ours may be
                                                  * cut out of the chain: a fresh one over the top, once) */
        if (job->at && GetTickCount() - job->at >= RC_LOST_MS) { job->at = 0; rc_put_in(*(void ***)dev, 1); }
        return 1;
    }
    if (s != RC_DONE) return 0;                  /* (asked from inside its own run) */
    job->at = GetTickCount() | 1;
    if (!rc_push(job)) { InterlockedExchange(&job->state, RC_DONE); return 0; }   /* (every slot taken) */
    if (rc_put_in(*(void ***)dev, 0)) return 1;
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
/* --- posted calls (Windower's: see the top) */
RC_STATIC rc_post_t *render_post_new(size_t n) {
    rc_post_t *p = (rc_post_t *)calloc(1, offsetof(rc_post_t, data) + (n ? n : 1));
    return p;
}
RC_STATIC void *render_post_data(rc_post_t *p) { return p->data; }
/* p out of the posted list, if it is still there: 1 if it was */
static int rc_unpost(rc_post_t *p) {
    int out = 0;
    while (InterlockedCompareExchange(&g_rc_qlock, 1, 0)) Sleep(0);
    for (rc_post_t **q = &g_rc_head, *prev = NULL; *q; prev = *q, q = &(*q)->next)
        if (*q == p) { *q = p->next; if (g_rc_tail == p) g_rc_tail = prev; out = 1; break; }
    InterlockedExchange(&g_rc_qlock, 0);
    return out;
}
/* ours in the chain for p's frame (the DLL's own hook running: none needed); a fresh one over the top once p has waited
 * RC_LOST_MS with none of ours on top (cut out, or under a hook that does not call down) */
static int rc_post_hook(rc_post_t *p) {
    DWORD now = GetTickCount();
    if (g_rc_own_at && now - g_rc_own_at < RC_OWN_MS) return 1;
    int in = rc_put_in(p->vt, 0);
    if (in && !p->fresh && now - p->at >= RC_LOST_MS) { unsigned f0 = g_rc_fresh; rc_put_in(p->vt, 1); p->fresh = g_rc_fresh != f0; }
    return in;
}
RC_STATIC int render_post(void *dev, rc_post_t *p, void (*run)(void *), int keep) {
    if (!dev || !p) return 0;
    p->run = run; p->state = RC_WAITING; p->refs = keep ? 2 : 1; p->at = GetTickCount(); p->vt = *(void ***)dev; p->next = NULL;
    while (InterlockedCompareExchange(&g_rc_qlock, 1, 0)) Sleep(0);
    if (g_rc_tail) g_rc_tail->next = p; else g_rc_head = p;
    g_rc_tail = p;
    InterlockedExchange(&g_rc_qlock, 0);
    if (rc_post_hook(p)) return 1;
    if (!rc_unpost(p)) return 1;                 /* (taken meanwhile, at a frame of our hook left in a chain) */
    if (!keep) free(p);
    return 0;
}
/* 1 once made (keep's); else 0, and ours put in again if it came out at a frame that took nothing of p's */
RC_STATIC int render_post_done(rc_post_t *p) {
    if (p->state == RC_DONE) return 1;
    rc_post_hook(p);
    return 0;
}
/* the caller lets go of p (keep's): now, or by the render thread once it is made */
RC_STATIC void render_post_free(rc_post_t *p) { if (p && !InterlockedDecrement(&p->refs)) free(p); }
/* (for a status line: how many times a fresh hook of ours went in over one cut out of the chain) */
RC_STATIC unsigned render_fresh(void) { return g_rc_fresh; }
#endif
