// xiperf: helpers the other files share.
//   xi_write(at, bytes, n)     n bytes written over code or a vtable entry (made writable for the write, then put
//                              back as it was; the instruction cache flushed). 1 done, 0 not writable.
//   xi_looks_like_return(v)    v (a value on a stack) points just past a call instruction: a return address. The
//                              7 bytes before it must be readable (checked).
//   xi_find(b, pattern)        where a pattern of bytes is in the code of the image at b (its executable sections),
//                              when it is there exactly once; else NULL (not there: another build, or not the game;
//                              more than once: not sure which). The pattern is hex bytes, "?" for any byte:
//                              "8b 44 24 08 e8 ? ? ? ? 85 c0". Each fix finds its code this way rather than at a fixed
//                              address, so it still finds it when a game update moves it; the bytes that change with
//                              the code's place (addresses, calls out of the function) are "?".
//   xi_find_in(at, n, pattern) the same within [at, at + n).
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

// the pattern as bytes and a mask (1: must match); its length, or 0 if it is not a pattern
static int Parse(const char* pat, uint8_t* v, uint8_t* m, int max) {
    int n = 0;
    for (const char* p = pat; *p;) {
        if (*p == ' ') { p++; continue; }
        if (n == max) return 0;
        if (*p == '?') { v[n] = 0; m[n++] = 0; p += p[1] == '?' ? 2 : 1; continue; }
        int h = 0;
        for (int k = 0; k < 2; k++, p++) {
            char c = *p;
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) return 0;
            h = h * 16 + d;
        }
        v[n] = (uint8_t)h; m[n++] = 1;
    }
    return n;
}

// how often the pattern is in [at, at + len) (counting stops at 2), and where the first one is
static int Count(uint8_t* at, size_t len, const uint8_t* v, const uint8_t* m, int n, uint8_t** first) {
    int c = 0;
    if (len < (size_t)n) return 0;
    for (uint8_t* p = at, *end = at + len - n; p <= end && c < 2; p++) {
        p = memchr(p, v[0], end - p + 1);
        if (!p) break;
        int i = 1;
        while (i < n && (!m[i] || p[i] == v[i])) i++;
        if (i == n && !c++) *first = p;
    }
    return c;
}

uint8_t* xi_find_in(uint8_t* at, size_t len, const char* pat) {
    uint8_t v[256], m[256], *f = NULL;
    int n = Parse(pat, v, m, 256);
    if (!n || !m[0] || !at) return NULL;
    return Count(at, len, v, m, n, &f) == 1 ? f : NULL;
}

uint8_t* xi_find(uint8_t* b, const char* pat) {
    uint8_t v[256], m[256], *f = NULL, *g;
    int n = Parse(pat, v, m, 256), c = 0;
    if (!n || !m[0] || !b || IsBadReadPtr(b, 0x400) || b[0] != 'M' || b[1] != 'Z') return NULL;
    uint32_t pe = *(const uint32_t*)(b + 0x3c);
    if (pe > 0x300 || memcmp(b + pe, "PE\0\0", 4)) return NULL;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(b + pe);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections && c < 2; i++) {
        uint8_t* at = b + sec[i].VirtualAddress;
        size_t len = sec[i].Misc.VirtualSize;
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || !len) continue;
        if (IsBadReadPtr(at, len)) return NULL;
        c += Count(at, len, v, m, n, c ? &g : &f);
    }
    return c == 1 ? f : NULL;
}
