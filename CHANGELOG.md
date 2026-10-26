# Changelog

## 1.8 (2026-10-26)

- Light glare without waiting for the GPU (on by default; `/fastdxt glare off` to compare). For each light, the game
  read a 16x16 brightness sample back from the GPU and waited for it; in Al Zahbi (fifty and more lights) that was
  about 60% of the game thread's time, at 40-50 fps. The game's CopyRects call at 0x6c8f9 now goes to fastdxt, which
  gives the game each light's sample from a few frames before. `/fastdxt` shows how many were read.
- `/fastdxt profile [seconds]`: where the game's time goes over every frame, to `profile_<time>.txt` (it was
  briefly hdui's `/hdui profile`).
- `build.sh` builds `src/glare.c` and `src/profile.c` too and runs the glare test on a real Direct3D 8 device.

## 1.7 (2026-10-25)

- Its own project (it was xi-interp's tools/fastdxt): `src/`, `addon/`, `tests/`, `tools/`, `build.sh` (builds into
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
