# Changelog (fastdxt until 2.0)

## 2.33 (2026-11-24)

- `/xp addons` tests the addons loaded now (it always took the startup script's list: Ashita's addon list was asked for
  the wrong way), and `/xp report` lists them. A name or folder with a space is taken out of the report whole.

## 2.32 (2026-10-30)

- `/xp report`'s first part is now the suite's (xireport.lua, the same in every addon): besides the game's build,
  Windows or Wine, the CPU and Direct3D 8, it says Ashita's version, the replacement Direct3D 8's name and version,
  the suite's DLLs and the addons loaded, the fixes that did not take, and Ashita's last logged errors. Paths and names
  are taken out of every line. GitHub issues open on a form asking for the report.

- `/xp addons <names>` checks the names against the startup script's addons when Ashita cannot list the loaded ones
  (in game it could not, so 2.31 still started a test of a name that was no addon).

## 2.31 (2026-10-30)

From testing every command on the test server:

- `/xp off` and `/xp on` switch all of xiperf: every fix and the stall log off (the game as without xiperf, your
  remembered settings untouched), then back as they were. They used to switch only the faster encoder, which is now
  `/xp encoder off|on`.
- Mistyped commands are refused instead of starting something: `/xp <switch> maybe` says it takes on or off;
  `/xp profile x`, `/xp bench x` and `/xp sample x` say it isn't a number. A number out of range is brought in and
  the answer says so (`/xp sample 2`: "over 5 ms (5 ms is the least)").
- `/xp addons <names>` refuses a name that isn't a loaded addon, and says "1 addon" with the right time (it said
  "1 addons" and timed every loaded addon).
- The benchmark no longer rewrites `xiperf.cfg` each time it switches texture reuse.

## 2.30 (2026-10-30)

- The state-block guard no longer asks the device what is bound after every block it did not see made. The game makes
  some blocks before addons load and applies them tens of thousands of times a second (a test server: about 52,000 a
  second, tokens 2, 4, 5, 7, 8, 11, 12 and 14), so 2.28 read 25 slots back from the device each time. Now such an
  apply only marks what is bound as not known, and a slot is read back only when a block saves it (a few hundred
  blocks a second).
- `/xp report` breaks the guard's work down: blocks made with all state, of other kinds, recorded and deleted; how
  often blocks never seen made were applied, and their tokens. (2.29 was this report, on the test server only.)

## 2.28 (2026-10-30)

- The state-block guard (`/xp blocks on|off`, on by default, remembered): a fix for a rare crash with DXVK, in its
  SetIndices inside the game's ApplyStateBlock on a zone change (a test server, 2026-10-29). A state block saves the
  textures, vertex buffers and index buffer bound when it is made, recaptured or recorded, and binds them again when
  applied; DXVK's d3d8 keeps plain pointers to them (Windows' d3d8 keeps them alive), so a block applied after the
  game let go of one bound freed memory. xiperf now holds a reference on each until the block is deleted or
  recaptured. The game sees the same reference counts as before (AddRef and Release of those objects take xiperf's
  off), and xiperf never asks the device what is bound except right after a block it did not see made is applied.
  Texture reuse never keeps or hands back a texture a block holds. `/xp status` and `/xp report` show what it holds.

## 2.27 (2026-10-30)

- A line in the chat when a newer xiperf release is on GitHub (`xiupdate.lua`, the same in every addon of the suite):
  checked at most once a day, at the title screen or behind a zone's loading screen, with GitHub's certificate checked
  against Windows' trusted roots. Only the version number is read; nothing is downloaded. `/xp update [on|off|now]`;
  kept in `config\addons\xiperf\update.txt`.

## 2.26 (2026-10-29)

