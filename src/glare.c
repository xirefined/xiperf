// xiperf: the game's light glare without waiting for the GPU.
//
// For each light it may draw a glare for (street lamps: Al Zahbi has fifty and more in view), FFXiMain (0x6c8b0)
// draws a 16x16 sample of the scene, copies it into a system-memory surface (CopyRects, 0x6c8fd), locks that
// straight away (LockRect, 0x6c91c) and counts its bright texels, then unlocks it (0x6c969). The lock waits for the GPU
// to finish everything queued before it: in Al Zahbi the game's thread spent about 60% of its time in that wait.
//
// The three calls go to xiperf instead, each with the same arguments (stdcall, like the methods):
//   0x6c8f9  mov ecx,[eax]; push edx; push eax; call [ecx+70h]   ->  push edx; push eax; call xiperf_glare_copy
//   0x6c918  mov edx,[edi]; push eax; push edi; call [edx+24h]   ->  push eax; push edi; call xiperf_glare_lock
//   0x6c966  mov eax,[edi]; push edi; call [eax+28h]             ->  push edi; call xiperf_glare_unlock
// glare_copy copies the sample into a surface of xiperf's own (DXVK only queues that copy) and, for the game's
// surface, keeps that light's sample from GL_LAG frames before in memory of its own; glare_lock hands the game that
// memory, so the game's surface is not touched (and nothing waits). xiperf's own surfaces are read GL_LAG frames
// later, when the GPU is long done with them. A glare's brightness follows a few frames late; nothing else changes.
// Each sample is kept for its light: the game's function runs with the light's object in ebp, which the copy's
// entry stub notes (1.9 matched lights by their order in the frame, and a light given another's sample flickered as
// lights came into view or the order changed). A light seen for the first time is given a blank sample (not visible)
// until its own is read back, GL_LAG frames on: 2.1 made the game's own copy and lock for it, and waited, and walking
// into a new area brought a burst of new lights (the hitches). It shows up those few frames late, as every light's
// brightness already follows.
//
// The same function is the game's visibility check for characters and doors, not only lights (its six callers: two
// in the effect generator, the flare element, the door actor, the character actor's OnDraw, and its OcclusionClip,
// which nothing calls). A character is checked every 4th frame (the frame counter & 3 against its own phase), its
// answer kept in between; 0 and it is not drawn. A blank sample for a new character would leave it undrawn until its
// next check, one cadence late: so the calls from OnDraw and the door actor go through xiperf_glare_actor, which notes
// the probe object, and a new one of theirs is given a full sample (drawn at once; where a wall is in front, the depth
// test hides it). The effects keep the blank: their glare draws without a depth test, so "visible" would flash it
// through a wall.
#include <windows.h>
#include <d3d8.h>
#include <stdint.h>
#include <string.h>
#include "xi_find.h"   // (the suite's shared pattern finder: xi_find, xi_find_in, xi_device)

#define EXPORT __declspec(dllexport)
#define GL_LAG 3
#define GL_MAX 160
#define GL_LIGHTS 512
#define GL_HASH 1024                                  // (a power of two, at least twice GL_LIGHTS)
int xp_write(void* at, const void* b, int n);         // util.c
int xp_unpatch(void* at, const void* orig, const void* mine, int n);

// The code from 0x6c8e5 to the unlock (in FFXiMain.dll 2026-10-05), found by its bytes: the copy, the lock, the loop
// counting bright texels and the unlock ("?": the rects' addresses, which move with the image)
static const char* kGlare = "6a 00 52 8b 80 bc 0e 00 00 8b 54 24 14 6a 01 68 ? ? ? ? 8b 08 52 50 ff 51 70 8b 44 24 0c 50 8b 08 ff 51 08 "
    "8b 7d 04 6a 10 8d 44 24 18 68 ? ? ? ? 8b 17 50 57 ff 52 24 85 c0 75 4a 8b 4c 24 14 c7 44 24 0c 08 00 00 00 53 8d 14 09 "
    "89 54 24 14 8b 54 24 1c 8d 4a 40 8b c2 3b d1 73 11 8b 18 83 c0 08 81 e3 80 00 00 00 03 f3 3b c1 72 ef 8b 4c 24 14 8b 44 "
    "24 10 03 d1 48 89 44 24 10 75 d5 8b 07 57 ff 50 28";
