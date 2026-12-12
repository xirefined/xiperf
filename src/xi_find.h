/* xi_find.h: finding the game's code by its bytes, and the game's Direct3D device. Shared by the suite's DLLs; the master
 * copy is xihdui's (dll/xi_find.h), copied into the others by xihdui's tools/suite.py sync: change it there.
 * Include it in one source file (everything in it is static); <windows.h> before it. docs/PROTOCOL.md describes it.
 *
 *   xi_find(image, pattern)        where a pattern of bytes is in the executable sections of the module at image (its
 *                                  code only: data and resources are not looked through), when it is there exactly
 *                                  once; else NULL. Not there: another build, or not the game. More than once: not sure
 *                                  which, so not taken. The pattern is hex bytes, "?" or "??" for any byte, spaces
 *                                  anywhere between bytes: "8b 44 24 08 e8 ? ? ? ? 85 c0". It may be any length; its
 *                                  first byte must be a fixed one. A malformed pattern finds nothing.
 *   xi_find_in(at, len, pattern)   the same within [at, at + len), exactly once.
 *   xi_device(image)               the game's IDirect3DDevice8: the game keeps its graphics object in a global, the device
 *                                  at +0x0C in it. The global is found by the game's own code that reads it (two known
 *                                  sites, the second if the first moved). NULL before the game has made it, or when what
 *                                  is there is not a device (its vtable's entries not in code). image: FFXiMain.dll
 *                                  (NULL for the loaded one); the global is looked for once per image.
 *
 * Use the byte "?" only for the bytes that change with where the code sits (absolute addresses, calls out of the
 * function): offsets and constants are kept, so a game update that moves the code keeps it found and one that changes
 * it makes the feature that wanted it stay off. */
#ifndef XI_FIND_H
#define XI_FIND_H
#ifndef XI_STATIC
#if defined(__GNUC__)
#define XI_STATIC static __attribute__((unused))   /* (a DLL need not use every one) */
#else
#define XI_STATIC static
#endif
#endif
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* the pattern's length in bytes, or 0 if it is not a pattern */
XI_STATIC int xi_find_len(const char *pat) {
    int n = 0;
    for (const char *p = pat; p && *p; ) {
        if (*p == ' ') { p++; continue; }
        if (*p == '?') { n++; p += p[1] == '?' ? 2 : 1; continue; }
        for (int k = 0; k < 2; k++, p++)
            if (!((*p >= '0' && *p <= '9') || (*p >= 'a' && *p <= 'f') || (*p >= 'A' && *p <= 'F'))) return 0;
        n++;
    }
    return n;
}
/* the pattern as bytes and a mask (1: must match); n its length (xi_find_len) */
XI_STATIC void xi_find_parse(const char *pat, uint8_t *v, uint8_t *m) {
    int n = 0;
    for (const char *p = pat; *p; ) {
        if (*p == ' ') { p++; continue; }
        if (*p == '?') { v[n] = 0; m[n++] = 0; p += p[1] == '?' ? 2 : 1; continue; }
        int h = 0;
        for (int k = 0; k < 2; k++, p++) h = h * 16 + (*p <= '9' ? *p - '0' : (*p | 0x20) - 'a' + 10);
        v[n] = (uint8_t)h; m[n++] = 1;
    }
}
/* how often the pattern is in [at, at + len) (counting stops at 2), and where the first one is */
XI_STATIC int xi_find_count(const uint8_t *at, size_t len, const uint8_t *v, const uint8_t *m, size_t n, uint8_t **first) {
    int c = 0;
    if (len < n) return 0;
    for (const uint8_t *p = at, *end = at + len - n; p <= end && c < 2; p++) {
        p = memchr(p, v[0], (size_t)(end - p) + 1);
        if (!p) break;
        size_t i = 1;
        while (i < n && (!m[i] || p[i] == v[i])) i++;
        if (i == n && !c++) *first = (uint8_t *)p;
    }
    return c;
}
/* the pattern parsed into one block (bytes, then mask), or NULL */
XI_STATIC uint8_t *xi_find_pat(const char *pat, int *n) {
    *n = xi_find_len(pat);
    if (!*n) return NULL;
    uint8_t *b = malloc((size_t)*n * 2);
    if (!b) return NULL;
    xi_find_parse(pat, b, b + *n);
    if (!b[*n]) { free(b); return NULL; }          /* (its first byte must be fixed) */
    return b;
}
XI_STATIC uint8_t *xi_find_in(uint8_t *at, size_t len, const char *pat) {
    int n; uint8_t *f = NULL, *b = at ? xi_find_pat(pat, &n) : NULL;
    if (!b) return NULL;
    int c = xi_find_count(at, len, b, b + n, (size_t)n, &f);
    free(b);
    return c == 1 ? f : NULL;
}
XI_STATIC uint8_t *xi_find(uint8_t *image, const char *pat) {
    if (!image || IsBadReadPtr(image, 0x400) || image[0] != 'M' || image[1] != 'Z') return NULL;
    uint32_t pe = *(const uint32_t *)(image + 0x3c);
    if (pe > 0x300 || memcmp(image + pe, "PE\0\0", 4)) return NULL;
    int n; uint8_t *f = NULL, *g = NULL, *b = xi_find_pat(pat, &n);
    if (!b) return NULL;
    const IMAGE_NT_HEADERS32 *nt = (const IMAGE_NT_HEADERS32 *)(image + pe);
    const IMAGE_SECTION_HEADER *sec = IMAGE_FIRST_SECTION(nt);
    int c = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && c < 2; i++) {
        uint8_t *at = image + sec[i].VirtualAddress;
        size_t len = sec[i].Misc.VirtualSize;
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || !len) continue;
        if (IsBadReadPtr(at, len)) { c = 0; break; }
        c += xi_find_count(at, len, b, b + n, (size_t)n, c ? &g : &f);
    }
    free(b);
    return c == 1 ? f : NULL;
}

