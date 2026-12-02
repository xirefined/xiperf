/* The suite's render calls (render_call.h: render_call, render_later, render_settle, render_run) on a vtable of its own,
 * no game. Shared by the suite with render_call.h (the master copy is xihdui's dll/test_render_call.c; tools/suite.py
 * sync copies it): each DLL's build compiles it with render_call.h on its include path, and runs it where it runs its
 * own native tests.
 * The orders checked: the one that crashed Windower at boot in ximap 0.31.0.1 (a render call puts our hook on top of
 * Present; before the frame comes another addon's hook, portfix's, which keeps the slot it found and calls it, goes over
 * it; the call runs, installing a hook of its own on top; ours cannot come out; the next call put it on top again, over
 * the chain it was still in, and Present called round that chain for ever); a call taken by the render thread just as
 * its time ran out (it ran from the caller's stack after the caller had given up); no frame at all; the unload made
 * later, with no one waiting; the DLL's own Present hook; two callers at once while frames come; and our hook cut out
 * of the chain while marked in (a hook placed without compare-and-swap, which read the slot before ours went in and
 * wrote it after: every call after would wait out its time), or under a hook that stops calling down; and the standoff
 * that failed in game (Windower, ximap reloaded every 1.2 s: 3 of 64 after a zone change, 2026-12-01): the render
 * thread waiting, in a hook over ours (Windower's), for the caller's thread to take an event, while that thread waits in
 * render_call for the frame (frames of exactly the wait's 5 s at zone changes). render_post never waits: posted calls
 * made in their order at the next frame, polled, let go of.
 * Checked: each Present reaches the device's own once, nothing loops, every call is made on the render thread (here the
 * main thread) and never on the caller's, and a call with no frame drawn gives up in its time and is never made.
 * Prints "PASS ..." lines and "render_call: all passed" (exit 0), or "FAIL ..." lines (exit 1). */
#include <windows.h>
#include <stdio.h>
static volatile LONG g_pause_taken;           /* (ms: the render thread paused between taking a job and running it) */
#define RC_TEST_TAKEN() do { if (g_pause_taken) Sleep(g_pause_taken); } while (0)
#include "render_call.h"

static void *g_vt[128];                       /* the device's vtable (writable, as the game's is made writable) */
static struct { void **vt; } g_dev = { g_vt };
static void *dev(void) { return &g_dev; }
#define TOP (g_vt[RC_PRESENT])

static int g_bottom, g_loop;                  /* the device's own Present: calls; a loop seen */
static HRESULT __stdcall bottom(void *d, const RECT *a, const RECT *b, HWND w, const void *r) { g_bottom++; return S_OK; }
/* portfix's way: the slot's function kept once, called after its work (a hook that does not speak the suite's protocol) */
static void *g_pf_next; static int g_pf_depth;
static HRESULT __stdcall pf(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    if (g_pf_depth >= 8) { g_loop = 1; return S_OK; }   /* (the loop cut here, so the test reports instead of crashing) */
    g_pf_depth++; HRESULT hr = ((rc_present_t)g_pf_next)(d, a, b, w, r); g_pf_depth--;
    return hr;
}
/* an install, as a render call runs it: a hook of its own on top */
static void *g_xm_next;
static HRESULT __stdcall xm(void *d, const RECT *a, const RECT *b, HWND w, const void *r) { return ((rc_present_t)g_xm_next)(d, a, b, w, r); }
/* a hook placed without compare-and-swap: it read the slot when it held the device's own, and wrote itself in after
 * ours went in (ours cut out of the chain, still marked in) */
