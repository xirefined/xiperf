# xiperf commands

`/xp` is short for `/xiperf`; either works. On Windower, type `//xp`: it has no settings window (`//xp` alone lists
the commands), no update check, and `//xp report` writes `report.txt` without the clipboard. A fix's command with no `on` or `off` after it says whether that fix is
on. A number out of a command's range is brought into it, and the answer says so; anything that isn't a number, or
isn't `on` or `off`, is refused. Back to the [README](../README.md).

## Everyday

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window |
| `/xp off` | Turns all of xiperf off for now: every fix and the stall log, so the game runs as without it. Your remembered settings stay as they are |
| `/xp on` | Puts back what `/xp off` turned off |
| `/xp status` | Says which fixes are on, and what each has done, in the chat log |
| `/xp update` | Says whether the daily check for a newer release is on, and the latest release. `/xp update on` or `off` switches the check; `/xp update now` checks again at once |
| `/xp priority normal`, `above` or `high` | The game's share of the CPU when other programs are busy (remembered; above normal by default). Above normal runs the game before other programs; high also before much of Windows, for when you are playing. `/xp priority` alone says which it is |
| `/xp report` | Copies a bug report to the clipboard and saves it as `report.txt` in the addon folder: your versions, graphics setup, each fix's state and what each has done (no paths or names) |

## The fixes

Each is on by default except texture compression. Only texture compression, texture reuse, the 3D picture's shape and
the state-block guard are remembered; the others come back on when xiperf loads.

| Command | What it does |
|---|---|
| `/xp compression on` or `off` | Texture compression: on gives fewer small hitches and softer textures; off (the default) gives sharper textures and shorter loading freezes, and uses more memory. Changes the textures loaded from then on |
| `/xp reuse on` or `off` | Reuse textures the game has finished with, instead of making new ones (fewer hitches walking) |
| `/xp aspect on` or `off` | The 3D picture in the shape of the screen: some scenes are projected for another screen shape (the character creator for 4:3, a third too wide; the world slightly too wide on a 16:9 screen). Keeps the picture's height. Things just past the old edges may be missing at the sides |
| `/xp blocks on` or `off` | The state-block guard: keeps the textures and buffers the game's saved graphics states point to until the game is done with them (with DXVK, the game could otherwise crash, rarely, on a zone change) |
| `/xp glare on` or `off` | Street lamps' glare without waiting on the graphics card (towns full of lamps) |
| `/xp buffers on` or `off` | Character and object models without waiting on the graphics card |
| `/xp sse on` or `off` | The game's faster code for moving characters, on AMD processors too |
| `/xp net on` or `off` | The Network window's numbers without waiting on Windows |
| `/xp encoder on` or `off` | The faster texture encoder (used with texture compression on) |

## Measuring

| Command | What it does |
|---|---|
| `/xp bench [seconds]` | Compares the game with xiperf's fixes on and off, switching every 5 seconds (60 seconds by default). Stand somewhere busy and do the same thing throughout. The result is in the chat log, the window and `bench_<time>.txt` |
| `/xp bench stop` | Stops the benchmark; the fixes come back on |
| `/xp profile [seconds]` | Records where the game's time goes (30 seconds by default), to `profile_<time>.txt` |
| `/xp addons [seconds] [names]` | Measures what each of your other addons costs, by unloading each in turn and loading it back. Stand still somewhere busy |
| `/xp addons stop` | Stops the addon test; the addon that is out is loaded back |
| `/xp sample [ms]` or `off` | Logs every frame longer than `ms` (50 by default) to `stalls.log`, with what the game was doing; on at load |
| `/xp mark <label>` | Writes a timestamped label to `marks.log`, for comparing settings |

How each fix works: [TECHNICAL.md](../TECHNICAL.md).
