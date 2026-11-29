// xiperf: leaving a Direct3D vtable chain cleanly (the protocol xihdui, ximap and xiperf share).
//
// When another hook was put into a slot after one of xiperf's, the vtable points at it and it calls xiperf's: putting
// the slot back would cut it out, so xiperf's hook used to stay as a pass-through until the game restarted. Instead,
// each of our DLLs answers two exports for its own hook functions:
//   int xi_chain_next(void *hook, void **next)    1 and the function that hook calls next, or 0 (not one of ours)
//   int xi_chain_relink(void *hook, void *next)   1 once that hook calls next instead, or 0
// Leaving a slot it is not on top of, xiperf walks the chain from the vtable down, asking each hook's DLL what it
// calls next; the one that calls xiperf's hook is told to call what xiperf's calls instead (xi_splice_out). A hook
// of a DLL without the protocol ends the walk, and xiperf's stays as a pass-through, as before.
//
// xiperf's hooks register where they keep the function they call next (chain_register), so these can be answered.
#include <windows.h>

int xi_write(void* at, const void* b, int n);   // util.c
#define EXPORT __declspec(dllexport)
#define CHAIN_MAX 32

static struct { void* hook; void** next; } g_hooks[CHAIN_MAX];
static int g_nhooks;

void chain_register(void* hook, void** next) {
    for (int i = 0; i < g_nhooks; i++) if (g_hooks[i].hook == hook) { g_hooks[i].next = next; return; }
    if (g_nhooks < CHAIN_MAX) { g_hooks[g_nhooks].hook = hook; g_hooks[g_nhooks].next = next; g_nhooks++; }
}

EXPORT int xi_chain_next(void* hook, void** next) {
    for (int i = 0; i < g_nhooks; i++) if (g_hooks[i].hook == hook && *g_hooks[i].next) { *next = *g_hooks[i].next; return 1; }
    return 0;
}
EXPORT int xi_chain_relink(void* hook, void* next) {
    for (int i = 0; i < g_nhooks; i++) if (g_hooks[i].hook == hook && *g_hooks[i].next) { *g_hooks[i].next = next; return 1; }
    return 0;
}

typedef int (*chain_next_t)(void*, void**);
typedef int (*chain_relink_t)(void*, void*);
// mine (in vtbl[slot]'s chain, calling my_next) taken out of it: 1 when done (the hook above it calls my_next now)
int xi_splice_out(void** vtbl, int slot, void* mine, void* my_next) {
    void* cur = vtbl[slot];
    for (int step = 0; step < 32 && cur && cur != mine; step++) {
        HMODULE m = NULL;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)cur, &m) || !m) return 0;
        chain_next_t nf = (chain_next_t)(void*)GetProcAddress(m, "xi_chain_next");
        chain_relink_t rf = (chain_relink_t)(void*)GetProcAddress(m, "xi_chain_relink");
        void* nx = NULL;
        if (!nf || !rf || !nf(cur, &nx) || !nx) return 0;
        if (nx == mine) return rf(cur, my_next);
        cur = nx;
    }
    return 0;
}

// Going in (2.36, as xihdui's hdui_chain_place): a DLL may say of a hook of its own
//   int xi_chain_first(void *hook)                1 while that hook should be called before others
// and xiperf goes in under the hooks on top that do, telling the lowest of them to call it. Never where its hook is in
// the chain already (left there as a pass-through by an earlier off, or placed under one that is first): placed again,
// it would be told to call itself, and the game would hang (xihdui 0.16.92).
typedef int (*chain_first_t)(void*);
// 1 while mine is somewhere in vtbl[slot]'s chain (on top, or under hooks that say what they call)
int xi_chain_has(void** vtbl, int slot, void* mine) {
    void* cur = vtbl[slot];
    for (int step = 0; step < 32 && cur; step++) {
        if (cur == mine) return 1;
        HMODULE m = NULL;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)cur, &m) || !m) return 0;
        chain_next_t nf = (chain_next_t)(void*)GetProcAddress(m, "xi_chain_next");
        void* nx = NULL;
        if (!nf || !nf(cur, &nx) || !nx) return 0;
        cur = nx;
    }
    return 0;
}
// mine into vtbl[slot], *my_next what it calls (set before anything calls mine): under the hooks that are to be first,
// else on top. 1 when placed; -1 when it was in the chain already (*my_next left as it is); 0 when it could not be written.
int xi_place(void** vtbl, int slot, void* mine, void** my_next) {
    if (xi_chain_has(vtbl, slot, mine)) return -1;
    void *cur = vtbl[slot], *over = NULL;
    chain_relink_t over_relink = NULL;
    for (int step = 0; step < 32 && cur; step++) {
        HMODULE m = NULL;
        if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)cur, &m) || !m) break;
        chain_first_t ff = (chain_first_t)(void*)GetProcAddress(m, "xi_chain_first");
        chain_next_t nf = (chain_next_t)(void*)GetProcAddress(m, "xi_chain_next");
        chain_relink_t rf = (chain_relink_t)(void*)GetProcAddress(m, "xi_chain_relink");
        void* nx = NULL;
        if (!ff || !nf || !rf || ff(cur) != 1 || !nf(cur, &nx) || !nx) break;
        over = cur; over_relink = rf; cur = nx;
    }
    *my_next = cur;
    if (over && over_relink(over, mine) == 1) return 1;
    *my_next = vtbl[slot];
    return xi_write(&vtbl[slot], &mine, sizeof mine);
}

// hook out of vtbl[slot]: the slot put back when it is on top, else spliced out. 1 when it is out of the chain (it
// may still be called by whoever held it a moment ago: it stays loaded), 0 when it stays in as a pass-through.
int xi_leave(void** vtbl, int slot, void* hook, void* next) {
    if (vtbl[slot] == hook) return xi_write(&vtbl[slot], &next, sizeof next);
    return xi_splice_out(vtbl, slot, hook, next);
}