static HRESULT __stdcall stale(void *d, const RECT *a, const RECT *b, HWND w, const void *r) { return bottom(d, a, b, w, r); }
/* a hook that stops calling down while g_mute is set (the frame not passed on) */
static void *g_mute_next; static volatile LONG g_mute; static int g_muted;
static HRESULT __stdcall mute(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    if (g_mute) { g_muted++; return S_OK; }
    return ((rc_present_t)g_mute_next)(d, a, b, w, r);
}
/* Windower's own hook, stood in: over ours, it waits for the caller's thread to take an event (a packet, a key) before
 * it calls down; at most 3 s here, so the test reports instead of hanging */
static void *g_win_next; static HANDLE g_taken; static DWORD g_win_waited;
static HRESULT __stdcall win(void *d, const RECT *a, const RECT *b, HWND w, const void *r) {
    DWORD t0 = GetTickCount();
    WaitForSingleObject(g_taken, 3000);
    g_win_waited = GetTickCount() - t0;
    return ((rc_present_t)g_win_next)(d, a, b, w, r);
}
/* a DLL's own Present hook that runs what waits (xihdui's) */
static void *g_own_next;
static HRESULT __stdcall own(void *d, const RECT *a, const RECT *b, HWND w, const void *r) { render_run(); return ((rc_present_t)g_own_next)(d, a, b, w, r); }

static DWORD g_main;                          /* the render thread: this one */
static int g_ran[32]; static volatile LONG g_wrong;   /* each job's runs; runs off the render thread */
static void note(int n) { g_ran[n]++; if (GetCurrentThreadId() != g_main) InterlockedIncrement(&g_wrong); }
static void job_install(void *p) { note((int)(INT_PTR)p); g_xm_next = TOP; TOP = (void *)xm; }
static void job_nothing(void *p) { note((int)(INT_PTR)p); }
static void post_job(void *d) { note(*(int *)d); }
static int g_order[16], g_order_n;
static void post_order(void *d) { if (g_order_n < 16) g_order[g_order_n++] = *(int *)d; note(*(int *)d + 0); }

/* the Lua thread: one render call */
typedef struct { void (*run)(void *); int n, timeout, r; volatile LONG done; DWORD took; } call_t;
static DWORD WINAPI lua_thread(LPVOID p) {
    call_t *c = p; DWORD t0 = GetTickCount();
    c->r = render_call(dev(), c->run, (void *)(INT_PTR)c->n, c->timeout);
    c->took = GetTickCount() - t0;
    InterlockedExchange(&c->done, 1);
    return 0;
}
static HANDLE start(call_t *c) { return CreateThread(NULL, 0, lua_thread, c, 0, NULL); }
static void present(void) { ((rc_present_t)TOP)(dev(), NULL, NULL, NULL, NULL); }
static int waiting(void) { return rc_waiting(); }
/* frames until the call is done (at most 500) */
static int frames_until(call_t *c) { int f = 0; while (!c->done && f < 500 && !g_loop) { present(); f++; Sleep(1); } return f; }
static int fails;
#define CHECK(c, ...) do { if (c) printf("PASS " __VA_ARGS__); else { printf("FAIL " __VA_ARGS__); fails++; } printf("\n"); } while (0)
/* as a DLL just loaded: the slot the device's own, ours in no chain */
static void fresh(void) { TOP = (void *)bottom; memset((void *)g_rc_in, 0, sizeof g_rc_in); memset((void *)g_rc_lost, 0, sizeof g_rc_lost); g_loop = 0; g_pf_depth = 0; g_bottom = 0; }

/* two callers at once */
static volatile LONG g_stress_ok, g_stress_bad, g_stress_go;
static void job_count(void *p) { (void)p; if (GetCurrentThreadId() != g_main) InterlockedIncrement(&g_wrong); }
static DWORD WINAPI stress_thread(LPVOID p) {
    (void)p;
    for (int i = 0; i < 150; i++) {
        if (render_call(dev(), job_count, NULL, 2000)) InterlockedIncrement(&g_stress_ok); else InterlockedIncrement(&g_stress_bad);
        if (i % 7 == 0) Sleep(2);
    }
    return 0;
}

