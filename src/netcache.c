// xiperf: the network adapters' table (GetIfTable) answered from a copy refreshed off the game's thread.
//
// PlayOnline's core (polcore.dll, reached from the game's thread through its host table entry 0xb04, FFXiMain 0xdaf51)
// calls IPHLPAPI's GetIfTable for the adapters' byte counters (the Network window's numbers). Windows answers it
// from the kernel (NsiAllocateAndGetTable, a device I/O control), which takes milliseconds on a PC with virtual
// adapters (WSL, Hyper-V): in 25% of the slow frames of a 30 s profile against 0.6% of the others (2.15).
//
// GetIfTable is hooked through its hotpatch entry (Windows' DLLs are built for it: `mov edi,edi` at the entry and 5
// spare bytes before it; the spare bytes get `jmp xiperf's`, the entry `jmp short` back to them; the original goes on
// at entry + 2). Only when those bytes are as expected; else nothing changes. A thread of xiperf's calls the real one
// every NC_EVERY ms into a copy; the game's call copies that (a few microseconds). The first call, and one with
// another sort order, go to the real one. The counters move at most every NC_EVERY ms, which the Network window's
// numbers, shown once a second or so, do not notice.
#include <windows.h>
#include <iphlpapi.h>
#include <stdint.h>
#include <string.h>
#include <stddef.h>

#define EXPORT __declspec(dllexport)
#define NC_EVERY 500

typedef DWORD(WINAPI* GetIfTable_t)(PMIB_IFTABLE, PULONG, BOOL);
static uint8_t* g_entry;               // GetIfTable's entry, hooked when g_on
static GetIfTable_t g_real;             // entry + 2: the function past the hotpatch jump
static int g_on;
static CRITICAL_SECTION g_cs; static int g_cs_init;
static uint8_t* g_copy; static ULONG g_copy_size; static BOOL g_copy_order; static DWORD g_copy_ret = ~0u;
static volatile LONG g_gen; static HANDLE g_thread;   // the refresher runs while g_gen is still the one it was given
static double g_served, g_direct, g_refreshed;
static uint8_t g_saved[7];             // the 5 spare bytes and the 2 at the entry, as they were

static void refresh(LONG gen) {
    ULONG size = g_copy_size ? g_copy_size : 4096;
    for (int tries = 0; tries < 3; tries++) {
        uint8_t* buf = (uint8_t*)HeapAlloc(GetProcessHeap(), 0, size);
        if (!buf) return;
        ULONG got = size;
        DWORD r = g_real((PMIB_IFTABLE)buf, &got, g_copy_order);
        if (r == ERROR_INSUFFICIENT_BUFFER) { HeapFree(GetProcessHeap(), 0, buf); size = got + 1024; continue; }
        if (r == NO_ERROR) {                                   // (the table's own size: what an exact caller allocates)
            ULONG need = (ULONG)(offsetof(MIB_IFTABLE, table) + ((PMIB_IFTABLE)buf)->dwNumEntries * sizeof(MIB_IFROW));
            if (need <= size) got = need;
        }
        EnterCriticalSection(&g_cs);
        if (g_gen != gen) { LeaveCriticalSection(&g_cs); HeapFree(GetProcessHeap(), 0, buf); return; }   // (turned off meanwhile)
        uint8_t* old = g_copy;
        g_copy = r == NO_ERROR ? buf : NULL; g_copy_size = r == NO_ERROR ? got : 0; g_copy_ret = r;
        LeaveCriticalSection(&g_cs);
        if (old) HeapFree(GetProcessHeap(), 0, old);
        if (r != NO_ERROR) HeapFree(GetProcessHeap(), 0, buf);
        g_refreshed++;
        return;
    }
}
static DWORD WINAPI refresher(void* p) {
    const LONG gen = (LONG)(intptr_t)p;
    while (g_gen == gen) { refresh(gen); for (int i = 0; i < NC_EVERY / 50 && g_gen == gen; i++) Sleep(50); }
    return 0;
}

