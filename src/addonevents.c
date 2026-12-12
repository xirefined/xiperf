// xiperf: Ashita's addons plugin, its per-draw events looked for only while an addon has a handler for them (Ashita).
//
// Ashita gives each plugin every Direct3D draw call (IPluginBase's Direct3DDrawPrimitive, ...IndexedPrimitive,
// ...PrimitiveUP and ...IndexedPrimitiveUP: its SDK's slots 21 to 24). The addons plugin then walks its addons and, for
// each one loaded, builds the event's name as a std::string ("d3d_dp", "d3d_dip", "d3d_dpup", "d3d_dipup"), looks it
// up in that addon's events by its FNV-1a hash and frees the string, even when no addon has registered that event.
// With 18 addons that was about 43,000 lookups a frame in Al Zahbi (counted at the lookup, the test server,
// 2026-12-12). Skipping them freed about 2 ms of the game's thread a frame at 144 fps (its thread 98% busy without,
// 70% with) and 2.4 ms with 100 NPCs around (xiperf's profile). None of the addons in use registered a per-draw event.
//
// So those four slots of the plugin's vtable go to xiperf, which asks Ashita's own handler only while some loaded
// addon has a handler for that event, and otherwise answers as Ashita does when none has one (not blocked). Whether
// one has is looked up the plugin's way (its lock held, its list of addons, each one's events) at most every 50 ms
// for each event: an addon that registers one is called within 50 ms of it. Begin and end scene, present and every
// other event are Ashita's as before. Nothing in Ashita's code is changed: four pointers in its vtable, put back when
// switched off.
//
// Everything is found by its bytes in addons.dll (Ashita 4.3.2.1, its addons plugin 4.20): the vtable by its four thunks, each
// thunk's handler, the handler's per-addon call and the name it looks up, the lookup itself; with the offsets it
// relies on (the addon list +0x18, next +0x20, an addon's state +0x24 and its events +0xfc) fixed bytes in those
// patterns. Anything not found exactly so: nothing is changed.
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"

#define EXPORT __declspec(dllexport)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);

#define NEV 4
#define SLOT0 21   // Direct3DDrawPrimitive: the SDK's IPluginBase, slots 21 to 24 in order below
static const char* const kName[NEV] = { "d3d_dp", "d3d_dip", "d3d_dpup", "d3d_dipup" };
static const int kArgs[NEV] = { 0x0c, 0x14, 0x10, 0x20 };   // each slot's argument bytes (its ret)
// the plugin's thunk: push ebp; mov ebp,esp; mov ecx,[ecx+14] (the addon manager); test ecx,ecx; jne +6;
// xor al,al; pop ebp; ret <args>; pop ebp; jmp <handler>
#define THUNK "55 8b ec 8b 49 14 85 c9 75 06 32 c0 5d c2 %02x 00 5d e9"
#define THUNK_JMP 17
// the handler: mov esi,ecx; ...; push esi; call [EnterCriticalSection]; mov eax,[esi+18] (the first addon);
// test al,1; mov ecx,0; cmovne eax,ecx
static const char* kLock = "8b f1 89 b5 ? ? ? ? c7 85 ? ? ? ? 00 00 00 00 c6 85 ? ? ? ? 00 56 ff 15 ? ? ? ? 8b 46 18 a8 01 b9 00 00 00 00 0f 45 c1";
#define LOCK_IAT 28
// ... mov ecx,eax; call <per addon>; mov [ebp-..],al; cmp al,1
static const char* kEach = "8b c8 e8 ? ? ? ? 88 85 ? ? ? ? 3c 01";
// the next addon: mov ecx,[esi+20]; mov eax,[eax+ecx]
static const char* kNext = "8b 4e 20 8b 04 08";
// the per-addon call: cmp dword [edi+24],1 (loaded); jne; push <len>; xorps; mov [ebp-..],0; push <name>
#define EACH "83 7f 24 01 0f 85 ? ? ? ? 6a %02x 0f 57 c0 c7 85 ? ? ? ? 00 00 00 00 68 %02x %02x %02x %02x"
// ... lea eax,[ebp-..] (the name); push eax; lea ecx,[edi+fc] (its events); call <lookup>
static const char* kEvents = "8d 85 ? ? ? ? 50 8d 8f fc 00 00 00 e8";
// the lookup (operator[]: the node's value, the handlers' vector): push ebp; mov ebp,esp; and esp,-8; sub esp,8;
// lea eax,[esp]; push [ebp+8]; push eax; call; mov eax,[eax]; add eax,20; mov esp,ebp; pop ebp; ret 4
static const char* kLookup = "55 8b ec 83 e4 f8 83 ec 08 8d 04 24 ff 75 08 50 e8 ? ? ? ? 8b 00 83 c0 20 8b e5 5d c2 04 00";

// MSVC's std::string (x86): 16 bytes in place (or a pointer), its size, its capacity (15: in place)
typedef struct { char buf[16]; uint32_t size, cap; } MsStr;
typedef void** (__fastcall* Lookup_t)(void* events, void* edx, const MsStr* name);   // (thiscall, callee pops)
typedef void(WINAPI* Cs_t)(CRITICAL_SECTION*);