- Fixed a crash with texture reuse on DXVK (on a test server, 2026-10-29). To keep no texture still bound to a texture
  stage, reuse asked the device what each stage held, every time the game let go of a texture. DXVK's state blocks
  hold plain pointers, so a stage can hold a texture already freed, and asking about it crashed the game. Reuse no
  longer asks: a bound texture is kept like any other, which is safe because the device holds its own reference to
  what is bound (Windows' Direct3D 8 and DXVK alike).
- `/xiperf report` also says what each fix has done so far: texture reuse's textures made, handed back, kept and let
  go of (and what it holds now), the glare fix's lights, the model buffer locks without waiting, the encoder's blocks.
- When its DLL does not load, xiperf says what to do: extract the whole zip when the DLL is missing, or allow it in
  your antivirus when it is there but refused (it said only Windows' error before).

## 2.25 (2026-10-29)

- `/xiperf bench [s]` (and the Profile tab): the fixes on against off in the same scene, every 5 s in turn for 60 s;
  each half's frame rate, median, 1% low, worst, frames over 50 ms and the game thread's CPU time a frame, to the chat
  log, the window and `bench_<time>.txt`.
- `/xiperf report` (and Copy report in the Settings tab, under Problems, which counts the fixes that did not take): the
  versions, the game's build, Windows' or Wine's version, the CPU, which Direct3D 8, and each fix's state, to
  `report.txt` and the clipboard. No paths or names.
- `tools/unpack.py`: the game's FFXiMain.dll unpacked into the image the tests use. The build unpacks the installed
  one and checks that every fix finds its code in it (`test.exe ... check`, `xiperf_sites`), so a game update shows
  at once what still works.
- Looked into, not done: the game's own palette conversion (D3DX) is under 0.5% of the long frames' time in this PC's
  stall log, and the file reads in them are the graphics wrapper's (d3d9.dll), not the game's DAT files, so neither a
  faster conversion nor reading DAT files ahead would help. `pol.exe` is large-address aware already (4 GB).

## 2.24 (2026-10-29)

- Every fix finds the game code it patches by a pattern of its bytes (`xi_find`, with `?` for addresses and calls
  out of the function) instead of at a fixed address, so the fixes keep working when a game update moves the code.
  A pattern not found, or found more than once, leaves that fix off and the code untouched, as before. The SSE fix
  reads the CPU table's address from the reader it finds and needs exactly two calls to it.
- Tested with the game's code moved: every fix goes in at the new place and comes out exactly; refused when a byte of
  its code differs or its pattern is there twice.
- A fix that did not find its code says so: "its code was not found in this FFXiMain.dll (a game update changed it)".

## 2.23 (2026-10-29)

- Texture reuse hands textures back, and keeps them, only for the game's own calls. The hooked CreateTexture is the
  device's, so Ashita's fonts and primitives and other addons (xihdui, ximap) went through it too and could be given a
  kept texture with what it held before. The call's return address must be in FFXiMain.dll; past code that only
  passes the call on (Ashita's device, xiperf's profile hook, a DLL of the chain protocol) the call that reached it is
  found up the stack by its arguments. Other callers go straight through (`/xiperf status`: "not the game's"). Tested
  with a stand-in Ashita.dll on every Direct3D 8 the tests run on.
- Texture reuse keeps 24 MB at most with compression off (48 MB with it on), and nothing while the address space is
  more than 80% used.
- `xiperf_texpool_generation()`: how many textures have been handed back out, for addons that cache by texture address.
- The stall sampler costs less: 1 ms timer ticks only while it samples a long frame (2.22 held them all session),
  return addresses checked in memory instead of a ReadProcessMemory call a stack word, the module list retaken at most
  every 5 s, at most one report every 2 s, and stalls.log moved to stalls.old.log past 1 MB. Long frames are measured
  on the game thread. Stopping it no longer closes the handles of a sampler thread still running.
- The profile's hooks are taken out on the game thread, at the frame after the run, instead of from its own thread.
- Unloading xiperf during the addon test loads back the addon that is out. The test takes the addons Ashita has
  loaded, else the startup script's (`script=<file>` in xiperf.cfg for another than xi.txt).
- Commands: a switch with no `on` or `off` says whether it is on (`/xp compression` alone turned compression off);
  `/xp sample` without a number keeps the threshold last set; a fix that does not take at load says so, off ones too.
- No compression checks the code around its two sites too; uninstalling the encoder undoes only xiperf's own jumps.
- The network refresher can be turned off and on at once (each its own generation), and its copy is let go of; light
  glare's own surfaces are let go of when it is turned off; a light's sample is found by a hash.
- The settings window's sizes follow the font (imguiscale). No allocation per frame in the addon. Old DLLs found by
  listing the folder. One code-writing helper and one return-address check (`src/util.c`); stale names fixed;
  `xiperf_watched_threads` removed.

## 2.22 (2026-10-28)

- `/xp`, a short form of `/xiperf` for every command (the suite's short commands: `/xp`, `/xh`, `/xm`, `/xr`).
- Ready for distribution: MIT licence, machine paths in an untracked `local.env`, `release.sh` packs the zip for a
  GitHub release, install steps for users in the README.

## 2.21 (2026-10-27)

- SSE skinning on AMD CPUs (on; `/xiperf sse off` to compare, and a switch in the window). The game skins characters
  on the CPU each frame and has an SSE version of that alongside its x87 one, picked when its CPU table says SSE. Its
  start-up detection (FFXiMain 0xd400) only reads the SSE bit for Intel CPUs; for AMD it looks only for 3DNow!, so on
  a Ryzen the game ran the x87 version: 31% of the game thread's time in Bastok Markets (2.20's profile). xiperf sets
  the table's SSE byte when CPUID reports SSE, after the detection has run; the game then takes its own SSE code (the
  skinning dispatcher 0x2f1d0 and one other vertex routine, 0x311a0, are the only readers). No code is patched.
  Thanks to xi-on-anything's build metadata, which names these functions (`geometry_feature_sse` and the rest).

## 2.20 (2026-10-27)

- `/xiperf profile` breaks the game's own time down by function (found by the padding between them): where its thread
  was, and what was on its stack (a function and what it called), over all frames and the slow ones. To measure the
  game's CPU skinning (FFXiMain 0x2f200, transforming each character's vertices by its bones with x87 code through
  0x28230 and 0x282c0) in a crowded area before deciding whether to rewrite it.

