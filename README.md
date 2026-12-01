# xiperf

Performance fixes for FINAL FANTASY XI on [Ashita v4](https://www.ashitaxi.com/) or
[Windower 4](https://www.windower.net/): shorter loading freezes, fewer hitches, steadier frame rates in busy towns.
Nothing on disk is changed, and every fix can be switched off.

<!-- screenshots: the maintainer adds them here (taken by hand; none generated) -->

## What you get

- Shorter freezes when you zone, and when players and NPCs load in around you
- Fewer hitches walking into new areas and as gear loads
- Sharper textures (with texture compression off, the default)
- Steadier frame rates in towns full of street lamps
- Smoother crowds on AMD processors
- No hitch every second and a half while the gamepad set in the game's settings is unplugged or switched off
  (0.1 to 0.4 s each time as measured on Windower; on Ashita the same searches cost under 17 ms a frame)
- Fewer stutters while other programs are busy: the game runs before them (CPU priority, above normal by default)
- A fix for a rare crash with DXVK on zone changes (the game's saved graphics states pointing at freed memory)
- A benchmark (`/xp bench`) that shows what xiperf does on your PC: a minute of the same scene, with the fixes on and
  off in turn
- A settings window (`/xp`, on Ashita): every fix on or off, with a short explanation, and a live frame-rate readout

## Requirements

- [Ashita v4](https://www.ashitaxi.com/) or [Windower 4](https://www.windower.net/)
- The game's own graphics, or DXVK, dgVoodoo2 or d3d8to9: xiperf is tested on each

## Install

### Ashita

1. Download `xiperf-<version>.zip` from [Releases](https://github.com/xirefined/xiperf/releases) (not the green
   Code button).
2. Extract it into your Ashita folder: the one with `ashita-cli.exe`, `addons` and `scripts` in it (on HorizonXI:
   `HorizonXI\Game`). It lands in `addons\xiperf`.
3. In game: `/addon load xiperf`. To load it every time, add that line to your Ashita script.

### Windower

1. Download `xiperf-<version>-windower.zip` from [Releases](https://github.com/xirefined/xiperf/releases).
2. Extract it into your Windower folder: the one with `Windower.exe` and `addons` in it. It lands in
   `addons\xiperf`.
3. In game: `//lua load xiperf`. To load it every time, add `lua load xiperf` to `Windower\scripts\init.txt`.

## Update

On Ashita, xiperf checks GitHub for a newer release once a day and says so in the chat when there is one (it only
reads the version number; nothing is downloaded). `/xp update off` turns the check off.

To update, extract the new zip over your `addons\xiperf` folder, then `/addon reload xiperf` (or `//lua reload xiperf`
on Windower). Your settings are kept.

## Commands

| Command | What it does |
|---|---|
| `/xiperf` or `/xp` | Opens the settings window |
| `/xp status` | Says which fixes are on, and what each has done, in the chat log |
| `/xp off`, `/xp on` | All of xiperf off for now (the game as without it), then back as it was |
| `/xp priority normal`, `above` or `high` | The game's share of the CPU when other programs are busy |
| `/xp bench` | Compares the game with xiperf's fixes on and off, for a minute |
| `/xp compression on` or `off` | Texture compression on (fewer small hitches, softer) or off (the default: sharper) |
| `/xp report` | Copies a bug report to the clipboard |

Every command: [docs/commands.md](docs/commands.md).

On Windower, type `//xp` in place of `/xp`. There is no settings window there: every fix is a command
(`//xp glare off`, `//xp status`), `//xp report` saves the bug report to `addons\xiperf\report.txt`, and there is no
update check.

## Settings

- **Kept in** `addons\xiperf\xiperf.cfg`: texture compression (off by default), texture reuse (on), the state-block
  guard (on) and the CPU priority (above normal). The other fixes are on at every load.
- **The settings window** (`/xp`, Ashita only) has every fix with a short explanation, the stall log's threshold, the
  CPU priority, a profile and the benchmark, and a live frame-rate readout.
- **CPU priority:** above normal runs the game before other programs; high also before much of Windows, for when you
  are playing; normal is the game's own.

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

Other addons and plugins:

- **TrueFPS** (Ashita): used together with xiperf. TrueFPS sets the frame rate and keeps the game at normal speed;
  xiperf's fixes work inside each frame. Neither changes what the other does.
- **LimitBreak** (Ashita): raises the game's memory pool for HD texture packs, at the game's start. It changes
  something xiperf doesn't touch; the two have not been tested together yet.
- **MipmapFix** (Windower): both work on textures. Report anything that looks wrong with both on.
- **FrameFix, PacketFlow, drawcull:** not tested with xiperf.

## Troubleshooting

- **Nothing happens after `/addon load xiperf`:** check the folder is `addons\xiperf` (not `addons\xiperf\xiperf`
  or `addons\xiperf-main`).
- **"xiperf-<version>.dll is missing" (on Windower, "xiperf-<version>-windower.dll is missing"), or it won't load:**
  your antivirus may have removed it. Restore it and add an exception for `addons\xiperf`.
- **A fix says it did not take, after a game update:** most updates don't stop xiperf, since each fix finds the game
  code it needs wherever an update moves it. When one does, that fix stays off and the game runs as it would without
  it, until a new xiperf release. Please report it (below).
- **Running out of memory in crowded areas:** turn texture compression on (`/xp compression on`).
- **Linux/Wine:** untested.
- **A problem to report:** type `/xp report`, open a [new issue](https://github.com/xirefined/xiperf/issues/new/choose)
  and paste it (it's on the clipboard, and in `addons\xiperf\report.txt`). It holds the versions, your graphics setup
  and each fix's state, and no paths or names.

## Uninstall

`/addon unload xiperf`, delete `addons\xiperf`, and remove the line from your Ashita script (on Windower:
`//lua unload xiperf`, delete `Windower\addons\xiperf`, and remove its line from `init.txt`).

## Build it yourself

In Linux or WSL (Ubuntu: `sudo apt install gcc-mingw-w64-i686 luajit python3`), from a clone at a release tag (main
carries a build number between releases, and the packer refuses it):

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
Like every addon that changes the game, it's outside Square Enix's terms of service; use at your own risk. How it
works and how to build it: [TECHNICAL.md](TECHNICAL.md). Changes: [CHANGELOG.md](CHANGELOG.md).
