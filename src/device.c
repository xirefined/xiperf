// xiperf: what the addon used to ask its loader for, found by the DLL itself, so the same DLL serves Ashita and
// Windower (Windower gives its addons no Direct3D device, no high-resolution clock, no memory reads).
//   xiperf_device()           the game's IDirect3DDevice8: the game keeps its graphics object in a global, the device
//                             at +0x0C in it (1595 of the game's device calls read it, 2026-10-05's FFXiMain.dll). The
//                             global is found by the game's own code that reads it (SetTexture(0, NULL) at the end of
//                             a function; a second site if that one moved). NULL before the game has made it, or when
//                             what is there is not a device (its vtable not in a loaded module's code).
//   xiperf_now()              seconds, from the high-resolution counter (the frame clock).
//   xiperf_draw_distance(o)   the game's world and entity draw-distance multipliers (o[0], o[1]; what Ashita's
//                             drawdistance addon writes, 1.0 at start): 1 found, 0 not.
#include <windows.h>
#include <stdint.h>
#include <d3d8.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)

// the device: the suite's shared finder (xi_device, xi_find.h: the graphics object's global found by the game's own
// code that reads it, the device at +0x0C in it, checked to be one)
EXPORT void* xiperf_device(void) { return xi_device(NULL); }
// (for the tests: the global found in an image at base, and the device behind it; holder_out the global's address)
EXPORT void* xiperf_device_at(void* base, void*** holder_out) {
    void** h = xi_device_holder((uint8_t*)base);
    if (holder_out) *holder_out = h;
    return h ? xi_device_at(h) : NULL;
}

EXPORT double xiperf_now(void) {
    static LARGE_INTEGER f;
    LARGE_INTEGER t;
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)f.QuadPart;
}

EXPORT int xiperf_draw_distance(double* out) {
    uint8_t* at = xi_find((uint8_t*)GetModuleHandleA("FFXiMain.dll"), "8b c1 48 74 08 d8 0d");
    if (!at || !out) return 0;
    float* w = *(float**)(at + 0x07);
    float* e = *(float**)(at + 0x0F);
    if (!w || !e || IsBadReadPtr(w, 4) || IsBadReadPtr(e, 4)) return 0;
    out[0] = *w; out[1] = *e;
    return 1;
}
