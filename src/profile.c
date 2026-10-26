// fastdxt: /fastdxt profile - where the game's frame time goes, sampled from inside the game (an outside tool
// cannot open a game run as administrator). A background thread suspends the game thread (the one that called
// fastdxt_profile: the addon's command handler runs on it) about once a millisecond, reads where it is (EIP) and the
// return addresses on its stack, and resumes it; nothing is changed. Between suspend and resume nothing that could
// take a lock (the heap, stdio) is called: the suspended thread may hold it. The report (CPU per thread, time by
// module, the busiest addresses, who called into each module, and the game's code under each sample) is written
// when it is done. Unlike the stall sampler, it covers every frame, not just long ones.
#include <windows.h>
#include <tlhelp32.h>
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define EXPORT __declspec(dllexport)

static volatile DWORD g_prof_tid;            /* the game thread */
static volatile LONG g_prof_busy;
static char g_prof_path[MAX_PATH]; static DWORD g_prof_ms;

typedef struct { DWORD base, size; char name[48]; } Mod;
static Mod p_mods[512]; static int p_nmods;
static int modof(DWORD a) { for (int i = 0; i < p_nmods; i++) if (a - p_mods[i].base < p_mods[i].size) return i; return -1; }

typedef struct { DWORD key; int n; } Ent;
#define HN 32768
static Ent h_ip[HN], h_call[HN], h_game[HN];
/* for samples where the thread is waiting (in ntdll or KERNELBASE): the nearest return address in each of these */
static const char *const kWaitIn[3] = { "d3d8.dll", "d3d9.dll", "fastdxt" };
static Ent h_wait[3][HN];
void fastdxt_glare_stats(double *out);   /* glare.c */
static int m_n[512], m_from[512][512];
static void add(Ent *h, DWORD k) { unsigned i = (k * 2654435761u) % HN; for (int t = 0; t < HN && h[i].n && h[i].key != k; t++) i = (i + 1) % HN; h[i].key = k; h[i].n++; }
static int cmp(const void *a, const void *b) { return ((const Ent *)b)->n - ((const Ent *)a)->n; }
static void name(char *o, size_t on, DWORD a) { int m = modof(a); if (m >= 0) snprintf(o, on, "%s+%lx", p_mods[m].name, (unsigned long)(a - p_mods[m].base)); else snprintf(o, on, "?%08lx", (unsigned long)a); }

