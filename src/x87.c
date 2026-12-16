// xiperf: the game's x87 code run as SSE2, for Macs.
//
// FFXiMain.dll is compiled for the x87 FPU. On an Apple silicon Mac, Rosetta emulates the x87 in software, at tens of
// nanoseconds an instruction, and the game's own maths is most of the frame. x87sse (src/x87sse, vendored) writes an SSE2
// copy of each function it can follow beside the game and puts a 5-byte jump to the copy at the start of the original.
// On a PC, where the x87 is fast, the exact copies are slower than the game's own code: the setting's default, auto,
// is exact on a Mac and off everywhere else.
//
// What could go wrong here and not in a program of its own: Ashita, Windower, their plugins and addons look for the
// game's functions by patterns of their bytes, and hook them. A pattern that covers the first 5 bytes of a converted
// function would no longer be found, or, worse, another place would be. So:
//   - No function whose first 5 bytes a known pattern covers is converted into use. The patterns are read as everyone
//     writes them, as text: in the memory of every DLL in the game that isn't Windows' (plugins, the addons' DLLs, the
//     loader, xiperf itself), in the loader's addons (every .lua in the addons folder, loaded or not, so one loaded
//     later is known already) and in Ashita's pointer lists (config\ashita\*.pointers.ini). Every place such a pattern
//     fits counts, not only the first. (Ashita's own search takes text patterns, in Lua and in its plugin SDK alike;
//     Windower's Lua has no search of its own.) A few plugins keep theirs as the bytes themselves (portfix does): a
//     function whose start, 8 bytes of it in a row that reach into the first 5, is in a DLL's data is left out too.
//   - When another DLL is loaded, the game's own code is put back before that DLL's code first runs (a loader
//     notification), and stays until 5 s have passed with no other; its patterns are read before the copies
//     come back. An addon about to be loaded has its files read again first (xiperf_x87_addon).
//   - The same when a DLL is unloaded. A plugin takes its patches out of the game as it goes, and a copy made with them in
//     would go on running them, into a DLL that is no longer there. For the same reason a function that holds the address
//     of something outside the game (but for this DLL, which stays) is never converted: Ashita's Nameplate puts calls of
//     its own into the game's functions that way, and crashed the game on a Mac when it was unloaded (2026-12-15).
//   - A function that something changed before the conversion is converted as it is then, if it can be followed (a jump
//     out of the game's code can't); one changed later goes back to the game's own code within a second.
// A pattern kept in neither form can't be read: a search with one, made long after its DLL was loaded, could miss a
// function. TECHNICAL.md "The x87 code" has what was checked.
//
// Everything is made on the thread that draws, at xiperf's own Present hook (later.c): that thread runs the game's
// floating-point code, and its FPU there is as the game has it, which inside a loader's Lua callback it need not be.
// Other threads run an untouched copy (x87sse's thread_check = 2). Only the going back can come from another thread.
// The copies and the numbers they use are in memory of their own, not in this DLL.
//
//   xiperf_x87(dev, base, mode)   0 off, 1 exact, 2 fast (values held as floats). 1 taken, 0 no game here, -1 VanaCore is
//                                 loaded (it has a setting of its own for this), -2 no device to draw with. The copies come
//                                 into use some seconds later (below). dev NULL: no hook put in (the tests call the frame).
//   xiperf_x87_frame()            each frame, on the thread that draws
//   xiperf_x87_addon(name)        an addon is about to be loaded: its files read again
//   xiperf_x87_stats(double[16])  see there
//   xiperf_mac()                  1 on a Mac (Wine says what it runs on)
#include <windows.h>
#include <tlhelp32.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include "x87sse/x87sse.h"

#define EXPORT __declspec(dllexport)
static unsigned g_quiet = 5000;   // ms with no DLL loaded before the copies come (back) into use
#define X_SETTLE 1000        // ms after xiperf last changed the game's code itself, before it is read (again)
#define X_CHECK 1000         // ms between looks at whether something changed a converted function, or the FPU's mode
#define X_OPENS 8            // conversions in one run of the game: each leaves its copies in memory (about 1.6 MB)
#define PAT_FIXED 5          // the fixed bytes a pattern has at least
#define PAT_MAX 512          // the longest pattern, in bytes
#define FILE_MOST (8u << 20)

int xiperf_vanacore(void);                       // util.c
unsigned xp_code_writes(void);
int xp_x87_frames(void* dev, int on);            // later.c
__declspec(dllexport) int xiperf_x87(void* dev, void* base, int mode);

