# xiperf

Performance fixes for FINAL FANTASY XI: shorter loading freezes, fewer hitches, steadier frame rates in busy towns.

Ashita v4 and Windower 4 · pre-release · MIT · changes no game files, and every fix can be switched off · on Ashita,
checks GitHub once a day for a newer version

<!-- screenshots: the maintainer adds them here (taken by hand; none generated) -->

## What you get

- **Shorter freezes** when you zone, and when players and NPCs load in around you.
- **Fewer hitches** walking into new areas and as gear loads.
- **Sharper textures**, with texture compression off (the default).
- **Steadier frame rates** in towns full of street lamps.
- **Smoother crowds** on AMD processors.
- **Fewer stutters while other programs are busy:** the game gets the CPU first (above normal priority by default).
- **No hitch every second and a half with the gamepad unplugged.** While the gamepad set in the game's
  settings is unplugged or off, the game looks for it every 1.5 s. On Windower each look froze the game for 0.1 to
  0.4 s.
- **A fix for a rare crash** with DXVK on zone changes, on Ashita (for the graphics states the game saves after xiperf
  loads; on Windower the game saves none then, so there is nothing for it to keep).
- **A benchmark** (`/xp bench`) that shows what xiperf does on your PC: a minute of the same scene, with the fixes on
  and off in turn.
- **A settings window** (`/xp`, on Ashita): every fix on or off, with a short explanation, and a live frame-rate
  readout.

## Requirements

