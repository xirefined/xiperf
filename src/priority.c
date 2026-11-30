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
#include <string.h>

#define EXPORT __declspec(dllexport)

static DWORD g_was;   // the class before xiperf set one (0: not set yet)
static int g_stuck;    // the last change was taken but did not change the class

// 0 as it was (when xiperf first set one), 1 normal, 2 above normal, 3 high. Returns 1; 2 when set past a hook (below);
// 0 if Windows refused; -1 if Windows took the call but the class did not change.
//
// (2.49) Ashita hooks SetPriorityClass in the game's process, and its hook takes the call without changing the class:
// the priority xiperf set from 2.38 on never took on Ashita (`/xp report`'s "Windows says" showed it). When the class
// does not change, xiperf asks again one layer down, with ntdll's NtSetInformationProcess (what SetPriorityClass itself
// calls), which no hook in kernel32 or KernelBase sees. A job that fixes the priority class (a group of processes the
// program that started the game made) holds it there too, and nothing changes it then; xiperf_priority_held says
// what xiperf can tell.
typedef LONG (WINAPI* NtSetInfoFn)(HANDLE, ULONG, PVOID, ULONG);
static int Below(HANDLE me, DWORD cls) {
    NtSetInfoFn set = (NtSetInfoFn)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");
    // PROCESS_PRIORITY_CLASS { BOOLEAN Foreground; UCHAR PriorityClass; }: 2 normal, 3 high, 6 above normal
    struct { BYTE fg, cls; } pc = { 0, (BYTE)(cls == HIGH_PRIORITY_CLASS ? 3 : cls == ABOVE_NORMAL_PRIORITY_CLASS ? 6
                                            : cls == NORMAL_PRIORITY_CLASS ? 2 : 0) };
    if (!set || !pc.cls) return 0;
    return set(me, 18 /* ProcessPriorityClass */, &pc, sizeof pc) >= 0 && GetPriorityClass(me) == cls;
}
EXPORT int xiperf_priority(int level) {
    HANDLE me = GetCurrentProcess();
    if (!g_was) g_was = GetPriorityClass(me);
    DWORD cls = level == 1 ? NORMAL_PRIORITY_CLASS : level == 2 ? ABOVE_NORMAL_PRIORITY_CLASS : level == 3 ? HIGH_PRIORITY_CLASS
              : g_was ? g_was : NORMAL_PRIORITY_CLASS;
    if (!SetPriorityClass(me, cls)) return 0;
    if (GetPriorityClass(me) == cls) { g_stuck = 0; return 1; }
    if (Below(me, cls)) { g_stuck = 0; return 2; }
    g_stuck = 1;
    return -1;
}
// Why the priority may not take, as bits: 1 the game runs in a job that fixes its priority class (its own job; a job
// around that one is not seen), 2 SetPriorityClass starts with a jump in kernel32 or KernelBase (another program's
// hook in front of it), 4 the last change xiperf made was taken but did not change the class. 0: nothing known.
static int Jumps(const char* dll) {
    HMODULE h = GetModuleHandleA(dll);
    const BYTE* p = h ? (const BYTE*)GetProcAddress(h, "SetPriorityClass") : NULL;
    if (!p) return 0;
    if (p[0] == 0xFF && p[1] == 0x25) {   // (kernel32's own entry is a jump to KernelBase's: followed once)
        const BYTE* q = **(const BYTE***)(p + 2);
        if (!q) return 0;
        p = q;
    }
    return p[0] == 0xE9 || p[0] == 0xEB || (p[0] == 0x68 && p[5] == 0xC3) || (p[0] == 0xFF && p[1] == 0x25);
}
// The file name of the module a hook in front of SetPriorityClass jumps into ("" if none, or not known), for the
// report: which program holds the game's priority.
EXPORT int xiperf_priority_hook(char* out, int n) {
    if (!out || n < 2) return 0;
    out[0] = 0;
    const char* dlls[2] = { "kernel32.dll", "KernelBase.dll" };
    for (int i = 0; i < 2; i++) {
        HMODULE h = GetModuleHandleA(dlls[i]);
        const BYTE* p = h ? (const BYTE*)GetProcAddress(h, "SetPriorityClass") : NULL;
        if (!p) continue;
        if (p[0] == 0xFF && p[1] == 0x25) { p = **(const BYTE***)(p + 2); if (!p) continue; }
        const BYTE* to = p[0] == 0xE9 ? p + 5 + *(const LONG*)(p + 1)
                       : p[0] == 0xEB ? p + 2 + (signed char)p[1]
                       : (p[0] == 0x68 && p[5] == 0xC3) ? *(const BYTE* const*)(p + 1)
                       : (p[0] == 0xFF && p[1] == 0x25) ? **(const BYTE* const* const*)(p + 2) : NULL;
        HMODULE m = NULL;
        char path[MAX_PATH];
        if (to && GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)to, &m)
            && GetModuleFileNameA(m, path, sizeof path)) {
            const char* name = strrchr(path, '\\');
            lstrcpynA(out, name ? name + 1 : path, n);
        } else if (to) lstrcpynA(out, "(memory outside any module)", n);
        if (out[0]) return 1;
    }
    return 0;
}
EXPORT int xiperf_priority_held(void) {
    int why = g_stuck ? 4 : 0;
    JOBOBJECT_BASIC_LIMIT_INFORMATION li;
    if (QueryInformationJobObject(NULL, JobObjectBasicLimitInformation, &li, sizeof li, NULL)
        && (li.LimitFlags & JOB_OBJECT_LIMIT_PRIORITY_CLASS)) why |= 1;
    if (Jumps("kernel32.dll") || Jumps("KernelBase.dll")) why |= 2;
    return why;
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