static ULONGLONG cpu(HANDLE t) { FILETIME c, e, k, u; GetThreadTimes(t, &c, &e, &k, &u); return ((ULONGLONG)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((ULONGLONG)u.dwHighDateTime << 32 | u.dwLowDateTime); }

static DWORD WINAPI prof_thread(void *unused) {
    (void)unused;
    memset(h_ip, 0, sizeof h_ip); memset(h_call, 0, sizeof h_call); memset(h_game, 0, sizeof h_game); memset(h_wait, 0, sizeof h_wait);
    memset(m_n, 0, sizeof m_n); memset(m_from, 0, sizeof m_from); p_nmods = 0;
    HANDLE sn = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    MODULEENTRY32 me = { .dwSize = sizeof me };
    for (BOOL ok = Module32First(sn, &me); ok && p_nmods < 512; ok = Module32Next(sn, &me)) {
        p_mods[p_nmods].base = (DWORD)(uintptr_t)me.modBaseAddr; p_mods[p_nmods].size = me.modBaseSize;
        snprintf(p_mods[p_nmods].name, sizeof p_mods[0].name, "%s", me.szModule); p_nmods++;
    }
    CloseHandle(sn);
    int game = -1;
    for (int i = 0; i < p_nmods; i++) if (!_stricmp(p_mods[i].name, "FFXiMain.dll")) game = i;
    int waitmod[3] = { -1, -1, -1 }, ntdll = -1, kbase = -1;
    for (int i = 0; i < p_nmods; i++) {
        for (int j = 0; j < 3; j++) if (!_strnicmp(p_mods[i].name, kWaitIn[j], strlen(kWaitIn[j]))) waitmod[j] = i;
        if (!_stricmp(p_mods[i].name, "ntdll.dll")) ntdll = i;
        if (!_stricmp(p_mods[i].name, "KERNELBASE.dll")) kbase = i;
    }
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, g_prof_tid);
    FILE *f = fopen(g_prof_path, "w");
    if (!t || !f) { if (t) CloseHandle(t); if (f) fclose(f); InterlockedExchange(&g_prof_busy, 0); return 0; }
    /* every thread's CPU over the run, too (is the main thread the one that is busy?) */
    DWORD tids[128]; HANDLE ths[128]; ULONGLONG t0[128]; int nt = 0;
    sn = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = { .dwSize = sizeof te };
    for (BOOL ok = Thread32First(sn, &te); ok && nt < 128; ok = Thread32Next(sn, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId() || te.th32ThreadID == GetCurrentThreadId()) continue;
        HANDLE h = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (h) { tids[nt] = te.th32ThreadID; ths[nt] = h; t0[nt] = cpu(h); nt++; }
    }
    CloseHandle(sn);
    timeBeginPeriod(1);
    DWORD start = GetTickCount(), end = start + g_prof_ms; int n = 0, nfail = 0;
    static DWORD stk[1024];
    while (GetTickCount() < end) {
        if (SuspendThread(t) == (DWORD)-1) break;
        CONTEXT cx; memset(&cx, 0, sizeof cx); cx.ContextFlags = CONTEXT_CONTROL;
        SIZE_T got = 0;
        BOOL ok = GetThreadContext(t, &cx);
        if (ok) ReadProcessMemory(GetCurrentProcess(), (LPCVOID)(uintptr_t)cx.Esp, stk, sizeof stk, &got);
        ResumeThread(t);
        if (!ok) { nfail++; Sleep(1); continue; }
        n++;
        int m = modof(cx.Eip);
        add(h_ip, cx.Eip);
        if (m >= 0) m_n[m]++;
        int seen_other = 0, seen_game = m == game, waiting = m >= 0 && (m == ntdll || m == kbase), seen_w = waiting ? 0 : 7;
        for (unsigned i = 0; i < got / 4 && !(seen_other && seen_game && seen_w == 7); i++) {
            int mm = modof(stk[i]);
            if (mm < 0) continue;
            const uint8_t *c = (const uint8_t *)(uintptr_t)stk[i];
            if (IsBadReadPtr(c - 7, 7)) continue;
            int call = c[-5] == 0xE8 || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10) || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10) ||
                       (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10) || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10);
            if (!call) continue;
            if (!seen_other && mm != m) { add(h_call, stk[i]); if (m >= 0) m_from[m][mm]++; seen_other = 1; }
            if (!seen_game && mm == game) { add(h_game, stk[i]); seen_game = 1; }
            for (int j = 0; j < 3; j++) if (!(seen_w & 1 << j) && mm == waitmod[j]) { add(h_wait[j], stk[i]); seen_w |= 1 << j; }
        }
        Sleep(1);
    }
    timeEndPeriod(1);
    double wall = (GetTickCount() - start) / 1000.0;
    fprintf(f, "fastdxt profile: %d samples of thread %lu over %.1f s (%d failed)\n\nthreads, CPU over the run:\n", n, (unsigned long)g_prof_tid, wall, nfail);
    for (int i = 0; i < nt; i++) {
        double pc = (cpu(ths[i]) - t0[i]) / 1e7 / wall * 100;
        if (pc >= 1) fprintf(f, "  %6lu %5.1f%%%s\n", (unsigned long)tids[i], pc, tids[i] == g_prof_tid ? "  (game)" : "");
        CloseHandle(ths[i]);
    }
    fprintf(f, "\nby module (where the thread was; who called into it):\n");
    int order[512]; for (int i = 0; i < p_nmods; i++) order[i] = i;
    for (int i = 0; i < p_nmods; i++) for (int j = i + 1; j < p_nmods; j++) if (m_n[order[j]] > m_n[order[i]]) { int x = order[i]; order[i] = order[j]; order[j] = x; }
    for (int k = 0; k < p_nmods; k++) {
        int i = order[k];
        if (m_n[i] * 200 < n) break;
        fprintf(f, "  %5.1f%%  %-24s from:", m_n[i] * 100.0 / n, p_mods[i].name);
        for (int j = 0; j < p_nmods; j++) if (m_from[i][j] * 20 >= m_n[i]) fprintf(f, " %s %d%%", p_mods[j].name, m_from[i][j] * 100 / m_n[i]);
        fputc('\n', f);
    }
    char b[96];
    qsort(h_ip, HN, sizeof h_ip[0], cmp); qsort(h_call, HN, sizeof h_call[0], cmp); qsort(h_game, HN, sizeof h_game[0], cmp);
    for (int j = 0; j < 3; j++) qsort(h_wait[j], HN, sizeof h_wait[j][0], cmp);
    double gs[5]; fastdxt_glare_stats(gs);
    fprintf(f, "\nlight glare: %s, %g read last frame, %g in all, last passed on: reason %g formats %g\n", gs[0] ? "on" : "off", gs[1], gs[2], gs[3], gs[4]);
    for (int j = 0; j < 3; j++) {
        fprintf(f, "\nwhile waiting, the nearest return address in %s:\n", kWaitIn[j]);
        for (int i = 0; i < 12 && h_wait[j][i].n; i++) { name(b, sizeof b, h_wait[j][i].key); fprintf(f, "  %5d  %s\n", h_wait[j][i].n, b); }
    }
    fprintf(f, "\nbusiest addresses:\n");
    for (int i = 0; i < 40 && h_ip[i].n; i++) { name(b, sizeof b, h_ip[i].key); fprintf(f, "  %5d  %s\n", h_ip[i].n, b); }
    fprintf(f, "\ncalls into another module (return addresses):\n");
    for (int i = 0; i < 40 && h_call[i].n; i++) { name(b, sizeof b, h_call[i].key); fprintf(f, "  %5d  %s\n", h_call[i].n, b); }
    fprintf(f, "\nthe game's code under each sample (nearest return address in FFXiMain):\n");
    for (int i = 0; i < 40 && h_game[i].n; i++) { name(b, sizeof b, h_game[i].key); fprintf(f, "  %5d  %s\n", h_game[i].n, b); }
    fclose(f); CloseHandle(t);
    InterlockedExchange(&g_prof_busy, 0);
    return 0;
}

/* starts a profile of the calling (game) thread for ms milliseconds, written to path when done. 0, or -1 (one
 * already running) */
EXPORT int fastdxt_profile(const char *path, int ms) {
    if (InterlockedExchange(&g_prof_busy, 1)) return -1;
    g_prof_tid = GetCurrentThreadId();
    strncpy(g_prof_path, path, MAX_PATH - 1); g_prof_ms = ms < 500 ? 500 : ms > 60000 ? 60000 : ms;
    HANDLE h = CreateThread(NULL, 0, prof_thread, NULL, 0, NULL);
    if (!h) { InterlockedExchange(&g_prof_busy, 0); return -1; }
    CloseHandle(h);
    return 0;
}