enum { X_OFF, X_WAIT, X_READ, X_ON, X_MODE, X_FAILED };
static CRITICAL_SECTION g_cs; static volatile LONG g_csReady;
static volatile LONG g_want;                     // the mode asked for
static int g_state;                              // X_
static x87sse* g_conv; static int g_mode;        // the copies, and the mode they were made in
static uint8_t* g_base; static int g_module;     // the game's image; it is a module (not a test's mapping)
static uint8_t* g_text; static uint32_t g_textAt, g_textLen;   // its code as it is without the copies' jumps
static uint32_t* g_fn; static uint8_t* g_out; static uint32_t g_nfn;   // the converted functions; a pattern covers it
static volatile LONG g_on;                       // the copies are in use
static volatile DWORD g_quietAt; static volatile LONG g_waiting;       // not before g_quietAt (GetTickCount), while waiting
static DWORD g_checkAt, g_wroteAt; static unsigned g_writes;           // xiperf's own writes over code seen so far
static unsigned g_openWrites;                    // ... when the code was read
static int g_opens, g_holds, g_changed, g_pc24;
static double g_openMs;
static uint32_t g_x87, g_x87All;
static volatile uintptr_t g_lo, g_hi;            // the copies lie within
static wchar_t g_addons[MAX_PATH];               // the loader's addons folder
static void* g_cookie;

static void lock_init(void) {
    if (InterlockedCompareExchange(&g_csReady, 1, 0) == 0) { InitializeCriticalSection(&g_cs); InterlockedExchange(&g_csReady, 2); }
    while (g_csReady != 2) Sleep(0);
}

