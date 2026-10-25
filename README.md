# fastdxt

Faster texture compression for retail FFXI (FFXiMain.dll 2026-10-05). It targets the half-second
freezes when other players' gear and NPCs load.

## Why

The xi28 stall sampler found the in-world freezes sitting in FFXiMain's statically linked
D3DX8 software DXT encoder (RVA 0x2f2700-0x2f3800). D3DX compresses every texture as it loads,
4x4 texels at a time, on the game's main thread. It is x87 float code with error-diffusion
dithering. The analysis is in `research_notes/FFXI loading and pop-in/ffximain_stalls.md`.

## What it does

### Faster encoder (on by default)

D3DX's per-format block encoders are entered through a codec object:

| Format | Entry |
|---|---|
| DXT1 | 0x2f379c |
| DXT3 | 0x2f37b4 |
| DXT5 | 0x2f38c8 |

Each is called as `encode(out, 16 RGBA floats) -> 0`. The DXT2 and DXT4 wrappers call the DXT3
and DXT5 entries, so they are covered too.

Each entry gets a `jmp` into fastdxt.dll. The encoder is our own:

- principal-axis endpoints;
- one least-squares refinement, skipped when the fit is already within about 2 levels per channel;
- exact-match tables for single-colour blocks;
- DXT1 transparency exactly as D3DX does it: alpha below 0.5 is transparent, 3-colour mode, and
  all-transparent blocks become `0000 FFFF FFFFFFFF`.

The block format is the same as before, so memory use does not change. The game's decoders are
cheap and are left alone.

### No compression (optional)

FFXiMain decides per texture category (0x39b4e):

- category 9: never compressed;
- category 10: not compressed when `[0x10456ab0]` is non-zero;
- categories 1-15: not compressed when the category is at most `[0x10456ad0]`.

Writing 15 and 1 there skips D3DX entirely for textures loaded after the change. That is the
fastest option and the sharpest, but each texture takes 4x the memory. FFXI is 32-bit, so it has
about 4 GB of address space, and managed textures keep a system-memory copy. Watch the
address-space figure in `/fastdxt` in crowded zones.

## Test results

Synthetic blocks (smooth, textured, edges, noise, flat), against the game's own D3DX on the
mapped image:

| Format | Speed vs D3DX | Colour error (RMSE) vs D3DX |
|---|---|---|
| DXT1 | 3.8x faster | 15-33% lower on real-world kinds; DXT1 transparency exact |
| DXT3 | 4.2x faster | lower; alpha RMSE 3.36 vs 3.68 |
| DXT5 | 3.0x faster | alpha RMSE 5.58 vs 4.72 (FFXI does not ask for DXT5) |

All checks pass at 0x10000000 and at 0x0E8E0000, with the image relocated as the game loads it:

- the game's three entry points now return fastdxt's blocks;
- the DXT2 wrapper routes through the patched DXT3 entry;
- uninstall leaves the code byte-identical;
- the no-compression switch sets its values and puts the game's back.

## Build and test

```
bash build.sh
./test.exe ../native-selftest/FFXiMain-20261005.unpacked.bin fastdxt.dll [0e8e0000]
```

## Install (Ashita)

Copy `fastdxt.lua` and `fastdxt.dll` to `ashita\addons\fastdxt\`, then load it with
`/addon load fastdxt` (or add that line to `scripts\xi.txt`).

The addon checks the game build and patches nothing on another build. The DLL pins itself
while patched, so unloading the addon is safe.

| Command | Effect |
|---|---|
| `/fastdxt` | Status: blocks encoded per format, ms spent encoding, address space used |
| `/fastdxt off`, `/fastdxt on` | Remove or restore the faster encoder |
| `/fastdxt uncompressed on`, `/fastdxt uncompressed off` | Turn the no-compression switch on or off |
