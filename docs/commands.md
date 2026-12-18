# xiperf commands

`/xp` is short for `/xiperf`; either works. On Windower, type `//xp`: it has no settings window (`//xp` alone says the status, `//xp help` the main commands), no update check, and `//xp report` writes `report.txt` without the clipboard. A fix's command with no `on` or `off` after it says whether that fix is on. A number out of a command's range is brought into it, and the answer says so; anything that isn't a number, or isn't `on` or `off`, is refused. Back to the [README](../README.md).

## Everyday

| Command | What it does |
|---|---|
| `/xp` | Opens the settings window |
| `/xp off` | Turns all of xiperf off for now: every fix and the stall log, so the game runs as without it. Your remembered settings stay as they are |
| `/xp on` | Puts back what `/xp off` turned off |
| `/xp status` | Says in the chat log the build running and when it loaded (`2.50.3, loaded at 10:41.`), then a short line for each part: the frame rate and the slowest frame, which fixes are on (`On: every fix but texture compression.`), the stall log while it runs, and anything not working, with why (`Not working: light glare. Its code isn't in this game version.`). A fix that stays off on purpose says so (`Off here: light glare.`, under a renderer's own Direct3D 8; or a fix whose code VanaCore changes, under VanaCore). A line says what to type only when something is off or wrong |
| `/xp status all` | The same first line, then everything for a bug report, a short `label: values` line each: what each fix has done, the encoder's times, the address space, the CPU priority, and which thread the stall log samples (and whether it's the one that draws). The report has these too |
| `/xp help` | The main commands in one line, and where this list is. A word xiperf doesn't know says the same |
| `/xp update` | Says whether the daily check for a newer release is on, and the latest release. `/xp update on` or `off` switches the check; `/xp update now` checks again at once |
| `/xp priority normal`, `above` or `high` | The game's share of the CPU when other programs are busy (remembered; above normal by default). Above normal runs the game before other programs; high also before much of Windows, for when you are playing. `/xp priority` alone says which it is |
| `/xp report` | Copies a bug report to the clipboard and saves it as `report.txt` in the addon folder: your versions, graphics setup, each fix's state and what each has done (no paths or names) |

## The fixes

Each is on by default except texture compression. Only texture compression, texture reuse, the state-block guard and the x87 code are remembered; the others come back on when xiperf loads.

| Command | What it does |
|---|---|
| `/xp compression on` or `off` | Texture compression: on gives fewer small hitches and softer textures; off (the default) gives sharper textures and shorter loading freezes, and uses more memory. Changes the textures loaded from then on |
| `/xp reuse on` or `off` | Reuse textures the game has finished with, instead of making new ones (fewer hitches walking) |
| `/xp blocks on` or `off` | The state-block guard, on Ashita: keeps the textures and buffers the game's saved graphics states point to until the game is done with them (with DXVK, the game could otherwise crash, rarely, on a zone change). It covers the states the game saves after xiperf loads; on Windower the game saves none then. Off keeps no new ones, and lets go of what it keeps as the game deletes each state |
| `/xp glare on` or `off` | The game's check of what is hidden (street lamps' glare, characters, doors) without waiting on the graphics card (towns full of lamps). Stays off under a renderer's own Direct3D 8 (VanaCore's D3D11 and D3D12), where it would only slow the game |
| `/xp buffers on` or `off` | Character and object models without waiting on the graphics card |
| `/xp sse on` or `off` | The game's faster code for moving characters, on AMD processors too |
| `/xp events on` or `off` | Ashita only: Ashita's addons asked about each draw only while one of them has a handler for it. Ashita looks every draw up in every loaded addon, about 2 ms a frame with 17 addons |
| `/xp shadows on` or `off` | The round shadow under each character made only from the ground it falls on, instead of from all the ground around it |
| `/xp skin on` or `off` | Characters' moved vertices made in ordinary memory, then copied into the game's buffers in one pass, instead of written straight into them a few bytes at a time |
| `/xp pads on` or `off` | The gamepad looked for only when a device is plugged in or out. While the one set in the game's settings is missing, the game looks for it every second and a half, a hitch each time |
| `/xp login on` or `off` | Logging in as soon as the game's fade to black is done, after you pick a character. Off, the game holds the black screen in steps of 60 frames first, about 2 s at 60 FPS |
| `/xp net on` or `off` | The Network window's numbers without waiting on Windows |
| `/xp encoder on` or `off` | The faster texture encoder (used with texture compression on) |
| `/xp x87 auto`, `off`, `exact` or `fast` | How the game's x87 maths runs ([On a Mac](../README.md#on-a-mac)), remembered. `auto`, the default, is `exact` on a Mac and `off` everywhere else. `off` is the game's code. `exact` runs it as SSE2 code with the same results. On a PC that is slower than `off`. `fast` is SSE2 code too, with numbers held as floats, so very large and very small ones can come out differently. `/xp x87` alone says which it is |

### The x87 code in `/xp status all`

| Line | What it means |
|---|---|
| `x87 code: auto, exact on this Mac, in use` | The setting, then its state. `starting`: it waits for a quiet moment, or reads what plugins and addons look for. `off: the game's FPU mode changed`: something changed how the game rounds numbers. `off: it could not be made`: restart the game |
| `1266 of 1290 functions in use, 39500 of 53855 x87 instructions converted` | How many of the game's functions run as SSE2 code now, of those that could, and how much of its x87 code they hold |
| `left to the game: 20 for a pattern (1979 read), 2 changed since` | Functions that run the game's code on purpose: those a plugin or addon may search for, and those something patched after xiperf read them |
| `made 1 times, the last in 500 ms, FPU in single precision` | How often the copies were made. Each time is a short stop, and the eighth is the last until the game restarts |
| `paused 2 times for a DLL coming or going` | How often a plugin's loading or unloading put the game's code back for a while. `(none can be seen here)` after it means xiperf isn't told about them in this version of Wine. Then load your plugins before you log in, or use `/xp x87 off` |

## Measuring

| Command | What it does |
|---|---|
| `/xp bench [seconds]` | Compares the game with xiperf's fixes on and off, switching every 5 seconds (60 seconds by default, 20 to 600, rounded to a multiple of 10). On a Mac, turn the x87 code off first (`/xp x87 off`): with it on, functions a fix changes run as slow x87 code while that fix is off, which makes the fixes look better than they are. Stand somewhere busy and do the same thing throughout. The chat log says the difference in one line; every number is in the window and `bench_<time>.txt` |
| `/xp bench stop` | Stops the benchmark; the fixes come back on |
| `/xp profile [seconds]` | Records where the game's time goes (30 seconds by default, 1 to 60), to `profile_<time>.txt`. Not on a Mac, where pausing the game's thread can crash the game. The chat log says the frame rate, the median and the worst frame; the window's Profile tab has a summary |
| `/xp addons [seconds] [names]` | Measures what each of your other addons costs, by unloading each in turn and loading it back. Stand still somewhere busy. The chat log names the three that cost the most; every addon is in `addons_<time>.txt` |
| `/xp addons stop` | Stops the addon test; the addon that is out is loaded back |
| `/xp sample [ms]` or `off` | Logs every frame longer than `ms` (5 to 10000) to `stalls.log`, with what the game was doing. On at load, at 50 ms (never on a Mac, for the same reason as the profile); without a number, the last one set |
| `/xp mark <label>` | Writes a timestamped label to `marks.log`, for comparing settings |

How each fix works: [TECHNICAL.md](../TECHNICAL.md).
