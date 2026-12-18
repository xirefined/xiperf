// xiperf: what a bug report needs to say about the PC and the game, for /xiperf report (the addon adds xiperf's own
// state). No paths or names: only the game's build, Windows' (or Wine's) version, the CPU, and which Direct3D 8 the game
// runs on (Windows' own, or a d3d8.dll in the game's folder, and what that loaded under it).
#include <windows.h>
#include <intrin.h>
#include <stdio.h>
#include <time.h>
#include <string.h>
#include <stdint.h>

#define EXPORT __declspec(dllexport)

static int Add(char* out, int n, int at, const char* fmt, const char* a, const char* b) {
    if (at < 0 || at >= n - 1) return at;
    int w = _snprintf(out + at, n - at, fmt, a, b);
    if (w >= 0 && at + w < n) return at + w;
    out[n - 1] = 0;   // (cut short: _snprintf does not end it)
    return n - 1;
}

uint8_t* xp_find_encoder(uint8_t* b);   // xiperf.c
uint8_t* xp_find_formats(uint8_t* b);
uint8_t* xp_find_glare(uint8_t* b);     // glare.c
void xp_device_module(char* out, int n);
uint8_t* xp_find_vb(uint8_t* b);        // vblock.c
uint8_t* xp_find_sse(uint8_t* b);       // sse.c
uint8_t* xp_find_pads(uint8_t* b);      // padscan.c
uint8_t* xp_find_skin(uint8_t* b);      // skinbuf.c
uint8_t* xp_find_shadows(uint8_t* b);   // shadows.c
uint8_t* xp_find_loginwait(uint8_t* b); // loginwait.c

// Whether each fix finds its code in the image at base (NULL: the game's FFXiMain.dll), without changing anything: a
// line a fix ("glare: found at 0x6c8e5", or "glare: not found"), into out (n bytes, ended by 0). Returns how many
// were found (of 9). For checking a new game build (test.exe <image> <dll> <address> check): only on code xiperf has
// not patched (a fix that is on has changed the code it looks for).
EXPORT int xiperf_sites(void* base, char* out, int n) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    static const char* names[9] = { "encoder and bump maps", "no compression", "glare", "model buffers", "sse skinning", "gamepad search", "skinned vertices", "character shadows", "login wait" };
    uint8_t* (*const find[9])(uint8_t*) = { xp_find_encoder, xp_find_formats, xp_find_glare, xp_find_vb, xp_find_sse, xp_find_pads, xp_find_skin, xp_find_shadows, xp_find_loginwait };
    int at = 0, found = 0;
    if (out && n > 0) out[0] = 0;
    for (int i = 0; i < 9; i++) {
        uint8_t* p = b ? find[i](b) : NULL;
        char where[32] = "not found";
        if (p) { _snprintf(where, sizeof where, "found at 0x%lx", (unsigned long)(p - b)); found++; }
        if (out) at = Add(out, n, at, "%s: %s\n", names[i], where);
    }
    return found;
}

// Writes lines ("game: ...", "windows: ...", "cpu: ...", "d3d8: ...") into out (n bytes, ended by 0). Returns the length.
EXPORT int xiperf_env(char* out, int n) {
    if (!out || n < 2) return 0;
    char buf[160];
    int at = 0;
    out[0] = 0;
    // the game: its image's link time and size (the same for everyone on one build)
    const BYTE* b = (const BYTE*)GetModuleHandleA("FFXiMain.dll");
    if (b) {
        const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew);
        time_t t = nt->FileHeader.TimeDateStamp;
        struct tm* g = gmtime(&t);
        char when[32] = "?";
        if (g) strftime(when, sizeof when, "%Y-%m-%d %H:%M", g);
        _snprintf(buf, sizeof buf, "linked %s UTC, image 0x%lx bytes", when, (unsigned long)nt->OptionalHeader.SizeOfImage);
        at = Add(out, n, at, "game: FFXiMain.dll %s%s\n", buf, "");
    } else at = Add(out, n, at, "game: FFXiMain.dll not loaded%s%s\n", "", "");
    // Windows (RtlGetVersion: GetVersionEx says 6.2 to programs without a manifest), and Wine when it is Wine
    HMODULE nd = GetModuleHandleA("ntdll.dll");
    typedef LONG(WINAPI* RtlGetVersionFn)(OSVERSIONINFOW*);
    typedef const char*(__cdecl* WineVersionFn)(void);
    RtlGetVersionFn rgv = nd ? (RtlGetVersionFn)(void*)GetProcAddress(nd, "RtlGetVersion") : NULL;
    WineVersionFn wine = nd ? (WineVersionFn)(void*)GetProcAddress(nd, "wine_get_version") : NULL;
    OSVERSIONINFOW v = { sizeof v };
    if (rgv && rgv(&v) == 0) _snprintf(buf, sizeof buf, "%lu.%lu build %lu", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    else strcpy(buf, "?");
    at = Add(out, n, at, "windows: %s%s\n", buf, "");
    if (wine) at = Add(out, n, at, "wine: %s%s\n", wine(), "");
    // the CPU's brand string
    int r[4];
    char brand[49] = { 0 };
    __cpuid(r, 0x80000000);
    if ((unsigned)r[0] >= 0x80000004) {
        for (int i = 0; i < 3; i++) { __cpuid(r, 0x80000002 + i); memcpy(brand + 16 * i, r, 16); }
        char* s = brand;
        while (*s == ' ') s++;
        for (size_t e = strlen(s); e && s[e - 1] == ' '; e--) s[e - 1] = 0;
        at = Add(out, n, at, "cpu: %s%s\n", s, "");
    }
    // Direct3D 8: where the d3d8.dll in use is (Windows' own folder or not), and what it loaded under it
    HMODULE d8 = GetModuleHandleA("d3d8.dll");
    char path[MAX_PATH] = "", sys[MAX_PATH] = "";
    if (d8) GetModuleFileNameA(d8, path, MAX_PATH);
    GetSystemDirectoryA(sys, MAX_PATH);
    size_t sl = strlen(sys);
    int windows = d8 && sl && !_strnicmp(path, sys, sl) && (path[sl] == '\\' || path[sl] == '/');
    // (under Wine, its own d3d8 is in its system32 too, as "Windows' own")
    _snprintf(buf, sizeof buf, "%s%s%s%s%s%s", !d8 ? "not loaded" : windows ? "Windows' own" : "a replacement (not in Windows' folder)",
              GetModuleHandleA("d3d9.dll") ? "; d3d9" : "", GetModuleHandleA("d3d11.dll") ? "; d3d11" : "",
              GetModuleHandleA("d3d12.dll") ? "; d3d12" : "", GetModuleHandleA("vulkan-1.dll") ? "; vulkan" : "",
              GetModuleHandleA("dxgi.dll") ? "; dxgi" : "");
    at = Add(out, n, at, "d3d8: %s%s\n", buf, "");
    // the module the game's device lives in (a file name: d3d8.dll, or a renderer's own, where the glare fix stays out)
    char dm[MAX_PATH];
    xp_device_module(dm, sizeof dm);
    at = Add(out, n, at, "device: %s%s\n", dm[0] ? dm : "not made yet", "");
    return at;
}