// ---- the patterns -----------------------------------------------------------------------------------------------
typedef struct { uint32_t at, n; } Pat;          // n bytes and their mask at g_bytes[at]
static Pat* g_pat; static uint32_t g_npat, g_capPat;
static uint32_t g_covered;                       // those the converted functions were held against
static uint8_t* g_bytes; static uint32_t g_nbytes, g_capBytes;
static uint32_t* g_hash; static uint32_t g_capHash;                    // open addressing: index + 1

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : (c | 0x20) >= 'a' && (c | 0x20) <= 'f' ? (c | 0x20) - 'a' + 10 : -1; }
static int wordc(int c) { return hexv(c) >= 0 || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'; }

static void add_pattern(const uint8_t* v, const uint8_t* m, uint32_t n) {
    uint32_t h = 2166136261u, i, fixed = 0;
    while (n && !m[n - 1]) n--;                  // (wildcards at the ends say nothing)
    while (n && !m[0]) { v++; m++; n--; }
    for (i = 0; i < n; i++) { fixed += m[i]; h = (h ^ (m[i] ? v[i] : 0x100u)) * 16777619u; }
    if (fixed < PAT_FIXED) return;
    if ((g_npat + 1) * 2 > g_capHash) {
        uint32_t cap = g_capHash ? g_capHash * 2 : 4096, *t = (uint32_t*)calloc(cap, 4);
        if (!t) return;
        for (i = 0; i < g_capHash; i++) if (g_hash[i]) {
            const Pat* p = &g_pat[g_hash[i] - 1]; const uint8_t* q = g_bytes + p->at; uint32_t k, z = 2166136261u;
            for (k = 0; k < p->n; k++) z = (z ^ (q[p->n + k] ? q[k] : 0x100u)) * 16777619u;
            for (z &= cap - 1; t[z]; z = (z + 1) & (cap - 1)) {}
            t[z] = g_hash[i];
        }
        free(g_hash); g_hash = t; g_capHash = cap;
    }
    for (h &= g_capHash - 1; g_hash[h]; h = (h + 1) & (g_capHash - 1)) {
        const Pat* p = &g_pat[g_hash[h] - 1]; const uint8_t* q = g_bytes + p->at;
        if (p->n != n || memcmp(q + n, m, n)) continue;
        for (i = 0; i < n && (!m[i] || q[i] == v[i]); i++) {}
        if (i == n) return;                      // (known)
    }
    if (g_npat == g_capPat) { uint32_t cap = g_capPat ? g_capPat * 2 : 1024; Pat* t = (Pat*)realloc(g_pat, cap * sizeof(Pat)); if (!t) return; g_pat = t; g_capPat = cap; }
    if (g_nbytes + 2 * n > g_capBytes) { uint32_t cap = g_capBytes ? g_capBytes * 2 : 65536; uint8_t* t = (uint8_t*)realloc(g_bytes, cap); if (!t) return; g_bytes = t; g_capBytes = cap; }
    for (i = 0; i < n; i++) g_bytes[g_nbytes + i] = m[i] ? v[i] : 0;
    memcpy(g_bytes + g_nbytes + n, m, n);
    g_pat[g_npat].at = g_nbytes; g_pat[g_npat].n = n; g_nbytes += 2 * n;
    g_hash[h] = ++g_npat;
}

// Every run of byte tokens in a text: two hex digits (with or without 0x or \x before them), or ?, ?? or ** for any
// byte; nothing, spaces or a comma between them.
static void read_text(const uint8_t* s, size_t len) {
    const uint8_t *p = s, *end = s + len;
    uint8_t v[PAT_MAX], m[PAT_MAX];
    while (p < end) {
        uint32_t n = 0; const uint8_t* last = p;
        if (!(hexv(*p) >= 0 || *p == '?' || *p == '*' || *p == '\\') || (p > s && wordc(p[-1]))) { p++; continue; }
        for (const uint8_t* q = p; q < end && n < PAT_MAX;) {
            if (end - q >= 4 && ((q[0] == '0' && (q[1] | 0x20) == 'x') || (q[0] == '\\' && q[1] == 'x'))) q += 2;
            if (end - q >= 2 && hexv(q[0]) >= 0 && hexv(q[1]) >= 0) { v[n] = (uint8_t)(hexv(q[0]) << 4 | hexv(q[1])); m[n++] = 1; q += 2; }
            else if (*q == '?' || *q == '*') { v[n] = 0; m[n++] = 0; q += end - q >= 2 && q[1] == *q ? 2 : 1; }
            else break;
            last = q;
            while (q < end && (*q == ' ' || *q == ',') && q - last < 3) q++;
        }
        if (n >= PAT_FIXED) add_pattern(v, m, n);
        p = last > p ? last : p + 1;
    }
}

// The starts of the game's x87 functions, to look for in DLLs' data: every 8 bytes in a row that reach into the first 5.
// Made with the copies (make), read by the reading thread; what it finds is kept by the function's place in the game.
#define WINDOWS 32768
typedef struct { uint64_t w; uint32_t rva; int next; } Win;
static Win* g_win; static int g_nwin; static int* g_winHead;           // (g_patCs)
static uint32_t* g_raw; static int g_nraw, g_capRaw;
static unsigned win_hash(uint64_t w) { return (unsigned)((w * 0x9E3779B97F4A7C15ull) >> 49); }
static void add_start(const uint8_t* text, uint32_t len, uint32_t e, uint32_t rva) {
    for (int s = -7; s < 5; s++) {
        uint64_t w; int fill = 0, kinds = 0, k, j; const uint8_t* p = text + e + s;
        if ((int)e + s < 0 || e + s + 8 > len || g_nwin >= WINDOWS) continue;
        for (k = 0; k < 8; k++) {
            fill += p[k] == 0x90 || p[k] == 0xCC;
            for (j = 0; j < k && p[j] != p[k]; j++) {}
            kinds += j == k;
        }
        if (fill >= 3 || kinds < 5) continue;    // (the filling between functions, or nearly nothing: says nothing)
        memcpy(&w, p, 8);
        unsigned h = win_hash(w);
        g_win[g_nwin].w = w; g_win[g_nwin].rva = rva; g_win[g_nwin].next = g_winHead[h]; g_winHead[h] = ++g_nwin;
    }
}
static int is_raw(uint32_t rva) { for (int i = 0; i < g_nraw; i++) if (g_raw[i] == rva) return 1; return 0; }
static void read_raw(const uint8_t* p, size_t len) {
    if (!g_winHead || len < 8) return;
    for (size_t i = 0; i + 8 <= len; i++) {
        uint64_t w; memcpy(&w, p + i, 8);
        for (int k = g_winHead[win_hash(w)]; k; k = g_win[k - 1].next) if (g_win[k - 1].w == w && !is_raw(g_win[k - 1].rva)) {
            if (g_nraw == g_capRaw) { int cap = g_capRaw ? g_capRaw * 2 : 256; uint32_t* t = (uint32_t*)realloc(g_raw, (size_t)cap * 4); if (!t) return; g_raw = t; g_capRaw = cap; }
            g_raw[g_nraw++] = g_win[k - 1].rva;
        }
    }
}

static void read_file(const wchar_t* path) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD n = GetFileSize(f, NULL), got = 0;
    uint8_t* b = n && n <= FILE_MOST ? (uint8_t*)VirtualAlloc(NULL, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE) : NULL;
    if (b && ReadFile(f, b, n, &got, NULL)) read_text(b, got);
    if (b) VirtualFree(b, 0, MEM_RELEASE);
    CloseHandle(f);
}
static int ends(const wchar_t* s, const wchar_t* with) {
    size_t a = wcslen(s), b = wcslen(with);
    return a >= b && !_wcsicmp(s + a - b, with);
}
static void read_folder(const wchar_t* dir, const wchar_t* ext, int depth) {
    wchar_t p[MAX_PATH]; WIN32_FIND_DATAW d; HANDLE h;
    if (_snwprintf(p, MAX_PATH, L"%ls\\*", dir) < 0) return;
    h = FindFirstFileW(p, &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (d.cFileName[0] == L'.' || _snwprintf(p, MAX_PATH, L"%ls\\%ls", dir, d.cFileName) < 0) continue;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) { if (depth > 0) read_folder(p, ext, depth - 1); }
        else if (ends(d.cFileName, ext)) read_file(p);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

// Windows' own: nothing in its folder looks for the game's code (and the game itself loads and frees some as it runs)
static int of_windows(const wchar_t* path) {
    static wchar_t win[MAX_PATH]; static UINT n;
    if (!n) n = GetWindowsDirectoryW(win, MAX_PATH);
    return n && !_wcsnicmp(path, win, n) && path[n] == L'\\';
}
// in the game's own folder: its xinputdll.dll comes and goes every 1.5 s while a gamepad is missing (padscan.c)
static int of_game(const wchar_t* path) {
    wchar_t g[MAX_PATH]; const wchar_t* e;
    if (!g_module || !GetModuleFileNameW((HMODULE)g_base, g, MAX_PATH) || !(e = wcsrchr(g, L'\\'))) return 0;
    return !_wcsnicmp(path, g, (size_t)(e - g) + 1) && !wcschr(path + (e - g) + 1, L'\\');
}
#define MODS 512
static HMODULE g_seen[MODS]; static uint32_t g_seenStamp[MODS]; static int g_nseen;   // DLLs read (the worker's alone)
static uint8_t* g_chunk;                         // (the worker's: what it reads, copied here first)
#define CHUNK 65536u
#define LAP 4096u            // read again at the start of the next chunk: longer than any pattern as text
// n bytes of memory that may be gone, or not to be read, by the time they are read: asked page by page what can be, then
// copied by the system, which answers a fault with an error instead of raising it (mingw has no frame handler to catch
// one). What can't be read is left zero. How many bytes were.
static size_t copy_safely(const uint8_t* from, uint8_t* to, size_t n) {
    size_t at = 0, read = 0;
    memset(to, 0, n);
    while (at < n) {
        MEMORY_BASIC_INFORMATION q; SIZE_T got = 0;
        size_t k = 4096 - ((uintptr_t)(from + at) & 4095);
        if (k > n - at) k = n - at;
        if (VirtualQuery(from + at, &q, sizeof q) && q.State == MEM_COMMIT && !(q.Protect & (PAGE_NOACCESS | PAGE_GUARD | PAGE_EXECUTE))
            && ReadProcessMemory(GetCurrentProcess(), from + at, to + at, k, &got)) read += k;
        at += k;
    }
    return read;
}
// a section's text, chunk by chunk, each with the end of the one before
static void read_section(const uint8_t* p, size_t n) {
    for (size_t at = 0; at < n; at += CHUNK - LAP) {
        size_t k = n - at < CHUNK ? n - at : CHUNK, skip = 0;
        if (copy_safely(p + at, g_chunk, k)) {
            // (a later chunk may begin inside a pattern, read whole with the chunk before: from after it)
            if (at) while (skip < LAP && skip < k && (wordc(g_chunk[skip]) || strchr("?* ,\\", g_chunk[skip] ? g_chunk[skip] : 1))) skip++;
            read_text(g_chunk + skip, k - skip);
            read_raw(g_chunk, k);
        }
        if (k < CHUNK) break;
    }
}
// Every DLL in the game that isn't Windows'. One may be on its way out while it is read: nothing is taken from the list
// on trust, and it isn't held loaded either (letting go of it here would run its own clean-up on this thread).
static void read_modules(void) {
    HANDLE sn; MODULEENTRY32W e;
    if (!g_chunk) g_chunk = (uint8_t*)VirtualAlloc(NULL, CHUNK, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!g_chunk) return;
    sn = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (sn == INVALID_HANDLE_VALUE) return;
    e.dwSize = sizeof e;
    for (BOOL ok = Module32FirstW(sn, &e); ok; ok = Module32NextW(sn, &e)) {
        static union { uint8_t b[4096]; IMAGE_DOS_HEADER dos; } head; int i;
        IMAGE_SECTION_HEADER s[32]; int ns; uint32_t stamp, size, pe;
        const uint8_t* b = e.modBaseAddr;
        if (of_windows(e.szExePath) || e.hModule == (HMODULE)g_base || e.hModule == GetModuleHandleW(NULL)) continue;
        if (copy_safely(b, head.b, sizeof head.b) < sizeof head.b || head.dos.e_magic != IMAGE_DOS_SIGNATURE) continue;
        pe = (uint32_t)head.dos.e_lfanew;
        if (pe > sizeof head.b - sizeof(IMAGE_NT_HEADERS32)) continue;
        const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(head.b + pe);
        if (nt->Signature != IMAGE_NT_SIGNATURE) continue;
        size = nt->OptionalHeader.SizeOfImage; stamp = nt->FileHeader.TimeDateStamp ^ size;
        for (i = 0; i < g_nseen && !(g_seen[i] == e.hModule && g_seenStamp[i] == stamp); i++) {}
        if (i < g_nseen) continue;
        ns = nt->FileHeader.NumberOfSections < 32 ? nt->FileHeader.NumberOfSections : 32;
        i = (int)((const uint8_t*)IMAGE_FIRST_SECTION(nt) - head.b);
        if (i + ns * (int)sizeof s[0] > (int)sizeof head.b) continue;
        memcpy(s, head.b + i, (size_t)ns * sizeof s[0]);
        for (i = 0; i < ns; i++) {
            if ((s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) || s[i].VirtualAddress >= size) continue;
            read_section(b + s[i].VirtualAddress, s[i].Misc.VirtualSize < size - s[i].VirtualAddress ? s[i].Misc.VirtualSize : size - s[i].VirtualAddress);
        }
        if (g_nseen < MODS) { g_seen[g_nseen] = e.hModule; g_seenStamp[g_nseen++] = stamp; }
    }
    CloseHandle(sn);
}

// The functions whose first 5 bytes a pattern from `from` on covers, anywhere it fits in the game's code (with g_cs).
// Returns how many more there are.
static int cover(uint32_t from) {
    int more = 0;
    for (uint32_t f = 0; f < g_nfn; f++) {
        if (g_out[f]) continue;
        if (is_raw(g_fn[f])) { g_out[f] = 1; more++; continue; }
        const uint32_t e = g_fn[f] - g_textAt;
        for (uint32_t k = from; k < g_npat && !g_out[f]; k++) {
            const uint32_t n = g_pat[k].n; const uint8_t *v = g_bytes + g_pat[k].at, *m = v + n;
            uint32_t a = e + 1 > n ? e + 1 - n : 0, to = e + 4;
            if (n > g_textLen) continue;
            if (to > g_textLen - n) to = g_textLen - n;
            for (; a <= to; a++) {
                const uint8_t* t = g_text + a; uint32_t i = 1;
                if (t[0] != v[0]) continue;      // (a pattern's first byte is always a fixed one)
                while (i < n && (!m[i] || t[i] == v[i])) i++;
                if (i < n) continue;
                // (also where its bytes there are wildcards: what it is looked for is often the address in them)
                g_out[f] = 1; more++;
                break;
            }
        }
    }
    return more;
}

// ---- the reading, on a thread of its own ------------------------------------------------------------------------
static volatile LONG g_reading;                  // 1 under way, 2 done
static volatile LONG g_readAll = 1;              // the addons folder still to read
static volatile LONG g_new;                      // a DLL loaded since the reading began
static CRITICAL_SECTION g_patCs;                 // the patterns' lists (g_cs may be taken inside it, not the other way)
static int g_patInit;
static DWORD WINAPI read_main(LPVOID p) {
    (void)p;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    EnterCriticalSection(&g_patCs);
    read_modules();
    if (InterlockedExchange(&g_readAll, 0) && g_addons[0]) {
        wchar_t p2[MAX_PATH];
        read_folder(g_addons, L".lua", 8);
        if (_snwprintf(p2, MAX_PATH, L"%ls\\..\\config\\ashita", g_addons) > 0) read_folder(p2, L".pointers.ini", 0);
    }
    LeaveCriticalSection(&g_patCs);
    InterlockedExchange(&g_reading, 2);
    return 0;
}

// ---- on and off -------------------------------------------------------------------------------------------------
// The game's own code back, now, on any thread (with g_cs). 1 when it all is.
static int put_back(void) {
    int tries;
    if (!g_conv || !g_on) return 1;
    for (tries = 0; tries < 50; tries++) {       // (a thread may stand in a function's first bytes)
        uint32_t i, left = 0;
        x87sse_enable_list(g_conv, NULL, 0, 0);
        for (i = 0; i < x87sse_count(g_conv); i++) left += x87sse_get(g_conv, i)->on;
        if (!left) { InterlockedExchange(&g_on, 0); return 1; }
        Sleep(1);
    }
    return 0;
}
static void forget(int close) {                  // (with g_cs; the copies stay: a thread may be in one)
    if (g_conv && close) x87sse_close(g_conv);   // (not when the game's DLL is gone: nothing of it is touched then)
    g_conv = NULL; InterlockedExchange(&g_on, 0);
    g_lo = g_hi = 0;
    free(g_fn); free(g_out); g_fn = NULL; g_out = NULL; g_nfn = 0; g_covered = 0;
    if (g_text) VirtualFree(g_text, 0, MEM_RELEASE);
    g_text = NULL;
}

// A DLL is being loaded or unloaded: told before any of its code runs, or before it is gone, on the thread that loads it, with Windows' loader lock held
// (so nothing here may wait for a thread that could want that lock: the game's thread holds g_cs for at most the moment
// a switch takes, or for a conversion, which looks at g_waiting before it switches anything on).
typedef struct { USHORT Length, MaximumLength; const wchar_t* Buffer; } UStr;
typedef struct { ULONG Flags; const UStr* Full; const UStr* Base; void* At; ULONG Size; } DllNote;
typedef LONG(NTAPI* Register_t)(ULONG, void (CALLBACK*)(ULONG, const DllNote*, void*), void*, void**);
typedef LONG(NTAPI* Unregister_t)(void*);
static void hold(void) {
    g_quietAt = GetTickCount() + g_quiet;
    InterlockedExchange(&g_waiting, 1);
    if (!g_on) return;
    for (int i = 0; i < 2000; i++) {
        if (TryEnterCriticalSection(&g_cs)) {
            if (g_on) { put_back(); g_holds++; }
            LeaveCriticalSection(&g_cs);
            return;
        }
        if (i > 1000) Sleep(1); else SwitchToThread();
    }
}
static void CALLBACK dll_note(ULONG why, const DllNote* n, void* ctx) {
    wchar_t path[MAX_PATH]; size_t len;
    (void)ctx;
    if ((why != 1 && why != 2) || !g_want || !n || !n->Full || !n->Full->Buffer) return;
    len = n->Full->Length / 2;
    if (len >= MAX_PATH) len = MAX_PATH - 1;
    memcpy(path, n->Full->Buffer, len * 2); path[len] = 0;
    if (of_windows(path) || of_game(path)) return;
    if (why == 1) InterlockedExchange(&g_new, 1);
    hold();
}
static void watch_dlls(int on) {
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    if (on && !g_cookie) {
        Register_t r = (Register_t)(void*)GetProcAddress(nt, "LdrRegisterDllNotification");
        if (!r || r(0, dll_note, NULL, &g_cookie) < 0) g_cookie = NULL;
    } else if (!on && g_cookie) {
        Unregister_t u = (Unregister_t)(void*)GetProcAddress(nt, "LdrUnregisterDllNotification");
        if (u && u(g_cookie) >= 0) g_cookie = NULL;
    }
}

static int fpu_single(void) { unsigned short cw; __asm__ volatile("fnstcw %0" : "=m"(cw)); return !(cw & 0x300); }
// The copies made (on the thread that draws, with g_patCs and g_cs): 1, or 0
static int make(void) {
    x87sse_options o; LARGE_INTEGER f, a, b; uint32_t i, n; uintptr_t lo = ~(uintptr_t)0, hi = 0;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(g_base + ((const IMAGE_DOS_HEADER*)g_base)->e_lfanew);
    const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt);
    QueryPerformanceFrequency(&f); QueryPerformanceCounter(&a);
    memset(&o, 0, sizeof o);
    o.pc24 = g_pc24 = fpu_single();
    o.float_range = g_want == 2;
    o.own = (const void*)&xiperf_x87;            // (pinned: the shadow fix's call through a pointer may stay in a copy)
    o.thread_check = 2;                          // (a loader's threads may call the game's functions too, in their own precision)
    g_opens++;
    g_openWrites = xp_code_writes();
    g_conv = x87sse_open(g_base, &o);
    if (!g_conv) return 0;
    for (i = 0; i < nt->FileHeader.NumberOfSections && memcmp(s[i].Name, ".text", 6); i++) {}
    g_textAt = s[i].VirtualAddress; g_textLen = s[i].Misc.VirtualSize;
    g_text = (uint8_t*)VirtualAlloc(NULL, g_textLen, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (g_text) memcpy(g_text, g_base + g_textAt, g_textLen);
    x87sse_convert_all(g_conv, 1);
    n = x87sse_count(g_conv);
    g_fn = (uint32_t*)malloc(n * 4 + 4); g_out = (uint8_t*)calloc(n + 1, 1);
    if (!g_text || !g_fn || !g_out) { forget(1); return 0; }
    g_nfn = g_x87 = g_x87All = 0;
    if (!g_win) { g_win = (Win*)malloc(WINDOWS * sizeof(Win)); g_winHead = (int*)malloc(32768 * sizeof(int)); }
    g_nwin = 0;
    if (g_win && g_winHead) memset(g_winHead, 0, 32768 * sizeof(int)); else { free(g_winHead); g_winHead = NULL; }
    for (i = 0; i < n; i++) {
        const x87sse_function* q = x87sse_get(g_conv, i);
        g_x87All += q->x87;
        if (g_winHead) add_start(g_text, g_textLen, q->rva - g_textAt, q->rva);   // (all of them: the same ones each time)
        if (!q->code) continue;
        g_fn[g_nfn++] = q->rva; g_x87 += q->x87;
        if ((uintptr_t)q->code < lo) lo = (uintptr_t)q->code;
        if ((uintptr_t)q->code + q->code_size > hi) hi = (uintptr_t)q->code + q->code_size;
    }
    g_mode = g_want;
    g_lo = lo & ~(uintptr_t)0xFFFF; g_hi = hi + 0x10000;   // (second ways and data lie around the copies)
    QueryPerformanceCounter(&b);
    g_openMs = (double)(b.QuadPart - a.QuadPart) * 1000.0 / (double)f.QuadPart;
    return 1;
}
// Into use: those no pattern covers (with g_cs). How many of them are not, as something changed them since they were read.
static uint32_t switch_on(void) {
    uint32_t i, n = 0, on = 0, *l = (uint32_t*)malloc(g_nfn * 4 + 4);
    if (!l) return 0;
    for (i = 0; i < g_nfn; i++) if (!g_out[i]) l[n++] = g_fn[i];
    LONG were = InterlockedExchange(&g_on, 1);   // (first, then the look: either a DLL loading now sees it, or it is seen)
    if (!g_waiting) on = x87sse_enable_list(g_conv, l, n, 1);
    else { on = n; if (!were) InterlockedExchange(&g_on, 0); }   // (in use already: that DLL's loading puts them back itself)
    free(l);
    return n - on;
}

EXPORT void xiperf_x87_frame(void) {
    DWORD now = GetTickCount();
    if (!g_want) return;
    if (g_module && GetModuleHandleA("FFXiMain.dll") != (HMODULE)g_base) {   // (the game's DLL is gone, its code with it)
        EnterCriticalSection(&g_cs); forget(0); InterlockedExchange(&g_want, 0); g_state = X_OFF; LeaveCriticalSection(&g_cs);
        watch_dlls(0);
        return;
    }
    if (xp_code_writes() != g_writes) {          // (xiperf changed the game's code: a fix switched)
        g_writes = xp_code_writes(); g_wroteAt = now;
        if (g_on) { EnterCriticalSection(&g_cs); x87sse_check(g_conv); LeaveCriticalSection(&g_cs); }
    }
    if (g_state == X_MODE || g_state == X_FAILED) return;
    if (g_waiting) {
        if ((LONG)(now - g_quietAt) < 0) { g_state = X_WAIT; return; }
        InterlockedExchange(&g_waiting, 0);
    }
    if (!g_on && g_new && g_reading == 2) { InterlockedExchange(&g_new, 0); InterlockedExchange(&g_reading, 0); }   // (its patterns first)
    if (now - g_wroteAt < X_SETTLE) return;
    if (g_reading != 2 && (g_conv || g_reading == 1)) {   // (the copies are made first: what is read is held against them)
        if (InterlockedCompareExchange(&g_reading, 1, 0) == 0) {
            HANDLE t = CreateThread(NULL, 0, read_main, NULL, 0, NULL);
            if (t) CloseHandle(t); else InterlockedExchange(&g_reading, 0);
        }
        if (!g_on) g_state = X_READ;
        return;
    }
    if (!TryEnterCriticalSection(&g_patCs)) return;   // (an addon's files being read)
    EnterCriticalSection(&g_cs);
    if (!g_on) {
        if (g_conv && (g_mode != g_want || fpu_single() != g_pc24)) forget(1);
        if (!g_conv) { if (g_opens >= X_OPENS || !make()) g_state = X_FAILED; }   // (into use at a later frame)
        else if (!x87sse_state_ok(g_conv)) g_state = X_MODE;   // (rounding or the SSE unit set otherwise)
        else if (g_reading == 2) {
            cover(g_covered); g_covered = g_npat;
            uint32_t left = switch_on();
            // something of xiperf's own changed since they were read (a fix switched on or off): read again, once settled
            if (left && g_openWrites != xp_code_writes() && g_opens < X_OPENS && put_back()) { forget(1); g_state = X_WAIT; }
            else if (g_on) { g_state = X_ON; g_changed = (int)left; g_checkAt = now; }
        }
    } else if (now - g_checkAt >= X_CHECK) {
        g_checkAt = now;
        x87sse_check(g_conv);
        if (!x87sse_state_ok(g_conv)) { put_back(); g_state = X_MODE; }
        else {
            // those whose code is as it was read again (a fix switched back on, another tool's patch taken out) come back
            g_changed = (int)switch_on();
            // a fix of xiperf's switched for good (/xp bench switches them every 5 s): the code read again as it is now
            if (!g_changed) g_openWrites = xp_code_writes();
            else if (g_openWrites != xp_code_writes() && now - g_wroteAt >= 2 * g_quiet) {
                if (g_opens < X_OPENS && put_back()) { forget(1); g_state = X_WAIT; } else g_openWrites = xp_code_writes();
            }
        }
    }
    LeaveCriticalSection(&g_cs);
    LeaveCriticalSection(&g_patCs);
}

EXPORT int xiperf_x87(void* dev, void* base, int mode) {
    lock_init();
    if (!g_patInit) { InitializeCriticalSection(&g_patCs); g_patInit = 1; }
    if (mode <= 0) {
        InterlockedExchange(&g_want, 0);
        xp_x87_frames(NULL, 0);
        watch_dlls(0);
        EnterCriticalSection(&g_cs);
        int r = put_back();
        g_state = X_OFF;
        LeaveCriticalSection(&g_cs);
        return r;
    }
    HMODULE game = GetModuleHandleA("FFXiMain.dll"), self;
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)game;
    if (!b) return 0;
    if (xiperf_vanacore()) return -1;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_x87, &self);
    if (!g_addons[0]) {                          // (<loader>\addons\xiperf\xiperf-<version>.dll)
        wchar_t p[MAX_PATH], *e;
        if (GetModuleFileNameW(self, p, MAX_PATH) && (e = wcsrchr(p, L'\\'))) {
            *e = 0;
            if ((e = wcsrchr(p, L'\\'))) { *e = 0; if (ends(p, L"\\addons")) wcscpy(g_addons, p); }
        }
    }
    EnterCriticalSection(&g_cs);
    if (g_conv && (g_base != b || g_mode != mode)) { put_back(); forget(1); }
    g_base = b; g_module = (HMODULE)b == game;
    if (g_state != X_ON || !g_on) {
        g_state = X_WAIT;
        if (!g_conv) { g_quietAt = GetTickCount() + g_quiet; InterlockedExchange(&g_waiting, 1); }   // (the rest of the start-up's addons and plugins)
        g_wroteAt = GetTickCount(); g_writes = xp_code_writes();
    }
    InterlockedExchange(&g_want, mode);
    LeaveCriticalSection(&g_cs);
    watch_dlls(1);
    if (dev && !xp_x87_frames(dev, 1)) { xiperf_x87(NULL, NULL, 0); return -2; }
    return 1;
}
// the addon unloading: off, and what the conversion kept freed (the copies stay: a thread may be in one)
void xp_x87_unload(void) {
    if (!g_csReady) return;
    xiperf_x87(NULL, NULL, 0);
    EnterCriticalSection(&g_cs);
    if (!g_on) forget(1);
    LeaveCriticalSection(&g_cs);
}