/* --- the device ------------------------------------------------------------------------------------------------- */
static const char *const XI_DEVICE_SITES[] = {
    "a1 ? ? ? ? 6a 00 6a 00 8b 40 0c 50 8b 08 ff 91 f4 00 00 00 5e 81 c4 94 00 00 00 c3",
    "a1 ? ? ? ? 6a 00 6a 00 8b 40 0c 50 8b 08 ff 91 f4 00 00 00 83",
};
/* code: what a vtable entry must point into. A loaded module's, or code made at run time: VanaCore's own Direct3D 8
 * (renderer d3d11 or d3d12) gives the game a device whose methods are in no module (VanaCore 0.9.49-0.9.51), and the
 * Windower builds, which have only this finder, found no device there. Executable and committed is the test. */
XI_STATIC int xi_in_code(const void *p) {
    MEMORY_BASIC_INFORMATION mi;
    if (!p || !VirtualQuery(p, &mi, sizeof mi) || mi.State != MEM_COMMIT) return 0;
    return (mi.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}
/* the global holding the graphics object, in the image (the game's code that reads it), or NULL */
XI_STATIC void **xi_device_holder(uint8_t *image) {
    for (int i = 0; i < 2; i++) {
        uint8_t *at = xi_find(image, XI_DEVICE_SITES[i]);
        if (at) return *(void ***)(at + 1);
    }
    return NULL;
}
/* the device behind that global, checked (IDirect3DDevice8's 97 entries readable, the first, one in the middle and the
 * last in code); NULL if none */
XI_STATIC void *xi_device_at(void **holder) {
    if (!holder || IsBadReadPtr(holder, 4)) return NULL;
    uint8_t *gfx = (uint8_t *)*holder;
    if (!gfx || IsBadReadPtr(gfx, 0x10)) return NULL;
    void **dev = *(void ***)(gfx + 0x0C);
    if (!dev || IsBadReadPtr(dev, 4)) return NULL;
    void **vt = (void **)*dev;
    if (!vt || IsBadReadPtr(vt, 97 * sizeof(void *)) || !xi_in_code(vt[0]) || !xi_in_code(vt[61]) || !xi_in_code(vt[96])) return NULL;
    return dev;
}
XI_STATIC void *xi_device(uint8_t *image) {
    static uint8_t *looked; static void **holder;
    if (!image) image = (uint8_t *)GetModuleHandleA("FFXiMain.dll");
    if (image != looked) { looked = image; holder = xi_device_holder(image); }
    return xi_device_at(holder);
}
#endif
