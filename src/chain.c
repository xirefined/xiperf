// xiperf: its hooks in the suite's hook chain. The chain itself is the suite's shared xi_chain.c (xihdui's master copy,
// synced by its tools/suite.py; the contract is xihdui's docs/PROTOCOL.md), included here once with XI_CHAIN_REGISTRY:
// it keeps the table of xiperf's hooks and exports xi_chain_next and xi_chain_relink from it, so the other suite DLLs
// can walk past and relink xiperf's hooks. xiperf's other files reach it through these two:
//   xp_chain_register(hook, &next)          hook, and where it keeps the function it calls next
//   xp_chain_place(vtbl, slot, hook, &next) hook into vtbl[slot], by the suite's rules: on top, or under the hooks
//                                           there that are to be called first (ximap's); next set to what it calls.
//                                           Nothing done if it is in the chain already.
//   xp_chain_unhook(vtbl, slot, hook, next) hook out of vtbl[slot]: the slot put back when it is on top, else spliced
//                                           out. 1 when it is out of the chain (it may still be called by whoever held
//                                           it a moment ago: it stays loaded), 0 when it stays in as a pass-through.
#include <windows.h>
#include <stddef.h>
#define XI_CHAIN_REGISTRY
#include "xi_chain.c"

void xp_chain_register(void* hook, void** next) { xi_chain_register(hook, next); }
void xp_chain_place(void** vtbl, int slot, void* hook, void** next) { xi_chain_place(vtbl, slot, hook, next); }
int xp_chain_unhook(void** vtbl, int slot, void* hook, void* next) { return xi_chain_unhook(vtbl, slot, hook, next); }
