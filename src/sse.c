// xiperf: the game's own SSE skinning on AMD CPUs.
//
// FFXiMain skins characters on the CPU: each frame, every visible character's vertices are moved by their bones. It
// has two versions of that: x87 code (0x2f200), and SSE code Square Enix wrote for CPUs with SSE (0x300b0: a
// one-bone path and a two-bone path, through SSE routines at 0x309b0 and 0x30a40). The dispatcher (0x2f1d0) picks
// the SSE one when the game's CPU table says SSE (byte 9) or SSE2 (byte 0xc). That table is filled at start-up by
// 2000s-era detection (0xd400): it reads the SSE bit only for Intel CPUs ("GenuineIntel", or a third vendor); for AMD it
// looks only for 3DNow! (Athlons of the time had no SSE). Byte 0xc is never set. So on any AMD CPU (a Ryzen, say)
// the game skins with x87: in Bastok Markets 31% of the game thread's time was in 0x2f200 alone (2.20).
//
// This sets byte 9 (SSE) when the CPU has SSE, as the game's detection does for Intel ones, after it has run (the
// table is filled before addons load). Exactly two places read it (both through 0xd680): the skinning dispatcher and
// another vertex routine of the same kind (0x311a0), each then taking its SSE version. Nothing is patched in the
// game's code; off puts the byte back as it was. The reader is found by its bytes (0xd680 in FFXiMain.dll 2026-10-05),
// the table through the address in it; only when exactly two calls in the game's code go to it.
#include <windows.h>
#include <intrin.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)
// the reader: mov eax,[the game's pointer to its CPU table]; mov al,[eax+9]; ret
static const char* kReader = "a1 ? ? ? ? 8a 40 09 c3";

// how many call rel32 in the image's code go to fn (counting stops at 3)
static int CallsTo(uint8_t* b, const uint8_t* fn) {
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(b + *(const uint32_t*)(b + 0x3c));
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    int c = 0;
    for (int i = 0; i < nt->FileHeader.NumberOfSections && c < 3; i++) {
        if (!(sec[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || sec[i].Misc.VirtualSize < 5) continue;
        const uint8_t* p = b + sec[i].VirtualAddress, *end = p + sec[i].Misc.VirtualSize - 5;
        for (; p <= end && c < 3; p++) if (*p == 0xE8 && p + 5 + *(const int32_t*)(p + 1) == fn) c++;
    }
    return c;
}

static uint8_t* g_flag;           // the table's byte 9 when set by xiperf
static uint8_t g_was;
static int g_on;

static int cpu_has_sse(void) {
    int r[4];
    __cpuid(r, 1);
    return (r[3] >> 25) & 1;
}

// the reader, when found and exactly two calls go to it (in 2026-10-05: the skinning dispatcher, 0x2f1d3, and the
// other vertex routine, 0x311b8); else NULL (also used by report.c)
uint8_t* xp_find_sse(uint8_t* b) {
    uint8_t* rd = xi_find(b, kReader);
    return rd && CallsTo(b, rd) == 2 ? rd : NULL;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build, -1 no SSE, -2 the table not made yet
// (the reader found, the game's pointer to its table still 0: a loader that runs addons before the game fills it; the
// addon tries again later).
EXPORT int xiperf_sse(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_flag && *g_flag == 1) *g_flag = g_was;   // (only while it is still xiperf's 1)
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    if (!b) return 0;
    const uint8_t* rd = xp_find_sse(b);
    if (!rd) return 0;
    uint8_t* const* tp = *(uint8_t* const* const*)(rd + 1);   // (an address in the image: relocated with it)
    if (IsBadReadPtr(tp, 4)) return 0;
    uint8_t* table = *tp;
    if (!table) return -2;
    if (IsBadWritePtr(table + 9, 1)) return 0;
    if (!cpu_has_sse()) return -1;
    g_flag = table + 9;
    g_was = *g_flag;
    *g_flag = 1;
    g_on = 1;
    return 1;
}
// out[0] on, [1] the byte before xiperf set it (0: the game had not found SSE) (pass at least 2 doubles)
EXPORT void xiperf_sse_stats(double* out) { out[0] = g_on; out[1] = g_was; }