- [Ashita v4](https://www.ashitaxi.com/) or [Windower 4](https://www.windower.net/). Nothing else.
- Tested with the game's own graphics (Direct3D 8) and with the replacements players use for it: DXVK, d3d8to9 and
  dgVoodoo2.
- Windows. Linux and Wine: untested. The gamepad fix needs Windows 8 or later (before that it says so and stays off).
- Like every addon that changes the game, it's outside Square Enix's terms of service: use it at your own risk.
  Private servers have their own rules for addons, so check yours first.

## Install

### Ashita

1. Download `xiperf-<version>.zip` from [Releases](https://github.com/xirefined/xiperf/releases). Take the zip under
   Assets, not the green Code button.
2. Extract it into your Ashita folder, the one with `ashita-cli.exe` in it (on HorizonXI: `HorizonXI\Game`). The files
   land in `addons\xiperf`.
3. In game, type `/addon load xiperf`.
4. Check it works: `/xp status` lists the fixes that are on, and anything not working.

Optional: to load it every time, add `/addon load xiperf` to your Ashita script. That's the `.txt` file in Ashita's
`scripts` folder that your launcher profile runs (often `default.txt`). To load the whole suite, see
[Works with](#works-with).

### Windower

1. Download `xiperf-<version>-windower.zip` from [Releases](https://github.com/xirefined/xiperf/releases).
2. Extract it into your Windower folder, the one with `Windower.exe` in it. The files land in `addons\xiperf`.
3. In game, type `//lua load xiperf`.
4. Check it works: `//xp status` lists the fixes that are on, and anything not working.

Optional: to load it every time, add `lua load xiperf` to `Windower\scripts\init.txt`.

## Update

1. Download the new zip.
2. Extract it where you extracted the first one, over the old files.
3. Type `/addon reload xiperf` (Windower: `//lua reload xiperf`).

Your settings are kept. On Ashita, xiperf says in the chat log when a newer release is out. It checks GitHub at most
once a day and reads only the version number. `/xp update off` turns the check off. Windower has no update check.

## Commands

Type `/xiperf` or `/xp` on Ashita, `//xiperf` or `//xp` on Windower.

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window (Ashita) |
| `/xp status` | Says the build running and when it loaded, the frame rate, which fixes are on, and anything not working. `/xp status all` adds what each fix has done |
| `/xp off`, `/xp on` | Turns all of xiperf off for now (the game as without it), then back on as it was |
| `/xp priority normal`, `above` or `high` | Sets the game's share of the CPU when other programs are busy |
| `/xp bench` | Compares the game with the fixes on and off, for a minute |
| `/xp compression on` or `off` | Texture compression: on for fewer small hitches and less memory, off (the default) for sharper textures |
| `/xp report` | Makes a bug report (see [Troubleshooting](#troubleshooting)) |

On Windower there's no settings window: each fix has a command (`//xp glare off`), and `//xp status` shows them.
Every command: [docs/commands.md](docs/commands.md).

## Settings

- **Where they're kept:** in `addons\xiperf\xiperf.cfg`. It holds texture compression (off by default), texture reuse
  (on), the DXVK crash fix (on) and the CPU priority (above normal). The other fixes are on at every load.
- **The settings window** (`/xp`, Ashita only) has every fix with a short explanation, the CPU priority, the
  benchmark, a profile and a live frame-rate readout.
- **CPU priority:** above normal runs the game before other programs. High also runs it before much of Windows, for
  while you're playing. Normal is the game's own.

## Works with

<!-- xirefined:load (the same in every xirefined README; xihdui's tools/suite.py checks it) -->
- Works on its own, and with the rest of the suite: xihdui, ximap, xirange, xiperf, xiwide, imguiscale, xikeys. To load
  them all on Ashita, put these lines in your Ashita script in this order, xihdui first, right after `/load addons`
  (so the title screen never flickers):

  ```
  /addon load xihdui
  /addon load imguiscale
  /addon load xiperf
  /addon load xiwide
  /addon load xirange
  /addon load ximap
  /addon load xikeys
  ```

  On Windower, add `lua load xihdui`, `lua load xiperf`, `lua load xiwide`, `lua load xirange`, `lua load ximap` and
  `lua load xikeys` to `Windower\scripts\init.txt`, in that order. imguiscale is Ashita only.
<!-- /xirefined:load -->
- **TrueFPS** (Ashita): works together with xiperf. TrueFPS sets the frame rate and keeps the game at normal speed;
  xiperf's fixes work inside each frame.
- **LimitBreak** (Ashita): raises the game's memory for HD texture packs when the game starts. xiperf doesn't touch
  that, but the two haven't been tested together yet.
- **MipmapFix** (Windower): both work on textures. Report anything that looks wrong with both on.
- **FrameFix, PacketFlow, drawcull:** not tested with xiperf.

## Troubleshooting

- **Nothing happens after loading it:** the folder must be `addons\xiperf`, not `addons\xiperf\xiperf` or
  `addons\xiperf-main`. Move the files so `xiperf.lua` is directly in `addons\xiperf`.
- **"`xiperf-<version>.dll` is missing"** (on Windower, `xiperf-<version>-windower.dll`): the zip was only partly
  extracted, or your antivirus removed the DLL. Extract the whole zip into your Ashita or Windower folder again. It puts
  the DLL in `addons\xiperf`, beside `xiperf.lua`. Then reload.
- **"... couldn't be loaded":** your antivirus may have quarantined or blocked the DLL. Restore it, add an exception
  for `addons\xiperf`, then reload.
- **After a game update, xiperf says "Not working: light glare" (or another fix):** `/xp status` says why. That fix stays off and the game runs as it would without it,
  until a new xiperf release. Most updates don't stop xiperf, since each fix finds the code it needs wherever an
  update moves it. Please report it (below).
- **Running out of memory in crowded areas:** turn texture compression on (`/xp compression on`).
- **To report a problem:** type `/xp report`, open a [new issue](https://github.com/xirefined/xiperf/issues/new/choose)
  and paste it: on Ashita it's on the clipboard. On Windower, attach `addons\xiperf\report.txt` instead. The report holds the versions, your graphics
  setup and each fix's state, and no paths or names.

## Uninstall

1. Type `/addon unload xiperf` (Windower: `//lua unload xiperf`).
2. Close the game, then delete `addons\xiperf`: its DLL stays in use until the game closes. Your settings go with it.
3. Remove its line from your Ashita script (Windower: `scripts\init.txt`).
4. Optional, on Ashita: delete `config\addons\xiperf` too. It holds the update check's on/off and its last answer.

## Build it yourself

In Linux or WSL (Ubuntu: `sudo apt install gcc-mingw-w64-i686 luajit python3`), from a clone at a release tag (main
holds changes waiting for the next release, and the packer refuses it):

```bash
git checkout v<version>
bash release.sh             # builds and tests, packs build/release/xiperf-<version>.zip and -windower.zip
```

`bash build.sh --no-test` builds the DLLs alone; `bash tests/run.sh` runs the Lua tests, which need no game. The tests
on the game's code and on a real Direct3D 8 device need the game: set `XIPERF_GAME` (its folder, a WSL path) in
`local.env`; without it they are skipped and say so. GitHub builds each release's zips the same way from its tag
(`.github/workflows/release.yml`). More: [TECHNICAL.md](TECHNICAL.md#build-test-install).

## Contributing

Reports, ideas and fixes are welcome: see CONTRIBUTING.md in the [repository](https://github.com/xirefined/xiperf/blob/main/CONTRIBUTING.md).

## Credits and licence

MIT ([LICENSE](LICENSE)). The code is written with AI (Claude, by Anthropic) and tested in game. No third-party code.
How it works and how to build it: [TECHNICAL.md](TECHNICAL.md). Changes: [CHANGELOG.md](CHANGELOG.md).
