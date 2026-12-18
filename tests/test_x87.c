// The x87 conversion (src/x87.c) beside the loaders: test_x87 image.bin xiperf.dll fake_plugin.dll fake_gaps.dll [load address]
// On an unpacked game image (tools/unpack.py), with xiperf's fixes in: what is converted into use, and each thing a
// loader, a plugin, an addon or another tool does to the game's code, or looks for in it, while it is.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/xi_find.h"

// the game's functions used here, each by its first bytes (the first place they are: the maths ones are there twice)
enum { PRODUCT, PRODUCT2, THROUGH, TO_MATRIX, QUATS, BLEND, SHADOWS, SHADOWS2, GROUND, POSE, AFFINE, SKY, NFN };
static const char* const PAT[NFN] = {
    "83 ec 40 33 d2 53 8b 5c 24 48",                        // a matrix by a matrix (0x27d10 in FFXiMain.dll 2026-12-03)
    "83 ec 40 8b 54 24 44 8d 41 20",                        // the same, the other way round (0x27e90)
    "8b 44 24 08 8b 4c 24 0c 8b 54 24 04 d9 40 20 d8 49 08",   // a point through a matrix (0x183620): cdecl, out, matrix, point
    "d9 41 0c d9 41 08 d9 41 04 d9 01 d9 c0 d8 c9 d9 c2",   // a quaternion to a matrix (0x32da0)
    "83 ec 1c 56 8b f1 8d 4c 24 10",                        // a quaternion by a quaternion (0x32b50)
    "d9 44 24 0c d8 1d ? ? ? ? 83 ec 20",                   // two quaternions blended (0x33220)
    "81 ec 28 01 00 00 d9 84 24 30",                        // the round shadows (0x1866a0)
    "81 ec 18 01 00 00 d9 84 24 28", "81 ec d0 00 00 00 53 55 56 57", "83 ec 24 8b 4c 24 2c 53 56 57",   // (0x187360, 0x16c890, 0x16da50)
    "83 ec 60 53 56 8b 74 24 6c 57 8b 7c 24 74 33 c9 d9 06", "83 ec 10 56 57 8b f9 8b 54 24" };          // (0x183270, 0x6ee00)
static unsigned at[NFN];                                    // (offsets in the image)

static int fails;
#define CHECK(ok, ...) do { int k_ = !!(ok); printf("%s ", k_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); if (!k_) fails++; } while (0)

typedef int (*Sw)(void*, int);
static uint8_t* base; static uint8_t* was; static size_t textLen;
static HMODULE m;
static int (*x87)(void*, void*, int); static void (*frame)(void); static void (*stats)(double*); static int (*is)(unsigned);
static int (*addon)(const char*); static void (*addons)(const wchar_t*); static void (*quiet)(unsigned); static unsigned (*game_code)(unsigned);
static Sw glare, vb, skin, shadows, pads, login, plain; static int (*install)(void*); static int (*uninstall)(void);
static wchar_t dir[MAX_PATH];