// an addon about to be loaded (Ashita's /addon load and reload): its files as they are now, before it can search
EXPORT int xiperf_x87_addon(const char* name) {
    wchar_t dir[MAX_PATH]; int more = 0;
    if (!g_want || !g_addons[0] || !name || !name[0] || strpbrk(name, "\\/:*?.")) return 0;
    if (_snwprintf(dir, MAX_PATH, L"%ls\\%hs", g_addons, name) < 0) return 0;
    EnterCriticalSection(&g_patCs);
    uint32_t from = g_npat;
    read_folder(dir, L".lua", 8);
    EnterCriticalSection(&g_cs);
    if (g_conv && g_npat > from) {
        more = cover(g_covered); g_covered = g_npat;
        if (more && g_on) for (uint32_t i = 0; i < g_nfn; i++) if (g_out[i] && x87sse_find(g_conv, g_fn[i])->on) x87sse_enable(g_conv, g_fn[i], 0);
    }
    LeaveCriticalSection(&g_cs);
    LeaveCriticalSection(&g_patCs);
    return more;
}
// (for the tests, and for a loader whose addons are elsewhere)
EXPORT void xiperf_x87_addons(const wchar_t* dir) { wcsncpy(g_addons, dir, MAX_PATH - 1); InterlockedExchange(&g_readAll, 1); }

