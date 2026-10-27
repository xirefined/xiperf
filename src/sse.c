// xiperf: the game's own SSE skinning on AMD CPUs.
//
// FFXiMain skins characters on the CPU: each frame, every visible character's vertices are moved by their bones. It
// has two versions of that: x87 code (0x2f200), and SSE code Square Enix wrote for CPUs with SSE (0x300b0: a
// one-bone path and a two-bone path, through SSE routines at 0x309b0 and 0x30a40). The dispatcher (0x2f1d0) picks
// the SSE one when the game's CPU table says SSE (byte 9) or SSE2 (byte 0xc). That table is filled at start-up by
// 2000s-era detection (0xd400): it reads the SSE bit only for Intel CPUs ("GenuineIntel", or a third vendor); for AMD it
// looks only for 3DNow! (Athlons of the time had no SSE). Byte 0xc is never set. So on any AMD CPU (here a Ryzen 7
// 5800X) the game skins with x87: in Bastok Markets 31% of the game thread's time was in 0x2f200 alone (2.20).
//
// This sets byte 9 (SSE) when the CPU has SSE, as the game's detection does for Intel ones, after it has run (the
// table is filled before addons load). Exactly two places read it (both through 0xd680): the skinning dispatcher and
// another vertex routine of the same kind (0x311a0), each then taking its SSE version. Nothing is patched in the
// game's code; off puts the byte back as it was. Only when the readers' bytes are as in this build.
#include <windows.h>
#include <intrin.h>
#include <stdint.h>
#include <string.h>

#define EXPORT __declspec(dllexport)
#define TABLE_RVA 0x4566e8        // the game's pointer to its CPU table
#define READER_RVA 0xd680         // mov eax,[0x104566e8]; mov al,[eax+9]; ret

static uint8_t* g_flag;           // the table's byte 9 when set by xiperf
static uint8_t g_was;
static int g_on;

static int cpu_has_sse(void) {
    int r[4];
    __cpuid(r, 1);
    return (r[3] >> 25) & 1;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build or no table yet, -1 no SSE.
EXPORT int xiperf_sse(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_flag) *g_flag = g_was;
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    if (!b) return 0;
    const uint8_t* rd = b + READER_RVA;
    // a1 <table ptr address> 8a 40 09 c3, the address being the image's own 0x...4566e8 (relocated with it)
    if (rd[0] != 0xa1 || *(const uint32_t*)(rd + 1) != (uint32_t)(uintptr_t)(b + TABLE_RVA) || rd[5] != 0x8a || rd[6] != 0x40 || rd[7] != 0x09 || rd[8] != 0xc3)
        return 0;
    // the two callers: the skinning dispatcher (0x2f1d3) and the other vertex routine (0x311b8)
    static const uint32_t callers[2] = { 0x2f1d3, 0x311b8 };
    for (int i = 0; i < 2; i++) {
        const uint8_t* c = b + callers[i];
        if (c[0] != 0xE8 || c + 5 + *(const int32_t*)(c + 1) != rd) return 0;
    }
    uint8_t* table = *(uint8_t**)(b + TABLE_RVA);
    if (!table || IsBadWritePtr(table + 9, 1)) return 0;
    if (!cpu_has_sse()) return -1;
    g_flag = table + 9;
    g_was = *g_flag;
    *g_flag = 1;
    g_on = 1;
    return 1;
}
// out[0] on, [1] the byte before xiperf set it (0: the game had not found SSE) (pass at least 2 doubles)
EXPORT void xiperf_sse_stats(double* out) { out[0] = g_on; out[1] = g_was; }