uint8_t* xp_find_glare(uint8_t* b) { return xi_find(b, kGlare); }   // (report.c)
typedef struct { uint32_t off, n; uint8_t orig[8]; } Site;   // (off: from where kGlare starts)
static const Site kCopy = { 0x14, 7, { 0x8b, 0x08, 0x52, 0x50, 0xff, 0x51, 0x70 } };     // 0x6c8f9
static const Site kLock = { 0x33, 7, { 0x8b, 0x17, 0x50, 0x57, 0xff, 0x52, 0x24 } };     // 0x6c918
static const Site kUnlock = { 0x81, 6, { 0x8b, 0x07, 0x57, 0xff, 0x50, 0x28 } };         // 0x6c966

static IDirect3DSurface8* g_stage[GL_LAG + 1][GL_MAX];
static const void* g_stkey[GL_LAG + 1][GL_MAX];      // whose sample each is (the light)
static IDirect3DDevice8* g_stage_dev;                // the device g_stage's surfaces were made with (NULL: none made)
static int g_n[GL_LAG + 1], g_slot, g_idx, g_last;
static unsigned g_fr;
// each light's latest sample read back (fmt 0: none yet)
typedef struct { const void* key; unsigned used; D3DFORMAT fmt; int bpp; uint8_t d[16 * 16 * 4]; } Light;
static Light g_lights[GL_LIGHTS];
static uint16_t g_lhash[GL_HASH];                    // each light's entry (index + 1) by its key, open addressing
static Light* g_cur;                                 // the light the game is copying, locking and unlocking now
const void* volatile g_glare_light;                  // ebp at the game's CopyRects call (entry stub)
static uint8_t* g_gbase;                             // where kGlare is (when on)
static uint8_t g_mine[3][8];                         // what xiperf wrote at the three calls
static int g_on;
static double g_total, g_why_fmt, g_new;
// The calls that check a character (XiSkeletonActor::OnDraw: the answer kept at +0x9f4) and a door (XiDoorActor), each
// "lea ecx,[esi+probe]; call <the check>; ...", found by their bytes (FFXiMain 2026-11-02: 0x100cc682, 0x100ac88e). The
// call's target is pointed at xiperf_glare_actor, which notes the probe object (ecx) and goes on to the game's check.
static const char* kActorCalls[2] = {
    "8d 8e f0 08 00 00 e8 ? ? ? ? 3b c5 89 86 f4 09 00 00",   // characters: cmp eax,ebp; mov [esi+9f4h],eax
    "8d 8e 8c 08 00 00 e8 ? ? ? ? 85 c0 0f 84",               // doors: test eax,eax; je
};
static uint8_t* g_actsite[2];                        // each call's rel32 (null: not found, or not on)
static uint8_t g_actorig[2][4], g_actmine[2][4];
void* g_probe_entry;                                 // the game's check, where the two calls went
const void* volatile g_actor_probe;                  // the probe object of the character or door being checked now
static int g_act_idx, g_act_last;
static double g_act_total, g_act_shown;
// In place of the check's address in the two calls: the probe object noted, then the game's check (thiscall, ecx kept).
EXPORT __attribute__((naked)) void xiperf_glare_actor(void) {
    __asm__ volatile ("movl %%ecx, %0\n\tjmp *%1" :: "m"(g_actor_probe), "m"(g_probe_entry));
}
static int g_why;                    // why the last call was passed on unchanged (0 none; see xiperf_glare_copy)

// xiperf's own surfaces let go of (made again as needed), and what was queued in them forgotten
static void ReleaseStages(void) {
    for (int k = 0; k <= GL_LAG; k++) {
        for (int i = 0; i < GL_MAX; i++) {
            if (g_stage[k][i]) { IDirect3DSurface8_Release(g_stage[k][i]); g_stage[k][i] = NULL; }
            g_stkey[k][i] = NULL;
        }
        g_n[k] = 0;
    }
    g_stage_dev = NULL;
}