static void* get(HMODULE d, const char* n) { void* p = (void*)GetProcAddress(d, n); if (!p) { printf("FAIL no export %s\n", n); exit(1); } return p; }
static void take(HMODULE d) {
    m = d;
    x87 = get(d, "xiperf_x87"); frame = get(d, "xiperf_x87_frame"); stats = get(d, "xiperf_x87_stats"); is = get(d, "xiperf_x87_is");
    addon = get(d, "xiperf_x87_addon"); addons = get(d, "xiperf_x87_addons"); quiet = get(d, "xiperf_x87_quiet"); game_code = get(d, "xiperf_x87_game");
    glare = get(d, "xiperf_glare"); vb = get(d, "xiperf_vb"); skin = get(d, "xiperf_skin"); shadows = get(d, "xiperf_shadows"); pads = get(d, "xiperf_pads"); login = get(d, "xiperf_loginwait");
    plain = get(d, "xiperf_uncompressed"); install = get(d, "xiperf_install"); uninstall = get(d, "xiperf_uninstall");
    addons(dir); quiet(300);
}
static void fixes(int on) {
    if (on) install(base); else uninstall();
    plain(base, on); glare(base, on); vb(base, on); skin(base, on); shadows(base, on); pads(base, on); login(base, on);
}
static void cw(unsigned short w) { __asm__ volatile("fninit\n\tfldcw %0" : : "m"(w)); }
static int state(void) { double d[16]; stats(d); return (int)d[1]; }
static double stat(int i) { double d[16]; stats(d); return d[i]; }
// frames made until the state is s, or ms have passed: whether it is
static int until(int s, DWORD ms) { DWORD t = GetTickCount(); do { frame(); if (state() == s) return 1; Sleep(2); } while (GetTickCount() - t < ms); return 0; }
static void frames(DWORD ms) { DWORD t = GetTickCount(); do { frame(); Sleep(2); } while (GetTickCount() - t < ms); }
static int as_it_was(void) { return !memcmp(base + 0x1000, was, textLen); }
static void write_code(uint8_t* at, const void* b, int n) { DWORD o; VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &o); memcpy(at, b, n); FlushInstructionCache(GetCurrentProcess(), at, n); }
static void write_lua(const wchar_t* name, const char* text) {
    wchar_t p[MAX_PATH]; _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, name); CreateDirectoryW(p, NULL);
    _snwprintf(p, MAX_PATH, L"%ls\\%ls\\%ls.lua", dir, name, name);
    FILE* f = _wfopen(p, L"wb"); if (f) { fputs(text, f); fclose(f); }
}
// a point through a matrix (0x183620: cdecl, out, matrix, point), the result's bits
typedef void(__cdecl* Point_t)(float*, const float*, const float*);
static const float mat[16] = { 0.7f, 0.1f, -0.3f, 0, 0.2f, 1.3f, 0.6f, 0, -0.4f, 0.5f, 0.9f, 0, 3, 5, 7, 1 };
static float pt[4] = { 1.1f, 2.3f, 3.7f, 1 };
static void point(uint32_t* r) { float o[4] = { 0 }; cw(0x7F); ((Point_t)(base + at[THROUGH]))(o, mat, pt); memcpy(r, o, 12); }
static DWORD WINAPI other_thread(LPVOID p) { float o[4] = { 0 }; cw(0x27F); ((Point_t)(base + at[THROUGH]))(o, mat, pt); memcpy(p, o, 12); return 0; }

// a plugin loaded and freed over and over on a thread of its own: how often, and how often it saw a jump of xiperf's
static volatile LONG g_stop, g_loads, g_saw; static char g_again[MAX_PATH];
static DWORD WINAPI loads(LPVOID p) {
    (void)p;
    for (int k = 0; !g_stop; k++) {
        HMODULE h = LoadLibraryA(g_again);
        DWORD t = GetTickCount(), hold = k % 7 ? (DWORD)rand() % 40 : 130, o;
        if (h) {
            g_loads++; g_saw += memcmp(GetProcAddress(h, "seen"), was + at[BLEND] - 0x1000, 5) != 0;
            uint8_t* p = (uint8_t*)(((uintptr_t)GetProcAddress(h, "pages") + 4095) & ~(uintptr_t)4095);
            while (GetTickCount() - t < hold) {       // (pages that can be read one moment and not the next)
                VirtualProtect(p, 8 * 4096, PAGE_NOACCESS, &o); for (volatile int i = 0; i < 2000; i++) {}
                VirtualProtect(p, 8 * 4096, PAGE_READWRITE, &o); for (volatile int i = 0; i < 2000; i++) {}
            }
            FreeLibrary(h);
        }
        Sleep(hold / 2);
    }
    return 0;
}

static int relocate(void) {
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    uint32_t d = (uint32_t)(uintptr_t)base - nt->OptionalHeader.ImageBase; int n = 0;
    IMAGE_DATA_DIRECTORY r = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_BASERELOC];
    if (!d) return 0;
    uint32_t from = r.VirtualAddress, end = from + r.Size; IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++) if (!memcmp(s[i].Name, ".reloc", 6)) from = s[i].VirtualAddress;   // (the packer's own table is the directory's)
    while (from < end) {
        IMAGE_BASE_RELOCATION* b = (IMAGE_BASE_RELOCATION*)(base + from); uint16_t* e = (uint16_t*)(b + 1);
        if (!b->SizeOfBlock) break;
        for (unsigned i = 0; i < (b->SizeOfBlock - 8) / 2; i++) if (e[i] >> 12 == 3) { *(uint32_t*)(base + b->VirtualAddress + (e[i] & 0xFFF)) += d; n++; }
        from += b->SizeOfBlock;
    }
    return n;
}

