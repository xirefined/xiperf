<div align="center">

# <img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/name-xiperf.png" alt="xiperf" height="84">

**Shortens FINAL FANTASY XI's loading freezes and hitches, and steadies its frame rate in busy towns.**

<a href="https://www.playonline.com/ff11us/"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/badge-ffxi.svg" alt="FINAL FANTASY XI"></a>
<a href="https://www.ashitaxi.com/"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/badge-ashita.svg" alt="Ashita v4"></a>
<a href="https://www.windower.net/"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/badge-windower.svg" alt="Windower 4"></a>
<a href="LICENSE"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/badge-mit.svg" alt="License: MIT"></a>

<a href="https://github.com/xirefined/xiperf/releases/latest"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/button-download.svg" alt="Download"></a>
<a href="https://xirefined.com/#mod-xiperf"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/button-website.svg" alt="Website"></a>
<a href="CHANGELOG.md"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/button-changelog.svg" alt="Changelog"></a>
<a href="https://github.com/xirefined/xiperf/issues/new/choose"><img src="https://raw.githubusercontent.com/xirefined/xirefined-site/main/site/art/readme/button-bug.svg" alt="Report a bug"></a>

</div>

---

<!-- screenshots: the maintainer adds them here (taken by hand; none generated) -->

FFXI does most of its work on one thread, which often stops to wait for textures, the graphics card or Windows. xiperf takes those waits out, changing the game's code in memory, never a file. `/xp bench` compares its fixes on and off on your PC.

It has been tested on Windows with Ashita and Windower, in a window at 16:9, 4:3 and 21:9. Its graphics fixes are also tested on the game's Direct3D 8, DXVK, d3d8to9 and dgVoodoo2. It has also been tested on one Mac, with Ashita ([On a Mac](#on-a-mac)). Not tested yet: exclusive full screen, Linux, and Windower on a Mac.

The code is written by AI (Claude, by Anthropic). The maintainer decides what gets made and what ships. Changes are tested before they ship, and what hasn't been tested yet is listed above. [How AI is used and tested](docs/ai.md)

## What you get

- The game compresses each texture as it loads. xiperf leaves them uncompressed, so textures are sharper and zoning freezes shorter, 127-129 ms in place of 322-355 ms in Port Bastok. They take 4 times the memory.
- New textures for models and gear cause hitches. xiperf reuses ones the game let go of.
- The game waits for the graphics card before filling a model's buffer. xiperf gives it fresh memory.
- Each light's glare check waits for the graphics card. In Al Zahbi that's about 60% of the game's time. xiperf uses a check a few frames old, so a glare shows about 4 frames late. How much that gains depends on your Direct3D 8: most with DXVK ([Which Direct3D 8](#which-direct3d-8)).
- On AMD processors the game moves characters with slower code than on Intel. xiperf gives AMD the faster code.
- Each character's round shadow is made from all the ground 6 yalms around it, every triangle, though only a yalm or so of it shows. xiperf leaves out the ground it doesn't fall on. With 100 people around that took the frame from 11.3 to 9.5 ms (87 to 102 FPS).
- The game writes each character's moved vertices straight into graphics memory, a few bytes at a time, which is slow. xiperf has it write them into ordinary memory and copies them over in one pass. With 100 people around that took the frame from 13.6 to 11.3 ms (73 to 88 FPS).
- With the gamepad set in the game's settings unplugged, the game looks for it about every 1.5 s, a hitch each time. xiperf looks only when a device is plugged in or out (Windows 8 or later).
- After you pick a character, the game fades to black, checks whether the fade is done only every 60 frames, then holds the black screen for 60 frames more. xiperf has it log in as soon as the fade is done. At 60 FPS that took logging in from 14.1 to 12.0 s, and with TrueFPS from 11.3 to 10.1 s.
- On Ashita, every draw call is looked up in every loaded addon, even when none of them wants it: about 43,000 lookups a frame with 18 addons. xiperf skips them while no addon has a handler. With 100 people around that took the frame from 16.3 to 13.9 ms (60 to 71 FPS). An addon that starts handling a draw event gets its calls within 50 ms. If an Ashita update changes this part of Ashita, xiperf leaves it alone.
- At Windows' normal priority the game waits behind other busy programs. xiperf runs it at above normal.
- Reading the Network window's numbers makes the game wait on Windows. xiperf reads them from a copy.
- With DXVK the game could crash on a zone change, rarely, using graphics memory it had freed. On Ashita, xiperf keeps that memory until the game is done with it.
- On an Apple silicon Mac, the game's maths has to be emulated, and that takes most of each frame. xiperf runs it as faster code. On one Mac that took Al Zahbi from 12 to 22 FPS ([On a Mac](#on-a-mac)).

