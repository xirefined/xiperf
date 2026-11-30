# xiperf: guide for AI coding assistants

The guide for people is [CONTRIBUTING.md](CONTRIBUTING.md).

## What it is

An [Ashita v4](https://www.ashitaxi.com/) and [Windower 4](https://www.windower.net/) addon: performance fixes for FINAL FANTASY XI: it patches the running game's code and Direct3D 8 use in memory, never a file, and every fix can be switched off. A Lua addon loads a 32-bit DLL. **No game file is changed.** Details:
[TECHNICAL.md](TECHNICAL.md). One of a suite of seven that work alone or together: xihdui, ximap, xirange, xiperf, xiwide, imguiscale, xikeys.

| Folder | Contents |
|---|---|
| `addon/` | `xiperf_core.lua` the addon on both loaders (plain Lua 5.1); Ashita's: `xiperf.lua` the entry, `xiperf_native.lua` the DLL through ffi, `xiperf_ui.lua` the settings window |
| `windower/` | Windower 4's entry (`xiperf/xiperf.lua`) and `MANIFEST`, the files its zip takes |
| `src/` | C: one file per fix or tool; `chain.c` the hook chain (the suite's shared `xi_chain.c`, with `xi_find.h` the shared finder of the game's code and device: synced from xihdui, never edited here), `sbguard.c` the state-block guard, `device.c` the device for the Windower build; `windower/` the Lua module the Windower DLL adds |
| `tests/`, `tools/` | the device and code tests; `tools/`: `unpack.py` the game's code unpacked, `wrappers.sh` the Direct3D 8 wrappers, `sweep.py`, `cut.py` the release step; `release.sh` (top) packs the zips |
| `addon/xireport.lua`, `addon/xiupdate.lua`, `tests/test_xireport.lua`, `tests/lua51_check.lua` | shared by the suite, the same file in each: change them in xihdui, then run `python tools/suite.py sync` there |

## Making a change

1. Work on a branch. Check `git status` first, and leave uncommitted work that is not yours alone.
2. Follow the style of the code around it (comment density, names, idiom). Comments say why.
3. Check it (below), and in the game where it can be seen. State what was checked and what could not be.
4. Add the change's lines at the end of `## Unreleased` in `CHANGELOG.md` (what it does for a player; `- For contributors:`
   for the rest), and raise the build number: the last number of the version in `addon/xiperf.lua` and
   `windower/xiperf/xiperf.lua` (2.49.1 to 2.49.2; after release 2.50, 2.50.1). Releases are made only when the
   maintainer asks (`tools/cut.py`, TECHNICAL.md "Releases").

## Checks

| Check | Command | Who |
|---|---|---|
| Lua tests | `bash tests/run.sh` (needs luajit; WSL on Windows) | anyone |
| The DLL compiles | `bash build.sh --no-test` (needs gcc-mingw-w64-i686, python3, luajit) | anyone |
| The DLL and every test it can run: with the game (`XIPERF_GAME` in `local.env`) it checks each fix still finds its code | `bash build.sh` | anyone with the game |

GitHub runs the checks marked anyone, and refuses game files and built files. Installing: `install.ps1`.

## Rules specific to xiperf

- **Code is found by its bytes** (`xi_find`), never by a fixed address: exactly one match, or that fix stays off and nothing is written.
  Uninstalling leaves the code byte-identical; the tests check it.
- Every claim of speed is measured (`/xp bench`, TECHNICAL.md "Measured"), with the fix on and off in the same scene. Approaches
  not used are in "Not shipped".
- Windows' d3d8, DXVK, d3d8to9 and dgVoodoo2 all have to work. Freed state blocks, stale references and calling into the device inside a
  Release can each crash the game.
- Performance fixes that are not about the interface belong here, not in xihdui.
- One addon on two loaders: logic goes in `xiperf_core.lua`; loader calls only in the entry files and
  `xiperf_native.lua`. A function the DLL gives the Lua is added to both `xiperf_native.lua` and
  `src/windower/lua_module.c`, with the same name and result. What Windower gets is plain Lua 5.1 (`tests/lua51_check.lua`).
- An image of the game's code (`unpack.py` makes one) is never committed, uploaded or pasted.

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

Use your own name, and say in the pull request if AI wrote the code and that it was run. A commit made by an assistant names the
assistant as author and committer.