static void** g_slots;          // the vtable's slot 21, while xiperf's
static void* g_orig[NEV];       // the thunks
static Lookup_t g_lookup;
static int g_on;
static DWORD g_last[NEV];       // when each was last looked up (GetTickCount)
static int g_has[NEV];          // 1: some addon has a handler for it
static int g_checked[NEV];      // looked up at least once since switched on
static double g_skipped, g_passed, g_checks;

// 1 while a loaded addon has a handler for event i (the plugin's own walk, its lock held)
static int listens(uint8_t* mgr, int i) {
    MsStr name;
    memset(&name, 0, sizeof name);
    name.size = (uint32_t)strlen(kName[i]); name.cap = 15;
    memcpy(name.buf, kName[i], name.size);
    int any = 0;
    EnterCriticalSection((CRITICAL_SECTION*)mgr);
    uint32_t a = *(uint32_t*)(mgr + 0x18), next = *(uint32_t*)(mgr + 0x20);
    for (int n = 0; a && !(a & 1) && n < 4096; n++) {
        uint8_t* addon = (uint8_t*)a;
        if (*(int32_t*)(addon + 0x24) == 1) {
            void** v = g_lookup(addon + 0xfc, NULL, &name);
            if (v && v[0] != v[1]) { any = 1; break; }
        }
        a = *(uint32_t*)(addon + next);
    }
    LeaveCriticalSection((CRITICAL_SECTION*)mgr);
    return any;
}
// whether to give this draw to Ashita's handler
static int wanted(void* self, int i) {
    uint8_t* mgr = *(uint8_t**)((uint8_t*)self + 0x14);
    if (!mgr) return 0;   // (no manager: Ashita's thunk answers false too)
    DWORD now = GetTickCount();
    if (!g_checked[i] || now - g_last[i] >= 50) {
        g_has[i] = listens(mgr, i); g_last[i] = now; g_checked[i] = 1; g_checks++;
    }
    if (g_has[i]) { g_passed++; return 1; }
    g_skipped++;
    return 0;
}
typedef BOOL(__fastcall* Dp_t)(void*, void*, DWORD, UINT, UINT);
typedef BOOL(__fastcall* Dip_t)(void*, void*, DWORD, UINT, UINT, UINT, UINT);
typedef BOOL(__fastcall* Dpup_t)(void*, void*, DWORD, UINT, const void*, UINT);
typedef BOOL(__fastcall* Dipup_t)(void*, void*, DWORD, UINT, UINT, UINT, const void*, DWORD, const void*, UINT);
// (bool in al: Ashita's thunks set only al; the game's call reads al)
static BOOL __fastcall ev_dp(void* s, void* e, DWORD t, UINT a, UINT b) {
    return wanted(s, 0) ? ((Dp_t)g_orig[0])(s, e, t, a, b) : 0;
}
static BOOL __fastcall ev_dip(void* s, void* e, DWORD t, UINT a, UINT b, UINT c, UINT d) {
    return wanted(s, 1) ? ((Dip_t)g_orig[1])(s, e, t, a, b, c, d) : 0;
}
static BOOL __fastcall ev_dpup(void* s, void* e, DWORD t, UINT a, const void* v, UINT st) {
    return wanted(s, 2) ? ((Dpup_t)g_orig[2])(s, e, t, a, v, st) : 0;
}
static BOOL __fastcall ev_dipup(void* s, void* e, DWORD t, UINT a, UINT b, UINT c, const void* ix, DWORD f, const void* v, UINT st) {
    return wanted(s, 3) ? ((Dipup_t)g_orig[3])(s, e, t, a, b, c, ix, f, v, st) : 0;
}
static void* const kMine[NEV] = { (void*)ev_dp, (void*)ev_dip, (void*)ev_dpup, (void*)ev_dipup };

static int in_image(uint8_t* image, const void* p) {
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(image + *(const uint32_t*)(image + 0x3c));
    return (const uint8_t*)p >= image && (const uint8_t*)p < image + nt->OptionalHeader.SizeOfImage;
}
static uint8_t* rel_target(uint8_t* at) { return at + 5 + *(int32_t*)(at + 1); }   // (a call or jmp rel32 at at)

