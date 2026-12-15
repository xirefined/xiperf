# xiperf: guide for AI coding assistants

The guide for people is [CONTRIBUTING.md](CONTRIBUTING.md).

## What it is

An [Ashita v4](https://www.ashitaxi.com/) and [Windower 4](https://www.windower.net/) addon: performance fixes for FINAL FANTASY XI: it patches the running game's code and Direct3D 8 use in memory, never a file, and every fix can be switched off. A Lua addon loads a 32-bit DLL. **No game file is changed.** Details: [TECHNICAL.md](TECHNICAL.md). One of a suite of seven that work alone or together: xihdui, ximap, xirange, xiperf, xiwide, imguiscale, xikeys.

| Folder | Contents |
|---|---|
| `addon/` | `xiperf_core.lua` the addon on both loaders (plain Lua 5.1); Ashita's: `xiperf.lua` the entry, `xiperf_native.lua` the DLL through ffi, `xiperf_ui.lua` the settings window |
| `windower/` | Windower 4's entry (`xiperf/xiperf.lua`) and `MANIFEST`, the files its zip takes |
| `src/` | C: one file per fix or tool; `chain.c` the hook chain (the suite's shared `xi_chain.c`, with `xi_find.h` the shared finder of the game's code and device and `render_call.h` the calls made on the thread that draws: synced from xihdui, never edited here), `sbguard.c` the state-block guard, `device.c` the device for the Windower build; `x87.c` the x87 conversion for Macs and `x87sse/` the converter it uses (vendored: changed only in its own repository); `windower/` the Lua module the Windower DLL adds |
| `tests/`, `tools/` | the device and code tests; `tools/`: `unpack.py` the game's code unpacked, `wrappers.sh` the Direct3D 8 wrappers, `sweep.py`, `ci.sh` what GitHub checks; `release.sh` (top) packs the zips |
| `changes/` | one file per change waiting for the next release: its changelog lines ([changes/README.md](changes/README.md)) |
| `addon/xireport.lua`, `addon/xiupdate.lua`, `tests/test_xireport.lua`, `tests/lua51_check.lua`, `tools/xiver.py` (the version, the change files, the changelog), `tools/test_xiver.py`, `.github/workflows/` (`checks.yml`, `prepare-release.yml`, `release.yml`) | shared by the suite, the same file in each: change them in xihdui, then run `python tools/suite.py sync` there |

## Making a change

1. Work on a branch. Check `git status` first, and leave uncommitted work that is not yours alone.
2. Follow the style of the code around it (comment density, names, idiom). Comments say why.
3. Check it (below), and in the game where it can be seen. State what was checked and what could not be.
   - **Facts about the game come from the game, never a guess:** patch sites and their bytes, offsets, timings, which thread calls what, how a fix behaves. Read them from it (a profile, the stall log, `/xp status`, a capture, `unpack.py`'s image checked by `build.sh`) before building on them, and say where each came from (the profile, the log, the capture, the commit). Not measurable yet? Say so and measure first; don't ship a guess as a fact.
   - **Performance claims are measured** (`/xp bench`, a profile), with the build and the conditions said: the scene, the loader, which Direct3D 8, what else was loaded.
   - **A picture, video or measurement of a fix is of the build that has it:** `/xp status` starts with the build running and when it loaded. Reload after installing, and check that before measuring or asking anyone to look.
4. Describe it in `changes/<name>.md`: lines starting `- `, as they will read in the changelog (what it does for a player; `- For contributors:` for the rest). Never edit `CHANGELOG.md` or the version in `addon/xiperf.lua` and `windower/xiperf/xiperf.lua`: a release writes them. A build's third number (2.50.3) comes from git (`tools/xiver.py build`), never a commit. Releases are made only when the maintainer asks, on GitHub (Actions, "prepare release": TECHNICAL.md "Releases").

## Checks

| Check | Command | Who |
|---|---|---|
| Lua tests | `bash tests/run.sh` (needs luajit; WSL on Windows) | anyone |
| The DLL compiles | `bash build.sh --no-test` (needs gcc-mingw-w64-i686, python3, luajit) | anyone |
| The DLL and every test it can run: with the game (`XIPERF_GAME` in `local.env`) it checks each fix still finds its code; with Ashita (`XIPERF_ASHITA`), that the addon draw events fix finds Ashita's | `bash build.sh` | anyone with the game |
| Everything GitHub runs | `bash tools/ci.sh` | anyone |
| The version, the change files waiting, this checkout's build | `python tools/xiver.py check` (`pending`, `build`) | anyone |

GitHub runs `tools/ci.sh` on every push and pull request (it refuses game files and built files), and refuses a pull request that sets a version or edits `CHANGELOG.md`. Installing: `install.ps1` (the DLL named with this checkout's build; with `XIPERF_WINDOWER` in `local.env` one run installs both loaders, `-AshitaOnly` Ashita's alone). Install both loaders from one run, never two: the version comes from git, and a commit in between names the second run's files with another.

## Rules specific to xiperf

- **Code is found by its bytes** (`xi_find`), never by a fixed address: exactly one match, or that fix stays off and nothing is written. Uninstalling leaves the code byte-identical; the tests check it.
- Every claim of speed is measured (`/xp bench`, TECHNICAL.md "Measured"), with the fix on and off in the same scene. Approaches not used are in "Not shipped".
- Windows' d3d8, DXVK, d3d8to9 and dgVoodoo2 all have to work. Freed state blocks, stale references and calling into the device inside a Release can each crash the game.
- Performance fixes that are not about the interface belong here, not in xihdui.
- A patch that jumps or calls straight out of the game's code keeps the function it is in from being converted on a Mac (TECHNICAL.md "The x87 code"): in a function with much x87 code, call through a pointer (`call [mem]`) and branch within the function instead.
- One addon on two loaders: logic goes in `xiperf_core.lua`; loader calls only in the entry files and `xiperf_native.lua`. A function the DLL gives the Lua is added to both `xiperf_native.lua` and `src/windower/lua_module.c`, with the same name and result. What Windower gets is plain Lua 5.1 (`tests/lua51_check.lua`).
- An image of the game's code (`unpack.py` makes one) is never committed, uploaded or pasted.

## Docs: part of every change

A change isn't done until every doc that states what it changed says the new thing. The docs are public: short sentences, "you", plain words, and no one's name, path or PC; "the maintainer" where a role is needed.

| When you change | Also update |
|---|---|
| A command, its arguments or its reply | `docs/commands.md`; the README's Commands table if listed there; the reply or help text in the code |
| A setting or its default | `docs/commands.md`; the README's Settings; its tooltip in the settings window |
| Anything a player sees or does differently | a `changes/<name>.md` line, and the README section that describes it |
| A message the addon prints | the README's Troubleshooting, if it quotes the message |
| A file, folder, build or test command | TECHNICAL.md (its Map and build section), CONTRIBUTING.md's steps, this file's Checks |
| How it works (threads, hooks, the game's code) | TECHNICAL.md, and its Invariants if one changes |
| Something only on Ashita, or only on Windower | say which, wherever the fact is stated |

Before you finish, search the docs for the old name, value or message (`git grep -n "<old>" -- "*.md"`) and fix every hit. Then say in your report which docs you changed, or why none needed it.

`python3 tools/docscheck.py` checks what a script can: every relative link and #anchor, every command the code answers named in the docs and every documented command still in the code. `tools/ci.sh` runs it on every pull request, and `.claude/settings.json` runs it when Claude Code stops, after a change: it hands back any fault once. A command left out of the docs on purpose goes in its `undocumented` list, with why.

## Never

- Commit or share anything of Square Enix's, a capture, or a built file.
- Write to the game's files, or automate play on the live servers. Game input is for a private test server only.
- Put anyone's name, e-mail, path or chat in the repo. `/xp report` strips them.
- Rewrite history, push or publish; make a release only when the maintainer asks for one.
- Say something works that was not run.

## Pitfalls

- Backslashes in shell heredocs get eaten. Write scripts to a file.
- Line endings are mixed: keep each file's own. Windows PowerShell 5.1's `Get-Content`/`Set-Content` corrupt UTF-8.
- Every command says what it did, or what it takes; a mistyped one is refused, not ignored.

## Committing

Use your own name, and say in the pull request if AI wrote the code and that it was run. A commit made by an assistant names the assistant as author and committer.
