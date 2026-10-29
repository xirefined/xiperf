# xiperf

Performance fixes for Final Fantasy XI on [Ashita v4](https://www.ashitaxi.com/). xiperf makes the game itself do
less waiting and less needless work, so it runs smoother: shorter freezes when you zone or when players and NPCs
load in, fewer hitches walking into new areas, steadier frame rates in busy towns.

It changes nothing on disk: every fix is applied in memory while the game runs, and each can be switched off.

## What it fixes

- **Loading freezes.** The game prepares every texture on its main thread as it loads, with slow 2000s-era code.
  xiperf does that work faster, and by default skips texture compression altogether, which also makes textures
  sharper (it uses more memory; you can turn compression back on).
- **Hitches in new areas.** As models and gear load, the game keeps making new textures and waiting on the graphics
  card to refill model data. xiperf reuses textures the game has finished with and refills model data without
  waiting.
- **Towns full of lights.** For every light's glare, the game stops and waits for the graphics card to finish the
  whole frame so far. xiperf gives it the reading from a few frames earlier instead, so it never waits.
- **Characters on AMD processors.** The game has fast code for moving characters' bodies (SSE) but its 2000s
  processor check only picks it on Intel CPUs. xiperf lets AMD CPUs use it too.
- **The Network window.** Its numbers are read in the background instead of on the game's thread.

## Tools

- **A settings window** (`/xp`): every fix on or off, with a short explanation, and a live readout of your frame rate.
- **A profiler** (`/xp profile`): where the game spends its time over 30 seconds, written to a file.
- **An addon cost test** (`/xp addons`): unloads each of your addons in turn and measures what it costs per frame.
- **A stall log**: any unusually long frame is written to `stalls.log` with what the game was doing.
- **A benchmark** (`/xp bench`): switches xiperf's fixes on and off every few seconds for a minute, in the same
  scene, and compares frame rate, 1% lows and hitches with and without them.
- **A bug report** (`/xp report`, or Copy report in the settings): your versions and each fix's state, copied to
  the clipboard, ready to paste into an [issue](https://github.com/petreman/xiperf/issues). No paths or names.

## Install

Needs Ashita v4. xiperf works with the game's own graphics (Direct3D 8) and with the graphics wrappers
players use: DXVK, dgVoodoo2 (on Direct3D 11 or 12) and d3d8to9. Its automated tests run on all of them; in game it
has been played most with DXVK.

**Linux, Steam Deck and macOS:** it uses nothing Windows-only beyond what Ashita itself needs, so it should work
wherever Ashita v4 runs, including under Wine, Proton or CrossOver. It hasn't been tested there yet; if you try it,
please say how it went in an [issue](https://github.com/petreman/xiperf/issues).

1. Download `xiperf-<version>.zip` from the [releases](https://github.com/petreman/xiperf/releases).
2. Extract it into your Ashita folder (the one with `addons` and `scripts` in it): it lands in `addons\xiperf`.
3. In game, `/addon load xiperf`, or put that line in your Ashita script to load it at start-up.
4. `/xp` opens the settings window.

To update, extract the new zip over the old one and `/addon reload xiperf`.

## Commands

`/xp` is short for `/xiperf`; either works.

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window |
| `/xp status` | Lists which fixes are on, in the chat log |
| `/xp bench` | Compares the game with xiperf's fixes on and off, for a minute |
| `/xp report` | Copies a bug report (versions, each fix's state) to the clipboard |
| `/xp profile [seconds]` | Records where the game's time goes, to a file in the addon's folder |
| `/xp addons` | Measures what each of your other addons costs |
| `/xp <fix> on` or `off` | Turns one fix on or off: `reuse`, `glare`, `buffers`, `sse`, `net` (with neither, says whether it is on) |
| `/xp compression on` or `off` | Turns the game's texture compression back on (smoother, softer) or off (the default: sharper) |

The full list is in [TECHNICAL.md](TECHNICAL.md).

## Good to know

- **Game updates.** Each fix finds the game code it changes by that code's own instructions, not at a fixed place,
  so it keeps working when an update moves the code around, as most updates do. If an update changes the code
  itself, or xiperf can't be sure it found the right place, that fix stays off (the game runs as it would without
  it) until a new xiperf release. The settings window shows which fixes are on.
- **Square Enix's terms.** Like every Ashita addon that changes the game's code in memory, xiperf is outside what
  Square Enix's terms of service allow. Use it at your own risk.
- **How it works.** What each fix changes, how it was found and tested, and how to build xiperf yourself:
  [TECHNICAL.md](TECHNICAL.md).

## Licence

MIT (see [LICENSE](LICENSE)). Everything here is written for this project; no third-party code.
