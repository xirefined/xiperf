// Test stand-in for Ashita.dll (built as fake\Ashita.dll by build.sh): the game's Direct3D calls go through Ashita's
// device, which passes them on to the real one, so the game's CreateTexture reaches xiperf's hook from inside
// Ashita.dll, under frames of Ashita's own; and Ashita makes textures of its own (fonts) through the real device.
#include <windows.h>
#include <d3d8.h>
#include <string.h>

static volatile char g_sink;
static __attribute__((noinline)) HRESULT pass_on(IDirect3DDevice8* dev, UINT w, UINT h, UINT lv, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture8** out) {
    volatile char big[3000];   // a large frame between the game's call and the hook, as Ashita's are
    memset((char*)big, 0x5a, sizeof big);
    g_sink = big[100];
    return IDirect3DDevice8_CreateTexture(dev, w, h, lv, usage, fmt, pool, out);
}
// as the game's call goes: into Ashita's device (its arguments as the game gave them), then the real device
__declspec(dllexport) HRESULT __stdcall proxy_create(IDirect3DDevice8* dev, UINT w, UINT h, UINT lv, DWORD usage, D3DFORMAT fmt, D3DPOOL pool, IDirect3DTexture8** out) {
    HRESULT hr = pass_on(dev, w, h, lv, usage, fmt, pool, out);
    g_sink++;
    return hr;
}
// a texture of Ashita's own (a font's), made through the real device from Ashita's code
__declspec(dllexport) HRESULT __stdcall own_create(IDirect3DDevice8* dev, IDirect3DTexture8** out) {
    return IDirect3DDevice8_CreateTexture(dev, 128, 128, 6, 0, D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, out);
}