## 2.19 (2026-10-27)

- The addon test alternates: for each addon, three pairs of a short measure with it and one right after without it (5 s
  each by default), and the median of the pairs' differences, with half their spread as its own noise (results inside
  it marked as noise). 2.18's one 15 s pair an addon was still noisier than most addons cost in a busy spot: the
  "with" measures moved 12-18 ms from one pair to the next.

## 2.18 (2026-10-27)

- The addon test measures each addon in a pair, with it and then right away without it, and compares the two (2.17
  had one baseline at each end: the scene drifted by 1.5 ms over the minutes, more than most addons cost, and three
  addons came out as making the game cheaper). The noise shown is how much the "with" measures move from one to the
  next. A run takes about twice as long.

## 2.17 (2026-10-27)

- The addon test: `/xiperf addons [s] [names]`, or the window's Addons tab. A baseline, then each addon your startup
  script loads (`scripts\xi.txt`, xiperf left out) unloaded in turn for s seconds (15 by default; 2 s to settle after
  unloading, 3 after loading back), then a baseline again. For each: the game thread's CPU time per frame (what the
  frame rate cap hides), the frame time and its 99th percentile; ranked by what each saves, with the two baselines'
  difference as the noise. Shown in the window and the chat log, and saved to `addons_<time>.txt`.
  `/xiperf addons stop` stops it, loading back the addon that is out.
- `xiperf_thread_ms()`: the calling thread's CPU time; `tests/test_addons.lua` runs the real addon file with Ashita
  stood in for (the commands queued, the ranking).