int main(void) {
    g_main = GetCurrentThreadId();
    fresh();

    /* 1. alone: in for one frame, made there, out again */
    call_t c1 = { job_nothing, 0, 2000 }; HANDLE t = start(&c1);
    while (!rc_ours(TOP) && !c1.done) Sleep(1);
    int frames = frames_until(&c1);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c1.r == 1 && g_ran[0] == 1 && !g_wrong && TOP == (void *)bottom && !rc_any_in() && g_bottom == frames,
          "alone: made on the render thread, the slot back to the device's own (%d frames)", frames);

    /* 2. the boot: portfix goes over our hook before its frame; the call installs a hook of its own on top */
    call_t c2 = { job_install, 1, 2000 }; t = start(&c2);
    while (!rc_ours(TOP) && !c2.done) Sleep(1);
    g_pf_next = TOP; TOP = (void *)pf;          /* (portfix's start: once, what it found kept) */
    g_bottom = 0; frames = frames_until(&c2);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c2.r == 1 && g_ran[1] == 1 && !g_wrong && TOP == (void *)xm && rc_any_in() && g_bottom == frames && !g_loop,
          "under portfix: made, the install's hook on top, ours left in, each frame the device's own once (%d frames)", frames);

    /* 3. the next call (the one that crashed): our hook is still in the chain, under portfix */
    call_t c3 = { job_nothing, 2, 2000 }; t = start(&c3);
    g_bottom = 0; frames = frames_until(&c3);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c3.r == 1 && g_ran[2] == 1 && !g_wrong && !g_loop && !g_rc_loops && g_bottom == frames && TOP == (void *)xm,
          "the next call: made from inside the chain, not put in again, no loop (%d frames, the device's own %d times%s)", frames, g_bottom, g_loop ? ", LOOPED" : "");
    for (int i = 0; i < 50 && !g_loop; i++) present();
    CHECK(!g_loop && !g_rc_loops, "50 more frames: no loop");

    /* 4. no frame drawn: the call gives up in its time, is never made, and nothing waits */
    fresh();
    call_t c4 = { job_nothing, 3, 300 }; t = start(&c4);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c4.done && c4.r == 0 && g_ran[3] == 0 && c4.took >= 250 && c4.took < 2000 && !waiting(),
          "no frame: given up after %lu ms, not made (nothing run on the caller's thread)", (unsigned long)c4.took);
    CHECK(TOP == (void *)bottom && !rc_any_in(), "no frame: our hook taken out again");
    for (int i = 0; i < 5 && !g_loop; i++) present();
    CHECK(!g_loop && g_ran[3] == 0, "its job not made later");

    /* 5. taken just as the time runs out: the render thread takes the job, then is held 400 ms before it marks it
     * running; the caller (100 ms) must wait for it, not give up (its job is on its stack) */
    fresh();
    call_t c5 = { job_nothing, 4, 100 }; t = start(&c5);
    while (!waiting() && !c5.done) Sleep(1);
    g_pause_taken = 400; present(); g_pause_taken = 0;
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c5.done && c5.r == 1 && g_ran[4] == 1 && !g_wrong && c5.took >= 380,
          "taken at its time: waited for and made once (%lu ms), never given up under the render thread", (unsigned long)c5.took);

    /* 6. the DLL's own Present hook runs what waits: ours is not put in while it runs */
    fresh();
    g_own_next = TOP; TOP = (void *)own;
    present();                                  /* (it has run: a frame lately) */
    call_t c6 = { job_nothing, 5, 2000 }; t = start(&c6);
    int ours_seen = 0; frames = 0;
    while (!c6.done && frames < 500) { present(); frames++; ours_seen |= rc_ours(TOP); Sleep(1); }
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c6.r == 1 && g_ran[5] == 1 && !g_wrong && !ours_seen && TOP == (void *)own, "own hook: made there, ours never put in (%d frames)", frames);
    /* its hook stops running (taken out, no frames through it): after a while ours goes in again for a call */
    TOP = (void *)bottom; Sleep(RC_OWN_MS + 50);
    call_t c7 = { job_nothing, 6, 2000 }; t = start(&c7);
    while (!rc_ours(TOP) && !c7.done) Sleep(1);
    frames = frames_until(&c7);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c7.r == 1 && g_ran[6] == 1 && !g_wrong && TOP == (void *)bottom, "own hook gone: ours in for the call, and out (%d frames)", frames);

    /* 7. Ashita's unload: render_later, none waiting */
    fresh();
    static rc_job_t later = RC_JOB(job_nothing, (void *)7);
    CHECK(render_later(dev(), &later) == 1 && rc_ours(TOP) && g_ran[7] == 0, "later: set at once, nothing made yet");
    CHECK(render_later(dev(), &later) == 1, "later: asked twice before its frame");
    g_bottom = 0; present();
    CHECK(g_ran[7] == 1 && !g_wrong && TOP == (void *)bottom && g_bottom == 1, "later: made once at the next frame, the slot back");
    present();
    CHECK(g_ran[7] == 1, "later: not again");
    /* a load at its first frame settles one still waiting */
    render_later(dev(), &later);
    CHECK(render_settle(&later) == 1 && g_ran[7] == 2, "settle: the waiting job made now");
    present();
    CHECK(g_ran[7] == 2 && TOP == (void *)bottom, "settle: not made again at the frame, the hook out");
    CHECK(render_settle(&later) == 0, "settle: nothing waiting, nothing made");
    /* under another hook: left in, and never put in twice */
    render_later(dev(), &later);
    g_pf_next = TOP; TOP = (void *)pf;
    present();
    CHECK(g_ran[7] == 3 && TOP == (void *)pf && rc_any_in(), "later under portfix: made, left in");
    render_later(dev(), &later);
    CHECK(TOP == (void *)pf, "later again: not put in a second time");
    for (int i = 0; i < 20 && !g_loop; i++) present();
    CHECK(g_ran[7] == 4 && !g_loop && !g_rc_loops, "later again: made from inside the chain, no loop");

    /* 8. a later job and a waiting call in the same frame: both made, once each */
    fresh();
    static rc_job_t later2 = RC_JOB(job_nothing, (void *)8);
    call_t c9 = { job_nothing, 9, 2000 }; t = start(&c9);
    while (!waiting() && !c9.done) Sleep(1);
    render_later(dev(), &later2);
    present();
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c9.r == 1 && g_ran[8] == 1 && g_ran[9] == 1 && !g_wrong, "a later job and a call in one frame: both made");

    /* 9. two callers at once, while frames come and another hook goes over ours now and then */
    fresh();
    HANDLE s1 = CreateThread(NULL, 0, stress_thread, NULL, 0, NULL), s2 = CreateThread(NULL, 0, stress_thread, NULL, 0, NULL);
    int n = 0;
    while (WaitForMultipleObjects(2, (HANDLE[]){ s1, s2 }, TRUE, 0) == WAIT_TIMEOUT && n < 20000 && !g_loop) {
        present(); n++;
        if (n == 300) for (;;) {                /* (portfix loads meanwhile, over whatever is on top; by compare-and-swap,
                                                 * as the callers put ours in at the same time) */
            void *top = TOP; g_pf_next = top;
            if (InterlockedCompareExchangePointer(&TOP, (void *)pf, top) == top) break;
        }
        if (n % 3 == 0) Sleep(1);
    }
    WaitForSingleObject(s1, 10000); WaitForSingleObject(s2, 10000); CloseHandle(s1); CloseHandle(s2);
    for (int i = 0; i < 20 && !g_loop; i++) present();
    CHECK(g_stress_ok == 300 && !g_stress_bad && !g_wrong && !g_loop && !g_rc_loops && !waiting(),
          "two callers, %d frames: %ld made, %ld given up, %ld off the render thread, no loop", n, (long)g_stress_ok, (long)g_stress_bad, (long)g_wrong);

    /* 10. cut out of the chain while marked in: the call is made through a fresh hook of ours, put on top after it waited
     * RC_LOST_MS, and the next call is made at once, through another */
    fresh(); g_loop = 0;
    unsigned f0 = g_rc_fresh;
    call_t c10 = { job_nothing, 11, 3000 }; t = start(&c10);
    while (!rc_ours(TOP) && !c10.done) Sleep(1);
    TOP = (void *)stale;                        /* (ours cut out) */
    frames = frames_until(&c10);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c10.r == 1 && g_ran[11] == 1 && !g_wrong && c10.took < RC_LOST_MS + 1000 && g_rc_fresh == f0 + 1 && !g_loop,
          "cut out: made through a fresh hook after %lu ms (%u fresh)", (unsigned long)c10.took, g_rc_fresh - f0);
    call_t c11 = { job_nothing, 12, 3000 }; t = start(&c11);
    frames = frames_until(&c11);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c11.r == 1 && g_ran[12] == 1 && c11.took < RC_LOST_MS && g_rc_fresh == f0 + 1 && TOP == (void *)stale,
          "cut out: the next call made at once (%lu ms), the lost hook not counted on, the slot as the other hook left it", (unsigned long)c11.took);
    for (int i = 0; i < 20 && !g_loop; i++) present();
    CHECK(!g_loop && !g_rc_loops, "cut out: no loop");

    /* 11. under a hook that stops calling down: a fresh one over it makes the call; once that hook calls down again, ours
     * under it passes calls through, and nothing loops */
    fresh(); f0 = g_rc_fresh;
    call_t c12 = { job_nothing, 13, 3000 }; t = start(&c12);
    while (!rc_ours(TOP) && !c12.done) Sleep(1);
    for (;;) { void *top = TOP; g_mute_next = top; if (InterlockedCompareExchangePointer(&TOP, (void *)mute, top) == top) break; }
    g_mute = 1; g_muted = 0; g_bottom = 0;
    frames = frames_until(&c12);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c12.r == 1 && g_ran[13] == 1 && g_rc_fresh == f0 + 1 && g_muted > 0, "under a hook that does not call down: made through a fresh hook (%lu ms)", (unsigned long)c12.took);
    g_mute = 0; g_bottom = 0;
    for (int i = 0; i < 20 && !g_loop; i++) present();
    CHECK(!g_loop && !g_rc_loops && g_bottom == 20, "that hook calls down again: each frame the device's own once, no loop");

    /* 12. no frame with ours on top: no fresh hook spent on it, and taken out again */
    fresh(); f0 = g_rc_fresh;
    call_t c13 = { job_nothing, 14, 700 }; t = start(&c13);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    call_t c14 = { job_nothing, 14, 700 }; t = start(&c14);
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c13.r == 0 && c14.r == 0 && g_ran[14] == 0 && g_rc_fresh == f0 && TOP == (void *)bottom && !rc_any_in(),
          "no frame, ours on top: given up, no fresh hook spent, taken out");

    /* 13. render_later cut out: asked again after RC_LOST_MS, a fresh hook makes it */
    fresh(); f0 = g_rc_fresh;
    static rc_job_t later3 = RC_JOB(job_nothing, (void *)15);
    render_later(dev(), &later3);
    TOP = (void *)stale;
    for (int i = 0; i < 5; i++) present();
    int before15 = g_ran[15];
    Sleep(RC_LOST_MS + 50);
    render_later(dev(), &later3);
    present();
    CHECK(before15 == 0 && g_ran[15] == 1 && g_rc_fresh == f0 + 1, "later cut out: made once asked again, through a fresh hook");
    fresh();

    /* 14. the standoff: render_call from the thread the render thread waits on. The frame waits in Windower's hook for
     * the event the caller would take, the caller waits in render_call for the frame: neither moves until the call's
     * time runs out (in game: 5 s frames at zone changes, the call not made) */
    fresh();
    g_taken = CreateEventA(NULL, FALSE, FALSE, NULL);
    call_t c15 = { job_nothing, 16, 1000 }; t = start(&c15);
    while (!rc_ours(TOP) && !c15.done) Sleep(1);
    for (;;) { void *top = TOP; g_win_next = top; if (InterlockedCompareExchangePointer(&TOP, (void *)win, top) == top) break; }
    present();                                  /* (the event is set only once the call is back: the standoff) */
    WaitForSingleObject(t, 5000); CloseHandle(t);
    CHECK(c15.r == 0 && g_win_waited >= 900 && g_ran[16] == 0,
          "standoff with render_call: the frame held %lu ms, the call not made (reproduced; render_call is not for this thread)", (unsigned long)g_win_waited);

    /* 15. the same with render_post: posted at once, the event taken, the frame goes on, the call made in it */
    fresh();
    rc_post_t *pp = render_post_new(sizeof(int));
    *(int *)render_post_data(pp) = 17;
    CHECK(render_post(dev(), pp, post_job, 1) == 1 && g_ran[17] == 0 && !render_post_done(pp), "post: at once, nothing made yet, nothing waits");
    for (;;) { void *top = TOP; g_win_next = top; if (InterlockedCompareExchangePointer(&TOP, (void *)win, top) == top) break; }
    SetEvent(g_taken);                           /* (the caller's thread free: it takes the event) */
    present();
    CHECK(render_post_done(pp) && g_ran[17] == 1 && g_win_waited < 100 && !g_wrong, "post: no standoff (the frame held %lu ms), made at that frame", (unsigned long)g_win_waited);
    render_post_free(pp);
    CloseHandle(g_taken);

    /* 16. posts made in the order posted, with a job of render_later's; one let go of before it is made is still made,
     * once, and freed by the render thread; one with no frame waits, nothing waiting on it, until frames come */
    fresh(); g_order_n = 0;
    for (int i = 0; i < 5; i++) { rc_post_t *q = render_post_new(sizeof(int)); *(int *)render_post_data(q) = i; render_post(dev(), q, post_order, 0); }
    rc_post_t *kept = render_post_new(sizeof(int)); *(int *)render_post_data(kept) = 5;
    render_post(dev(), kept, post_order, 1);
    render_post_free(kept);                      /* (let go of before it is made) */
    for (int i = 0; i < 20; i++) Sleep(1);       /* (no frame: nothing made, nothing waits) */
    int none = g_order_n;
    present();
    int inorder = g_order_n == 6;
    for (int i = 0; i < 6; i++) inorder &= g_order[i] == i;
    CHECK(none == 0 && inorder && TOP == (void *)bottom, "posts: none made without a frame, then all at the next, in their order, the hook out");

    /* 17. a post cut out of the chain: polled, a fresh hook makes it */
    fresh(); f0 = g_rc_fresh;
    rc_post_t *cut = render_post_new(sizeof(int)); *(int *)render_post_data(cut) = 18;
    render_post(dev(), cut, post_job, 1);
    TOP = (void *)stale;
    int polls = 0;
    while (!render_post_done(cut) && polls < 200) { present(); Sleep(5); polls++; }
    CHECK(render_post_done(cut) && g_ran[18] == 1 && g_rc_fresh == f0 + 1, "post cut out: made through a fresh hook, polled");
    render_post_free(cut);
    fresh();

    /* 18. on the render thread itself: made at once */
    int before = g_ran[10];
    CHECK(render_call(dev(), job_nothing, (void *)10, 0) == 1 && g_ran[10] == before + 1, "on the render thread: made at once");

    if (!fails) printf("render_call: all passed\n");
    return fails ? 1 : 0;
}
