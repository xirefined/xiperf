// xiperf: the game's CPU priority (2.38).
//
// The game's work is mostly one thread (its main loop: the game, and the Direct3D 8 calls DXVK takes on), so a busy PC
// shows low CPU use overall while that one thread waits its turn. At Windows' normal priority, the game shares the
// CPU evenly with everything else that is normal: background builds, a browser, another client. Above normal, the
// game's threads run first and the rest get what is left; high goes further (Windows' own work at normal priority
// waits for the game too: for playing, not for leaving the game running in the background).
//
// xiperf runs inside the game's process, so it can set its own process's priority class without asking for more
// rights. The class the process had before xiperf first set one is kept, and put back by level 0 ("as it was").
#include <windows.h>

#define EXPORT __declspec(dllexport)

static DWORD g_was;   // the class before xiperf set one (0: not set yet)

// 0 as it was (when xiperf first set one), 1 normal, 2 above normal, 3 high. Returns 1, or 0 if Windows refused.
EXPORT int xiperf_priority(int level) {
    HANDLE me = GetCurrentProcess();
    if (!g_was) g_was = GetPriorityClass(me);
    DWORD cls = level == 1 ? NORMAL_PRIORITY_CLASS : level == 2 ? ABOVE_NORMAL_PRIORITY_CLASS : level == 3 ? HIGH_PRIORITY_CLASS
              : g_was ? g_was : NORMAL_PRIORITY_CLASS;
    return SetPriorityClass(me, cls) ? 1 : 0;
}
// the process's class now: 1 normal, 2 above normal, 3 high, 0 another (idle, below normal, realtime)
EXPORT int xiperf_priority_now(void) {
    switch (GetPriorityClass(GetCurrentProcess())) {
    case NORMAL_PRIORITY_CLASS: return 1;
    case ABOVE_NORMAL_PRIORITY_CLASS: return 2;
    case HIGH_PRIORITY_CLASS: return 3;
    default: return 0;
    }
}
