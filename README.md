# xiperf

Performance fixes for FINAL FANTASY XI on [Ashita v4](https://www.ashitaxi.com/) or [Windower 4](https://www.windower.net/): shorter loading freezes, fewer
hitches, steadier frame rates in busy towns. Nothing on disk is changed, and every fix can be switched off.

## What you get

- Shorter freezes when you zone, and when players and NPCs load in around you
- Fewer hitches walking into new areas and as gear loads
- Sharper textures (with texture compression off, the default)
- Steadier frame rates in towns full of street lamps
- Smoother crowds on AMD processors
- The 3D picture in the shape of your screen: some scenes, such as the character creator, are drawn for another shape
  and look stretched
- A fix for a rare crash with DXVK on zone changes (the game's saved graphics states pointing at freed memory)
- A benchmark (`/xp bench`) that shows what xiperf does on your PC: a minute of the same scene, with the fixes on and
  off in turn
- A settings window (`/xp`, on Ashita): every fix on or off, with a short explanation, and a live frame-rate readout

## Requirements

- [Ashita v4](https://www.ashitaxi.com/) or [Windower 4](https://www.windower.net/)
- The game's own graphics, or DXVK, dgVoodoo2 or d3d8to9: xiperf is tested on each

## Install

### Ashita

1. Download `xiperf-<version>.zip` from [Releases](https://github.com/petreman/xiperf/releases) (not the green
   Code button).
2. Extract it into your Ashita folder: the one with `ashita-cli.exe`, `addons` and `scripts` in it (on HorizonXI:
   `HorizonXI\Game`). It lands in `addons\xiperf`.
3. In game: `/addon load xiperf`. To load it every time, add that line to your Ashita script.

### Windower

1. Download `xiperf-<version>-windower.zip` from [Releases](https://github.com/petreman/xiperf/releases).
2. Extract it into your Windower folder: the one with `Windower.exe` and `addons` in it. It lands in
   `addons\xiperf`.
3. In game: `//lua load xiperf`. To load it every time, add `lua load xiperf` to `Windower\scripts\init.txt`.

## Update

Extract the new zip over your `addons\xiperf` folder, then `/addon reload xiperf`. Your settings are kept (in
`addons\xiperf\xiperf.cfg`).

xiperf checks GitHub for a newer release once a day and says so in the chat when there is one (it only reads the
version number; nothing is downloaded). `/xp update off` turns the check off.

## Use

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window |
| `/xp status` | Says which fixes are on, in the chat log |
| `/xp bench` | Compares the game with xiperf's fixes on and off, for a minute |
| `/xp compression on` or `off` | Texture compression on (fewer small hitches, softer) or off (the default: sharper) |
| `/xp report` | Copies a bug report to the clipboard |

`/xiperf` works in place of `/xp`. Every command: [docs/commands.md](docs/commands.md).

### On Windower

Type `//xp` in place of `/xp`. There is no settings window: every fix is a command (`//xp glare off`, `//xp status`).
`//xp report` saves the bug report to `addons\xiperf\report.txt` (attach it to the issue), and there is no update
check. If Windower's MipmapFix plugin is loaded too, both work on textures; report anything that looks wrong with
both on.

## Troubleshooting

- **Nothing happens after `/addon load xiperf`:** check the folder is `addons\xiperf` (not `addons\xiperf\xiperf`
  or `addons\xiperf-main`).
- **"xiperf-<version>.dll is missing" (or it won't load):** your antivirus may have removed it. Restore it and add
  an exception for `addons\xiperf`.
- **A fix says it did not take, after a game update:** that fix stays off and the game runs as it would without it,
  until a new xiperf release. Please report it (below).
- **Running out of memory in crowded areas:** turn texture compression on (`/xp compression on`).
- **A problem to report:** type `/xp report`, open a [new issue](https://github.com/petreman/xiperf/issues/new/choose)
  and paste it (it's on the clipboard, and in `addons\xiperf\report.txt`). It holds the versions, your graphics setup
  and each fix's state, and no paths or names.

## Uninstall

`/addon unload xiperf`, delete `addons\xiperf`, and remove the line from your Ashita script.

## Notes

- Most game updates don't stop xiperf: each fix finds the game code it needs wherever an update moves it.
<!-- xirefined:load (the same in every xirefined README; xihdui's tools/suite.py checks it) -->
- Works on its own, and with the rest of the suite: xihdui, ximap, xirange, xiperf, imguiscale, xikeys. To load them
  all on Ashita, put these lines in your Ashita script in this order, xihdui first, right after `/load addons` (so the
  title screen never flickers):

  ```
  /addon load xihdui
  /addon load imguiscale
  /addon load xiperf
  /addon load xirange
  /addon load ximap
  /addon load xikeys
  ```

  On Windower, add `lua load xiperf`, `lua load xirange`, `lua load ximap` and `lua load xikeys` to
  `Windower\scripts\init.txt`. xihdui and imguiscale are Ashita only.
<!-- /xirefined:load -->
- Like every addon that changes the game, it's outside Square Enix's terms of service. Use at your own risk.
- Linux/Wine: untested.

## Contributing

Reports, ideas and fixes are welcome: see CONTRIBUTING.md in the [repository](https://github.com/petreman/xiperf/blob/main/CONTRIBUTING.md).

## Credits and licence

MIT ([LICENSE](LICENSE)). The code is written with AI (Claude, by Anthropic) and tested in game. No third-party code. How it works and how to build it: [TECHNICAL.md](TECHNICAL.md). Changes:
[CHANGELOG.md](CHANGELOG.md).