// (The DLLs copied for a test have the process's number in their names: build.sh runs two of these at once.)
// A plugin that puts calls of its own into the game's functions and takes them out as it goes (Ashita's Nameplate, which crashed the
// game on a Mac when it was unloaded, 2026-12-15); a hook into memory already freed; a DLL with gaps between its sections. In a
// fresh DLL of xiperf's, before anything else.
static void patches(const char* dll, const char* plugin, const char* gaps) {
    char name[MAX_PATH]; uint8_t patch[8] = { 0xBE, 0, 0, 0, 0, 0xFF, 0xD6, 0x90 }, *e = base + at[PRODUCT] + 12, hook[5] = { 0xE9 };   // mov esi, callee; call esi; nop
    strcpy(name, dll); wsprintfA(strrchr(name, '\\') ? strrchr(name, '\\') + 1 : name, "test_x87_patches_%lu.dll", GetCurrentProcessId()); CopyFileA(dll, name, FALSE);
    HMODULE x = LoadLibraryA(name), p = LoadLibraryA(plugin), g = LoadLibraryA(gaps);
    if (!x || !p || !g) { printf("FAIL cannot load %s, %s or %s\n", name, plugin, gaps); fails++; return; }
    take(x);
    void* callee = get(p, "callee"); memcpy(patch + 1, &callee, 4);
    write_code(e, patch, 8);
    uint8_t *gone = (uint8_t*)VirtualAlloc(NULL, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE), *h = base + at[AFFINE];
    int32_t rel = (int32_t)(gone - (h + 5)); memcpy(hook + 1, &rel, 4); write_code(h, hook, 5); VirtualFree(gone, 0, MEM_RELEASE);
    cw(0x7F);
    CHECK(x87(NULL, base, 1) == 1 && until(3, 20000) && is(at[PRODUCT2]) == 1, "in use with a plugin's patches in the game (%.0f functions)", stat(2));
    CHECK(is(at[PRODUCT]) == 0, "a function a plugin made call into itself is left as it is (%d)", is(at[PRODUCT]));
    CHECK(is(at[AFFINE]) == 0, "one hooked into memory that is gone too (%d)", is(at[AFFINE]));
    CHECK(is(at[SKY]) == 2, "a pattern read past the gaps in a DLL (%d)", is(at[SKY]));
    write_code(e, was + at[PRODUCT] + 12 - 0x1000, 8);   // (the plugin's way out: its patch, then itself)
    FreeLibrary(p);
    CHECK(GetModuleHandleA(plugin) == NULL && stat(2) == 0, "the plugin unloaded: the game's own code is back before it is gone (%.0f functions left)", stat(2));
    CHECK(until(3, 8000) && is(at[PRODUCT2]) == 1, "and the copies in use again later");
    x87(NULL, NULL, 0);
    write_code(h, was + at[AFFINE] - 0x1000, 5);
    ((void (*)(void))get(m, "xiperf_unload_now"))();
    CHECK(as_it_was(), "out: the game's code as it was");
    FreeLibrary(g);
}