static DWORD WINAPI nc_GetIfTable(PMIB_IFTABLE table, PULONG size, BOOL order) {
    if (!g_on || !size) return g_real(table, size, order);
    EnterCriticalSection(&g_cs);
    if (g_copy && g_copy_ret == NO_ERROR && order == g_copy_order) {
        DWORD r;
        if (!table || *size < g_copy_size) { *size = g_copy_size; r = ERROR_INSUFFICIENT_BUFFER; }
        else { memcpy(table, g_copy, g_copy_size); *size = g_copy_size; r = NO_ERROR; }
        LeaveCriticalSection(&g_cs);
        g_served++;
        return r;
    }
    LeaveCriticalSection(&g_cs);
    g_direct++;
    if (order != g_copy_order) { g_copy_order = order; }   // (the thread follows the order the game asks for)
    return g_real(table, size, order);
}

int xp_write(void* at, const void* b, int n);   // util.c
#define Write xp_write

// on 1 / off 0. Returns 1 done, 0 when GetIfTable is not there or not hotpatchable (nothing changed).
EXPORT int xiperf_net(int on) {
    if (!g_cs_init) { InitializeCriticalSection(&g_cs); g_cs_init = 1; }
    if (!on) {
        if (!g_on) return 1;
        g_on = 0;
        if (g_entry && g_entry[0] == 0xEB) {               // the entry back first, then the spare bytes
            Write(g_entry, g_saved + 5, 2);
            Write(g_entry - 5, g_saved, 5);
        }
        // the thread stopped: one still inside Windows' call after 2 s ends by itself, changing nothing (its
        // generation is gone), so a new one can start at once; then the copy let go of
        InterlockedIncrement(&g_gen);
        if (g_thread) { WaitForSingleObject(g_thread, 2000); CloseHandle(g_thread); g_thread = NULL; }
        EnterCriticalSection(&g_cs);
        uint8_t* old = g_copy;
        g_copy = NULL; g_copy_size = 0; g_copy_ret = ~0u;
        LeaveCriticalSection(&g_cs);
        if (old) HeapFree(GetProcessHeap(), 0, old);
        return 1;
    }
    if (g_on) return 1;
    HMODULE m = GetModuleHandleA("iphlpapi.dll");
    if (!m) m = LoadLibraryA("iphlpapi.dll");
    uint8_t* e = m ? (uint8_t*)(void*)GetProcAddress(m, "GetIfTable") : NULL;
    if (!e || IsBadReadPtr(e - 5, 7)) return 0;
    int pad = 1;
    for (int i = 1; i <= 5; i++) if (e[-i] != 0xCC && e[-i] != 0x90) pad = 0;
    if (!(e[0] == 0x8B && e[1] == 0xFF) || !pad) return 0;   // (not built for hotpatching: left alone)
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_net, &self);
    g_entry = e;
    g_real = (GetIfTable_t)(void*)(e + 2);
    memcpy(g_saved, e - 5, 7);
    g_copy_order = FALSE;
    g_thread = CreateThread(NULL, 0, refresher, (void*)(intptr_t)InterlockedIncrement(&g_gen), 0, NULL);
    uint8_t j[5] = { 0xE9 };
    int32_t rel = (int32_t)((uint8_t*)nc_GetIfTable - e);   // (from the spare bytes' end, which is the entry)
    memcpy(j + 1, &rel, 4);
    uint8_t s[2] = { 0xEB, 0xF9 };                            // jmp short -7: to the spare bytes
    if (!Write(e - 5, j, 5) || !Write(e, s, 2)) {
        Write(e - 5, g_saved, 5);
        InterlockedIncrement(&g_gen);
        if (g_thread) { CloseHandle(g_thread); g_thread = NULL; }
        return 0;
    }
    g_on = 1;
    return 1;
}
// out[0] on, [1] calls answered from the copy, [2] passed to the real one, [3] refreshes (pass at least 4 doubles)
EXPORT void xiperf_net_stats(double* out) { out[0] = g_on; out[1] = g_served; out[2] = g_direct; out[3] = g_refreshed; }
