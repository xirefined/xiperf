// xiperf: the game's gamepad search only when a device has come or gone.
//
// When the gamepad is on in the game's settings and the pad they name is not there (unplugged, switched off, or
// another pad in its place), the game looks for it again every 91 input polls (about 1.5 s at 60 fps): the poll
// (0x7445 in FFXiMain.dll 2026-11-02) counts at the input object's +0xda4 and, past 0x5a, calls the game's whole
// detection (0x83d0). That loads and frees the game's xinputdll.dll twice and asks DirectInput for every attached game
// controller (EnumDevices, class GAMECTRL), which walks every HID device's registry keys and properties: 100 to 130 ms
// in one frame on the game's thread, a hitch every 1.7 s for as long as the pad is missing (on the test server,
// 2026-11-30).
//
// What that search finds changes only when a device comes or goes. So the timer's call goes to xiperf instead, which
// calls the game's detection the first time and after Windows has said a device interface arrived or was removed
// (CM_Register_Notification, every interface class), and otherwise passes, as the detection does when it finds
// nothing (it returns 0, and the timer does not look at it). A pad plugged in is still found by the next tick, as
// before. Only the timer's call is changed: the detection at start-up and after a pad is lost are the game's own.
// Without CM_Register_Notification (before Windows 8; some Wine builds) nothing is changed.
#include <windows.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);

// the timer: mov ecx,[ebx+da4]; inc ecx; mov eax,ecx; mov [ebx+da4],ecx; cmp eax,5a; jle +11; mov ecx,ebx;
// mov dword [ebx+da4],0; call <detection>
static const char* kTimer = "8b 8b a4 0d 00 00 41 8b c1 89 8b a4 0d 00 00 83 f8 5a 7e 11 8b cb c7 83 a4 0d 00 00 00 00 00 00 e8";
#define TIMER_CALL 32
// the detection's start: mov al,[flag]; sub esp,7c; push ebx; xor ebx,ebx (checked at the call's target)
static const char* kDetect = "a0 ? ? ? ? 83 ec 7c 53 33 db";

// --- Windows' device notifications (cfgmgr32.dll, Windows 8 and later; declared here, found at run time)
typedef struct {
    DWORD cbSize, Flags, FilterType, Reserved;
    union { GUID ClassGuid; HANDLE hTarget; WCHAR InstanceId[200]; } u;
} NotifyFilter;
typedef DWORD(WINAPI* NotifyCb)(void* h, void* ctx, DWORD action, void* data, DWORD size);
typedef DWORD(WINAPI* Register_t)(NotifyFilter*, void*, NotifyCb, void**);
typedef DWORD(WINAPI* Unregister_t)(void*);
#define FILTER_DEVICEINTERFACE 0
#define FLAG_ALL_INTERFACE_CLASSES 1

typedef char(__fastcall* Detect_t)(void* self, void* edx);
static uint8_t* g_call;          // the timer's call instruction, while xiperf's
static int32_t g_rel;            // its rel32 as the game had it
static Detect_t g_detect;
static void* g_note;             // the notification's handle
static Unregister_t g_unreg;
static volatile LONG g_changed;  // 1: run the game's detection at the next tick
static int g_on;
static double g_ran, g_passed, g_changes;

static DWORD WINAPI on_device(void* h, void* ctx, DWORD action, void* data, DWORD size) {
    (void)h; (void)ctx; (void)data; (void)size;
    if (action <= 1) { InterlockedExchange(&g_changed, 1); g_changes++; }   // (0 arrived, 1 removed)
    return 0;
}

// the timer's call, made here: the game's detection when something came or went, else nothing found, as it says
static char __fastcall pad_tick(void* self, void* edx) {
    (void)edx;
    if (InterlockedExchange(&g_changed, 0)) { g_ran++; return g_detect(self, NULL); }
    g_passed++;
    return 0;
}

// the timer's call, when found and going to the game's search; else NULL (also used by report.c)
uint8_t* xp_find_pads(uint8_t* b) {
    uint8_t* t = b ? xi_find(b, kTimer) : NULL;
    if (!t) return NULL;
    uint8_t* call = t + TIMER_CALL;
    uint8_t* target = call + 5 + *(int32_t*)(call + 1);
    return !IsBadReadPtr(target, 16) && xi_find_in(target, 16, kDetect) == target ? call : NULL;
}

// for the tests: as if Windows said a device came
EXPORT void xiperf_pads_poke(void) { on_device(NULL, NULL, 0, NULL, 0); }

// on 1 / off 0. Returns 1 done (or already as asked), 0 not this FFXiMain build, -1 no device notifications here.
EXPORT int xiperf_pads(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (!g_on) return 1;
        int32_t mine = (int32_t)((uint8_t*)pad_tick - (g_call + 5));
        xp_unpatch(g_call + 1, &g_rel, &mine, 4);   // (only while the call is still xiperf's)
        if (g_note && g_unreg) g_unreg(g_note);
        g_note = NULL; g_on = 0;
        return 1;
    }
    if (g_on) return 1;
    uint8_t* call = xp_find_pads(b);   // (the call must go to the game's search)
    if (!call) return 0;
    int32_t rel = *(int32_t*)(call + 1);
    uint8_t* target = call + 5 + rel;
    HMODULE cfg = LoadLibraryA("cfgmgr32.dll");
    Register_t reg = cfg ? (Register_t)GetProcAddress(cfg, "CM_Register_Notification") : NULL;
    g_unreg = cfg ? (Unregister_t)GetProcAddress(cfg, "CM_Unregister_Notification") : NULL;
    if (!reg || !g_unreg) return -1;
    NotifyFilter f;
    memset(&f, 0, sizeof f);
    f.cbSize = sizeof f; f.Flags = FLAG_ALL_INTERFACE_CLASSES; f.FilterType = FILTER_DEVICEINTERFACE;
    void* h = NULL;
    if (reg(&f, NULL, on_device, &h) != 0 || !h) return -1;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_pads, &self);
    g_note = h; g_call = call; g_rel = rel; g_detect = (Detect_t)target;
    InterlockedExchange(&g_changed, 1);   // (the first tick: the game's own search, once)
    int32_t mine = (int32_t)((uint8_t*)pad_tick - (call + 5));
    if (!xp_write(call + 1, &mine, 4)) { g_unreg(h); g_note = NULL; return 0; }
    g_on = 1;
    return 1;
}
// out[0] on, [1] searches run (the game's), [2] searches passed (nothing came or went), [3] device changes Windows
// said (pass at least 4 doubles)
EXPORT void xiperf_pads_stats(double* out) { out[0] = g_on; out[1] = g_ran; out[2] = g_passed; out[3] = g_changes; }
