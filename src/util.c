// xiperf: helpers the other files share.
//   xi_write(at, bytes, n)     n bytes written over code or a vtable entry (made writable for the write, then put
//                              back as it was; the instruction cache flushed). 1 done, 0 not writable.
//   xi_looks_like_return(v)    v (a value on a stack) points just past a call instruction: a return address. The
//                              7 bytes before it must be readable (checked).
#include <windows.h>
#include <stdint.h>
#include <string.h>

int xi_write(void* at, const void* b, int n) {
    DWORD old;
    if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) return 0;
    memcpy(at, b, n);
    VirtualProtect(at, n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, n);
    return 1;
}

int xi_looks_like_return(uint32_t v) {
    const uint8_t* c = (const uint8_t*)(uintptr_t)v;
    if (v < 0x10000 || IsBadReadPtr(c - 7, 7)) return 0;
    return c[-5] == 0xE8                                    // call rel32
        || (c[-6] == 0xFF && (c[-5] & 0x38) == 0x10)        // call [mem] / [reg+disp32] (6 bytes, e.g. FF 15)
        || (c[-3] == 0xFF && (c[-2] & 0x38) == 0x10)        // call [reg+disp8] (3 bytes)
        || (c[-2] == 0xFF && (c[-1] & 0x38) == 0x10)        // call reg / [reg] (2 bytes)
        || (c[-7] == 0xFF && (c[-6] & 0x38) == 0x10);       // call [reg+index*s+disp32] (7 bytes)
}