static int Bpp(D3DFORMAT f) {
    if (f == D3DFMT_A8R8G8B8 || f == D3DFMT_X8R8G8B8) return 4;
    if (f == D3DFMT_R5G6B5 || f == D3DFMT_X1R5G5B5 || f == D3DFMT_A1R5G5B5 || f == D3DFMT_A4R4G4B4) return 2;
    return 0;
}
static unsigned HashOf(const void* key) { return (unsigned)(((uintptr_t)key >> 2) * 2654435761u) & (GL_HASH - 1); }
static void ClearLights(void) { memset(g_lights, 0, sizeof g_lights); memset(g_lhash, 0, sizeof g_lhash); }
// key's entry out of the hash (the run after it put back in place)
static void Unhash(const void* key) {
    unsigned h = HashOf(key);
    while (g_lhash[h] && g_lights[g_lhash[h] - 1].key != key) h = (h + 1) & (GL_HASH - 1);
    if (!g_lhash[h]) return;
    g_lhash[h] = 0;
    for (unsigned j = (h + 1) & (GL_HASH - 1); g_lhash[j]; j = (j + 1) & (GL_HASH - 1)) {
        uint16_t e = g_lhash[j];
        g_lhash[j] = 0;
        unsigned k = HashOf(g_lights[e - 1].key);
        while (g_lhash[k]) k = (k + 1) & (GL_HASH - 1);
        g_lhash[k] = e;
    }
}
// a light's entry (add: made, in place of an empty one or the one unused longest). Found by its key's hash; only a
// light seen for the first time looks through them all, for the one to replace.
static Light* FindLight(const void* key, int add) {
    if (!key) return NULL;
    for (unsigned h = HashOf(key); g_lhash[h]; h = (h + 1) & (GL_HASH - 1))
        if (g_lights[g_lhash[h] - 1].key == key) return &g_lights[g_lhash[h] - 1];
    if (!add) return NULL;
    Light* old = &g_lights[0];
    for (int i = 0; i < GL_LIGHTS && old->key; i++) if (!g_lights[i].key || g_lights[i].used < old->used) old = &g_lights[i];
    if (old->key) Unhash(old->key);
    memset(old, 0, sizeof *old);
    old->key = key; old->used = g_fr;
    unsigned h = HashOf(key);
    while (g_lhash[h]) h = (h + 1) & (GL_HASH - 1);
    g_lhash[h] = (uint16_t)(old - g_lights + 1);
    return old;
}

