# xiperf: technical details

How each fix works, what was measured while making it, the full command list, and how to build, test and release. For installing and using xiperf, see the [README](README.md).

An Ashita v4 and Windower 4 addon of performance fixes for FFXI (made on FFXiMain.dll 2026-10-05), each a patch to the game's own code on its main thread. It shortens the freezes when zones, other players' gear and NPCs load, stops the game waiting on the GPU for its light glare (towns full of lamps ran at 40-50 fps), and logs what the game is doing during any long frame.

FFXI compresses each texture as it loads, in software, on its main thread. It uses the D3DX8 code it is built with (FFXiMain 0x2f2700-0x2f3800): x87 float code with error-diffusion dithering. That code runs inside the 500-700 ms freezes when loading into Jeuno. xiperf replaces it, and one other slow loader, with faster code of its own.

Every fix finds the code it patches by a pattern of that code's bytes, not at a fixed address (see [Finding the game's code](#finding-the-games-code)), so it still applies when a game update moves the code. Where the pattern is not there, or is there more than once, the fix changes nothing. Addresses in this file are 2026-10-05's.

## Map

### Contents

- [What it does](#what-it-does): each fix, its default, and how it works.
- [Measured](#measured): the encoder's speed and quality, frame times in the game, the Direct3D 8s compared, and VanaCore's own renderers.
- [Leaving chains cleanly](#leaving-chains-cleanly): how xiperf's hooks share the device with the suite's.
- [The settings window](#the-settings-window): its four tabs.
- [The addon test](#the-addon-test): what each Lua addon costs the game's thread.
- [The benchmark](#the-benchmark): the fixes on against off in the same scene.
- [The report](#the-report): what `/xiperf report` holds.
- [Commands](#commands): every command.
- [Finding the game's code](#finding-the-games-code): the pattern each fix looks for, and how to make one.
- [Ashita and Windower](#ashita-and-windower): one addon on two loaders, and the thread each switch is made on.
- [Build, test, install](#build-test-install): the build, the tests on each Direct3D 8, and the install.
- [Not shipped](#not-shipped): fixes tried and left out, and why.
- [Releases](#releases): versions, change files and how a release is made.

### Codemap

| Path | What |
|---|---|
| `src/xiperf.c` | the faster DXT encoder and bump maps, no compression, and the stall sampler |
| `src/texpool.c` | texture reuse |
| `src/glare.c` | light glare without waiting |
| `src/vblock.c` | model buffers without waiting |
| `src/sse.c` | SSE skinning |
| `src/skinbuf.c` | skinned vertices made in ordinary memory |
| `src/shadows.c` | characters' round shadows made only from the ground they fall on |
| `src/padscan.c` | the gamepad search |
| `src/loginwait.c` | the wait after the login screens, without its 60-frame steps |
| `src/addonevents.c` | Ashita's per-draw addon events, asked only while an addon has a handler (Ashita only) |
| `src/netcache.c` | network numbers from a copy |
| `src/priority.c` | the CPU priority |
| `src/x87.c` | the game's x87 code run as SSE2 (for Macs): when it goes in and comes back, and which functions are left out |
| `src/x87sse/` | x87sse, the converter it uses: vendored, never edited here (`src/x87sse/README.md` has the commit) |
| `src/sbguard.c` | the state-block guard |
| `src/profile.c` | `/xiperf profile`, and the game thread's CPU time (`xiperf_thread_ms`) |
| `src/report.c` | the PC's part of the report (`xiperf_env`) |
| `src/device.c` | what Windower does not give an addon, found by the DLL itself: the game's device, a clock, the draw distances |
| `src/later.c` | xiperf's own `Present` hook: the unload made at the next frame on the thread that draws (both loaders); every switch off in one call (`xiperf_unload_now`); on Windower the frame's own work at each `Present`, and the switches made at the next frame while the Lua waits (`src/render_call.h`) |
| `src/chain.c` | xiperf's hooks in the suite's hook chain |
| `src/util.c` | helpers the other files share (writing over code, putting it back only while it is still xiperf's, telling a return address) |
| `src/xi_find.h`, `src/xi_chain.c`, `src/render_call.h`, `tests/test_render_call.c` | the suite's shared code (from xihdui, by its `tools/suite.py sync`): finding the game's code and device by pattern; the hook chain; calls made on the thread that draws, and their test |
| `src/windower/` | Windower's build: `lua_module.c` (the DLL as a Lua C module) and `luacore.def` (its `LuaCore.dll` import list) |
| `addon/xiperf.lua` | Ashita's entry: it loads the DLL and wires up the events and commands |
| `addon/xiperf_core.lua` | the addon itself, the same on both loaders (switches, settings, commands, status, the stall log, the profile, the benchmark, the addon test) |
| `addon/xiperf_native.lua` | the DLL's exports through ffi, as `N` (Ashita) |
| `addon/xiperf_ui.lua` | the settings window (Ashita) |
| `addon/xiupdate.lua`, `addon/xireport.lua` | the update check (Ashita) and the report's first part; the same files in every mod of the suite (changed in xihdui) |
| `windower/xiperf/xiperf.lua`, `windower/MANIFEST` | Windower's entry; the files its zip and install take |
| `build.sh` | builds both DLLs and the test program, and runs the tests |
| `install.ps1` | build, test, then copy to Ashita, Windower or both (one run, one version) |
| `release.sh` | the release zips, from a release as made |
| `tools/ci.sh` | the checks that need no game (GitHub runs them) |
| `tools/unpack.py` | FFXiMain.dll unpacked into the image the tests run on |
| `tools/wrappers.sh` | the device test on d3d8to9 and dgVoodoo2 |
| `tools/xiver.py`, `tools/test_xiver.py` | the version, the change files and the changelog (the suite's own); its tests |
| `tools/sweep.py` | TrueFPS frame captures matched to `/xiperf mark` labels |
| `tests/test.c` | the C test: the encoders against the game's D3DX, every fix in and out on the image, the device test |
| `tests/fake_ashita.c`, `tests/fake_d3d9.c` | stand-ins for `Ashita.dll` and `d3d9.dll` in the test |
| `tests/test_x87.c`, `tests/fake_plugin.c` | the x87 conversion beside the loaders, on the image: what looks for the game's code or changes it while the copies are in use; a stand-in plugin |
| `tests/run.sh` | the Lua tests and every Lua file's syntax |
| `tests/test_addons.lua`, `tests/test_ui.lua`, `tests/test_windower.lua` | the addon test's sequence; the settings window under a stand-in imgui; Windower's build under a stand-in Windower |
| `tests/lua51_check.lua`, `tests/test_xireport.lua` | the Windower files are plain Lua 5.1; the shared report |
| `changes/` | the changelog's lines of the changes waiting for the next release |
| `.github/workflows/` | `checks.yml` (each push and pull request), `prepare-release.yml` (a release made on GitHub) and `release.yml` (its GitHub release); the suite's own |
| `docs/commands.md` | every command and setting |

### Invariants

**Invariant:** patches to the game's code and hooks into the device's vtables go in and come out on the thread that draws, never on the thread a command came on. On Ashita the entry file makes the load and each command at a `d3d_present`, and hands the unload to the DLL (`src/later.c`). On Windower the module makes each fix's switch at the next `Present` (`src/windower/lua_module.c`, `src/render_call.h`), never on the Lua thread, and the Lua never waits for it (Windower's render thread may be waiting for the Lua thread). The frame's own work (the glare read-back, the profile's end, the frame clock) is made by xiperf's own `Present` hook on both loaders' thread that draws (Ashita's `d3d_present`; Windower's `src/later.c`), so the stall log and the profile sample that thread.

**Invariant:** no fix writes at a fixed address. Each finds its code with `xi_find`, and a pattern that is missing or found twice leaves the fix off with nothing written. The addresses in this file are 2026-10-05's, for reading only.

**Invariant:** a fix that comes out leaves the game's code as it was, byte for byte. `tests/test.c` checks this for the encoder, no compression, the glare and the model buffers. It puts back only bytes that are still the ones it wrote (`xp_unpatch`): another tool's patch made over the same place since is left as it is.

**Invariant:** a converted function's first 5 bytes are in no pattern xiperf has read, and it holds no address outside the game but xiperf's. Before any DLL's code runs for the first time, and before a DLL is gone, the game's code is back in place. Conversion and checks happen only at xiperf's own `Present` hook, on the thread that draws. `tests/test_x87.c` checks each.

**Invariant:** texture reuse's `Release` hook never calls into the device. Only the game's own `CreateTexture` calls get a texture back; every other caller's goes straight through. The device test checks both.

**Invariant:** `addon/xiperf_core.lua` names no loader. It is plain Lua 5.1, and reaches the DLL only through `N` and the loader only through its host. `tests/lua51_check.lua` checks the Lua 5.1 part.

**Invariant:** every build's DLL has its own name (`xiperf-<version>.dll`, `xiperf-<version>-windower.dll`). The game keeps a pinned DLL loaded, so a reused name would run the old code. `install.ps1` names it from `tools/xiver.py build`, and the addon removes older DLLs when it loads.

**Invariant:** the suite's shared files are changed only in xihdui. Its `tools/suite.py sync` copies them here. They are `src/xi_find.h`, `src/xi_chain.c`, `addon/xiupdate.lua`, `addon/xireport.lua`, `tests/lua51_check.lua`, `tests/test_xireport.lua`, `tools/xiver.py`, `tools/test_xiver.py`, `docs/ai.md` and the three workflows.

## What it does

| Part | Default | What changes |
|---|---|---|
| Faster DXT encoder | on | D3DX's DXT1, DXT3 and DXT5 block encoders jump to xiperf's: 3-4x faster, lower colour error, same block format and memory |
| Faster bump maps | on | The height-map to normal-map generator (0x1e0a0) is replaced by an SSE copy giving identical texels, about 3-4x faster |
| Compression off | on (remembered; `/xiperf compression on` turns compression back on) | Textures stay uncompressed: no encoding at all, sharper, 4x the memory per texture (2x for 16-bit) |
| Model buffers without waiting | on | The game's model vertex buffer is locked with DISCARD and refilled from the game's own copy, instead of waiting for the GPU |
| Skinned vertices | on (`/xiperf skin off` puts the game's way back) | Characters' skinned vertices are written into ordinary memory and copied into the game's locked vertex buffers in one pass, instead of straight into them (see [Skinned vertices](#skinned-vertices)) |
| Character shadows | on (`/xiperf shadows off` puts the game's way back) | The round shadow under each character is made only from the ground meshes it falls on (see [Character shadows](#character-shadows)) |
| SSE skinning | on | Sets the game's own "CPU has SSE" flag, which its 2000s detection only sets on Intel CPUs, so characters are skinned with its SSE code instead of x87 |
| Network numbers from a copy | on | Windows' GetIfTable, which PlayOnline's core calls from the game's thread for the Network window, answered from a copy refreshed every 500 ms off it. Not under Wine, whose GetIfTable has no room at its start for the hook: said as off here, not as a fault |
| Texture reuse | on (remembered) | A texture the game lets go of, of the kinds it makes (managed, 32x32 and up), is kept and handed back the next time it makes one of that kind, instead of DXVK making one anew |
| State-block guard | on (remembered) | What the game's state blocks save (textures, vertex and index buffers) is held until the block is deleted, so a block applied later never binds freed memory on DXVK (see [State-block guard](#state-block-guard)) |
| Light glare without waiting | on | The game's per-light 16x16 brightness read-back is given the sample from a few frames before instead of waiting for the GPU |
| Gamepad search | on (`/xiperf pads off` puts the game's way back) | While the gamepad set in the game's settings is missing, the game looks for it only after Windows says a device was plugged in or out, not every 1.5 s (see [Gamepad search](#gamepad-search)) |
| Login wait | on (`/xiperf login off` puts the game's way back) | After a character is picked, the game logs in as soon as its fade to black is done, not at the end of a 60-frame step and one more (see [Login wait](#login-wait)) |
| Addon draw events (Ashita only) | on (`/xiperf events off` puts Ashita's way back) | Ashita's addons plugin is given a draw call only while one of its addons has a handler for that draw event (see [Addon draw events](#addon-draw-events)) |
| CPU priority | above normal (remembered) | The game's process runs before other programs' when the CPU is busy (see [CPU priority](#cpu-priority)) |
| x87 code (for Macs) | auto: exact on a Mac, off elsewhere (remembered) | The game's x87 functions run as SSE2 copies made in memory (see [The x87 code](#the-x87-code)) |
| Stall sampler | on, 50 ms | Frames over the threshold are written to `stalls.log` (at most one every 2 s; past 1 MB it becomes `stalls.old.log`): where the game thread was, and what DXVK's threads and any other thread inside Direct3D were doing |

### The encoder

D3DX calls one encoder per format through a codec object, each as `encode(out, 16 RGBA floats) -> 0`:

| Format | Entry |
|---|---|
| DXT1 | 0x2f379c |
| DXT3 | 0x2f37b4 (DXT2's wrapper calls it) |
| DXT5 | 0x2f38c8 (DXT4's wrapper calls it) |

Each entry gets a `jmp` into xiperf's DLL. The encoder is written for this project:
- principal-axis endpoints;
- one least-squares refinement, skipped when the fit is already within about 2 levels per channel;
- exact-match tables for single-colour blocks;
- DXT1 transparency exactly as D3DX does it (alpha below 0.5 is transparent: 3-colour mode; an all-transparent block is `0000 FFFF FFFFFFFF`).

### No compression

FFXiMain's texture creation (0x39a80) sends most textures to its compressed path: every palette texture that has a palette goes there, whatever its category (0x39b5e). That path asks D3DX for a 'DXT3' texture (0x39c68) or a 'DXT1' one (0x39cf9). xiperf rewrites those two format constants to the uncompressed path's formats (A8R8G8B8 and A1R5G5B5), so D3DX converts straight to plain texels.

It only affects textures created after the switch. FFXI is a 32-bit process (about 4 GB of address space, and managed textures keep a system-memory copy), so watch the address-space figure in `/xiperf` in crowded zones. The game's `pol.exe` (Square Enix's and Ashita's bootloader copy) is large-address aware, so on 64-bit Windows it has the whole 4 GB, not 2 GB; texture reuse keeps nothing past 80% of it.

### Light glare

FFXiMain's visibility check (0x6c8b0) draws a 16x16 sample of the scene into a render target, copies it into a system-memory surface (CopyRects, 0x6c8fd) and locks that straight away (0x6c91c) to count its bright texels: 0 hidden to 256 fully visible. The lock waits for the GPU to finish everything queued before it. Al Zahbi has fifty and more lights in view: the game's thread spent about 60% of its time in that wait, at 40-50 fps (`/xiperf profile`).

Each check has its own object (the game's constructor 0x6c260), so its own surface. It's reached through 0x6c280, from six places (names from xi-on-anything's function list for an older build, matched by position):

| Caller | What the count does |
|---|---|
| The effect generator, twice (0x4a960, 0x4e6ff) | a glare's brightness, or whether it's drawn |
| The flare element (0x54ae2) | whether it's drawn; the only caller that can check at the sky's depth (the sun's flare) |
| The door actor (0xac894) | 0: the door isn't drawn |
| The character actor's OnDraw (0xcc688) | kept at the actor's +0x9f4; 0: the character isn't drawn |
| The character actor's OcclusionClip (0xcd011) | nothing calls the code that calls it |

A character is checked every 4th frame (the game's frame counter & 3 against the actor's own phase) and its answer kept in between, so the game already acts on answers up to 3 frames old.

xiperf rewrites the three calls, each keeping its pushes and calling xiperf directly with the same arguments:

| Site | Game's code | Becomes |
|---|---|---|
| 0x6c8f9 | `mov ecx,[eax]; push edx; push eax; call [ecx+70h]` (CopyRects) | `push edx; push eax; call xiperf_glare_copy` |
| 0x6c918 | `mov edx,[edi]; push eax; push edi; call [edx+24h]` (LockRect) | `push eax; push edi; call xiperf_glare_lock` |
| 0x6c966 | `mov eax,[edi]; push edi; call [eax+28h]` (UnlockRect) | `push edi; call xiperf_glare_unlock` |

The copy goes into a surface of xiperf's own (DXVK only queues it). For the game's surface, xiperf keeps that light's sample from 3 frames before in its own memory, and the lock hands the game that memory: the game's surface is not touched, so nothing waits. xiperf's own surfaces are read 3 frames later, when the GPU is done with them. A glare's brightness follows about 4 frames late; nothing else changes. Samples are kept per light: the game's function runs with the light's object in ebp, which `xiperf_glare_copy` (a two-instruction stub) notes before the copy. A light seen for the first time gets a blank sample (not visible) until its own comes back, so it too appears about 4 frames late instead of making the game wait. That's right for the effects: their glare draws without a depth test, so "visible" at once could flash it through a wall.

xiperf's own surfaces belong to the device they were made with. If the game is seen copying with another device (made again), they are all let go of and made again with the new one, as texture reuse does with its pool: a copy from one device's surface into another's fails on Windows' Direct3D 8, so every light would fall back to the game's waiting copy for the rest of the session, and the old surfaces would keep the old device alive. On DXVK such a copy happened to work in the device test. The device test makes a second device, and checks that its lights are read back without waiting and that the first device is no longer held. Whether the game makes its device again at all: in FFXiMain.dll (2026-12-03), its only CreateDevice calls are in the start-up code that makes the window and its graphics object, which tries a second time only when the first fails, and no Reset of its device was found; a Present that returns D3DERR_DEVICELOST is logged and tried again. Not yet checked in a running game (alt-tab out of exclusive full screen, a loader or wrapper that makes the device again).

For a character or a door a blank sample would mean not drawn until its next check, a cadence late. So the calls from the character's OnDraw and from the door actor (found by their bytes: `lea ecx,[esi+8f0h]; call ...; cmp eax,ebp; mov [esi+9f4h],eax` and `lea ecx,[esi+88ch]; call ...; test eax,eax; je`) are pointed at `xiperf_glare_actor`, which notes the check's object (ecx) and jumps on to 0x6c280. A new one of theirs gets a full sample: drawn at once, and where a wall is in front, the depth test hides it. After that a character's answer follows about 4 frames late, as a glare's does: one coming out from behind a wall is drawn about 4 frames later than the game alone would. A late answer moves each change once; it can't make a character flicker (that took another object's sample, which 1.9's samples by order gave lamps). Either call not found, or calling something else than the other: that one is left alone and its new ones get the blank, as before. `/xp status all` counts the checks and the new ones drawn at once.

What the fix gains depends on the Direct3D 8 ([Direct3D 8s compared](#direct3d-8s-compared)). Under Ashita, with the rest of xiperf on: DXVK 78 to 141 fps (+81%), d3d8to9 on DXVK's Direct3D 9 +73%, d3d8to9 on Windows' Direct3D 9 +21%, dgVoodoo2 +9% on Direct3D 11 and +12% on Direct3D 12, and Windows' own Direct3D 8 about -1%. DXVK's own work is cheap, but its lock waits longest: under VanaCore, in a lamp-lit Al Zahbi without xiperf, the game's own work per frame was 10.4 ms on DXVK against 4.3 ms on Windows' Direct3D 8. On Windows' Direct3D 8 the wait only moves, from the game's lock into xiperf's own copy (CopyRects 0.12 to 1.65 ms a frame there). The fix stays on with every Direct3D 8: it gains on all the others, and costs about 1% on Windows' own, measured with one graphics driver.

It stays out where the game's device is a renderer's own: VanaCore's D3D11 and D3D12 renderers implement the game's Direct3D 8 themselves, in `VanaCore.Core.dll`, and answer the check their own way (by default "visible", with no read-back). There the fix's copy only costs: on D3D12, 4 ms of CopyRects a frame, 99-102 fps with the fix off against 69-77 with it on ([VanaCore's own renderers](#vanacores-own-renderers)). Switching it on, `xiperf_glare` looks up the module most of the device's 97 methods are in (`GetModuleHandleEx` on each vtable entry; a hook moves only a few, such as xihdui's CopyRects). When that isn't the `d3d8.dll` loaded, or most are in no module (made at run time), it writes nothing and returns -1. It goes by the methods, not by where the vtable is: Windows' own Direct3D 8 makes its device's vtable in heap memory, with its entries in `d3d8.dll`. The device judged is the loader's: on Ashita its own (`xiperf_glare_device`, from `AshitaCore:GetDirect3DDevice()`), because the game is handed a layer of Ashita's in front of it, whose methods are in `Ashita.dll`; on Windower the game's (`xi_device`). A device not made yet, or one in a loader's layer (`Ashita.dll`, Windower's `Hook.dll`), counts as a Direct3D 8's. Windows' own, DXVK, d3d8to9 and dgVoodoo2 each have their methods in that `d3d8.dll`: the device test checks each one's device, a heap vtable with a Direct3D 8's methods and two hooked elsewhere, and stand-ins whose methods are in another module or none. On the test server under Ashita (2026-12-10), with DXVK and with Windows' own, the fix stayed on, and the report said the game's device is in `Ashita.dll` and Ashita's in `d3d8.dll`. Under VanaCore 0.9.49 (2.50.150, the same day) it stayed out on D3D12 (`Off here: light glare.`; the game's device not found by xiperf's finder, Ashita's methods in no module) and stayed on with the original renderer on DXVK (both devices the same object, in `d3d8.dll`). `/xp status` then says `Off here: light glare.`, not `Not working`; the settings window greys the switch with the reason and doesn't count it under Problems; the load line leaves it out. `/xp report` names the modules: on Ashita both devices' (`the game's in Ashita.dll, Ashita's in d3d8.dll`), on Windower the game's (`device: d3d8.dll`).

### Texture reuse

Walking into new areas, the game makes textures as models and gear load (D3DX's CreateTexture) and lets go of others. Profiled, the making was half the frames still dropped at 120 fps: 152 textures in 30 s, and 101 of their 103 ms fell in the slow frames, in batches of 5-11 (3-7.5 ms a frame). Filling them was negligible (7,337 locks, 9 ms). Nearly all were A8R8G8B8, managed, 6 levels: 128x128, 128x64 and 128x256, about 1 ms each and up to 7 (DXVK getting fresh memory); 64x64 ones took 0.02 ms.

xiperf hooks the device's CreateTexture and the textures' Release (one vtable entry each; CreateTexture placed by the suite's rules, under hooks that are to be called first). A texture of a kind it keeps (managed, no usage flags, at least 32x32, at most 512 a side) made through the hook is noted; when the game lets go of its last reference to it, xiperf keeps it instead (the game is told 0), at most 48 of a kind and 48 MB in all with compression on, 24 MB with it off (uncompressed textures are 4x the size, and a managed one keeps a copy in system memory too, in a 32-bit process), and nothing at all while the process's address space is more than 80% used (what is kept is let go of then). The next CreateTexture of that kind gets it back, its level of detail and priority set to 0, after its description is checked again. The game (D3DX) writes every level of a new texture before using it, so what it held before never shows. A texture still bound to a texture stage is kept like any other: binding takes a reference of the device's own, not one the game sees (the game's last Release says 0 while it is bound, with Windows' Direct3D 8 and with DXVK alike), so the pool's reference keeps it alive whatever the device does. DXVK's state blocks hold plain pointers, so a block applied after its texture was freed leaves a stage holding freed memory, and a GetTexture there can crash the game. So nothing in the Release calls into the device, and the test checks it makes no GetTexture call. The Release counts through the texture's own `AddRef` (its vtable's now), never a copy taken when the hook went in: that copy could be the state-block guard's hook for a kind it later gives to vertex buffers (after `/xp blocks off` and on), and the device test runs that sequence. Off (`/xiperf reuse off`), the kept ones are let go of and every call goes straight through.

The pool is trimmed (over its budget, or the address space low) only on the game's own CreateTexture calls, on the thread that draws, as everything else in it is: another caller may be on another thread, and the pool has no lock. A game call with another device than the one the kept textures were made by (the game made its device again) lets all of them go first: a texture is never handed to a device it was not made by.

Only the game's own textures are kept and handed back. The hooked CreateTexture is the device's, so every caller in the process goes through it: Ashita's fonts and primitives, and other addons (xihdui, ximap), which may not write every level of a new texture as D3DX does. A texture is handed back, or noted to be kept, only when the call came from FFXiMain.dll's code. The game's calls reach the hook through Ashita's device (Ashita.dll passes them on to the real one), and maybe through other hooks above xiperf's (its own profile's, or a DLL of the chain protocol below). So when the call's return address is in such code, xiperf looks up the stack for the call that reached it: a return address after a call instruction with all six of the request's arguments (size, levels, usage, format, pool) above it, as a hook passing the call on gives them. Any other caller's call goes straight through (`/xiperf status all` counts them: "not the game's"). The device test checks this with a stand-in `Ashita.dll` (`tests/fake_ashita.c`): the game's call through it under a 3 KB frame is served, and a texture it makes itself is not.

`xiperf_texpool_generation()` (an export, `unsigned` and no arguments) counts the textures handed back out of the pool. An addon that keeps anything by texture address (a cache of what it found in a texture, say) can clear it when the count moves: an address it saw may now be another texture.

What the making costs: DXVK waits about 6 ms once a frame, on the first texture made anew in it (the game thread in a kernel wait under d3d9.dll), whatever its size; the others made in that frame take 0.03 ms. Every size from 32x32 is kept, so past the first minutes nearly none is made anew.

Tested on a real device with Windows' Direct3D 8 and with the game's DXVK (`build.sh` runs both when it finds the game's `d3d8.dll`/`d3d9.dll`): kept and handed back, one reference, the right size and levels, small ones let go of, bound ones kept with no call into the device, a profile's hooks on top and off again, off putting everything back.

### CPU priority

`src/priority.c`, 2.38. The game's work is mostly one thread: its main loop, which also makes the Direct3D 8 calls that DXVK takes on. So a busy PC can show low CPU use overall (one of 16 threads is about 6%) while that thread waits its turn. Measured with three test clients, builds in WSL and other programs running (2026-11-29): each logical CPU 44-87% busy, the busiest game's main thread at 99% of one, and every game at Windows' normal priority (8), the same as the background work.

xiperf sets its own process's priority class (`SetPriorityClass`; it runs inside the game, so no extra rights are needed): normal, above normal (the default) or high. Above normal runs the game's threads before normal programs, which get what is left. High goes further: Windows' own work at normal priority waits for the game too, so it is for playing, not for leaving the game running in the background. The class the process had before xiperf first set one is kept: unload and `/xp off` put it back, and `/xp on` sets the remembered one again.

Both loaders hook `SetPriorityClass` in the game's process (Ashita in Ashita.dll, Windower in Hook.dll). Ashita's hook takes the call and leaves the class as it was, so from 2.38 to 2.45 the priority never took on Ashita, while `/xp priority` said it had (found 2026-11-29: `/xp report`'s "Windows says normal", base priority 8 from outside). Since 2.49 xiperf reads the class back after each change; when it did not change, xiperf sets it again with ntdll's `NtSetInformationProcess` (`ProcessPriorityClass`, what `SetPriorityClass` itself calls), past any hook in kernel32 or KernelBase, and reads it back again. A job that fixes the priority class holds it whatever is called: then `/xp priority` says so and nothing is remembered. `xiperf_priority_held` gives what xiperf can tell (bits: 1 its own job fixes the class, 2 a jump at the start of `SetPriorityClass`, 4 the last change did not take), and `xiperf_priority_hook` names the module a hook's jump goes into, for the report. Tests: a job that fixes the class (the test run again inside one), and a hook placed in KernelBase that takes the call and does nothing.

### The x87 code

`src/x87.c` hosts `src/x87sse`, for Macs. The x87 is the floating-point unit FFXiMain.dll is compiled for. SSE2 is what newer code uses.

#### Why it is slow there

On an Apple silicon Mac, Rosetta runs SSE2 code at about a PC's speed but emulates the x87 in software. In a small test program on one, a 4x4 matrix product took 4,800 ns in x87 code and 25 ns in SSE2 code; on a PC, 96 and 19. The game's work per frame in Al Zahbi was 44 ms there and 1.0 ms on the PC (2026-12-15, under VanaCore).

#### How the conversion works

x87sse reads the unpacked game in memory and works out what is on the x87's stack at every instruction. For each function it can follow with certainty it writes an SSE2 copy in memory of its own, then puts a 5-byte jump to the copy at the start of the original. Everything else stays x87. `exact` rounds every step as the game's FPU does: the results are the same bit for bit, but for numbers beyond a double's range and which of two NaNs comes out. `fast` holds values as floats, so a step above 3.4e38 or below 1.2e-38 comes out differently too.

On the 2026-12-03 game, with xiperf's fixes in, 1,328 functions can be converted (40,491 of 53,855 x87 instructions). That takes half a second and about 23 MB of address space.

#### When it opens, pauses and puts the code back

All of it happens at xiperf's own `Present` hook (`src/later.c`), on the thread that draws. That thread runs the game's maths, and its FPU is set there as the game has it, which inside a loader's Lua callback it need not be. Only putting the code back can come from another thread.

1. It waits until no DLL has loaded for 5 s, so the start-up's plugins and addons are done.
2. It makes the copies, then reads on a thread of its own what plugins and addons search for.
3. It puts in the jumps of every function nothing searches for. All other threads stop for that, about 0.1 ms on a PC.
4. Once a second it looks at whether something patched a converted function, and whether the FPU and the SSE unit are still set as they were. If they aren't, all of it goes back and the chat says so.
5. `/xp x87 off`, `/xp off` and an unload put every jump back first, then the fixes take out theirs. The copies stay in memory, as a thread may be in one.

The thread check (`thread_check = 2`) sends any other thread that calls a converted function to a copy with its x87 code untouched, because that thread's FPU rounds differently.

#### Other tools' patterns and patches

Ashita, Windower, their plugins and addons search the game's code for patterns of bytes and patch what they find. A jump at a function's start would hide it from a pattern, or make the pattern fit somewhere else.

| What another tool does | What xiperf does |
|---|---|
| Searches for a pattern that covers a function's first 5 bytes | Leaves that function to the game. It reads the patterns beforehand: as text, in the data of every DLL that isn't Windows', in every `.lua` under `addons` and in Ashita's `config\ashita\*.pointers.ini`; and as raw bytes, 8 of a function's start in a row, in the DLLs' data |
| Loads a DLL, which may search at once | Puts the game's code back before the DLL runs (`LdrRegisterDllNotification`), and waits 5 s again. DLLs of Windows' and in the game's folder don't count |
| Unloads a DLL, which takes its patches out | The same, before the DLL is gone |
| Loads or reloads an Ashita addon | Reads that addon's files again first |
| Patched a function before the conversion | Converts it with the patch in, unless the patch leads out of the game's code or holds an address outside it |
| Patches a function later | Puts that function back within a second, and its copy into use again when the patch is gone |
| Hooks a converted function over xiperf's jump | Leaves the hook. It goes on to the copy, also after xiperf is off |

The DLLs' memory is asked for page by page and copied by the system (`ReadProcessMemory`). A DLL may unload while it is read, and a page that goes away is then an error, not a fault.

xiperf's fixes are tools like any other here. A fix switched off or on sends its function back to the game's code at the next frame. If it stays that way for 10 s, the game is read again, at most 8 times in one run, as each leaves about 1.6 MB behind. Texture reuse, the stall log and the profile take an address in a copy as the place in the game it stands for.

#### The Nameplate crash, as an example

Ashita's Nameplate plugin writes `mov eax, <its function>; call eax` into the middle of the game's functions. Two of them have x87 code (0x86300 and 0x869f0). Up to 2.50.183 they were converted with those calls inside. On `/unload nameplate` the plugin restored the game's bytes and was freed, but the copies went on calling it until the next look, up to a second later. On a Mac the game crashed 2 of 2 times.

The game's code was clean at that moment, so looking at it more often wouldn't have been enough. Two rules came out of it. A function that holds an address outside the game isn't converted, because only a patch can have put it there (x87sse's `own` option lets xiperf's DLL through, which stays loaded). And the game's code goes back when a DLL unloads, not only when one loads. With both, 2.50.185 unloaded Nameplate 4 of 4 times without a crash. `tests/test_x87.c` has a plugin that does the same.

#### What it can't do

- A pattern it can't read: raw bytes with a wildcard every few, or a pattern made as the program runs. If its DLL searches more than 5 s after loading, the search can miss.
- A tool that follows a call into a converted function and reads its first bytes reads xiperf's jump.
- Code of another DLL's that asks whether its caller is inside `FFXiMain.dll` doesn't know a copy.
- A 5-byte `call` from the game into xiperf can't be followed. So the functions with the skinned vertices', light glare's and gamepad search's calls stay x87 while those fixes are on. Character shadows calls through a pointer and branches within its routine for this reason. That routine (0x1866a0) is the one a Mac spends most time in.
- It stays off with VanaCore loaded, which changes the same code.
- The stall log and the profile stay off on a Mac. They suspend the game's thread about once a millisecond, and a sampler that did so crashed the game there in 2 of 7 runs of 10 s (2026-12-15). That the x87's state is lost over a suspension there is likely, not proven.

#### Updating x87sse

`src/x87sse` is a copy. Its own repository, not public yet, has the tests that compare each converted function with the original, so a change is made and tested there (`test\run.cmd`). Then copy `x87sse.c` and `x87sse.h` here unchanged, put the commit in `src/x87sse/README.md`, and run `bash build.sh`. Check in `build/test_x87_game.log` that about as many functions are in use as before: a rule that refuses too much fails no test of x87sse's.

#### Measured and tested in the game

All on 2026-12-15. The Mac is an M2 Pro with macOS 15.7 and CrossOver 26.3, at 1920x1080.

| Ashita on the Mac, Wine's own Direct3D | Off | Exact | Fast |
|---|---|---|---|
| Al Zahbi (two rounds, the same) | 12 FPS | 22 | 23 |
| Al Zahbi, 60 people | not measured | 17 | not measured |
| La Theine Plateau | not measured | 29 | not measured |

Without the addons the frame rate there hardly changed. What takes the rest of the frame isn't known. In VanaCore, which draws through Direct3D 11, the same converter took Al Zahbi from 20 to 97 FPS on that Mac.

| Where | Build | In use | What was done |
|---|---|---|---|
| Ashita, the Mac | 2.50.183 and 185 | 1,277 of 1,290, then 1,266 | Minimap, portfix and Nameplate, xihdui, ximap, xirange and drawdistance reloaded; mapdot, aspect and XIUI loaded and unloaded; xiperf unloaded and loaded; zone changes; over a minute of fighting several monsters |
| Ashita, Windows | 2.50.183 | 1,255 to 1,258 | portfix, minimap and TrueFPS and six addons reloaded; five more loaded; xiperf unloaded and loaded; two zone changes; a fight |
| Windower, Windows | 2.50.185 | 1,311 of 1,313 | the suite's five other addons, portfix, distance, DistancePlus, battlemod and GearSwap reloaded; Config and MipmapFix unloaded and loaded; xiperf unloaded and loaded |

No crash but Nameplate's above, and nothing newly not found. Offline, on the files of one Ashita with 16 plugins and one Windower with 5, the 330 and 86 patterns that are in the game's code all fit the same places with the copies in use. Not tested: zone changes and fights with Windower, Windower on a Mac, other Macs, and long sessions.

### State-block guard

`src/sbguard.c`. A Direct3D 8 state block saves the textures, vertex buffers and index buffer bound when it is made (`CreateStateBlock` with `D3DSBT_ALL`), recaptured (`CaptureStateBlock`) or recorded (`BeginStateBlock` .. `EndStateBlock`), and binds them again when applied. DXVK's d3d8 keeps plain pointers to them, so a block applied after the game let go of one binds freed memory. The game can crash that way: in DXVK's d3d8 `SetIndices`, called from its state-block apply with the block's index buffer, whose memory held text by then.

xiperf holds a reference on each texture, vertex buffer and index buffer a block saves, swaps them when the block is recaptured, and lets go of them when it is deleted.

- **Off, unload and reload:** no block is held from then on, but what the blocks alive hold is not let go of all at once: some of it the game has let go of already, and a block applied after it was freed is the crash the guard is for. Each block lets go of its own when it is deleted, as when on (the DLL stays loaded, so its hooks keep working after an unload). The setters come out at once; `DeleteStateBlock`, `Reset` and the kinds' `AddRef` and `Release` after the last block holding anything is deleted. Turned on again before then, the blocks still holding are taken as blocks whose content is not known (what was recaptured meanwhile was not seen). A same-version reload is the same DLL, and goes on with the same table.
- **Reset:** Direct3D's `Reset` fails while a default-pool resource is alive, and a hold keeps one alive after the game's last `Release`. So before a `Reset` the holds on default-pool objects are let go of (the game must have let go of its own for the `Reset` to work), and those slots of their blocks are not known from then on. Needs a game check: alt-tab out of exclusive full screen with Windows' d3d8 or dgVoodoo2.

- **What a block saves** is read back from the device when a block is made with `D3DSBT_ALL` or recaptured (`GetTexture`, `GetStreamSource`, `GetIndices`: textures 0-7, streams 0-15, the index buffer). What is bound is alive (the device keeps its own reference), so the AddRef is safe. A slot the device can't answer for is not held, and counted (`/xp report`: slots not known). While recording, the setters (`SetTexture`, `SetStreamSource`, `SetIndices`, hooked) give the block being recorded what the game passes them: the game holds it then.
- **Never from what xiperf saw set.** Until 2.50.179 the guard kept a mirror of what its setter hooks saw bound, and held that. Other hooks bind below xiperf's: xihdui puts its own textures in the game's place, and its canvas or nothing in a stage. So what xiperf last saw set could be unbound and already let go of: the guard's AddRef brought back a freed texture, and the block's delete freed it again. On dgVoodoo2 the game crashed entering the world from character select, every time (a test server, 2026-12-12: in one run, 358 blocks made found stage 1 empty where xiperf last saw a texture set). The other Direct3D 8s went on, with the freed texture's memory written to. The game makes about 125 all-state blocks a second there, each deleted at once: 25 slots read back for each. With 100 NPCs in Al Zahbi on DXVK (build 2.50.179), the frame was 9.18 and 9.39 ms with the guard on against 9.38 and 9.36 ms off.
- **Blocks not seen made:** blocks made before the guard was on, or recorded where xiperf's setters did not see the calls (Windows' d3d8 puts recorders in the setter slots while recording; xiperf notices the slots changed). The game makes some blocks before addons load and applies them very often: measured, about 52,000 applies a second of blocks never seen made (tokens 2, 4, 5, 7, 8, 11, 12 and 14), against about 330 all-state blocks made and deleted a second. Those applies are only counted (`/xp report`); nothing is asked of the device there. A recapture of a block not seen made holds every slot, as the device binds them then. The blocks made before xiperf loaded stay unguarded: what they saved is not known. On Windower the device xiperf hooks sees no all-state blocks made at all (none in 36 zone changes, 2026-11-29, against about 1,000 in a few minutes on Ashita): the blocks it applies were all made before addons loaded and are never recaptured, so the guard has nothing to hold there. Windows' d3d8 also puts its own setters back over the slots at `EndStateBlock`: xiperf's are put back after it.
- **The counts the game sees** are unchanged: `AddRef` and `Release` of each kind of object held (its vtable, hooked the first time one is held: 2D textures, vertex buffers, index buffers, at most six kinds) return the count less xiperf's holds. So the game's last `Release` still says 0, and the object lives on until its block lets go of it.
- **Texture reuse** never keeps or hands back a texture a block holds.

The device test runs each sequence with the guard off first, for the counts that Direct3D 8 gives, then with it on. It covers a texture and an index buffer saved by a `D3DSBT_ALL` block and a texture saved by a recorded one, and a texture unbound below xiperf's setter (as xihdui does) and freed: a block made after it doesn't hold it (the guard before 2.50.179 did). In each case the game's `Release` (and `AddRef`) count is the same as without the guard. A texture the game let go of stays alive while its block lives. Applying the block binds it again where that Direct3D 8 does without the guard (not on dgVoodoo2). Off puts the setters back and keeps what a block alive holds until it is deleted; then the rest of the hooks come out. With texture reuse on too, the guard off and on with a vertex buffer held first: a texture's last `Release` never calls a vertex buffer's `AddRef`. It runs on Windows' d3d8, the game's DXVK, d3d8to9 and dgVoodoo2 (D3D11 and D3D12).

### SSE skinning

FFXI moves every visible character's vertices by their bones on the CPU, each frame, and has two versions of that: x87 code (FFXiMain 0x2f200) and SSE code Square Enix wrote for CPUs with SSE (0x300b0, through SSE routines at 0x309b0 and 0x30a40). The dispatcher (0x2f1d0) takes the SSE one when the game's CPU table (`[0x104566e8]`) says SSE (byte 9) or SSE2 (byte 0xc). The table is filled at start-up (0xd400): the vendor string first, then the SSE bit only for Intel (and a third vendor); for AMD only 3DNow!, which Athlons of the time had and Ryzens no longer do. Byte 0xc is never set. So on any AMD CPU the game skins with x87: 31% of the game thread's time in Bastok Markets, a CPU-bound spot (92 fps).

xiperf sets byte 9 when CPUID reports SSE, after the game's detection has run (before addons load; a loader that runs addons before the table is made gets "not ready", and the addon tries again: see [Not ready at load](#ashita-and-windower)). Exactly two places read it, both through 0xd680: the skinning dispatcher and another vertex routine of the same kind (0x311a0); each then takes its own SSE version, as on an Intel CPU. No code is patched; `/xiperf sse off` puts the byte back. The names come from xi-on-anything's build metadata (`geometry_parent`, `geometry_feature_sse`, `geometry_rigid`, `geometry_weighted`), a static recompilation of FFXiMain; nothing of its code is used.

### Skinned vertices

For each character it draws, FFXiMain 0x2dc10 locks the model's vertex buffers with `D3DLOCK_DISCARD`: two (positions and normals, the buffers at the model's +0x44 and +0x48, their pointers kept at +0x8E and +0x92), or four for a character with two bones a vertex (the object's +0x34 bit 0: also +0x50 and +0x54, pointers at +0x96 and +0x9A), each for the model's vertex count (+0x58) times 12 bytes. Then it calls the skinning (the dispatcher 0x2f1d0, the call at 0x2ddf4), which writes each vertex straight into those buffers: per vertex, 12 bytes to each stream as a 4-byte and an 8-byte store, two or four streams at once. Memory locked from a dynamic buffer is usually write-combined (DXVK's is), where small stores to several streams are slow. The game's own skinning code (0x303b0), mapped in a test program on synthetic characters, took 39-41 ns a vertex writing into write-combined memory and 7 ns into ordinary memory. With 100 characters around, skinning was about 22% of the game's thread.

xiperf points that call at its own function, which points the model's locked pointers at buffers of its own in ordinary memory, calls the game's skinning, puts the pointers back and copies each locked range (its vertex count times 12 bytes) into its buffer with one `memcpy`: 8.3-8.8 ns a vertex in all in the same test, the output byte for byte the game's (`tests/test.c` checks it on the game's code at both load addresses). The skinning, the locks and the unlocks are the game's own. Everything is found by its bytes: the call with the code after it, the dispatcher it goes to, the four locks before it with their offsets and the two-bone test, and the model's field (`mov ebp,[ebx+5Eh]`).

The portfix plugin already has that call: its function reads the character and calls the game's dispatcher through a pointer it kept. xiperf then wraps portfix's function the same way, as the skinning still writes through the model's pointers. A function of any other module there is left alone (it might draw the characters another way and not write, and xiperf would copy its own stale buffers back).

Measured on the test server (build 2.50.167, Ashita on DXVK, portfix loaded, Al Zahbi, 100 NPCs around, `/xiperf skin` switched in the same scene, `/xiperf profile 5` each, 2026-12-12): the median frame was 11.28 and 11.24 ms on against 13.64 and 13.64 ms off (87.7 and 88.0 FPS against 72.7 and 72.8). `/xiperf status all` counted 10.4 million vertices of 19,795 characters made through xiperf's buffers in 65 ms (about 6 ns a vertex, skinning and copy). On Windows' own Direct3D 8 (the same scene and setup, build 2.50.167, its d3d8 checked in the report) it gains less: 20.60 and 21.29 ms on against 22.36 and 22.32 ms off (about 47 against 44 FPS). On Windower (build 2.50.168, DXVK, another zone, 100 NPCs, the character's 60 FPS cap), the game's thread was 65.1% and 70.4% busy on against 77.6% and 77.0% off. Not measured yet: d3d8to9 and dgVoodoo2. Under VanaCore 0.9.52 with 100 NPCs: on its `renderer=d3d8` with DXVK, `/vana stats` gave 116-121 FPS off against 155-158 on (the game's own work 4.04 -> 2.08 ms); on its own D3D12 renderer, whose `Buffer_Lock` hands out ordinary memory (`_aligned_malloc`), it cost a little (59.3 against 56.7 FPS, +0.47 ms for the copy), so there it steps aside, judged by the game's device as the light glare fix judges it.

### Character shadows

The round shadow under each character is drawn by FFXiMain 0x1866a0 (its one caller at 0x33e76 picks it among three shadow routines by a mode setting) onto the ground's own triangles. It takes the zone's grid cells of 4 yalms (0.25 a yalm, `[0x1032ace4]`) in a 3x3 block around the character, and for every ground mesh in them and every triangle of the mesh (8 bytes each: three vertex indices, masked 0x7FFF, 0x3FFF, 0x3FFF, and a normal's), it projects each vertex with x87 code through a 4x4 the routine makes for that mesh: the shadow texture's u (column 0), its v (column 2) and the height from the character (column 1). The height gives each vertex's darkness (96 minus 48 times the height, through the C library's float-to-int at 0x31336c, which sets the FPU's control word twice), and a triangle is dropped only when all three vertices are too far above or below; the kept ones go into an array (24 bytes a vertex) drawn at the mesh's end (DrawPrimitiveUP, at most 1,501 a mesh). Nothing is dropped for being beside the shadow, so on flat ground every triangle of the 12x12 yalms is projected and drawn, while only the spot under the character, where u and v are within 0 to 1, darkens: the rest draws nothing. Skipping the routine entirely (a test build) took the median frame from 11.17 to 8.98 ms with 100 NPCs around, the routine 17% of the game's thread; the shadows disappeared.

xiperf calls from each mesh's start (12 bytes at 0x186bc9: `mov edx,[esp+6Ch]; mov dword [esp+74h],0`, where the mesh's triangles and the projection are ready) to a stub that makes those two instructions and asks: the box the mesh's triangle vertices are in, its 8 corners through the projection's u and v columns; when all of them are below 0 or above 1 in u, or in v (with a margin of 1/64), every triangle of the mesh would be beside the shadow, and its answer, in the flags, sends the patch's `jnz` to the mesh's end (0x18723d, where the game goes for a mesh with no triangles, before anything was put in the array). Otherwise the game's own loop makes the mesh, unchanged. Found by its bytes with the projection's last loop before it, the `mov edx,<array>` after it, the loop's u and v instructions (which say where the projection's columns are) and the end the `jle` goes to.

Each mesh's box is kept from frame to frame (2,048 places, by the mesh's address; a box is worked out again when the mesh's address, its vertices', its indices', its count or its first or last triangle's indices differ), and kept boxes are dropped when the fix goes in. Working the box out every time was most of the fix's own time: 1.9% of the game's thread with 100 NPCs. With `XIPERF_SHADOWS_CHECK` set in the game's process when the fix goes in, every kept box is worked out again and compared, and `/xp status all`'s triangle count becomes the number that differed: 0 of 1,116,546 meshes (build 2.50.175, the scene below). Measured with that check (which does the old work and a compare) against without it, switched in the same scene (build 2.50.176, 2026-12-12): 9.91 and 9.89 ms against 9.54 and 9.43 ms. With the boxes kept, xiperf's own code was 1.8% of the game's thread, against 4.7% before.

Measured on the test server (build 2.50.172, Ashita on DXVK, portfix loaded, Al Zahbi, 100 NPCs, `/xiperf shadows` switched in the same scene, `/xiperf profile 5` each, 2026-12-12): 9.46 and 9.62 ms on against 11.16 and 11.35 ms off (103.4 and 101.8 FPS against 88.2 and 86.6). `/xiperf status all` counted 149,878 of 164,565 ground meshes passed over (10.4 million triangles not made). The shadows under the characters were there and looked the same on and off in close-ups; a whole-frame pixel comparison wasn't possible there (the NPCs' idle animation, the map and the chat change between any two shots, the ground too). On Windows' own Direct3D 8 (build 2.50.173, the same scene, its d3d8 checked in the report): 18.83 and 19.00 ms on against 20.99 and 22.05 ms off (52.7 and 52.0 FPS against 47.5 and 44.3), the shadows the same in close-ups. On the Windower test character (build 2.50.173, another zone, 100 NPCs) the routine wasn't called at all (0 meshes looked at): its caller picks one of three shadow routines by the game's settings, and that client's draws them with another one, so nothing changed there. With the boxes kept (build 2.50.177, the same scene, `/xiperf shadows` switched, the Direct3D DLLs the game loaded checked in its module list): on Windows' own Direct3D 8, 17.44 and 18.40 ms on against 20.47 and 21.04 ms off; on dgVoodoo2 2.87.6 on Direct3D 11, 12.84 and 13.12 ms on against 14.54 and 14.74 ms off (with the state-block guard off: with it on, the game crashed entering the world from character select on dgVoodoo2 until build 2.50.179, [the guard](#state-block-guard)). With `XIPERF_SHADOWS_CHECK` on both, 0 kept boxes differed. Not measured yet: d3d8to9.

The other two routines don't need it. The caller (0x33da0) picks by a shadow mode word (`[0x1045c92a]`, read at 0x33da0): 0 this routine (or 0x186350 while a value at `[0x1045c9bc]` is 20 or more), 1 0x187360, 2 0x186350, 3 or more none. 0x186350 draws one quad a character from two ground lookups. 0x187360 is this routine's shape (the grid, a projection a mesh, the same array) but runs only for a character whose flag is set, and clears it. With the mode word set at run time on the test server (a test addon, 100 NPCs, the fix on): mode 0 9.39 ms, mode 1 9.52 ms, mode 2 9.61 ms, and neither 0x187360 nor 0x186350 was among the profile's busiest functions.

### Gamepad search

When the gamepad is on in the game's settings (`padmode000`) and the pad they name (`padguid000`) is not attached, the game looks for it again and again. The input poll counts at its input object's +0xda4 (FFXiMain 0x7445) and, past 0x5a, calls the game's whole detection (0x83d0, the call at 0x7465): it loads and frees `xinputdll.dll` from the game's folder twice (0x8d90, 0x8e10, with GetProcAddress for `XInputGetState_`, `XInputSetState_`, `XInputEnable_`), then asks DirectInput for every attached game controller (`EnumDevices`, class GAMECTRL, flags 0x101). DirectInput walks every HID device's registry keys and properties (cfgmgr32, SetupAPI, HID). On the test server's Windower client, whose registry names a pad that is not plugged in, that was 115 to 135 ms in one frame every 1.7 s (91 polls at 54 fps), the same with every addon unloaded (2026-11-30). With an XInput pad attached that is not the one named, it was 390 to 440 ms: for each game controller DirectInput lists, the enumeration's callback asks WMI whether it is an XInput device (0x8b4c on: IWbemLocator::ConnectServer, CoSetProxyBlanket, CreateInstanceEnum, IEnumWbemClassObject::Next with a 10 s timeout), and the game thread waits in MsgWaitForMultipleObjectsEx for it. An Ashita client, whose pad was not found either, searched as often, but its searches cost under 17 ms a frame (the worst frame of 10 s); why is not known. The detection's other callers (start-up, 0x5946; after a pad is lost, 0x6152) are left alone.

What the search finds changes only when a device comes or goes. xiperf points the timer's call at its own gate, which calls the game's detection the first time and after Windows has reported a device interface arriving or being removed (`CM_Register_Notification`, every interface class: a pad plugged in, out, switched on or off), and otherwise returns 0, as the detection does when it finds nothing (the timer ignores it). A pad plugged in is found by the next tick, as before. Only the call's 4-byte target changes; the call must go to code that starts like the detection (`mov al,[flag]; sub esp,7Ch; push ebx; xor ebx,ebx`), or nothing is changed. Without `CM_Register_Notification` (before Windows 8, some Wine builds) it says so and changes nothing. `/xiperf pads off` puts the game's call back.

### Login wait

After a character is picked and the lobby is done, the game's app object (the global FFXiMain +0x457aac, 2026-12-03 build) stays in state 5 (its +0x44) while the screen fades to black, one step a drawn frame, and goes to state 6 (logging in to the map server) only when the fade is done. It looks for that in steps of 60 frames. Its state-5 routine (0x13ad0) runs substates at the app's +4: substate 2 (0x13d40) stores the colour it waits for (0x80808080, at +0x334) and sets a countdown, a global, to 60 (`mov dword [..],3Ch` at 0x13d5e); substate 3 (0x13d76) takes 1 off the countdown each frame and, at 0, compares the colour at +0x31c with 0x80808080: not there, back to substate 2 for another 60. So the wait is the fade rounded up to whole 60-frame steps, plus one step more.

Measured on the test server (2026-12-17, Ashita, the game's own frame rate set with the fps addon, a timing addon logging the app's state, the countdown and the colours each frame), from the network bar closing to logging in: 171 frames (3.05 s) at the game's own 60, 233 (1.43 s) with TrueFPS at about 165, 109 (3.8 s) at the game's own 30. The rest of a login, from the "Yes" to the character's data all in (11 to 17 s on that server), is the lobby's own fades, the lobby server, the map server and the data coming in, at the same pace at any frame rate but the lobby's fades.

xiperf makes the countdown start at 0 (the mov's 60): substate 3 compares the colour every other frame, and the game logs in as soon as the fade is done. The fade and everything after it are the game's own, and what it sends is the same, only sooner. The pattern is substate 2's code through the mov and the call after it; substate 3's start (`mov eax,[countdown]; test eax,eax; jne; cmp dword [edi+31Ch],80808080h`) must follow within 0x80 bytes and name the same countdown, and the value must be 60, or nothing is changed. `/xiperf login off` puts the 60 back.

Measured with build 2.50.189 (2026-12-17, the test server, Ashita, one game, `/xiperf login` switched between logins, each from the "Yes" to the character's data all in): at the game's own 60 fps, the wait 0.90 s (49 frames) on against 3.05 s (171) off, a login 12.0 and 12.0 s on against 14.1 and 14.1 s off; with TrueFPS, which runs the login screens at about 165 fps, the wait 0.31 s on against 1.43 s off, a login 10.05 s against 11.26 s. Not measured with the fix: the game's own 30 fps.

Also tried, not shipped: the lobby's own counted waits (six loops of 8 to 34 frames each, from the character list closing to the network bar) made to return at once, together with this. The game ended, with no crash report, as it went on to log in. Which of them it needed was not looked into.

### Addon draw events

Ashita gives each plugin every Direct3D draw call: `Direct3DDrawPrimitive`, `...IndexedPrimitive`, `...PrimitiveUP` and `...IndexedPrimitiveUP`, slots 21 to 24 of `IPluginBase` in Ashita's SDK. Its addons plugin (Ashita 4.3.2.1, addons plugin 4.20) walks its addons for each one and, for each addon loaded, builds the event's name as a `std::string` (`d3d_dp`, `d3d_dip`, `d3d_dpup`, `d3d_dipup`), looks it up in that addon's events (an `unordered_map` keyed by the name, hashed with FNV-1a each time) and frees the string, whether or not any addon registered that event. Counted at the lookup on the test server (Al Zahbi, 18 addons, none with a per-draw handler, 2026-12-12): about 43,000 lookups a frame (`d3d_dp` 21,700, `d3d_dpup` 15,500, `d3d_dip` 4,750). With 100 NPCs around, each addon that does almost nothing per frame added 0.12 to 0.28 ms to the median frame. Skipping the lookups (below) freed about 2 ms a frame with no one around and 2.4 ms with 100 NPCs.

xiperf points those four slots of the plugin's vtable at its own functions. Each asks the plugin's own handler only while some loaded addon has a handler for that event, and otherwise answers not blocked, as the plugin does when none has one. Whether one has is looked up the plugin's way, at most every 50 ms per event: its lock held (the manager's `CRITICAL_SECTION`), its list of addons walked, each loaded one's events looked up with the plugin's own lookup. So an addon that registers a per-draw event gets its calls within 50 ms. Measured on the test server (build 2.50.163 with this fix, Ashita on DXVK, Al Zahbi, 17 addons, `/xiperf events` switched in the same scene, `/xiperf profile 5` each, 2026-12-12): with 100 NPCs around, the median frame was 13.79 and 14.06 ms on against 16.22 and 16.47 ms off (71.8 and 70.3 FPS against 60.8 and 60.2); with no one around at the 144 FPS cap, the game's thread was 69.5% busy on against 98.1% off. A test addon with a `d3d_dp` handler got 1,184 calls a frame with the fix on and with it off.

Begin and end scene, present and every other event are left to Ashita. Ashita's code is not changed: four pointers in its vtable, put back by `/xiperf events off` (only while they are still xiperf's).

Everything is found by its bytes in `addons.dll` (`src/addonevents.c`): the vtable as the one place in its data where four pointers in a row go to the plugin's four thunks (`mov ecx,[ecx+14h]`, the addon manager, then a jump to its handler, each with its own argument size); each handler's lock (`push esi; call [EnterCriticalSection]`, checked against Windows' own), its walk (the first addon at +0x18, the next at the offset kept at +0x20) and its call for each addon; in that call, the addon's state check (+0x24, loaded is 1) and the push of the event's name, then its events (+0xFC) and the lookup (`operator[]`, the handlers' vector at the node's +0x20). The offsets are fixed bytes in the patterns, so a plugin that moves them leaves the fix off; it then steps aside (said in `/xiperf status all`, not as a fault at load), since an Ashita that changed this code may have made the same fix itself (AshitaXI/Ashita#78). `bash build.sh` checks the finder against the installed plugin (`XIPERF_ASHITA`). Windower has no such plugin: there the fix steps aside.

### Model buffers

FFXiMain 0x2ce20 builds a model's geometry into a dynamic vertex buffer that works as a vertex cache across calls: new vertices go in at a running index and later triangles reuse ones written before. It locks the whole buffer from 0 with flags 0 (0x2cea5), so DXVK waits until the GPU has finished every draw from it: with texture reuse in, one such lock of 5-7.5 ms was in nearly every frame still dropped walking (12 of 13 profiled). The game also writes every vertex, at the same index, into a copy in system memory (`[esi+0x7a]`).

xiperf rewrites the call (`mov edx,[eax]; shl ecx,3; push ecx; push ebx; push eax; call [edx+2Ch]`, 11 bytes at 0x2ce9d) as `shl ecx,3; push ecx; push ebx; push eax; call xiperf_vb_lock`; an entry stub notes esi (the game's object). When the buffer is dynamic and in the default pool, and the lock is from 0 with flags 0 for the game's whole vertex count (the buffer itself may be larger; the game draws only vertices below its count), it is locked with D3DLOCK_DISCARD (fresh memory, nothing waits) and the game's copy is copied into it before the game writes, so the vertices it reuses are there. Anything else is locked as the game asked. `/xiperf buffers off` puts the game's call back.

### Profile

`/xiperf profile [seconds]` samples the game thread over every frame (the stall sampler only looks at long ones), about once a millisecond, the same way the sampler does, and writes `profile_<time>.txt`: CPU per thread, time by module, the busiest addresses, who called into each module, and the nearest FFXiMain return address under each sample.

"The game thread", for the profile and the stall sampler, is the thread `xiperf_frame` was last called from (the addon's Present callback), not the thread the command came on: on Ashita a command could come on a thread that only waited (a profile of one, 2026-11-30, was 100% in one wait while the game drew on another).

`/xp status all` and the report say which thread the stall log and a running profile sample, and whether it is the one seen drawing: the thread that last called `SetTexture`, as the state-block guard's hook sees it (not known while the guard is off). `xiperf_stats` gives the three (`out[10]` to `out[12]`).

### Stall sampler

The addon calls the DLL at every Present, which measures each frame on the game thread. Once a frame has run past half the threshold, a background thread pauses each watched thread about once a millisecond and copies its instruction pointer and the top of its stack. While a thread is paused, the sampler makes only kernel calls, so it cannot deadlock on a lock that thread holds.

A frame that ends over the threshold (its length as the game thread measured it, so the sampler's own delays never count) is written to the log: the commonest code locations (module+offset) and callers, for the game thread and the others.

What it costs when no frame is long: its thread wakes at Windows' timer tick (about 15.6 ms) to look at the frame; it asks for 1 ms ticks (`timeBeginPeriod`) only while it samples a long frame, until that frame ends. Return addresses are recognised from the code in memory, and an address in no known module retakes the module list at most every 5 s. A zone load is a run of long frames: at most one is written every 2 s, the next saying how many were not. Past 1 MB the log is moved to `stalls.old.log` (replacing the one before) and begun anew.

## Measured

Synthetic blocks against the game's own D3DX, on the mapped FFXiMain image (`tests/test.c`; the speeds as `bash build.sh` measured them on the 2026-11-02 game on 2026-12-01, over its runs at both load addresses: they vary with the PC and what else runs, and the test asks for at least 3x for DXT1 and DXT3, 2x for DXT5 and bump maps; a run under its bar is timed again, up to 3 runs, the best kept and the output saying so, as a busy PC slows one run more than another):

| | Speed vs the game's | Quality |
|---|---|---|
| DXT1 | 3.0-3.4x faster | colour RMSE 15-33% lower on real-world kinds; transparency exact |
| DXT3 | 3.2-4.0x faster | lower; alpha RMSE 3.36 vs 3.68 |
| DXT5 | 2.6-3.2x faster | alpha RMSE 5.58 vs 4.72 (FFXI does not ask for DXT5) |
| Bump maps | 3.2-4.3x faster | bit-identical texels |

In game, on a Port Bastok zone-in in one session:

| Setting | Worst frame |
|---|---|
| D3DX (before xiperf) | 322-355 ms |
| xiperf's encoder | 341 ms |
| No compression | 127-129 ms |

The encoder alone did not shorten that freeze much: the rest was the game's own loading. No compression cut it by 2.6x.

Walking in Al Zahbi with the light glare fix on (`/xiperf profile 30`, 120 fps cap; one walk each, so not the same route), compression on against off:

| Setting | Slow frames (over ~12.6 ms) in 30 s | 95% | 99% | Worst | Game thread busy |
|---|---|---|---|---|---|
| No compression | 47 | 9.1 ms | 14.1 ms | 17.7 ms | 65% |
| Compression (xiperf's encoder) | 20 | 9.8 ms | 11.3 ms | 19.4 ms | 79% |

The slow frames that are left are the game creating textures as new models and gear load (FFXiMain 0x2d3033: D3DX's call to CreateTexture). Uncompressed textures are 4x the data for DXVK to allocate and upload, so with compression the single-frame hitches came less than half as often, for more CPU spent encoding. No compression stays the default for its sharper textures; `/xiperf compression on` is the smoother one.

### Direct3D 8s compared

On the test server on 2026-12-10, under Ashita v4 with the other xirefined addons and the usual plugins loaded: xiperf 2.50.143 with every fix on but texture compression, Al Zahbi where `!zone 48` lands, the camera left as it was, the game's clock held at 22:00 so the lamps stay lit (unheld, readings drift as lamps come on; held by turning the game's timer off and setting its clock, as a cutscene does), no frame cap. A fresh game for each Direct3D 8, its files beside the loader, checked in `/xp report`. Each did three rounds of xiperf on, the light glare fix off, xiperf off, a `/xp profile 10` each. An AMD processor (so SSE skinning applies) and an NVIDIA graphics card. dgVoodoo2 windowed, with its VRAM set to 2048 MB (256 by default).

| Direct3D 8 | xiperf on | Light glare fix off | xiperf off |
|---|---|---|---|
| Windows' own | 74.0 (58.6, 74.0, 75.8) | 75.0 (59.5, 75.0, 76.4) | 71.1 (69.9, 73.8, 71.1) |
| DXVK 3.1.1 | 140.9 (148.6, 139.3, 140.9) | 77.6 (77.6, 79.3, 74.7) | 72.1 (72.1, 76.9, 67.9) |
| d3d8to9 1.16.0 on Windows' Direct3D 9 | 77.1 (64.1, 82.8, 77.1) | 63.7 (52.9, 66.1, 63.7) | 65.0 (55.0, 65.0, 75.2) |
| d3d8to9 1.16.0 on DXVK 3.1.1's Direct3D 9 | 131.2 (132.3, 127.8, 131.2) | 75.7 (75.6, 75.7, 77.1) | 75.9 (75.9, 76.1, 73.1) |
| dgVoodoo2 2.87.6 on Direct3D 11 | 86.0 (88.5, 83.4, 86.0) | 79.0 (83.2, 79.0, 78.8) | 78.6 (78.6, 77.9, 77.1) |
| dgVoodoo2 2.87.6 on Direct3D 12 | 91.0 (98.2, 91.0, 87.7) | 81.1 (84.2, 80.8, 81.1) | 82.3 (82.5, 77.0, 82.3) |

fps: the middle reading, then the three in order. The first round on Windows' Direct3D 8 and on d3d8to9 read low (just after the zone-in), so compare within a round.

- With xiperf, DXVK is fastest by far (141 fps), then d3d8to9 on DXVK (131); the rest are 74-91.
- Without xiperf, DXVK is no faster than Windows' Direct3D 8 (72 against 71 fps).
- The light glare fix is most of xiperf's gain on DXVK (+81%) and on d3d8to9 on DXVK (+73%); it gains 20-25% in every round on d3d8to9 on Windows' Direct3D 9, 9-12% on dgVoodoo2, and costs 0.6-1.5% in every round on Windows' own.

Under VanaCore the same day, Windows' Direct3D 8 against DXVK only: Al Zahbi, the same free-camera position facing the lamp-lit square, the clock held at 22:00, no frame cap, vsync off. Each reading is the average over 10 s; the settings were alternated within one game session. xiperf 2.50.143 with every fix on but texture compression, loaded through VanaCore 0.9.46's Ashita layer (its `renderer=d3d8`); VanaCore's own stats gave the frame and call times.

| Reading | Windows' Direct3D 8 | DXVK 3.1.1 |
|---|---|---|
| xiperf off | 92.2 fps (86.5 in an earlier session) | 75.1 fps (75.2, 75.2, 74.8) |
| xiperf on | 97.3-98.4 fps | 196.7-200.5 fps |
| xiperf on, light glare off | 97.9-99.0 fps | 81.9 fps |
| xiperf on, SSE skinning off | not measured | 164.6 fps |
| The game's own work a frame, xiperf off / on | 4.3 / 2.25 ms | 10.4 / 2.45 ms |
| Draw calls a frame | 3.9-4.2 ms | 0.95-1.06 ms |
| CopyRects a frame, xiperf off / on | 0.12 / 1.65 ms | 0.014 / 0.008 ms |

- DXVK's own work is about 4 times cheaper (draw calls 1.0 against 4.1 ms a frame).
- Without xiperf, DXVK is about 20% slower here: the game waits on its 16x16 glare read-backs, 10.4 ms of its own work against 4.3 ([Light glare](#light-glare)).
- With xiperf, DXVK is about twice as fast as Windows' Direct3D 8 (198 against 98 fps). The light glare fix alone takes DXVK from 82 to 200 fps; SSE skinning adds about 22% on top (165 to 200).
- On Windows' Direct3D 8, xiperf gains about 6% (92 to 98 fps), and the light glare fix none of it.

### VanaCore's own renderers

The same scene and method later that day on a quieter PC (so every number is higher than the table above: compare within this one), VanaCore 0.9.46, xiperf 2.50.143 (before the glare fix stayed out by itself), a restart between renderers. Each reading is the average over 10 s.

| Renderer | xiperf | fps | The game's own work | Draw calls |
|---|---|---|---|---|
| Original (`renderer=d3d8`) with DXVK 3.1.1 | on | 234, 238, 238 | 2.05 ms | 0.68 ms |
| Original with DXVK 3.1.1 | off | 115 | 6.37 ms | 0.73 ms |
| D3D11 | off | 127, 134, 134 | 2.05 ms | 4.0 ms |
| D3D12, DLSS off | off | 111, 112, 112 | 3.02 ms | 4.15 ms |
| D3D12, DLSS off | on, light glare off | 111.5 | 2.86 ms | 4.29 ms |
| D3D12, DLSS on (quality 100) | off | 100, 98 | 3.2 ms | 4.9 ms |
| D3D12, DLSS on | on | 71, 69, 77 | 3.1 ms | 5.5 ms, and CopyRects 4 ms |
| D3D12, DLSS on | on, light glare off | 102, 99, 101 | 3.0 ms | 4.9 ms |

- With xiperf, the original renderer on DXVK is about twice as fast as VanaCore's own (237 against 112-133 fps). Most of the gap is the draw calls: 4.0-4.2 ms a frame against 0.7.
- On D3D12 the light glare fix only costs (about 25%), and the rest of xiperf changes nothing (111.5 against 112).

VanaCore 0.9.49 the same evening, the same scene and method, xiperf 2.50.148 (whose glare fix didn't yet stay out there), xiperf off and on alternated twice in one session per renderer; the PC was 22-30% busy:

| Renderer | xiperf off | xiperf on | CopyRects a frame, off / on |
|---|---|---|---|
| D3D12, DLSS on | 84, 77 fps | 66, 67 fps | 0.06 / 2.1 ms |
| D3D11 | 129, 127 fps | 87, 84 fps | 0.005 / 3.5-3.7 ms |
| Original with DXVK, `dxvk.fixes=0` | 114, 115 fps | 225, 230 fps | |
| Original with DXVK, `dxvk.fixes=1` (0.9.49's default) | 206, 232 fps | 228, 227 fps | |

- On VanaCore's own renderers xiperf's glare fix costs 15-33%, all of it its copy. So it now stays out by itself there ([Light glare](#light-glare)). Ashita's device there has its methods in no module (made at run time), and xiperf's own finder doesn't find the game's.
- On the original renderer the devices are DXVK's (their methods in `d3d8.dll`), and the fix doubles the frame rate as under Ashita. With `dxvk.fixes=1`, VanaCore 0.9.49 patches the same code itself: xiperf's glare fix doesn't find its code and says it isn't working, while the game already runs without the wait.

## Leaving chains cleanly

xiperf, xihdui and ximap each hook a few Direct3D vtable entries, so their hooks chain. Each DLL answers two exports for its own hook functions: `int xi_chain_next(void *hook, void **next)` (1 and what the hook calls next, or 0 if it is not one of its own) and `int xi_chain_relink(void *hook, void *next)` (1 once it calls `next` instead). Leaving a slot it is not on top of, xiperf walks the chain from the vtable down and has the hook above its own call past it; a hook of a DLL without the protocol ends the walk, and xiperf's then stays as a pass-through. The chain code is the suite's shared `src/xi_chain.c` (xihdui's master copy, synced by its `tools/suite.py`; the contract is xihdui's `docs/PROTOCOL.md`), included once in `src/chain.c` with its registry of xiperf's hooks; the other files reach it through `xp_chain_register`, `xp_chain_place` and `xp_chain_unhook`.

Going in, xiperf places its hooks on the device (the state-block guard's, texture reuse's `CreateTexture`, a profile's) with `xp_chain_place`: on top, or under the hooks there that say they are to be called first (ximap's), as xihdui and ximap do. xiperf's own hook on `Present` (`src/later.c`: the unload, and Windower's frame work) is registered and placed the same way, so another DLL's walk passes it, and it is spliced out from under a hook of the suite that went over it. Only `src/render_call.h`'s boot hook, which carries Windower's switches before xiperf's own is in (the first frame), is outside the protocol: on top for a frame, and never put in twice.

Every hook is put in and taken out on the game thread, so xiperf never changes a chain while another addon does. A profile's timing hooks are taken out at the first frame after its run.

## The settings window

`/xiperf` opens it (`addon/xiperf_ui.lua`, Ashita's imgui, laid out as xihdui's window is; its sizes follow the font, so imguiscale scales it). Four tabs:

- **Settings**: each fix on or off (texture compression, texture reuse, the faster encoder, light glare, model buffers) and the stall log with its threshold. The same actions as the commands; compression and reuse are remembered in `xiperf.cfg` the same way. A fix that did not take (its code not found) is greyed, with the reason, and counted under Problems, beside the Copy report button (`/xiperf report`). The light glare fix staying out under a renderer's own Direct3D 8 is greyed with that reason, and not counted.
- **Live**: frames a second and the worst frame in the last 5 s (measured at each Present), lights read without waiting, textures reused and made anew, model buffer locks without waiting, address space used.
- **Addons**: the addon test (below).
- **Profile**: the benchmark (below) and a 30 s profile; when either is done, its headline lines show in the window, with the file's path.

## The addon test

`/xiperf addons [s] [names]` (or the window's Addons tab) measures what each Lua addon costs the game's thread: for each addon, three pairs of s seconds with it and s seconds without it (5 by default), loaded back each time; the median of the pairs' differences, with half their spread as that addon's noise. It reads the game thread's CPU time per frame, not the frame time, since with headroom the frame rate cap keeps that at the cap's whatever an addon costs. The addons are the ones Ashita has loaded (its addon manager), else the ones the startup script loads (`scripts\xi.txt`, then `default.txt`; another with `script=<file>` in `xiperf.cfg`), xiperf itself never; stand still somewhere busy while it runs. Unloading xiperf during the test loads back the addon that is out. The results are ranked by what each saves and saved to `addons_<time>.txt`. A quiet spot (a Mog House) gives the steadiest numbers.

## The benchmark

`/xiperf bench [s]` (or the Profile tab) compares xiperf's fixes on against off in the same scene: every 5 s, every fix that is on goes off, or back on, in turn, for s seconds (60 by default; rounded to whole on-off pairs, 20 to 600). The first second after each switch is not counted (switching the encoder suspends the game's threads for a moment). Each half's frames give its average frame rate, median frame, 1% low (the 99th percentile frame time as a rate), worst frame, frames over 50 ms, and the game thread's CPU time per frame: with a frame-rate cap the frame times stay at the cap, and the CPU time is what shows the saving (the result says so when the rates are within 1%). Compression is left as it is, since it changes only the textures made from then on. The result goes to the window and `bench_<time>.txt` (with the report's lines about the PC); the chat log gets its difference in one line. Doing the same thing throughout matters more than where: standing in a busy town is best. `/xiperf bench stop` stops it, the fixes on again.

## The report

`/xiperf report` (or Copy report in the Settings tab) writes `report.txt` in the addon's folder and puts it on the clipboard, for a GitHub issue. Its first part is the suite's, the same in every addon (`addon/xireport.lua`, with `tests/test_xireport.lua`; copied unchanged from xihdui, edit it there): Ashita's version, the suite's DLLs and the addons loaded, xiperf's last fixes that did not take, Ashita's last logged errors, and the PC's part as below, read in Lua; it takes paths, the Windows user name and your character's name out of every line. Then xiperf's own. In all: xiperf's version; the game's build (FFXiMain.dll's link time and image size, the same for everyone on one build); Windows' version (`RtlGetVersion`), and Wine's when it is Wine (`wine_get_version`); the CPU's brand string; which Direct3D 8 the game runs on (Windows' own or a replacement, and which of d3d9, d3d11, d3d12, Vulkan and DXGI it has loaded) and the module the game's device lives in (a file name; on Ashita, Ashita's device's too); each fix's state (on, off, did not take and why, or stepped aside and why); the address space; the long frames logged; what the fixes have done so far (texture reuse's made, handed back, kept and let go of, and what it holds now; the lights the glare fix read; the model buffer locks without waiting; the encoder's blocks and bump map texels), so a test, or a report, shows a fix that is on is also doing something; then what `/xp status all` says. It has no paths and no names. `xiperf_env` in `src/report.c` still gives the PC's part for the benchmark's file (the tests check it has no backslash and not the user's name).

## Commands

Every command also answers to `/xp`, the short form: `/xp` opens the window, `/xp profile` profiles.

| Command | Effect |
|---|---|
| `/xiperf` | The settings window (Windower, which has none: the status) |
| `/xiperf status` | Status: first the build running and when it loaded (`2.50.3, loaded at 10:41.`), then a short line for each thing a player would act on or ask about: the frame rate and slowest frame, the fixes on (`On: every fix but texture compression.`, by the settings window's names), the stall log while it runs, a line for each fix that isn't working and why (`Off here:` for the light glare fix staying out under a renderer's own Direct3D 8), the fixes still waiting for the game, the priority when Windows holds it, the address space nearly full, and a profile, benchmark or addon test running. A hint (Type ...) only where something is off or wrong. On Windower, `//xp` alone says the same |
| `/xiperf status all` | The same first line, then the lines for a diagnosis, each a lowercase `label: values` fragment of at most about 100 characters: blocks encoded per format, time spent, bump-map texels, address space, long frames logged, which thread the stall log (and a profile running) samples and whether it is the one that draws, each fix's counts, and why each fix that did not take didn't. The report ends with these lines too |
| `/xiperf help` | The main commands in one line, and where the full list is; an unknown word is refused with the same line |
| `/xiperf report` | What a bug report needs, to `report.txt` and the clipboard (see [The report](#the-report)) |
| `/xiperf bench [s]`, `/xiperf bench stop` | The fixes on against off in the same scene, every 5 s for s seconds (default 60, 20 to 600, rounded to a multiple of 10; see [The benchmark](#the-benchmark)) |
| `/xiperf off`, `/xiperf on` | All of xiperf off (every fix the game's way, the stall log stopped; `xiperf.cfg` untouched), or back as it was before |
| `/xiperf encoder off`, `/xiperf encoder on` | Remove or restore the faster encoder and bump maps |
| `/xiperf <switch>` | Any of the switches below with no `on` or `off`: says whether it is on |
| `/xiperf compression off`, `/xiperf compression on` | Texture compression off (the default) or on, for textures created from now on; remembered in `xiperf.cfg` |
| `/xiperf sample [ms]`, `/xiperf sample off` | Log frames longer than `ms` (5 to 10000; 50 at load; without a number, the last one set), or stop logging |
| `/xiperf glare off`, `/xiperf glare on` | The light glare read back the game's way (waiting for the GPU), or without waiting (the default); not remembered |
| `/xiperf buffers off`, `/xiperf buffers on` | The model vertex buffer locked the game's way (waiting), or without waiting (the default); not remembered |
| `/xiperf shadows off`, `/xiperf shadows on` | Characters' round shadows made from all the ground around them (the game's way), or only from the meshes they fall on (the default); not remembered |
| `/xiperf skin off`, `/xiperf skin on` | Characters' skinned vertices written straight into the game's locked buffers (the game's way), or into ordinary memory and copied in one pass (the default); not remembered |
| `/xiperf sse off`, `/xiperf sse on` | Characters skinned with the game's x87 code, or its SSE code (the default); not remembered |
| `/xiperf pads off`, `/xiperf pads on` | The missing gamepad looked for every 91 polls (the game's way), or only after a device came or went (the default); not remembered |
| `/xiperf login off`, `/xiperf login on` | After a character is picked, the black screen held in 60-frame steps before logging in (the game's way), or logging in as soon as the fade is done (the default); not remembered |
| `/xiperf events off`, `/xiperf events on` | Ashita only: every draw given to Ashita's addons plugin (Ashita's way), or only while an addon has a handler for that draw event (the default); not remembered |
| `/xiperf net off`, `/xiperf net on` | The network adapters' table asked of Windows each time, or from xiperf's copy (the default); not remembered |
| `/xiperf reuse off`, `/xiperf reuse on` | Texture reuse off or on (the default); remembered in `xiperf.cfg` |
| `/xiperf priority normal`, `above`, `high` | The game's CPU priority class (above normal by default); remembered in `xiperf.cfg`. No word after it: which it is (see [CPU priority](#cpu-priority)) |
| `/xiperf x87 auto`, `off`, `exact`, `fast` | The game's x87 code run as SSE2 copies: `auto` (the default) is exact on a Mac and off elsewhere; remembered in `xiperf.cfg`. No word after it: which it is (see [The x87 code](#the-x87-code)) |
| `/xiperf blocks off`, `/xiperf blocks on` | The state-block guard off or on (the default); remembered in `xiperf.cfg`. Off holds no new block; what blocks hold then is let go of as each is deleted |
| `/xiperf addons [s] [names]`, `/xiperf addons stop` | The addon test: three pairs with and without each addon, s seconds each (default 5); what it costs per frame |
| `/xiperf profile [s]` | Where the game's time goes over `s` seconds (default 30, 1 to 60), to `profile_<time>.txt` |
| `/xiperf mark <label>` | A timestamped label (with the draw distances) in `marks.log`, for settings sweeps |

`tools/sweep.py <marks.log> <truefps frames folder>` matches TrueFPS frame captures (`/truefps frames save`) to the marks and compares the settings.

## Finding the game's code

Each fix finds its code with `xi_find` (the suite's shared `src/xi_find.h`): a pattern of hex bytes, `?` for any byte, searched in FFXiMain.dll's executable sections. Only a pattern found exactly once is used; none, or two or more, and the fix stays off and nothing is written. The `?` bytes are the ones that change with where the code sits: absolute addresses (the rects of the glare copy, the texture code's table pointer, the bump generator's constants) and a call out of the function (the DXT1 entry's). Everything else, the struct offsets and constants a fix relies on included, must match, so a pattern still matching means the same instructions.

| Fix | Pattern (2026-10-05 address) | Then |
|---|---|---|
| encoders, bump maps | the first 24 bytes of each replaced function (0x2f379c, 0x2f37b4, 0x2f38c8, 0x1e0a0) | the bump generator's two constants read through the instructions that load them (within 0x200 bytes of its start), and checked (-255, 127) |
| no compression | each format constant with 15 bytes before and 14 after (0x39c59, 0x39cea) | the constant at +19 |
| glare | the copy, lock, bright-texel loop and unlock (0x6c8e5, 135 bytes) | the three calls at +0x14, +0x33, +0x81 |
| model buffers | the lock with 12 bytes before and 8 after (0x2ce91) | the lock at +12 |
| SSE skinning | the CPU table reader `mov eax,[table]; mov al,[eax+9]; ret` (0xd680) | exactly two `call`s to it in the game's code; the table through the reader's address |
| login wait | state 5's substate 2, from the colour made on the stack through `mov dword [countdown],3Ch` and the `call` after it (0x13d40) | substate 3's start within 0x80 bytes, naming the same countdown; the value 60 |

The network fix hooks Windows' GetIfTable, and texture reuse the Direct3D device: neither depends on the game's build.

`test.exe` checks this on the real image: every fix also goes in with the game's code moved 0x35 bytes up (as code added before it would move it: calls within it still meet, data stays put), at its new place, and comes out leaving the code exactly as it was; glare is refused with one byte of its code changed, and the buffers fix when its pattern is there twice.

To make a pattern for new code: take the bytes, make `?` every byte a relocation covers and every call or jump out of the function, and check it is found once (`xi_find`; a byte-pattern search over the unpacked image does the same).

## Ashita and Windower

- **One addon, two loaders.** `addon/xiperf_core.lua` is the addon on both: the fixes switched, what is remembered, the commands, status, the report's lines, the stall log, the profile, the benchmark, the addon test. It is plain Lua 5.1 (Windower's Lua: no LuaJIT, no ffi; `tests/lua51_check.lua` checks). It calls the DLL through `N`, the same functions on both: on Ashita `addon/xiperf_native.lua` makes them of the ffi exports; on Windower the DLL is a Lua C module (`src/windower/lua_module.c`, built only into `xiperf-<version>-windower.dll`) giving them itself. Each loader's entry file (`addon/xiperf.lua`, `windower/xiperf/xiperf.lua`) loads the DLL and wires up its events and commands; Ashita's has the settings window.
- **The Windower DLL** is the same C, plus the module, linked against Windower's `LuaCore.dll` (which exports the Lua 5.1 API) by an import library made at build time from `src/windower/luacore.def`; nothing of Windower's is in the repository. Windower loads it with `package.loadlib(<dll>, 'luaopen_xiperf')`, by its versioned name.
- **The render thread** (Windower): Windower runs its addons' Lua on a thread of its own while the game draws, and the game's device is not made for two threads. So the module makes every switch (each patch of the game's code, each hook into the device's vtables, each letting go of device objects), the stall log's and the profile's start (so they sample the thread that draws) and the profile's end at the next `Present`, on the thread that draws: posted (`render_post` of `src/render_call.h`, the suite's shared copy, through `xp_post` in `src/later.c`: by xiperf's own `Present` hook once it is in, by the header's boot hook before, which is never put in twice), each made after every call posted before it. Nothing is made on the Lua thread, and the Lua never waits for a frame: Windower's render thread may be waiting, in Windower's own hook, for the Lua thread to take an event, and a wait held both until it ran out (frames of exactly 5 s at zone changes, 2026-12-01). A switch's result suspends the coroutine that asked for it (the module yields): the entry (`windower/xiperf/xiperf.lua`) runs xiperf's work as tasks, one at a time (each frame's own, the start in the first, each command), and goes on with a suspended one at a later prerender once its switch is made (`collect`). With no frame, a task simply waits. With no device found, the module raises a Lua error starting "no device". `thread_ms` is read from the Lua thread: the CPU time of the thread the frame work last ran on (the one that draws). The first call made in a DLL settles another xiperf DLL's unload still waiting (a reload to another version: `xiperf_posts_settle`). The frame's own work (`xiperf_frame`: the glare read-back, which locks the device's surfaces; the profile's end, which takes its hooks out; the frame clock and which thread draws) is not made from `prerender`, which comes on the Lua thread: the first `prerender` asks for it (`xp_frames`), and xiperf's own `Present` hook (`src/later.c`, chain-registered and placed like the others) makes it at every `Present` from then on. The unload posts every switch off to the next frame, no one waiting, after every call posted before it (`unload_now` in the module). `thread_ms` of the drawing thread is what lets the addon test and the benchmark measure the game thread on Windower; the Lua thread's own reads about 0. So loading switches nothing in the load event: the fixes go on at the first `prerender` after it (`A.load(true)`), when the game draws again.
- **Not ready at load:** a switch that needs something the game makes at start-up and does not have yet says "not ready" rather than "not found": texture reuse and the state-block guard without a Direct3D device, SSE skinning before the game has made its CPU table (`xiperf_sse` returns -2). Loading tries those again 1 s later, then after 2, 4 ... 64 s more, says nothing of one that goes on (the load line said "on"; `/xp status` lists it as waiting meanwhile), and says in one line what is still not ready after that. Using that switch (its command, `/xp off` or `on`) drops its retry.
- **The render thread** (Ashita): Ashita runs an addon's load, unload and commands on the thread the command came on, while another thread draws (2026-11-30: a profile asked for from thread 42716, the game drawing on 35420; the profile's report says which asked and which draws). Its `d3d_present` event comes on the thread that draws, so the entry file (`addon/xiperf.lua`) makes everything that switches there: `A.load` at the first frame after loading, and a command queued and made at the next frame (blocked at once, its reply a frame later). The settings window is drawn there already. Waiting for the frame, as Windower's module does, could hold forever: the waiting thread holds the addon's Lua, and Ashita's Present runs the addon's `d3d_present` (that same Lua) before reaching the device. So the unload is handed to the DLL instead (`src/later.c`, `xiperf_unload_later`): it stays loaded (pinned), puts a `Present` hook of its own on the device and makes every switch off there at the next frame, with no one waiting, then takes the hook out (left in, passing through, under another's hook; never put in twice). A load settles a waiting unload at its first frame (`xiperf_unload_settle`), this DLL's and any other `xiperf-*.dll`'s in the game (a reload to another version loads another DLL, whose fixes the old one's late unload would otherwise undo).
- **The device without a loader** (`xi_device`, the suite's shared `src/xi_find.h`, behind `src/device.c`'s export): Ashita hands its addons the Direct3D device; Windower does not. The game keeps its graphics object in a global, its `IDirect3DDevice8` at +0x0C (the global is read before 1595 of the game's device calls in 2026-11-12's FFXiMain.dll: 748 SetRenderState, 706 SetTextureStageState, 111 SetTexture...). It is found by the game's code that reads it, as every fix finds its code: `SetTexture(0, NULL)` at the end of a function (`a1 ? ? ? ? 6a 00 6a 00 8b 40 0c 50 8b 08 ff 91 f4 00 00 00 5e 81 c4 94 00 00 00 c3`), or a second site if that one moved. What it points to is taken for a device only when its vtable's entries are code: committed, executable memory, a loaded module's or code made at run time (VanaCore's d3d11 and d3d12 renderers give the game a device whose methods are in no module, VanaCore 0.9.49-0.9.51). The global is at +0x45666c in 2026-10-05's image and +0x45781c in 2026-11-12's; the test finds it in the image and checks a stand-in graphics object hands back the test's device, and that a non-device is refused. On Ashita xiperf still uses Ashita's device; the report says whether the DLL finds the game's too (on Ashita it is a layer apart from Ashita's: the game is handed Ashita's).
- **Windower's layer**: the game's texture calls reach the device through Windower's `Hook.dll` as they do through `Ashita.dll`; texture reuse lets either pass the game's calls on (checked on the test server: 152 textures handed back over two zone changes, none counted as not the game's).
- **What is Ashita's only**: the addon draw events fix (Ashita's addons plugin), the settings window (imgui), the update check and the clipboard report (the suite's `xiupdate.lua` and `xireport.lua`, which need ffi). On Windower `//xp report` writes `report.txt` (the fixes' states, their counts, the DLL's environment line). The addon test there takes the addons named, or those `Windower\scripts\init.txt` loads (Windower cannot list the addons loaded), and unloads and loads them with `lua unload` and `lua load`. Each frame's tick comes from Windower's `prerender` event.

## Build, test, install

```
bash build.sh [unpacked FFXiMain image]
```

Builds `build/xiperf-<version>.dll` (the version is `XI_VERSION` when set, as `install.ps1` sets it, else `addon/xiperf.lua`'s) and `build/xiperf-<version>-windower.dll` (the same code as a Windower Lua module; `i686-w64-mingw32-dlltool` makes its import library). It needs `i686-w64-mingw32-gcc` (on Windows, from WSL: `sudo apt install gcc-mingw-w64-i686`), `python3`, and `luajit` for the Lua tests. The tests on the game's code run against an unpacked FFXiMain.dll image at both load addresses the game uses (0x10000000 and 0x0E8E0000); without one, they are skipped and only the Lua tests run. Images of the game's code are never committed.

Only what changed is built again, and the tests run only when something they use (the DLL, the test program, the Lua, the images, the wrappers' files) changed since they last all passed (`build/.passed-<version>`); `--force` builds and tests everything. The test runs are independent and run at once, each with its own folder, log and temporary files: the installed game's check, the full test (its two load addresses one after the other, since its speed checks time the encoders), the glare test, DXVK, the three wrappers and the Lua tests. A build started while another runs waits for it (`build/.lock`). A full run takes about 20 s.

The image is made from the game's own file: `python3 tools/unpack.py <FFXiMain.dll> <image.bin>`. The file's code is LZSS-packed in its POL1 section (the game's start-up stub unpacks it); the tool lays out the sections as Windows loads them and unpacks the code into `.text`, giving what the game has in memory at 0x10000000, byte for byte (checked against an image dumped from memory). When `XIPERF_GAME` is set, the build unpacks the installed FFXiMain.dll into `build/game/` (again whenever the DLL is newer) and checks it: `test.exe <image> <dll> 10000000 check` says which fixes find their code in that build and that each goes in and out leaving it exactly as it was, and the build fails unless every one does. That works on any build, so after a game update it shows at once what still works. The full tests are written for 2026-10-05 (they call the game's functions at their addresses there); `XIPERF_IMAGE` names that image, and without it they use the installed game's.

Settings for your machine go in `local.env` beside `build.sh` (not committed), one `KEY=value` a line:

| Key | For |
|---|---|
| `XIPERF_IMAGE` | The unpacked FFXiMain.dll 2026-10-05 image the full tests are written for (a WSL path) |
| `XIPERF_GAME` | The game's folder (a WSL path): its FFXiMain.dll is unpacked and checked, and when it has DXVK's `d3d8.dll` and `d3d9.dll`, the glare test runs on them too |
| `XIPERF_ASHITA` | The Ashita folder (a Windows path), for `install.ps1`; `build.sh` also checks the addon draw events fix finds its four slots in its `plugins\addons.dll` |
| `XIPERF_WINDOWER` | The Windower folder (a Windows path): `install.ps1` then installs Windower's build too, from the same run |

The device test (the glare read-back, texture reuse and model buffers on a real Direct3D 8 device) runs on every Direct3D 8 players use, each in a folder of its own beside a copy of the test program (a `d3d8.dll` beside the program wins the DLL search), and prints which `d3d8.dll` it got and what that loaded under it:

| Direct3D 8 | Runs on | When |
|---|---|---|
| Windows' own | itself | always |
| DXVK | Vulkan | when `XIPERF_GAME` has its `d3d8.dll` and `d3d9.dll` |
| d3d8to9 (crosire) | Direct3D 9 | when downloaded (below) |
| dgVoodoo2 (Dege) | Direct3D 11, and Direct3D 12 | when downloaded (below) |

`tools/wrappers.sh` runs the last three; the build runs it when `build/wrappers/dl` exists. Their files are not committed: download d3d8to9's `d3d8.dll` (github.com/crosire/d3d8to9 releases) as `build/wrappers/dl/d3d8to9.dll`, and from dgVoodoo2's zip (github.com/dege-diosg/dgVoodoo2 releases) `MS/x86/D3D8.dll` as `dgv_D3D8.dll` and `dgVoodoo.conf`. The script sets dgVoodoo2's output API (`d3d11_fl11_0`, `d3d12_fl11_0`), windowed, no watermark.

The test checks:
- the three entry points return xiperf's blocks;
- the DXT2 wrapper goes through the patched DXT3 entry;
- uninstalling leaves the code byte-identical;
- the no-compression switch sets its values and restores the game's;
- the bump maps match the game's code bit for bit;
- the x87 conversion (`test_x87.exe`, on both images and at both load addresses): the functions a Mac spends its time in are converted with xiperf's fixes in, and what [other tools do](#other-tools-patterns-and-patches) to the game's code is survived; on the device, that it goes in and comes out by the `Present` hook;
- the stall sampler finds a thread calling into Direct3D and ignores DXVK's own;
- on the device: texture reuse hands back only to the game's calls (this program stands for FFXiMain), also through a stand-in `Ashita.dll` passing the call on and through the profile's hook, and not to another caller or to the stand-in's own textures.

```
.\install.ps1 [-Ashita <ashita folder>] [-Windower <Windower folder>] [-AshitaOnly]
```

Builds, tests, then copies the addon's Lua and the DLL to `ashita\addons\xiperf\`, or with `-Windower` (alone) the files `windower/MANIFEST` lists to `Windower\addons\xiperf\` (both when both are given). With `XIPERF_WINDOWER` in `local.env`, a plain run installs both; `-AshitaOnly` installs Ashita's alone. Install both loaders from one run, never two: the version comes from git, and a commit landing between two runs names the second's files with another. The version is this checkout's build (`tools/xiver.py build`, [Releases](#releases)): the DLLs are built with it and the entries copied say it, and `/xp status` says it in game. Load it with `/addon load xiperf` (Ashita) or `//lua load xiperf` (Windower). After an update, reload it.

The DLL pins itself while patched, so unloading the addon is safe. The game keeps a pinned DLL loaded, so each build has its own filename. The addon removes older ones at load (any the game still has loaded stay until it restarts).

## Not shipped

- **`__ftol`** (0x311c6c), the CRT float-to-int the game calls everywhere. An in-place SSE3 `fisttp` version gave identical results for every input, but was no faster in real code: 3.00 ms per million calls either way. The CPU hides the control-word loads.
- **The object-list cleanup** (0x71fd0, a quadratic find-predecessor, up to 188 ms): a cache would go stale through list changes xiperf cannot see, and could corrupt the game's object list.
- **The ~53 ms waits in Clear**: DXVK synchronising with its command-stream thread. They need a change inside DXVK.

## Releases

Changes land on main one at a time, each tested; players get them in releases, made now and then when the maintainer decides, so an update notice means something worth installing. A release is made on GitHub, from main.

- **The version in the repo is always a release's** (two numbers: 2.50): the last one, until the next is made. Only a release sets it, in `addon/xiperf.lua` and `windower/xiperf/xiperf.lua` (`tests/test_windower.lua` checks they match); no change and no pull request touches it or `CHANGELOG.md`.
- **A build between releases** is the last release and one more number: how many commits it has since that release, merged branches' too (2.50.3). It comes from git when you build (`python tools/xiver.py build`), never a commit: `install.ps1` names the DLLs with it (`xiperf-2.50.3.dll`, so every build has its own file name) and writes it into the entries it installs. The addon removes older DLLs at load, whatever their number of parts. Versions sort as numbers (2.50 < 2.50.3 < 2.51), and the update check compares them so, so a build never says a release is out unless a newer one is.
- **Each change** says what it does for a player (or `- For contributors:` what only contributors see) in a file of its own, `changes/<name>.md` ([how](https://github.com/xirefined/xiperf/blob/main/changes/README.md)), so two changes never touch the same lines. `python tools/xiver.py pending` lists what is waiting.

GitHub runs `tools/ci.sh` (the DLL build, the Lua tests, nothing that must not be shared) on every push to main and every pull request (`.github/workflows/checks.yml`). The last check needs git to read the checkout: where it can't (a worktree made on Windows, run from WSL), `ci.sh` says it skipped it, and on GitHub fails. GitHub also refuses a pull request that sets a version or edits `CHANGELOG.md` (`tools/xiver.py pr`).

Making one: first `bash build.sh --force` on main with the game (the tests on the game's code, which GitHub's runner can't run), and main pushed. Then on GitHub: Actions, **prepare release**, Run workflow on main, with patch or minor (both 2.50 to 2.51), major (3.0) or an exact version; "dry run" makes and tests it and pushes nothing.

The workflow (`.github/workflows/prepare-release.yml`) gathers the change files into `CHANGELOG.md` as `## 2.51 (<date>)`, in the order they came onto main, deletes them and sets the version in both entries (`tools/xiver.py release`); runs `tools/ci.sh` and `release.sh` on that; commits `2.51: release`, tags `v2.51` and pushes both at once (nothing if main moved on meanwhile: run it again). Then `.github/workflows/release.yml` runs `release.sh` again from the tag and creates the release named `xiperf 2.51`, its notes that version's section of `CHANGELOG.md` and the zips' SHA-256, with the zips and `SHA256SUMS.txt` attached. It is a pre-release while `PRERELEASE` in that file is `'true'`. Afterwards, pull main: the release commit is GitHub's.

```
bash release.sh [unpacked FFXiMain image]
```

packs only a release as made (`tools/xiver.py packable`: nothing waiting in `changes/`, the changelog's newest section this version's); it builds and tests, and packs `build/release/xiperf-<version>.zip` (Ashita's: `addons/xiperf/` with the Lua files and the DLL) and `xiperf-<version>-windower.zip` (the files `windower/MANIFEST` lists), each with `LICENSE`, the README, this file, the changelog and `docs/`. With `XIREFINED_CI` set, as on GitHub, the game's tests are skipped.

If main is protected so that GitHub Actions may not push to it: a repository secret `RELEASE_TOKEN` (a token that may), or let GitHub Actions bypass the rule. A release run that failed after the tag was pushed: Actions, **release**, Run workflow, with the tag. A fix for a released version that can't wait: a branch from its tag, the fix and its change file, then `python tools/xiver.py release <version>`, a commit `<version>: release` and its tag, the tag pushed on its own (it runs `release.yml`), and the branch merged back into main.

`tools/xiver.py`, `tools/test_xiver.py` and the three workflows are the same files in every xirefined repo: change them in xihdui, whose `tools/suite.py` copies them.
