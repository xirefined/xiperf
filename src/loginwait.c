// xiperf: the game's wait after the login screens, without its 60-frame steps.
//
// After a character is picked and the lobby is done, the game's state 5 (its app object's +0x44) fades the screen to
// black, one step a drawn frame, and moves on to logging in (state 6) only when the fade is done. It looks for that
// in steps of 60 frames: one substate (0x13d40 in FFXiMain.dll 2026-12-03) sets the colour it waits for and a
// countdown of 60 (a global), the next (0x13d76) takes 1 off it each frame, and at 0 compares the colour: not there
// yet, back to the first for another 60. So the wait is the fade rounded up to whole 60-frame steps, then one step
// more: from the network bar closing to logging in, 171 frames (3.05 s) at the game's own 60 fps and 233 (1.43 s) at
// about 165, measured on the test server (2026-12-17).
//
// This makes the countdown start at 0 (the 60 in the first substate's mov): the colour is compared every other frame,
// and the game logs in as soon as the fade is done. The fade itself, and everything after it, is the game's own;
// what the game sends is the same, only sooner. Off puts the 60 back. On the test server at the game's own 60 fps,
// the wait went from 171 frames (3.07 s) to 49 (0.90 s), and a login from 14.1 s to 12.0 s.
#include <windows.h>
#include <stdint.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);

// the first substate: the colour 0x80808080 made on the stack and stored at +0x334, then mov dword [countdown],60;
// call <next substate>
static const char* kSet = "b0 80 8b cf 88 44 24 06 88 44 24 05 88 44 24 04 88 44 24 07 8b 44 24 04 89 87 34 03 00 00 "
                          "c7 05 ? ? ? ? 3c 00 00 00 e8";
#define SET_COUNT 32      // the countdown's address in the mov
#define SET_VALUE 36      // its 60
// the second, soon after: mov eax,[countdown]; test eax,eax; jne <take 1 off>; cmp dword [edi+31c],80808080
static const char* kCount = "a1 ? ? ? ? 85 c0 75 ? 81 bf 1c 03 00 00 80 80 80 80";
#define COUNT_NEAR 0x80   // how far after the first's call the second starts (0x36 bytes after the first's start)

static uint8_t* g_at;     // the 60, while xiperf's 0
static int g_on;

// the first substate's 60, when it and the second are found and name the same countdown; else NULL (also report.c)
uint8_t* xp_find_loginwait(uint8_t* b) {
    uint8_t* s = b ? xi_find(b, kSet) : NULL;
    if (!s) return NULL;
    uint8_t* c = xi_find_in(s + SET_VALUE + 4, COUNT_NEAR, kCount);
    if (!c || *(uint32_t*)(c + 1) != *(uint32_t*)(s + SET_COUNT)) return NULL;
    return s + SET_VALUE;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build.
EXPORT int xiperf_loginwait(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    static const uint32_t game = 60, mine = 0;
    if (!on) {
        if (!g_on) return 1;
        xp_unpatch(g_at, &game, &mine, 4);   // (only while it is still xiperf's 0)
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    uint8_t* at = xp_find_loginwait(b);
    if (!at || *(uint32_t*)at != game) return 0;
    if (!xp_write(at, &mine, 4)) return 0;
    g_at = at;
    g_on = 1;
    return 1;
}
// out[0] on (pass at least 1 double)
EXPORT void xiperf_loginwait_stats(double* out) { out[0] = g_on; }