// The copy itself (the stub below jumps here once it has noted the light).
__attribute__((used)) static HRESULT __stdcall glare_copy(IDirect3DDevice8* dev, IDirect3DSurface8* src, const RECT* r, UINT n, IDirect3DSurface8* dst, const POINT* pt) {
    D3DSURFACE_DESC sd = { 0 }, dd = { 0 };
    int bpp = 0;
    g_cur = NULL;
    int why = !g_on ? 1 : (n != 1 || !r || pt || !src || !dst) ? 2 : (r->left || r->top || r->right != 16 || r->bottom != 16) ? 3 :
              (FAILED(IDirect3DSurface8_GetDesc(src, &sd)) || FAILED(IDirect3DSurface8_GetDesc(dst, &dd))) ? 4 :
              (dd.Width != 16 || dd.Height != 16) ? 5 : dd.Format != sd.Format ? 6 : !(bpp = Bpp(dd.Format)) ? 7 : g_idx >= GL_MAX ? 8 : 0;
    if (why) { g_why = why; g_why_fmt = (double)sd.Format * 1000 + dd.Format; return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt); }
    // another device than the one xiperf's surfaces were made with (the game made its device again): they are the old
    // device's, and a copy into them from this one fails (every light would fall back to the game's waiting copy for
    // the rest of the session), and they keep the old device alive. Let go of, made again with this one.
    if (dev != g_stage_dev) { ReleaseStages(); g_stage_dev = dev; }
    int i = g_idx++;
    g_total++;
    int actor = g_glare_light && g_glare_light == g_actor_probe;   // (a character's or door's check)
    g_actor_probe = NULL;
    if (actor) { g_act_idx++; g_act_total++; }
    g_stkey[g_slot][i] = g_glare_light;
    IDirect3DSurface8** st = &g_stage[g_slot][i];
    D3DSURFACE_DESC td;
    if (*st && (FAILED(IDirect3DSurface8_GetDesc(*st, &td)) || td.Format != dd.Format)) { IDirect3DSurface8_Release(*st); *st = NULL; }
    if (!*st && FAILED(IDirect3DDevice8_CreateImageSurface(dev, 16, 16, dd.Format, st))) *st = NULL;
    int queued = *st && SUCCEEDED(IDirect3DDevice8_CopyRects(dev, src, r, 1, *st, NULL));
    if (queued) g_n[g_slot] = i + 1; else g_stkey[g_slot][i] = NULL;   // (nothing to read back for this one)
    Light* l = FindLight(g_glare_light, 0);
    if (!l || l->fmt != dd.Format) {
        // new: a blank sample until its own comes back (only when that is on its way: else the game's own copy); a
        // character's or door's a full one (drawn at once)
        if (!queued || !g_glare_light || !(l = FindLight(g_glare_light, 1))) return IDirect3DDevice8_CopyRects(dev, src, r, n, dst, pt);
        memset(l->d, actor ? 0xff : 0, sizeof l->d);
        if (actor) g_act_shown++;
        l->fmt = dd.Format; l->bpp = bpp;
        g_new++;
    }
    l->used = g_fr;
    g_cur = l;
    return D3D_OK;
}
// In place of IDirect3DDevice8::CopyRects at 0x6c8fd: notes the light (the game's ebp), then the copy.
EXPORT __attribute__((naked)) void xiperf_glare_copy(void) {
    __asm__ volatile ("movl %%ebp, %0\n\tjmp %P1" :: "m"(g_glare_light), "i"(glare_copy));
}
// In place of IDirect3DSurface8::LockRect at 0x6c91c: while the light being read has a sample, xiperf's copy of it.
EXPORT HRESULT __stdcall xiperf_glare_lock(IDirect3DSurface8* s, D3DLOCKED_RECT* lr, const RECT* r, DWORD flags) {
    Light* l = g_cur;
    if (!l || !lr || (r && (r->left < 0 || r->top < 0 || r->right > 16 || r->bottom > 16))) {
        g_cur = NULL;   // (the real lock, so the real unlock after it: else the surface stays locked)
        return IDirect3DSurface8_LockRect(s, lr, r, flags);
    }
    lr->Pitch = 16 * l->bpp;
    lr->pBits = l->d + (r ? r->top * lr->Pitch + r->left * l->bpp : 0);
    return D3D_OK;
}
// In place of IDirect3DSurface8::UnlockRect at 0x6c969.
EXPORT HRESULT __stdcall xiperf_glare_unlock(IDirect3DSurface8* s) {
    if (g_cur) { g_cur = NULL; return D3D_OK; }
    return IDirect3DSurface8_UnlockRect(s);
}

// Each frame (game thread): the samples copied GL_LAG frames ago into the cache; their surfaces reused for this one's.
void glare_frame(void) {
    if (!g_on) return;
    g_last = g_idx;
    g_act_last = g_act_idx; g_act_idx = 0;
    g_fr++;
    int k = (g_slot + 1) % (GL_LAG + 1);
    for (int i = 0; i < g_n[k]; i++) {
        IDirect3DSurface8* st = g_stage[k][i];
        D3DSURFACE_DESC d;
        D3DLOCKED_RECT lr;
        Light* l;
        if (!st || !g_stkey[k][i] || FAILED(IDirect3DSurface8_GetDesc(st, &d)) || !(l = FindLight(g_stkey[k][i], 1)) ||
            FAILED(IDirect3DSurface8_LockRect(st, &lr, NULL, D3DLOCK_READONLY))) continue;
        int bpp = Bpp(d.Format);
        for (int y = 0; y < 16; y++) memcpy(l->d + y * 16 * bpp, (const uint8_t*)lr.pBits + y * lr.Pitch, 16 * bpp);
        IDirect3DSurface8_UnlockRect(st);
        l->fmt = d.Format; l->bpp = bpp; l->used = g_fr;
    }
    g_n[k] = 0; g_slot = k; g_idx = 0;
}