## 2.16 (2026-10-27)

- The network adapters' table from a copy (on; `/xiperf net off` to compare, and a switch in the window). PlayOnline's
  core (polcore.dll) calls Windows' GetIfTable from the game's thread for the Network window's numbers (through the
  game's host table entry 0xb04, FFXiMain 0xdaf51); Windows answers it from the kernel, adapter by adapter, which
  takes milliseconds on this PC (65 adapters, with WSL's and Hyper-V's virtual ones). It was in 25% of the slow
  frames of a 30 s profile and 0.6% of the others (2.15). GetIfTable is hooked at its hotpatch entry (only when its
  bytes are as Windows builds them) and answered from a copy a thread of xiperf's refreshes every 500 ms.

## 2.15 (2026-10-27)

- `/xiperf profile` names the exported function an address is in, where its module has an export table (Windows'
  DLLs): "IPHLPAPI.DLL+1c85b (GetIfEntry2+1b)". To see which network query PlayOnline's core (polcore.dll, reached
  through the game's host table entry 0xb04) makes from the game's thread in some slow frames.

## 2.14 (2026-10-27)

- Leaving Direct3D's vtable chains cleanly: xiperf answers the protocol hdui (0.12.8) and minimapnative share,
  `xi_chain_next` and `xi_chain_relink` for its own hooks (texture reuse's CreateTexture and Release, the profile's
  timing hooks), and a hook turned off while another sits above it is spliced out of the chain instead of staying as
  a pass-through (`src/chain.c`). Unloading xiperf, or turning a fix off, leaves no hop behind.
