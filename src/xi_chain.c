/* xi_chain.c: the suite's hook chain, so several DLLs can hook the same Direct3D vtable slot and each leave it cleanly.
 * Shared by the suite's DLLs; the master copy is xihdui's (dll/xi_chain.c), copied into the others by xihdui's
 * tools/suite.py sync: change it there. Include it in one source file (everything in it is static); <windows.h> before.
 * docs/PROTOCOL.md describes the protocol.
 *
 * Each DLL exports, for its own hook functions:
 *   int xi_chain_next(void *hook, void **next)    1 and the function that hook calls next, or 0 (not one of its hooks)
 *   int xi_chain_relink(void *hook, void *next)   1 once that hook calls next instead, or 0
 *   int xi_chain_first(void *hook)                (optional) 1 while that hook is to be called before any other
 * The walks below ask the DLL a slot's hook is in (found by the hook's address) through those exports. A hook of a DLL
 * without them ends a walk.
 *
 *   xi_chain_has(vtbl, slot, mine)              1 while mine is in the slot's chain: on top, or below hooks that answer
 *                                               what they call
 *   xi_chain_place(vtbl, slot, mine, &my_next)  mine into the slot: on top of the vtable (the last placed is called
 *                                               first), or, when the hooks on top say they are to be first, just under
 *                                               the lowest of them (it is told to call mine). *my_next: what mine is to
 *                                               call, set before anything can call mine. Nothing done if mine is in the
 *                                               chain already (placing it again under a first hook would make it call
 *                                               itself).
 *   xi_chain_unhook(vtbl, slot, mine, my_next)  mine out: 1 when the vtable held mine (it then holds my_next) or the
 *                                               hook that called mine now calls my_next; 0 when that hook's DLL cannot
 *                                               be asked, and mine has to stay in the chain as a pass-through
 *   xi_chain_write(vtbl, slot, fn)              the slot set to fn (made writable for the write)
 *
 * With XI_CHAIN_REGISTRY defined before including it, it also keeps a table of the DLL's hooks and where each keeps
 * what it calls next (xi_chain_register(hook, &next)), and exports xi_chain_next and xi_chain_relink from it. */
#ifndef XI_CHAIN_C
#define XI_CHAIN_C
#ifndef XI_STATIC
#if defined(__GNUC__)
#define XI_STATIC static __attribute__((unused))   /* (a DLL need not use every one) */
#else
#define XI_STATIC static
#endif
#endif
#define XI_CHAIN_STEPS 32                       /* (the longest chain walked) */

typedef int (*xi_chain_next_t)(void *, void **);
typedef int (*xi_chain_relink_t)(void *, void *);
typedef int (*xi_chain_first_t)(void *);

/* the protocol's exports of the DLL holding fn; 0 if fn is in none */
XI_STATIC int xi_chain_dll(void *fn, xi_chain_next_t *nf, xi_chain_relink_t *rf, xi_chain_first_t *ff) {
    HMODULE m = NULL;
    if (!GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)fn, &m) || !m) return 0;
    if (nf) *nf = (xi_chain_next_t)(void *)GetProcAddress(m, "xi_chain_next");
    if (rf) *rf = (xi_chain_relink_t)(void *)GetProcAddress(m, "xi_chain_relink");
    if (ff) *ff = (xi_chain_first_t)(void *)GetProcAddress(m, "xi_chain_first");
    return 1;
}
XI_STATIC void xi_chain_write(void **vtbl, int slot, void *fn) {
    DWORD old;
    VirtualProtect(&vtbl[slot], sizeof(void *), PAGE_EXECUTE_READWRITE, &old);
    vtbl[slot] = fn;
    VirtualProtect(&vtbl[slot], sizeof(void *), old, &old);
}
XI_STATIC int xi_chain_has(void **vtbl, int slot, void *mine) {
    void *cur = vtbl[slot];
    for (int step = 0; step < XI_CHAIN_STEPS && cur; step++) {
        if (cur == mine) return 1;
        xi_chain_next_t nf = NULL; void *nx = NULL;
        if (!xi_chain_dll(cur, &nf, NULL, NULL) || !nf || !nf(cur, &nx) || !nx) return 0;
        cur = nx;
    }
    return 0;
}
XI_STATIC void xi_chain_place(void **vtbl, int slot, void *mine, void **my_next) {
    if (xi_chain_has(vtbl, slot, mine)) return;
    void *cur = vtbl[slot], *over = NULL; xi_chain_relink_t over_relink = NULL;
    for (int step = 0; step < XI_CHAIN_STEPS && cur; step++) {
        xi_chain_next_t nf = NULL; xi_chain_relink_t rf = NULL; xi_chain_first_t ff = NULL; void *nx = NULL;
        if (!xi_chain_dll(cur, &nf, &rf, &ff) || !ff || !nf || !rf || ff(cur) != 1 || !nf(cur, &nx) || !nx) break;
        over = cur; over_relink = rf; cur = nx;
    }
    *my_next = cur;
    if (over && over_relink(over, mine) == 1) return;
    *my_next = vtbl[slot];
    xi_chain_write(vtbl, slot, mine);
}
XI_STATIC int xi_chain_unhook(void **vtbl, int slot, void *mine, void *my_next) {
    void *cur = vtbl[slot];
    if (cur == mine) { xi_chain_write(vtbl, slot, my_next); return 1; }
    for (int step = 0; step < XI_CHAIN_STEPS && cur && cur != mine; step++) {
        xi_chain_next_t nf = NULL; xi_chain_relink_t rf = NULL; void *nx = NULL;
        if (!xi_chain_dll(cur, &nf, &rf, NULL) || !nf || !rf || !nf(cur, &nx) || !nx) return 0;
        if (nx == mine) return rf(cur, my_next);
        cur = nx;
    }
    return 0;
}

#ifdef XI_CHAIN_REGISTRY
#define XI_CHAIN_MAX 64
static struct { void *hook; void **next; } g_xi_hooks[XI_CHAIN_MAX];
static int g_xi_nhooks;
/* hook, and where it keeps what it calls next (read and written by the exports below) */
XI_STATIC void xi_chain_register(void *hook, void **next) {
    for (int i = 0; i < g_xi_nhooks; i++) if (g_xi_hooks[i].hook == hook) { g_xi_hooks[i].next = next; return; }
    if (g_xi_nhooks < XI_CHAIN_MAX) { g_xi_hooks[g_xi_nhooks].hook = hook; g_xi_hooks[g_xi_nhooks].next = next; g_xi_nhooks++; }
}
__declspec(dllexport) int xi_chain_next(void *hook, void **next) {
    for (int i = 0; i < g_xi_nhooks; i++) if (g_xi_hooks[i].hook == hook && *g_xi_hooks[i].next) { *next = *g_xi_hooks[i].next; return 1; }
    return 0;
}
__declspec(dllexport) int xi_chain_relink(void *hook, void *next) {
    for (int i = 0; i < g_xi_nhooks; i++) if (g_xi_hooks[i].hook == hook && *g_xi_hooks[i].next) { *g_xi_hooks[i].next = next; return 1; }
    return 0;
}
#endif
#endif