#define Patch xp_write
// the call's pushes kept, the vtable load dropped, the indirect call made a direct one to fn; mine: what was written
static void PatchCall(uint8_t* b, const Site* s, void* fn, uint8_t* mine) {
    uint8_t* c = mine;
    int pushes = s->n - 2 - 3;                          // (2: mov reg,[obj]; 3: call [reg+x])
    memcpy(c, s->orig + 2, pushes);
    c[pushes] = 0xE8;
    int32_t rel = (int32_t)((uint8_t*)fn - (b + s->off + s->n));
    memcpy(c + pushes + 1, &rel, 4);
    Patch(b + s->off, c, s->n);
}

// The device the loader holds, to judge by (Ashita's: the game is handed a layer of Ashita's in front of it, its
// methods in Ashita.dll, 2026-12-10); NULL: the game's (Windower's build, the tests).
static void* g_judge;
EXPORT void xiperf_glare_device(void* dev) { g_judge = dev; }
// Where a device's methods are, by most of its vtable's 97 entries (a hook moves only a few: xihdui's CopyRects, for
// one). Not where the vtable itself is: Windows' own Direct3D 8 makes its device's vtable in heap memory, its entries
// in d3d8.dll (a test program, 2026-12-10). Returns the module most entries are in (NULL: no device, or most are in no
// module, made at run time); name: its file name without the folder, or what was found instead.
#define DEV_SLOTS 97
static HMODULE DeviceModule(uint8_t* image, char* name, int n) {
    void* dev = g_judge ? g_judge : xi_device(image);
    void** vt;
    HMODULE seen[DEV_SLOTS], best = NULL;
    int count[DEV_SLOTS], kinds = 0, most = 0, none = 0;
    if (n) lstrcpynA(name, "not made yet", n);
    if (!dev || IsBadReadPtr(dev, 4) || !(vt = *(void***)dev) || IsBadReadPtr(vt, DEV_SLOTS * sizeof(void*))) return NULL;
    for (int i = 0; i < DEV_SLOTS; i++) {
        HMODULE m = NULL;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                                (LPCSTR)vt[i], &m) || !m) { none++; continue; }
        int k = 0;
        while (k < kinds && seen[k] != m) k++;
        if (k == kinds) { seen[kinds] = m; count[kinds++] = 0; }
        if (++count[k] > most) { most = count[k]; best = seen[k]; }
    }
    if (none >= most) { if (n) lstrcpynA(name, "no module (made at run time)", n); return NULL; }
    char p[MAX_PATH];
    DWORD k = GetModuleFileNameA(best, p, MAX_PATH);
    const char* f = p + k;
    while (f > p && f[-1] != '\\' && f[-1] != '/') f--;
    if (n) lstrcpynA(name, f, n);
    return best;
}
// Is the device a renderer's own, not a Direct3D 8's? Its methods are then elsewhere than in the d3d8.dll loaded: in
// another module, or in none (VanaCore's own renderers make the game's Direct3D 8 themselves; 0.9.49's D3D12 device's
// are in no module). Windows' own, DXVK, d3d8to9 and dgVoodoo2 each have theirs in the d3d8.dll. Such a renderer answers
// the game's copy its own way (VanaCore 0.9.46's D3D12: the copy costs 4 ms a frame in Al Zahbi with this fix on,
// 99 -> 71 fps; 0.9.49's: 2.1 ms, about 80 -> 67), so the fix stays out. 0 when the device isn't made yet, or is a
// loader's layer that hides what is behind it (Ashita.dll, Windower's Hook.dll: the game's device, when no other was
// given): then it is taken for a Direct3D 8.
static int OwnRenderer(uint8_t* image) {
    char name[MAX_PATH];
    HMODULE m = DeviceModule(image, name, sizeof name);
    if (!m) return lstrcmpiA(name, "not made yet") != 0;
    return m != GetModuleHandleA("d3d8.dll") && lstrcmpiA(name, "Ashita.dll") && lstrcmpiA(name, "Hook.dll");
}