int main(int argc, char** argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc < 5) return 2;
    unsigned long want = argc > 5 ? strtoul(argv[5], NULL, 16) : 0x10000000;
    FILE* f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open %s\n", argv[1]); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    base = (uint8_t*)VirtualAlloc((void*)want, n, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE);
    if (base != (uint8_t*)want) { printf("could not map at 0x%08lx\n", want); return 2; }
    fread(base, 1, n, f); fclose(f); relocate();
    textLen = ((IMAGE_NT_HEADERS32*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew))->OptionalHeader.SizeOfCode;
    was = malloc(textLen); memcpy(was, base + 0x1000, textLen);
    for (int i = 0; i < NFN; i++) {
        int len; uint8_t *b = xi_find_pat(PAT[i], &len), *first = NULL;
        xi_find_count(base + 0x1000, textLen, b, b + len, (size_t)len, &first);
        // (its first place in the code is the same function with the arguments taken off by it: the other one is meant)
        if (i == THROUGH && first) { uint8_t* from = first + 1; first = NULL; xi_find_count(from, (size_t)(base + 0x1000 + textLen - from), b, b + len, (size_t)len, &first); }
        free(b);
        if (!first) { printf("FAIL function %d not found in this build\n1 failed\n", i); return 1; }
        at[i] = (unsigned)(first - base);
    }
    GetTempPathW(MAX_PATH, dir); wcscat(dir, L"xiperf_x87_test"); wsprintfW(dir + wcslen(dir), L"%lu", GetCurrentProcessId());
    CreateDirectoryW(dir, NULL); wcscat(dir, L"\\addons"); CreateDirectoryW(dir, NULL);
    patches(argv[2], argv[3], argv[4]);
    // an addon's pattern that covers the start of the matrix product 0x27d10, in Ashita's form, with the next one's
    // start (0x27e90) as a C string with spaces: both with an address in it left open
    write_lua(L"one", "local p = ashita.memory.find('FFXiMain.dll', 0, '83EC4033D2538B5C24??56578D7424', 0, 0);\nlocal q = \"83 ec 40 8b 54 24 ? 8d 41 20 53 56 57 8d\"\n");

    HMODULE first = LoadLibraryA(argv[2]);
    if (!first) { printf("cannot load %s\n", argv[2]); return 2; }
    take(first); cw(0x7F);
    uint32_t r0[3], r1[3], t0[3], t1[3]; HANDLE th; int k, on;

    // ---- on and off
    for (k = 0; k < 1000; k++) {     // (a point whose result shows which precision it was worked out in)
        pt[0] += 0.37f; pt[1] -= 0.11f;
        point(r0); th = CreateThread(NULL, 0, other_thread, t0, 0, NULL); WaitForSingleObject(th, INFINITE); CloseHandle(th);
        if (memcmp(r0, t0, 12)) break;
    }
    CHECK(k < 1000, "the game's own function on two threads, their FPUs in two precisions: two results");
    fixes(1);
    uint8_t* with = malloc(textLen); memcpy(with, base + 0x1000, textLen);
    CHECK(x87(NULL, base, 1) == 1 && state() == 1, "asked for: it waits for a quiet moment first");
    CHECK(!memcmp(with, base + 0x1000, textLen), "nothing changed meanwhile");
    CHECK(until(3, 20000), "in use after it (%.0f functions, %.0f patterns read, made in %.0f ms)", stat(2), stat(7), stat(10));
    for (on = 0, k = THROUGH; k < NFN; k++) on += is(at[k]) == 1;
    CHECK(on == 10 && stat(2) > 1200, "the functions a Mac spends its time in are converted, xiperf's fixes in (%d of 10; %.0f in all)", on, stat(2));
    point(r1); CHECK(!memcmp(r0, r1, 12) && base[at[THROUGH]] == 0xE9, "a converted function gives the game's result");
    th = CreateThread(NULL, 0, other_thread, t1, 0, NULL); WaitForSingleObject(th, INFINITE); CloseHandle(th);
    CHECK(!memcmp(t0, t1, 12), "called on another thread, whose FPU is in another precision: its own result");
    {
        uint32_t copy = (uint32_t)(uintptr_t)(base + at[THROUGH] + 5) + *(uint32_t*)(base + at[THROUGH] + 1);
        CHECK(game_code(copy) == (uint32_t)(uintptr_t)(base + at[THROUGH]) && game_code(copy + 400) - (uint32_t)(uintptr_t)base - at[THROUGH] < 0x100 && game_code(1234) == 1234, "an address in a copy is told as the game's");
    }

    // ---- what looks for the game's code
    CHECK(is(at[PRODUCT]) == 2 && is(at[PRODUCT2]) == 2, "a function whose start an addon's pattern covers is left as it is (%d, %d)", is(at[PRODUCT]), is(at[PRODUCT2]));
    CHECK(xi_find(base, "83 EC 40 33 D2 53 8B 5C 24 ? 56 57 8D 74 24") == base + at[PRODUCT], "so the addon finds it");
    CHECK(addon("one") == 0, "an addon loaded again that asks for nothing new: nothing changes");
    write_lua(L"two", "-- new since\nlocal sig = { 0xD9, 0x41, 0x0C, 0xD9, 0x41, 0x08, 0xD9, 0x41, 0x04, 0xD9, 0x01 }\n");
    CHECK(is(at[TO_MATRIX]) == 1 && addon("two") >= 1 && is(at[TO_MATRIX]) == 2 && !memcmp(base + at[TO_MATRIX], was + at[TO_MATRIX] - 0x1000, 5), "an addon new on the disk, about to be loaded: what it looks for is put back first");
    CHECK(state() == 3 && is(at[THROUGH]) == 1, "the rest stays in use");

    // ---- a plugin loaded while it is in use: it looks at 0x33220 as it is loaded, and its text names 0x32b50
    {
        char look[16]; wsprintfA(look, "%08X", (unsigned)(uintptr_t)(base + at[BLEND])); SetEnvironmentVariableA("XIPERF_FAKE_LOOK", look);
        int in = base[at[BLEND]] == 0xE9 && is(at[QUATS]) == 1;
        HMODULE p = LoadLibraryA(argv[3]); const uint8_t* seen = p ? (const uint8_t*)GetProcAddress(p, "seen") : NULL;
        CHECK(in && seen && !memcmp(seen, was + at[BLEND] - 0x1000, 5), "a plugin sees the game's own code as it is loaded");
        CHECK(stat(8) == 1 && stat(2) == 0, "all of it is back");
        CHECK(!until(3, 200), "and stays back for a while");
        CHECK(until(3, 8000) && is(at[BLEND]) == 1, "then the copies are in use again");
        CHECK(is(at[QUATS]) == 2, "but for what a pattern of the plugin's covers (%d)", is(at[QUATS]));
        CHECK(is(at[GROUND]) == 2, "and for what it keeps as bytes (%d)", is(at[GROUND]));
        HMODULE w = LoadLibraryA("winhttp.dll");
        CHECK(w && state() == 3 && stat(8) == 1, "a DLL of Windows' own changes nothing");
    }

    {
        GetModuleFileNameA(m, g_again, MAX_PATH); wsprintfA(strrchr(g_again, '\\') + 1, "test_x87_plugin_%lu.dll", GetCurrentProcessId()); CopyFileA(argv[3], g_again, FALSE);
        quiet(60); int in = 0; double before = stat(8);
        th = CreateThread(NULL, 0, loads, NULL, 0, NULL);
        for (DWORD t = GetTickCount(), d; (d = GetTickCount() - t) < 5000 || (d < 30000 && (g_loads <= 20 || stat(8) - before < 5)); Sleep(1)) { frame(); in += base[at[BLEND]] == 0xE9; }   // (5 s, longer on a busy PC)
        g_stop = 1; WaitForSingleObject(th, INFINITE); CloseHandle(th); quiet(300);
        CHECK(g_loads > 20 && stat(8) - before >= 5 && in && !g_saw, "a plugin loaded again and again on another thread (%ld times, %.0f of them with the copies in use): it never sees a jump (%ld)", g_loads, stat(8) - before, g_saw);
        frames(400); CHECK(until(3, 8000), "in use again");
    }

    // ---- what changes the game's code
    {
        uint8_t* e = base + at[THROUGH]; uint8_t ours[5], theirs[5] = { 0xE9 }, b; int32_t rel = (int32_t)((uint8_t*)0x70000000 - (e + 5));
        // a hook over xiperf's jump, taken out again after xiperf is off
        memcpy(ours, e, 5); memcpy(theirs + 1, &rel, 4);
        write_code(e, theirs, 5);
        b = base[at[POSE] + 0x40] ^ 1; write_code(base + at[POSE] + 0x40, &b, 1);
        frames(1300);
        CHECK(is(at[POSE]) == 0 && !memcmp(base + at[POSE], was + at[POSE] - 0x1000, 5) && base[at[POSE] + 0x40] == b, "a function something patched inside goes back to the game's code, with the patch");
        CHECK(!memcmp(e, theirs, 5), "a hook put over a converted function's start stays");
        CHECK(x87(NULL, NULL, 0) == 1 && !memcmp(e, theirs, 5) && base[at[AFFINE]] == was[at[AFFINE] - 0x1000], "off: the hook stays, the rest is back");
        write_code(e, ours, 5);          // (the hook's own unhooking: the bytes it found)
        point(r1);
        CHECK(e[0] == 0xE9 && !memcmp(r0, r1, 12), "what it puts back, a jump to the copy, still works with xiperf off");
        write_code(e, was + at[THROUGH] - 0x1000, 5);
        b ^= 1; write_code(base + at[POSE] + 0x40, &b, 1);
        CHECK(!memcmp(with, base + 0x1000, textLen), "the code is as before it was on");
    }

    // ---- xiperf's own fixes switched while it is in use
    x87(NULL, base, 1);
    CHECK(until(3, 8000) && is(at[SHADOWS]) == 1, "on again (%.0f conversions so far)", stat(11));
    shadows(base, 0); frame();
    CHECK(is(at[SHADOWS]) == 0 && base[at[SHADOWS]] == was[at[SHADOWS] - 0x1000], "a fix switched off: the function it is in runs the game's code at once");
    shadows(base, 1); frames(1200);
    CHECK(is(at[SHADOWS]) == 1 && stat(11) == 1, "on again soon after, as /xp bench does: its copy in use again, nothing read again (%.0f conversion)", stat(11));
    shadows(base, 0); frames(2200);
    CHECK(until(3, 20000) && is(at[SHADOWS]) == 1 && stat(11) == 2, "off for good: converted as it is now");
    shadows(base, 1); frames(2200);
    CHECK(until(3, 20000) && is(at[SHADOWS]) == 1, "and again with the fix back in (%.0f conversions so far)", stat(11));
    {   // every fix still finds its code while the copies are in use
        fixes(0); frame();
        int (*sites)(void*, char*, int) = get(m, "xiperf_sites"); static char lines[1024]; int all = sites(base, lines, sizeof lines);
        CHECK(all == 9, "every fix finds its code with the copies in use (%d of 9)", all);
        fixes(1);
    }
    frames(2200);
    CHECK(until(3, 20000), "in use");

    // ---- the FPU's mode, and fast
    frames(1300); cw(0x27F); frames(1300);
    CHECK(state() == 4 && !memcmp(with, base + 0x1000, textLen), "the game's FPU in another mode: the game's own code");
    cw(0x7F);
    CHECK(x87(NULL, base, 2) == 1 && until(3, 20000) && stat(0) == 2 && is(at[AFFINE]) == 1, "fast: converted anew");

    // ---- another build of xiperf loaded after this one's unload
    {
        wchar_t p[MAX_PATH], q[MAX_PATH]; GetModuleFileNameW(m, p, MAX_PATH); wcscpy(q, p); wsprintfW(wcsrchr(q, L'\\') + 1, L"test_x87_second_%lu.dll", GetCurrentProcessId()); CopyFileW(p, q, FALSE);
        void (*unload)(void) = get(m, "xiperf_unload_now");
        plain(base, 0); unload();        // (that one looks for FFXiMain.dll itself, which is not loaded here)
        CHECK(as_it_was(), "unloaded: the game's code as it was before xiperf");
        HMODULE second = LoadLibraryW(q); take(second); fixes(1);
        CHECK(x87(NULL, base, 1) == 1 && until(3, 20000) && is(at[SHADOWS]) == 1, "another build loaded after it: in use again (%.0f functions)", stat(2));
        plain(base, 0); ((void (*)(void))get(m, "xiperf_unload_now"))();
        CHECK(as_it_was(), "unloaded too: as it was");
        point(r1); CHECK(!memcmp(r0, r1, 12), "and works");
    }
    wcscpy(wcsrchr(dir, L'\\'), L"");
    { char c[2 * MAX_PATH]; snprintf(c, sizeof c, "rmdir /s /q \"%ls\" 2>nul", dir); if (wcsstr(dir, L"xiperf_x87_test")) system(c); }
    printf("%d failed\n", fails);
    return fails != 0;
}
