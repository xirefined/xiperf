# Changelog (fastdxt until 2.0)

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