int xp_own_renderer(uint8_t* image) { return OwnRenderer(image); }   // (the skinned vertices fix asks it too)

// on 1 / off 0. Returns 1 done, 0 not this FFXiMain build, -1 the device is a renderer's own (OwnRenderer); nothing
// changed for 0 and -1. Called on the game thread, the only one that runs this function of the game's, so no thread
// is inside the bytes while they change.
EXPORT int xiperf_glare(void* base, int on) {
    uint8_t* b = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    if (!on) {
        if (g_on && g_gbase) {
            // (each only while it is still xiperf's call: another tool's patch over it since is left)
            xp_unpatch(g_gbase + kCopy.off, kCopy.orig, g_mine[0], kCopy.n);
            xp_unpatch(g_gbase + kLock.off, kLock.orig, g_mine[1], kLock.n);
            xp_unpatch(g_gbase + kUnlock.off, kUnlock.orig, g_mine[2], kUnlock.n);
            for (int k = 0; k < 2; k++) if (g_actsite[k]) xp_unpatch(g_actsite[k], g_actorig[k], g_actmine[k], 4);
        }
        g_actsite[0] = g_actsite[1] = NULL;
        g_actor_probe = NULL;
        g_on = 0;
        ClearLights();
        g_cur = NULL;
        ReleaseStages();   // (made again when it is turned on)
        g_idx = 0;
        return 1;
    }
    if (g_on) return 1;
    if (!(b = xi_find(b, kGlare))) return 0;
    if (OwnRenderer(base ? (uint8_t*)base : NULL)) return -1;
    HMODULE self;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, (LPCSTR)&xiperf_glare, &self);
    g_gbase = b; g_idx = 0;
    ClearLights(); g_cur = NULL;
    PatchCall(b, &kCopy, (void*)xiperf_glare_copy, g_mine[0]);
    PatchCall(b, &kLock, (void*)xiperf_glare_lock, g_mine[1]);
    PatchCall(b, &kUnlock, (void*)xiperf_glare_unlock, g_mine[2]);
    // the character and door calls: each only when found once and calling the same check (else that one stays the
    // game's, and its new ones get the blank, as before)
    uint8_t* image = base ? (uint8_t*)base : (uint8_t*)GetModuleHandleA("FFXiMain.dll");
    g_actor_probe = NULL;
    for (int k = 0; k < 2; k++) {
        uint8_t* s = xi_find(image, kActorCalls[k]);
        g_actsite[k] = NULL;
        if (!s) continue;
        uint8_t* rel = s + 7;
        void* target = rel + 4 + *(int32_t*)rel;
        if (g_probe_entry && target != g_probe_entry) continue;
        g_probe_entry = target;
        memcpy(g_actorig[k], rel, 4);
        int32_t mine = (int32_t)((uint8_t*)xiperf_glare_actor - (rel + 4));
        memcpy(g_actmine[k], &mine, 4);
        Patch(rel, g_actmine[k], 4);
        g_actsite[k] = rel;
    }
    g_on = 1;
    return 1;
}
// out[0] on, out[1] samples last frame, out[2] samples in all, out[3] why the last one passed on was (0 none),
// out[4] its formats (source * 1000 + destination), out[5] lights seen for the first time, out[6] the character and
// door calls marked (0-2), out[7] their checks last frame, out[8] in all, out[9] new ones drawn at once (pass at
// least 10 doubles)
EXPORT void xiperf_glare_stats(double* out) {
    out[0] = g_on; out[1] = g_last; out[2] = g_total; out[3] = g_why; out[4] = g_why_fmt; out[5] = g_new;
    out[6] = (g_actsite[0] != NULL) + (g_actsite[1] != NULL); out[7] = g_act_last; out[8] = g_act_total; out[9] = g_act_shown;
}
// (report.c) the file name of the module the device judged by lives in (no folder), "" when it isn't made yet
void xp_device_module(char* out, int n) { DeviceModule(NULL, out, n); }
