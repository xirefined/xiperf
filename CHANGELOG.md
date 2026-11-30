# Changelog

## Unreleased

- **No hitch every 1.5 s while the gamepad is missing.** When the gamepad is on in the game's settings and the pad
  they name is unplugged, switched off or replaced, the game looks for it about every 1.5 s. On Windower each look
  took 0.1 to 0.4 s in one frame (it loads its XInput DLL twice and asks Windows about every input device). xiperf
  now lets the game look only after Windows says a device was plugged in or out, so a pad plugged in is still found
  as quickly. `/xp pads off` puts the game's way back.
- The update check costs a frame almost nothing once it is done: whether the release it found is newer than yours
  is worked out once, when it is read or found, not every frame, and whether you are in game is asked only while
  there is something to say (about 2 microseconds less a frame, in each of the suite's addons).
- The profile (`/xp profile`) and the stall log sample the thread that draws the game, whichever thread the command
  came on. On Ashita a profile could sample a thread that only waited the whole run (100% in one wait) while the
  game drew on another. Its report says which thread asked for it, and whether that one draws.
- **Ashita: xiperf changes the game only on the thread that draws**, as on Windower since 2.50. Ashita loads, unloads
  and runs commands on another thread than the one drawing (seen 2026-11-30: a profile asked for from thread 42716,
  the game drawing on 35420), and each switch patches the game's code or hooks its graphics device. The fixes now go
  on at the first frame after loading, a command is made at the next frame (its reply comes a frame later), and the
  unload is handed to the DLL, which makes it at its next frame. A reload settles a waiting unload first, of this
  version or another.
- (2.50.4 was a test build only.)

## 2.50 (2026-11-30)

- On Windower, xiperf's replies name its commands as typed there (`//xp ...`), and `//xp` alone lists `priority` too.
- **Windower: xiperf changes the game only on the thread that draws.** Windower runs its addons on a thread of their
  own, and xiperf patched the game's code and hooked its graphics device from there while the game drew: the game
  could crash in the graphics driver as xiperf loaded. Every switch now waits for the next frame and is made on the
  game's drawing thread, as on Ashita.
- Windower: the addon test (`//xp addons`) and the benchmark measured the CPU time of Windower's Lua thread (about 0)
  in place of the game thread's. They measure the game thread now.
- For contributors: TECHNICAL.md says why the state-block guard has nothing to hold on Windower.
- For contributors: releases are made now and then, not with every change. Between releases the version is the last
  release and one more number (2.49.1), and each change adds its lines here; `tools/cut.py` makes a release, and
  `release.sh` packs only a release (TECHNICAL.md, Releases).
- For contributors: CONTRIBUTING.md and AGENTS.md name all seven of the suite, and AGENTS.md lists the tools.
- For contributors: a pushed release tag makes the GitHub release (`.github/workflows/release.yml`, the suite's shared
  workflow), built and packed by release.sh on GitHub's runner.

## 2.49 (2026-11-29)

- **The CPU priority takes on Ashita.** Ashita hooks Windows' SetPriorityClass in the game's process, and its hook
  takes the call without changing the priority: from 2.38 on, xiperf said "above normal" while the game ran at
  normal, on every Ashita client. When the priority does not change, xiperf now sets it one layer down
  (NtSetInformationProcess, which SetPriorityClass itself calls) and checks it took.
- When nothing can change it (a game started inside a Windows job that fixes its priority), `/xp priority` says so,
  and nothing is remembered. The report names the module of any hook in front of SetPriorityClass.
- (2.46 to 2.48 were test builds only.)

## 2.45 (2026-11-29)

- Links, the update check and the bug report point at the xirefined organisation on GitHub
  (github.com/xirefined/xiperf).

## 2.44 (2026-11-29)

- The suite's shared code in place of xiperf's own copies: the hook chain (`xi_chain.c`) and the game-code and
  device finder (`xi_find.h`), as xihdui keeps them. Every fix finds its code at the same place as before; nothing
  changes in game.

## 2.43 (2026-11-29)

- The 3D picture's shape (`/xp aspect`) has moved to an addon of its own, xiwide (`/xw`): it changes the picture, not
  the performance. Load xiwide for it; xiperf no longer changes the game's projection.

## 2.42 (2026-11-29)

- The suite's names only: the bug report no longer looks for a DLL by an old name, and the sources and documents use
  the suite's names throughout.

## 2.41 (2026-11-29)

- The 3D picture's shape is now corrected where the game builds its projection, not only where it hands it to the
  graphics card. The game places some things itself from its own copy of the projection, such as the glow of lamps
  and lanterns. With only the copy sent to the card corrected, the glow stayed where the old shape put it, beside its
  lantern. xiperf now gives the game's perspective builder the screen's shape (except the shadows', which are
  square), so the game's own copy, and everything it places by it, matches the picture. The correction where the
  projection reaches the card stays, for anything built another way.

## 2.40 (2026-11-29)

- The 3D picture's shape is corrected in the world too. The game draws the world into a surface of its own and copies
  it to the screen, and 2.37, which took only the screen itself, corrected almost none of it (4 of a frame's 476 world
  draws). It now takes any target of the screen's shape with a depth buffer. The characters' shadows, drawn without
  one, are still left alone.

## 2.39 (2026-11-29)

- Fixed a hang: turning the 3D picture's shape off and on again (`/xp aspect off`, then `on`; or `/xp off`, then
  `on`) could freeze the game. When another program's hook sat above xiperf's, turning it off left xiperf's hooks in
  place, passing calls through. Turning it on then put them in a second time, and they called each other forever. Now
  a hook still in place is used where it is. (A test-server client stalled at "Downloading data..." on zone-in after
  such an off and on, 2026-11-29.)

