# fastdxt

An Ashita v4 addon for retail FFXI (FFXiMain.dll 2026-10-05) that shortens the freezes when zones, other players'
gear and NPCs load, and logs what the game is doing during any long frame.

FFXI compresses each texture as it loads, in software, on its main thread. It uses the D3DX8 code it is built with
(FFXiMain 0x2f2700-0x2f3800): x87 float code with error-diffusion dithering. A stall sampler found that code inside
the 500-700 ms freezes in Jeuno. fastdxt replaces it, and one other slow loader, with faster code of its own.

It patches nothing on any other FFXiMain.dll build: it checks the bytes at every site first.

## What it does

| Part | Default | What changes |
|---|---|---|
| Faster DXT encoder | on | D3DX's DXT1, DXT3 and DXT5 block encoders jump to fastdxt's: 3-4x faster, lower colour error, same block format and memory |
| Faster bump maps | on | The height-map to normal-map generator (0x1e0a0) is replaced by an SSE copy giving identical texels, about 5x faster |
| No compression | on (remembered) | Textures stay uncompressed: no encoding at all, sharper, 4x the memory per texture (2x for 16-bit) |
| Stall sampler | on, 50 ms | Frames over the threshold are written to `stalls.log`: where the game thread was, and what DXVK's threads and any other thread inside Direct3D were doing |

### The encoder

D3DX calls one encoder per format through a codec object, each as `encode(out, 16 RGBA floats) -> 0`:

| Format | Entry |
|---|---|
| DXT1 | 0x2f379c |
| DXT3 | 0x2f37b4 (DXT2's wrapper calls it) |
| DXT5 | 0x2f38c8 (DXT4's wrapper calls it) |

Each entry gets a `jmp` into fastdxt's DLL. The encoder is written for this project:
- principal-axis endpoints;
- one least-squares refinement, skipped when the fit is already within about 2 levels per channel;
- exact-match tables for single-colour blocks;
- DXT1 transparency exactly as D3DX does it (alpha below 0.5 is transparent: 3-colour mode; an all-transparent
  block is `0000 FFFF FFFFFFFF`).

### No compression

FFXiMain's texture creation (0x39a80) sends most textures to its compressed path: every palette texture that has a
palette goes there, whatever its category (0x39b5e). That path asks D3DX for a 'DXT3' texture (0x39c68) or a 'DXT1'
one (0x39cf9). fastdxt rewrites those two format constants to the uncompressed path's formats (A8R8G8B8 and
A1R5G5B5), so D3DX converts straight to plain texels.

It only affects textures created after the switch. FFXI is a 32-bit process (about 4 GB of address space, and
managed textures keep a system-memory copy), so watch the address-space figure in `/fastdxt` in crowded zones.

### Stall sampler

The addon calls the DLL at every Present. Once a frame has run past half the threshold, a background thread pauses
each watched thread about once a millisecond and copies its instruction pointer and the top of its stack. While a
thread is paused, the sampler makes only kernel calls, so it cannot deadlock on a lock that thread holds.

A frame that ends over the threshold is written to the log: the commonest code locations (module+offset) and
callers, for the game thread and the others. A frame is only reported when exactly one frame boundary passed, so
the sampler's own delays are never counted as a long frame.

## Measured

Synthetic blocks against the game's own D3DX, on the mapped FFXiMain image (`tests/test.c`):

| | Speed vs the game's | Quality |
|---|---|---|
| DXT1 | 3.8x faster | colour RMSE 15-33% lower on real-world kinds; transparency exact |
| DXT3 | 4.2x faster | lower; alpha RMSE 3.36 vs 3.68 |
| DXT5 | 3.0x faster | alpha RMSE 5.58 vs 4.72 (FFXI does not ask for DXT5) |
| Bump maps | 4.8x faster | bit-identical texels |

In game, on a Port Bastok zone-in in one session:

| Setting | Worst frame |
|---|---|
| D3DX (before fastdxt) | 322-355 ms |
| fastdxt's encoder | 341 ms |
| No compression | 127-129 ms |

The encoder alone did not shorten that freeze much: the rest was the game's own loading. No compression cut it by
2.6x.

## Commands

| Command | Effect |
|---|---|
| `/fastdxt` | Status: blocks encoded per format, time spent, bump-map texels, address space, long frames logged |
| `/fastdxt off`, `/fastdxt on` | Remove or restore the faster encoder and bump maps |
| `/fastdxt uncompressed on`, `/fastdxt uncompressed off` | No compression for textures created from now on; remembered in `fastdxt.cfg` |
| `/fastdxt sample <ms>`, `/fastdxt sample off` | Log frames longer than `<ms>` (default 50), or stop logging |
| `/fastdxt mark <label>` | A timestamped label (with the draw distances) in `marks.log`, for settings sweeps |

`tools/sweep.py <marks.log> <truefps frames folder>` matches TrueFPS frame captures (`/truefps frames save`) to the
marks and compares the settings.

## Build, test, install

```
bash build.sh [unpacked FFXiMain image]
```

Builds `build/fastdxt-<version>.dll` (the version is `addon/fastdxt.lua`'s). It needs `i686-w64-mingw32-gcc`, from
WSL here. The test runs against an unpacked FFXiMain.dll image at both load addresses the game uses (0x10000000 and
0x0E8E0000). The default image is the xi-interp project's copy. Images of the game's code are never committed.

The test checks:
- the three entry points return fastdxt's blocks;
- the DXT2 wrapper goes through the patched DXT3 entry;
- uninstalling leaves the code byte-identical;
- the no-compression switch sets its values and restores the game's;
- the bump maps match the game's code bit for bit;
- the stall sampler finds a thread calling into Direct3D and ignores DXVK's own.

```
.\install.ps1
```

Builds, tests, then copies `fastdxt.lua` and the DLL to `ashita\addons\fastdxt\`. Load it with
`/addon load fastdxt`, or put that line in `scripts\xi.txt`. After an update, run `/addon reload fastdxt`.

The DLL pins itself while patched, so unloading the addon is safe. The game keeps a pinned DLL loaded, so each
build has its own filename. The addon removes older ones at load (any the game still has loaded stay until it
restarts).

## Not shipped

- **`__ftol`** (0x311c6c), the CRT float-to-int the game calls everywhere. An in-place SSE3 `fisttp` version gave
  identical results for every input, but was no faster in real code: 3.00 ms per million calls either way. The CPU
  hides the control-word loads. It was removed in 1.7; the measurements are in xi-interp's PLAN.md.
- **The object-list cleanup** (0x71fd0, a quadratic find-predecessor, up to 188 ms): a cache would go stale through
  list changes fastdxt cannot see, and could corrupt the game's object list.
- **The ~53 ms waits in Clear**: DXVK synchronising with its command-stream thread. They need a change inside DXVK.

Everything here is written for this project; no third-party code.