- `/xiperf profile`: each sample's whole call chain (the first return address in each next module up the stack); for
  the three top suspects in the slow frames, their commonest chain; and where the game's host table entry 0xb04
  points. In a 30 s run NSI.dll (Windows' network statistics) was in half the slow frames and 0.6% of the others,
  always under FFXiMain 0xdaf51, a call through that table (`call [[0x10456a2c]+0xb04]`).

## 2.13 (2026-10-27)

- Fixed a crash when a profile started from the window finished: imgui's Text functions take their string as a
  printf format, and the summary's lines have bare % signs in them ("95% 9.81"), so the C runtime ended the game.
  Every text the window draws now has its % doubled; the window's test fails on a bare %, as the real one crashes.

## 2.12 (2026-10-27)

- `/xiperf profile` looks at each slow frame on its own: for every sample, whose code it was (where the thread
  was, or the nearest return address that is not Windows or a C runtimes); then the code in more of the slow frames
  than of the others (the share of slow frames it is in against the share of the rest), the same for the games
  code under them, and each slow frames own top code. After 2.10 about 12 slow frames are left in 30 s, with no
  single cause in their sum.

## 2.11 (2026-10-27)

- A settings window: `/xiperf` opens it (`/xiperf status` is the old status in the chat log). Settings: each fix on
  or off and the stall log with its threshold, through the same actions as the commands (compression and reuse
  remembered as before); a fix this build does not take is greyed with the reason. Live: fps and the worst recent
  frame, lights read without waiting, textures reused and made anew, model buffer locks, address space. Profile: a
  30 s profile whose summary shows in the window when it is done. Laid out as hdui's, with short tooltips.
- At load, one line says what is on.
- `install.ps1` copies `xiperf_ui.lua` too; `build.sh` runs `tests/test_ui.lua` (a stand-in imgui).

## 2.10 (2026-10-27)

- The model vertex buffer fix (2.9) never applied: it asked for a lock of the buffer's exact size, and the game's
  buffers are larger than the vertex count it locks. It applies now when the lock is from 0 for the game's whole
  vertex count (`[esi+0x58]` x 8 bytes); the game draws only vertices below that count.

## 2.9 (2026-10-27)

- The game's model vertex buffer locked without waiting for the GPU (on; `/xiperf buffers off` to compare). FFXiMain
  0x2ce20 builds models into a dynamic vertex buffer kept as a vertex cache, locking it whole with flags 0, so DXVK
  waited for the GPU: 5-7.5 ms in 12 of the 13 frames still dropped in a 30 s walk (2.8's profile). The lock at
  0x2cea5 now goes to xiperf, which locks with D3DLOCK_DISCARD and copies in the game's own copy of the buffer
  (it keeps one in system memory, written at the same index), so the cached vertices are still there.

## 2.8 (2026-10-27)

- `/xiperf profile` also times vertex and index buffers: made and locked, how many, how long, and each call of
  0.2 ms or more in the slow frames (size, usage, pool, lock flags), with where the game thread was meanwhile. After
  2.7 no texture is made in a slow frame any more (198 in 30 s took 0.1 ms in all, slow frames 45 to 23); what is
  left waits under FFXiMain 0x2cea5, the game locking a models vertex buffer whole with flags 0 as it builds it.

## 2.7 (2026-10-26)

- Texture reuse keeps every size from 32x32 (was 128x64 and up). 2.6's log of each texture made: DXVK waits about
  6 ms once a frame, on the first texture made anew in it, whatever its size, and the others in that frame take
  0.03 ms; textures reuse handed back took 0.00. With the small ones not kept, the first made anew in a batch was a
  64x64, and it paid the wait (18 of the 45 slow frames in a 30 s walk).

## 2.6 (2026-10-26)

- `/xiperf profile` logs every texture made in the slow frames, in order (ms into the frame, size, time, whether
  reuse handed it back), the time per texture by its place in its frames batch, and where the game thread was
  (nearest d3d8/d3d9 returns) while one was being made; and texture reuses counts. 2.5s reuse took the 128-wide
  textures from about 94 ms to 23 ms in a walk, but 64x64 ones went from 0.8 to 70: about 6 ms a batch, paid by
  whichever texture is made anew first. This is to see what that is.

## 2.5 (2026-10-26)

- Texture reuse (on by default; `/xiperf reuse off` to compare, remembered): a texture the game lets go of, of the
  kinds it makes most walking around (managed, 128x64 and up), is kept and handed back the next time it makes one of
  that kind, instead of DXVK making one anew. Making them was half the frames still dropped at 120 fps (2.4's profile:
  batches of 5-11 at 3-7.5 ms a frame). A texture still bound to a stage is never kept. `/xiperf` shows how many were
  made, handed back, kept and let go of.
- `xiperf.cfg` holds both choices now (`compression=`, `reuse=`).
- `build.sh` also runs the Direct3D 8 tests on the game's own DXVK (its `d3d8.dll`/`d3d9.dll` beside a copy of the
  test), when it finds them.

## 2.4 (2026-10-26)

- `/xiperf profile` also times the textures the game makes while it runs (the devices CreateTexture, and
  textures LockRect and UnlockRect, hooked for the run only): how many, of which sizes, formats and pools, how long
  making and filling them took, and how much of that fell in the slow frames.

## 2.3 (2026-10-26)

- `/xiperf uncompressed on | off` is `/xiperf compression off | on` now (off, the default, is what "uncompressed on"
  was). `xiperf.cfg` says `compression=on` or `compression=off`; the old `uncompressed=0` is still read as
  compression on. The status line says "compression on/off".

## 2.2 (2026-10-26)

- No hitches from lights coming into view. A light seen for the first time had the game's own read-back, waited for
  (2.1 profile: the bursts of 21-24 ms frames walking into a new area). It is given a blank sample (not visible) now
  until its own comes back, a few frames on: it shows up that late, as every light's brightness already follows.
  `/xiperf` and the profile count the new lights.

## 2.1 (2026-10-26)

- `/xiperf profile` also records every frame's time: median, 95% and 99%, the worst, how many were over 20, 25, 33
  and 50 ms, and the slow frames (over 1.5x the median and 4 ms more) with when they came and what the game was
  doing in them. For hitches too short for the stall sampler. It runs 30 s by default (was 5).

## 2.0 (2026-10-26)

- Renamed from fastdxt to xiperf: it is performance fixes for the game as a whole now, not just the texture encoder.
  The addon, its DLL (`xiperf-<version>.dll`), its exports (`xiperf_*`), its commands (`/xiperf`) and its folder
  (`addons\xiperf`) all changed; nothing else did. Entries below keep the old name.

## 1.10 (2026-10-26)

- Light glare no longer flickers. 1.8 and 1.9 matched each light to its sample by its order in the frame, so as
  lights came into view, or the order changed, a light got another's brightness for a few frames. Samples are kept
  per light now: the game's glare function runs with the light's object in ebp, which the copy's entry stub notes,
  and the lock and unlock in the same call use that light's sample.

## 1.9 (2026-10-26)

- The light glare fix in 1.8 still waited: it wrote each light's earlier sample into the game's surface, and DXVK
  made that lock wait for the copies queued into the surface before. The game's LockRect (0x6c918) and UnlockRect
  (0x6c966) calls there now go to fastdxt too: a surface given a sample hands the game fastdxt's own copy of it, so
  the game's surface is not touched at all.
- `/fastdxt profile` also lists, for samples where the game is waiting, the nearest return address in d3d8.dll,
  d3d9.dll and fastdxt, and the light glare's counts.

## 1.8 (2026-10-26)

- Light glare without waiting for the GPU (on by default; `/fastdxt glare off` to compare). For each light, the game
  read a 16x16 brightness sample back from the GPU and waited for it; in Al Zahbi (fifty and more lights) that was
  about 60% of the game thread's time, at 40-50 fps. The game's CopyRects call at 0x6c8f9 now goes to fastdxt, which
  gives the game each light's sample from a few frames before. `/fastdxt` shows how many were read.
- `/fastdxt profile [seconds]`: where the game's time goes over every frame, to `profile_<time>.txt` (it was
  briefly hdui's `/hdui profile`).
- `build.sh` builds `src/glare.c` and `src/profile.c` too and runs the glare test on a real Direct3D 8 device.

## 1.7 (2026-10-25)

- Its own project (it was a tool in an earlier project): `src/`, `addon/`, `tests/`, `tools/`, `build.sh` (builds into
  `build/` and runs the tests at both load addresses), `install.ps1`.
- The addon loads `fastdxt-<its version>.dll` (the name was written out by hand) and removes older builds' DLLs.
- The unshipped `__ftol` patch is gone from the DLL and its tests (no gain; see the README).
- The README describes what 1.1-1.6 added: the bump maps, the no-compression patch as it works now, the stall
  sampler, marks and the settings sweep.

## 1.6 (2026-10-22)

- The stall sampler's lock-holder search ignores threads that started inside d3d8/d3d9 (DXVK's own idle threads
  were false positives).
- No compression is remembered in `fastdxt.cfg` (on by default) and applied at load, so a reload no longer turns it off.

## 1.5

- On each long frame, the sampler finds every other thread inside Direct3D and names it by its start address.

## 1.4

- Sampler: a frame is reported only when exactly one frame boundary passed. Most 50-59 ms reports at multiples of
  10 s had been the sampler's own rescan adding up several short frames.

## 1.3

- The bump-map generator (0x1e0a0) is replaced by an exact SSE copy, about 5x faster.

## 1.2

- The sampler also samples DXVK's named threads during long frames.

## 1.1

- No compression patches the compressed path's D3DX format constants. The category threshold it used before
  missed most textures.
- The stall sampler, writing to `stalls.log`.
- Versioned DLL names (the DLL is pinned while patched).

## 1.0

- The faster DXT1/DXT3/DXT5 encoder and the optional no-compression switch.
