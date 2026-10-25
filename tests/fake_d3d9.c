// Test stand-in for d3d9.dll (built as fake\d3d9.dll by build.sh): a thread calling spin() is "inside
// Direct3D" for the stall sampler's lock-holder search.
#include <windows.h>
__declspec(dllexport) void spin(volatile LONG* run) {
    volatile unsigned x = 0;
    while (*run) for (int i = 0; i < 100000; i++) x += i;
}
