// xiperf: helpers the other files share.
//   xp_write(at, bytes, n)     n bytes written over code or a vtable entry (made writable for the write, then put
//                              back as it was; the instruction cache flushed). 1 done, 0 not writable.
//   xp_unpatch(at, orig, mine, n)   n bytes put back to orig, only while they are still mine (what xiperf wrote):
//                              another tool's patch made over the site since is left as it is. 1 put back, 0 not.
//   xp_looks_like_return(v)    v (a value on a stack) points just past a call instruction: a return address. The
//                              7 bytes before it must be readable (checked).
// (Finding the game's code is the suite's shared xi_find.h.)
#include <windows.h>
#include <stdint.h>
#include <string.h>

// (how often xiperf has written over code or a vtable: x87.c reads the game's code again after a fix is switched)
static unsigned g_writes;
unsigned xp_code_writes(void) { return g_writes; }

int xp_write(void* at, const void* b, int n) {
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(at, b, n);
    g_writes++;
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return 1;
}

int xp_unpatch(void* at, const void* orig, const void* mine, int n) {
    if (memcmp(at, mine, n) != 0) return 0;
    return xp_write(at, orig, n);
}

// 1 when Windows is Wine
__declspec(dllexport) int xiperf_wine(void) { return GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != NULL; }

// 1 while VanaCore is loaded in the game (its core DLL): it changes the game's code in places xiperf looks too
__declspec(dllexport) int xiperf_vanacore(void) { return GetModuleHandleA("VanaCore.Core.dll") != NULL; }

int xp_looks_like_return(uint32_t v) {
    // (asked of the same places again and again, by the stall log and the profile for every value on a stack: kept. The 7
    // bytes are copied by the system, as the DLL they are in may be unloading on another thread)
    static volatile uint32_t yes[1024], no[1024];
    const unsigned h = (v ^ v >> 10) & 1023;
    uint8_t b[7]; const uint8_t* c = b + 7; SIZE_T got = 0;
    if (v < 0x10000) return 0;
    if (yes[h] == v) return 1;
    if (no[h] == v) return 0;
    if (!ReadProcessMemory(GetCurrentProcess(), (const void*)(uintptr_t)(v - 7), b, 7, &got) || got != 7) return 0;
    int r = c[-5] == 0xE8                                    // call rel32
        || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10)        // call [mem] / [reg+disp32] (6 bytes, e.g. FF 15)
        || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10)        // call [reg+disp8] (3 bytes)
        || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10)        // call reg / [reg] (2 bytes)
        || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10);       // call [reg+index*s+disp32] (7 bytes)
    *(r ? &yes[h] : &no[h]) = v;
    return r;
}