// addons.dll's vtable slot 21 (its four per-draw slots after it), the thunks checked, each one's handler and per-addon
// call and lookup as described above; lookup: the lookup. strict: its lock must be Windows' EnterCriticalSection
// (0 for the tests, which map the file without its imports). NULL if anything is not as expected.
void** xp_find_events(uint8_t* image, int strict, void** lookup) {
    if (!image || IsBadReadPtr(image, 0x400) || image[0] != 'M' || image[1] != 'Z') return NULL;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(image + *(const uint32_t*)(image + 0x3c));
    if (memcmp(nt, "PE\0\0", 4)) return NULL;
    // the thunks: each must be in the code exactly where a slot points; the vtable: the one place in the data where
    // four such pointers stand in order
    void** found = NULL;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    for (int s = 0; s < nt->FileHeader.NumberOfSections; s++) {
        if (sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
        uint8_t* at = image + sec[s].VirtualAddress;
        size_t len = sec[s].Misc.VirtualSize & ~3u;
        if (len < 16 || IsBadReadPtr(at, len)) continue;
        for (size_t k = 0; k + 16 <= len; k += 4) {
            void** v = (void**)(at + k);
            int ok = 1;
            for (int i = 0; i < NEV && ok; i++) {
                uint8_t* t = (uint8_t*)v[i];
                char pat[96];
                wsprintfA(pat, THUNK, kArgs[i]);
                ok = in_image(image, t) && !IsBadReadPtr(t, 24) && xi_find_in(t, 22, pat) == t;
            }
            if (!ok) continue;
            if (found) return NULL;   // (twice: not sure which)
            found = v;
        }
    }
    if (!found) return NULL;
    void* look = NULL;
    for (int i = 0; i < NEV; i++) {
        uint8_t* h = rel_target((uint8_t*)found[i] + THUNK_JMP);
        if (!in_image(image, h) || IsBadReadPtr(h, 0x300)) return NULL;
        uint8_t* lk = xi_find_in(h, 0x80, kLock);
        uint8_t* each = xi_find_in(h, 0x100, kEach);
        if (!lk || !each || !xi_find_in(h, 0x200, kNext)) return NULL;
        if (strict && **(void***)(lk + LOCK_IAT) != (void*)GetProcAddress(GetModuleHandleA("kernel32.dll"), "EnterCriticalSection")) return NULL;
        uint8_t* p = rel_target(each + 2);
        if (!in_image(image, p) || IsBadReadPtr(p, 0x100)) return NULL;
        // the name it looks up, by its address in the push
        const char* name = kName[i];
        int n = (int)strlen(name);
        uint8_t* str = NULL;
        for (int s = 0; s < nt->FileHeader.NumberOfSections && !str; s++) {
            if (sec[s].Characteristics & IMAGE_SCN_MEM_EXECUTE) continue;
            uint8_t* at = image + sec[s].VirtualAddress;
            size_t len = sec[s].Misc.VirtualSize;
            if (IsBadReadPtr(at, len)) continue;
            for (size_t k = 0; k + n + 1 <= len; k++) if (!memcmp(at + k, name, n + 1) && (k == 0 || at[k - 1] == 0)) { str = at + k; break; }
        }
        if (!str) return NULL;
        char pat[128];
        uint32_t sa = (uint32_t)(uintptr_t)str;
        wsprintfA(pat, EACH, n, sa & 0xff, (sa >> 8) & 0xff, (sa >> 16) & 0xff, sa >> 24);
        uint8_t* e = xi_find_in(p, 0x80, pat);
        uint8_t* ev = e ? xi_find_in(e, 0x60, kEvents) : NULL;
        if (!ev) return NULL;
        uint8_t* l = rel_target(ev + 13);
        if (!in_image(image, l) || IsBadReadPtr(l, 32) || xi_find_in(l, 32, kLookup) != l) return NULL;
        if (look && look != l) return NULL;   // (one lookup for all four)
        look = l;
    }
    if (lookup) *lookup = look;
    return found;
}

// on 1 / off 0. Returns 1 done (or already as asked), 0 its code not found in this addons.dll, -1 no Ashita addons
// plugin in this game (Windower).
EXPORT int xiperf_events(int on) {
    if (!on) {
        if (!g_on) return 1;
        for (int i = 0; i < NEV; i++) xp_unpatch(&g_slots[i], &g_orig[i], &kMine[i], sizeof(void*));   // (only those still xiperf's)
        g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    uint8_t* image = (uint8_t*)GetModuleHandleA("addons.dll");
    if (!image) return -1;
    void* look = NULL;
    void** slots = xp_find_events(image, 1, &look);
    if (!slots) return 0;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_events, &self);
    g_slots = slots; g_lookup = (Lookup_t)look;
    for (int i = 0; i < NEV; i++) { g_orig[i] = slots[i]; g_checked[i] = 0; }
    for (int i = 0; i < NEV; i++) {
        if (!xp_write(&slots[i], &kMine[i], sizeof(void*))) {
            while (--i >= 0) xp_write(&slots[i], &g_orig[i], sizeof(void*));
            return 0;
        }
    }
    g_on = 1;
    return 1;
}
// out[0] on, [1] draws not given to Ashita's addons (no addon had a handler), [2] given to it, [3] lookups of whether
// one has, [4] the events some addon has a handler for now (bits: 1 dp, 2 dip, 4 dpup, 8 dipup) (at least 5 doubles)
EXPORT void xiperf_events_stats(double* out) {
    int bits = 0;
    for (int i = 0; i < NEV; i++) if (g_has[i] && g_checked[i]) bits |= 1 << i;
    out[0] = g_on; out[1] = g_skipped; out[2] = g_passed; out[3] = g_checks; out[4] = bits;
}
// for the tests: the finder on an image (strict 0: its imports not resolved). Returns 1 found, 0 not.
EXPORT int xiperf_events_find(void* image) { return xp_find_events((uint8_t*)image, 0, NULL) != NULL; }