// an address in a copy as the place in the game it stands for, any other as it is (a return address, a sample)
uint32_t xp_game_code(uint32_t a) {
    uint32_t r = a;
    if (a - g_lo >= g_hi - g_lo || !g_csReady) return a;
    if (!TryEnterCriticalSection(&g_cs)) return a;   // (a conversion under way: the copies' list is being made)
    if (g_conv) r = (uint32_t)(uintptr_t)x87sse_original_address(g_conv, (const void*)(uintptr_t)a);
    LeaveCriticalSection(&g_cs);
    return r;
}

EXPORT int xiperf_mac(void) {
    typedef void(__cdecl* Host_t)(const char**, const char**);
    const char *sys = NULL, *rel = NULL;
    Host_t host = (Host_t)(void*)GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_host_version");
    if (host) host(&sys, &rel);
    return sys && !lstrcmpiA(sys, "Darwin");
}

// out[0] the mode asked for, [1] 0 off, 1 waiting for a quiet moment, 2 reading patterns, 3 on, 4 off: the FPU's mode
// changed, 5 could not be made; [2] functions in use, [3] functions converted, [4] x87 instructions in them, [5] in all;
// [6] functions left to the game as a pattern covers their start, [7] patterns read; [8] times a DLL's loading or unloading
// put the game's code back, [9] functions left to the game as something changed them since; [10] ms the last conversion took, [11] conversions made;
// [12] the game's FPU in single precision; [13] on a Mac; [14] DLL loading is seen (16 doubles)
EXPORT void xiperf_x87_stats(double* out) {
    uint32_t i, on = 0, left = 0;
    memset(out, 0, 16 * sizeof(double));
    out[13] = xiperf_mac();
    if (!g_csReady) return;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nfn; i++) { left += g_out[i]; on += g_conv ? x87sse_find(g_conv, g_fn[i])->on : 0; }
    out[0] = g_want; out[1] = g_state; out[2] = on; out[3] = g_nfn; out[4] = g_x87; out[5] = g_x87All; out[6] = left; out[7] = g_npat;
    out[8] = g_holds; out[9] = g_changed; out[10] = g_openMs; out[11] = g_opens; out[12] = g_pc24; out[14] = g_cookie != NULL;
    LeaveCriticalSection(&g_cs);
}
// for the tests: another quiet time; an address in a copy as the game's; whether the function at this offset is run as its copy (1), left out for a pattern (2) or neither (0)
EXPORT void xiperf_x87_quiet(unsigned ms) { g_quiet = ms; }
EXPORT unsigned xiperf_x87_game(unsigned a) { return xp_game_code(a); }
EXPORT int xiperf_x87_is(unsigned rva) {
    int r = 0;
    EnterCriticalSection(&g_cs);
    const x87sse_function* f = g_conv ? x87sse_find(g_conv, rva) : NULL;
    for (uint32_t i = 0; i < g_nfn; i++) if (g_fn[i] == rva && g_out[i]) r = 2;
    if (f && f->on) r = 1;
    LeaveCriticalSection(&g_cs);
    return r;
}