## Requirements

- [Ashita v4](https://www.ashitaxi.com/) or [Windower 4](https://www.windower.net/).
- Any Direct3D 8: the game's own (Windows'), DXVK, d3d8to9 or dgVoodoo2. DXVK with xiperf is the fastest ([Which Direct3D 8](#which-direct3d-8)).
- Not needed with [VanaCore](https://github.com/CatsAndBoats/VanaCore) 0.9.49 or later, which has these fixes built in, all but the shorter login wait ([VanaCore #93](https://github.com/CatsAndBoats/VanaCore/issues/93) asks for it). xiperf is for Ashita and Windower without VanaCore.
- Like every addon that changes the game, it's outside Square Enix's terms of service: use it at your own risk. Private servers have their own rules for addons, so check yours first.

## Install

### Ashita

1. Download `xiperf-<version>.zip` from [Releases](https://github.com/xirefined/xiperf/releases). Take the zip under Assets, not the green Code button.
2. Extract it into your Ashita folder, the one with `ashita-cli.exe` in it (on HorizonXI: `HorizonXI\Game`). The files land in `addons\xiperf`.
3. Add `/addon load xiperf` to your Ashita script, so it loads every time. That's the `.txt` file in Ashita's `scripts` folder that your launcher profile runs (often `default.txt`). If the game is already running, also type `/addon load xiperf`.
4. Check it works: `/xp status` says the version and **"On: every fix"** (or which fixes are off). If nothing happens, see [Troubleshooting](#troubleshooting).

### Windower

1. Download `xiperf-<version>-windower.zip` from [Releases](https://github.com/xirefined/xiperf/releases).
2. Extract it into your Windower folder, the one with `Windower.exe` in it. The files land in `addons\xiperf`.
3. Add `lua load xiperf` to `Windower\scripts\init.txt`, so it loads every time. If the game is already running, also type `//lua load xiperf`.
4. Check it works: `//xp status` says the version and **"On: every fix"** (or which fixes are off). If nothing happens, see [Troubleshooting](#troubleshooting).

## Update

1. Download the new zip.
2. Extract it where you extracted the first one, over the old files.
3. If the game is running, type `/addon reload xiperf` (Windower: `//lua reload xiperf`). Otherwise the new version loads the next time you start the game.

Your settings are kept. On Ashita, xiperf tells you in the chat log when a newer release is out. It checks GitHub at most once a day and reads only the version number. `/xp update off` turns the check off. Windower has no update check.

## Commands

Type `/xiperf` or `/xp` on Ashita, `//xiperf` or `//xp` on Windower.

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window |
| `/xp status` | The build running and when it loaded, the frame rate, which fixes are on, and any problem with why. `/xp status all` adds what each fix has done |
| `/xp off` / `on` | Turns all of xiperf off for now, so the game runs as without it, then back on as it was |
| `/xp priority normal` / `above` / `high` | Sets the game's CPU priority. High also puts the game before much of Windows, so it's for while you play |
| `/xp compression on` / `off` | Texture compression. On uses less memory and gives fewer small hitches. Off (the default) gives sharper textures and shorter freezes |
| `/xp x87 auto` / `off` | Turns the faster maths for Macs on or off ([On a Mac](#on-a-mac)). Auto, the default, is on only on a Mac |
| `/xp bench` | Compares the game with the fixes on and off, for a minute |
| `/xp report` | Makes a bug report (see [Troubleshooting](#troubleshooting)) |

Windower has no settings window. There, `//xp` alone says the status, `//xp help` lists the main commands, and each fix has its own (`//xp glare off`). Every command is in [docs/commands.md](docs/commands.md).

## Settings

xiperf keeps five settings in `addons\xiperf\xiperf.cfg`: texture compression (off by default), texture reuse (on), the crash guard (on), the CPU priority (above normal) and the faster maths for Macs (auto). The other fixes are on each time it loads.

The settings window (`/xp`, Ashita only) has every fix with a short explanation, the CPU priority, the faster maths for Macs, a live frame-rate readout, the benchmark and a profile.

## Works with

xiperf is part of [xirefined](https://github.com/xirefined), a set of FFXI addons.

<!-- xirefined:load (the same in every xirefined README; xihdui's tools/suite.py checks it) -->
The xirefined addons all work together. If you use several, load them in this order.

On Ashita, in your Ashita script, right after `/load addons` (xihdui first, so the title screen doesn't flicker):

```
/addon load xihdui
/addon load imguiscale
/addon load xiperf
/addon load xiwide
/addon load xirange
/addon load ximap
/addon load xikeys
```

On Windower, in `Windower\scripts\init.txt` (imguiscale is Ashita only):

```
lua load xihdui
lua load xiperf
lua load xiwide
lua load xirange
lua load ximap
lua load xikeys
```
<!-- /xirefined:load -->

### Which Direct3D 8

FFXI draws with Direct3D 8. You can keep Windows' own, or put a replacement's `d3d8.dll` beside the game: DXVK (on Vulkan), d3d8to9 (on Direct3D 9) or dgVoodoo2 (on Direct3D 11 or 12). xiperf works with all of them.

With xiperf, DXVK was the fastest by far. Without xiperf it was no faster than Windows' own Direct3D 8: each light's glare check makes the game wait for the graphics card, and with DXVK that wait is longest. xiperf's light glare fix takes the wait out. If you use DXVK, keep that fix on (`/xp glare on`, the default).

VanaCore's own renderers (its D3D11 and D3D12) aren't a `d3d8.dll`: they answer the game's glare check their own way, and there the light glare fix would only slow the game (15-33% slower in Al Zahbi). xiperf sees that and leaves that fix off by itself: `/xp status` says `Off here: light glare`. With VanaCore's original renderer and a Direct3D 8 beside the game, the fix works as above.

In Al Zahbi at night, from the same spot, under Ashita with the other xirefined addons loaded (fps, the middle of 3 readings):

| Direct3D 8 | Without xiperf | With xiperf |
|---|---|---|
| Windows' own | 71 | 74 |
| DXVK 3.1.1 | 72 | 141 |
| d3d8to9 1.16 on Windows' Direct3D 9 | 65 | 77 |
| d3d8to9 1.16 on DXVK's Direct3D 9 | 76 | 131 |
| dgVoodoo2 2.87.6 on Direct3D 11 | 79 | 86 |
| dgVoodoo2 2.87.6 on Direct3D 12 | 82 | 91 |

These are from one PC. Yours can differ, above all with another make of graphics card: `/xp bench` compares xiperf on and off on yours. [TECHNICAL.md](TECHNICAL.md#direct3d-8s-compared) has how they were measured, and the same comparison under VanaCore.

### On a Mac

FFXI does its maths in x87 code, made for an old kind of processor part. An Apple silicon Mac has to imitate that part in software, which is slow. xiperf makes copies of that code in memory that use newer instructions (SSE2), and the game runs those. No file is changed.

This is only for Macs, and it turns itself on there. Some seconds after xiperf loads, the game stops for about half a second. After that, `/xp status` says **"x87 code: exact"** and how many functions it runs.

On an M2 Pro Mac, Al Zahbi went from 12 to 22 FPS. That was with Ashita at 1920x1080, on macOS 15.7 with CrossOver 26.3 and its built-in Direct3D. What takes the rest of each frame there isn't known.

- `/xp x87 off` turns it off, and `/xp x87 auto` puts it back.
- `/xp x87 fast` rounds numbers a little less exactly. It was 1 FPS faster on that Mac.
- When a plugin loads or unloads, the game runs its slow code again for about 5 seconds, so the plugin finds the game as it expects.
- If an addon or plugin stops working, see [Troubleshooting](#troubleshooting).

It has been tested for minutes at a time, not hours. With Ashita, on that Mac and on Windows, addons and plugins were loaded and unloaded, with zone changes and fights. With Windower, only addons and plugins on Windows. Not tested yet: Windower on a Mac, other Macs, and long sessions.

The stall log and `/xp profile` don't run on a Mac, because they could crash the game there. With VanaCore loaded, xiperf leaves the x87 code alone.

### With other addons

- TrueFPS (Ashita) sets the frame rate and keeps the game at normal speed. xiperf's fixes work inside each frame, so the two work together.
- LimitBreak (Ashita) raises the game's memory for HD texture packs when the game starts. xiperf doesn't touch that, but the two haven't been tested together yet.
- MipmapFix (Windower) works on textures too. If anything looks wrong with both on, report it.
- VanaCore 0.9.49 or later makes the same fixes itself. On VanaCore 0.9.50, xiperf gained nothing on any of its renderers and cost 1 to 4% on some, so leave it out there. With VanaCore 0.9.46 or earlier, xiperf still helps on DXVK.
- FrameFix, PacketFlow and drawcull haven't been tested with xiperf.

## Troubleshooting

| What you see | What to do |
|---|---|
| Nothing happens after loading it | The folder must be `addons\xiperf`, not `addons\xiperf\xiperf` or `addons\xiperf-main`. Move the files so `xiperf.lua` is directly in `addons\xiperf`. |
| **"`xiperf-<version>.dll` is missing"** (Windower: `xiperf-<version>-windower.dll`) | Extract the whole zip into your Ashita or Windower folder again: it was only partly extracted, or your antivirus removed the DLL. Then reload. |
| **"`xiperf-<version>.dll` couldn't be loaded"** | Your antivirus probably blocked the DLL. Restore it, add an exception for `addons\xiperf`, then reload. |
| **"Not working: light glare"** (or another fix) after a game update | `/xp status` says why. That fix stays off, and the game runs as it would without it, until a new xiperf release. Report it. |
| **"Off here: light glare"** | Nothing is wrong. The game draws through a renderer's own Direct3D 8 (VanaCore's D3D11 or D3D12), where that fix would only slow it, so it stays off ([Which Direct3D 8](#which-direct3d-8)). |
| **"Off here: network numbers"** | Nothing is wrong. That fix takes over a function of Windows' own, and Wine's version (on a Mac or Linux) can't be taken over that way. |
| The game runs out of memory in crowded areas, or `/xp status` says **"Memory nearly full"** | Turn texture compression on: `/xp compression on`. |
| On a Mac, an addon or plugin stops working, or says it can't find something in the game | Type `/xp x87 off`, then reload that addon or plugin. If that helps, report it and say which one it was. |
| **"x87 code: off: the game's FPU mode changed"** (on a Mac) | Something changed how the game rounds numbers, so xiperf went back to the game's slow code. Type the command it names to try again, and report it. |

To report a problem, type `/xp report` and open a [new issue](https://github.com/xirefined/xiperf/issues/new/choose). On Ashita the report is on your clipboard, so paste it in. On Windower, attach `addons\xiperf\report.txt`. The report holds the versions, your graphics setup and each fix's state, and no paths or names.

## Uninstall

1. With the game closed, delete `addons\xiperf`. Your settings go with it.
2. Remove its line from your Ashita script (Windower: `scripts\init.txt`).
3. Optional, on Ashita: delete `config\addons\xiperf` too. It holds the update check setting.

## Build it yourself

In Linux or WSL (Ubuntu: `sudo apt install gcc-mingw-w64-i686 luajit python3`), from a clone at a release tag:

```bash
git checkout v<version>
bash release.sh             # builds and tests, packs build/release/xiperf-<version>.zip and -windower.zip
```

`bash build.sh --no-test` builds the DLLs alone. `bash tests/run.sh` runs the Lua tests, which need no game. The tests on the game's code and on a real Direct3D 8 device need the game: set `XIPERF_GAME` to its folder (a WSL path) in `local.env`. Without it they are skipped and say so. More in [TECHNICAL.md](TECHNICAL.md#build-test-install).

## Contributing

Bug reports and pull requests go to the [repository](https://github.com/xirefined/xiperf). How to set up and send a change is in [CONTRIBUTING.md](https://github.com/xirefined/xiperf/blob/main/CONTRIBUTING.md).

## Credits and licence

MIT ([LICENSE](LICENSE)). The code is written by AI (Claude, by Anthropic). No third-party code: the x87 converter in `src/x87sse` is a project of its own by the same maintainer, MIT too. How it works: [TECHNICAL.md](TECHNICAL.md). Changes: [CHANGELOG.md](CHANGELOG.md).
