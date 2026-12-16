// A stand-in for a loader's plugin, for tests/test_x87.c: as it is loaded (before LoadLibrary returns) it looks at the
// start of a function of the game's, as a plugin searching by a pattern does; and it carries a pattern as text, which
// covers the start of another, and one as the bytes themselves, which covers the start of a third.
#include <windows.h>
#include <stdint.h>

__declspec(dllexport) uint8_t seen[5];                // the function's first bytes as this DLL saw them
// (the quaternion product, FFXiMain 2026-10-05 0x32b50, as tests/test_x87.c fills it in; kept in this DLL's data)
__declspec(dllexport) volatile char pattern[160] = FAKE_PATTERN;

// (the ground lookup's, 0x16c890, its size left open as a plugin would: a mask says which bytes count)
__declspec(dllexport) volatile unsigned char raw[16] = { 0xD0, 0x00, 0x00, 0x00, 0x53, 0x55, 0x56, 0x57, 0x8B };

// what a patch in the game's code calls, as Ashita's Nameplate has the game's functions call its own: the two instructions the
// patch took the place of (in a matrix by a matrix: lea esi,[esp+0Ch]; lea edi,[esp+1Ch])
__declspec(dllexport) __attribute__((naked)) void callee(void) { __asm__("leal 0x10(%esp), %esi\n\tleal 0x20(%esp), %edi\n\tret"); }
// pages the test takes the access to away from while they are read, text in them
__declspec(dllexport) volatile char pages[16 * 4096] = "8B 0D ?? ?? ?? ?? 12 34 56";

BOOL WINAPI DllMain(HINSTANCE inst, DWORD why, LPVOID p) {
    (void)inst; (void)p;
    if (why == DLL_PROCESS_ATTACH) {
        char at[16];
        if (GetEnvironmentVariableA("XIPERF_FAKE_LOOK", at, sizeof at)) {
            const uint8_t* f = 0;
            for (const char* c = at; *c; c++) f = (const uint8_t*)((uintptr_t)f * 16 + (*c <= '9' ? *c - '0' : (*c | 32) - 'a' + 10));
            for (int i = 0; i < 5; i++) seen[i] = f[i];
        }
    }
    return TRUE;
}