## 2.38 (2026-11-29)

- **The game's CPU priority** (`/xp priority normal|above|high`, and in the window; remembered, above normal by
  default): the game's work is mostly one thread, so with other programs busy it waits its turn, and stutters, while
  the CPU looks far from full. Above normal runs the game before other programs; high also before much of Windows,
  for when you are playing. Unloading xiperf and `/xp off` put back the priority the game had.

## 2.37 (2026-11-29)

- The 3D picture's shape is corrected only for what is drawn to the screen itself. 2.36 also corrected anything drawn
  into a surface of the screen's shape, and the characters' shadows are drawn into one, with a square projection that
  must stay square: their shadows would have been drawn out of place.

## 2.36 (2026-11-29)

- **The 3D picture in the shape of the screen** (`/xp aspect on|off`, on by default, remembered): the game projects
  some scenes for another screen shape. On a 16:9 screen the character creator's scene is projected for 4:3, so the
  model and landscape are drawn a third too wide, and the world is about 5% too wide. A perspective projection now
  gets the shape of the viewport it draws into, keeping its height; the game's 2D, and targets not of the screen's
  shape, are left alone. Things just past the old edges may be missing at the sides, since the game still decides
  what to draw by its own field of view.
- xiperf's new hooks go into the hook chain as xihdui's do: under hooks that must be first, and never where one of
  xiperf's is in the chain already.

## 2.35 (2026-11-28)

- **Windower 4**: xiperf runs on Windower too, from its own zip (`xiperf-<version>-windower.zip`): every fix, the
  stall log, the profile, the benchmark and the addon test, by command (`//xp`; Windower has no settings window).
  Its DLL is a Lua module there (Windower's Lua has no ffi), and finds the game's Direct3D device itself, in the
  game's own code, since Windower does not give it. Texture reuse passes Windower's own layer (Hook.dll) through, as
  it does Ashita's. The update check and the clipboard report are Ashita's only; on Windower `//xp report` writes
  report.txt.
- `/xp status` starts with the frame rate and the worst frame of the last 5 s (the live readout's), and says what is
  running (a profile, the benchmark, the addon test). A profile's summary is said in the chat when the window is shut.
- The report says whether the DLL finds the game's device by itself (the Windower build's way).
- Underneath: the addon is the same code on both loaders (xiperf_core.lua), calling the DLL through
  xiperf_native.lua on Ashita.

## 2.34 (2026-11-25)

- Unloaded during a profile, its hooks come out at once.
- The state-block guard, switched off and on again under another addon's hook, puts back those of its hooks that came out.
- A profile, the addon test and the benchmark are not run at once.
- `update` says why a check failed (no connection, timed out), not "none published", and switched on it checks the same session.
- `report` lists xikeys.

## 2.33 (2026-11-24)

- `/xp addons` tests the addons loaded now (it always took the startup script's list: Ashita's addon list was asked for
  the wrong way), and `/xp report` lists them. A name or folder with a space is taken out of the report whole.

## Earlier versions

Earlier changes are in the git history.
