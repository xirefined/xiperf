# xiperf, for an AI working on it

For any coding assistant (Claude, Codex, Copilot, ...) and the person using it. People's version: [CONTRIBUTING.md](CONTRIBUTING.md).

## What it is

An [Ashita v4](https://www.ashitaxi.com/) addon: performance fixes for FINAL FANTASY XI: it patches the running game's code and Direct3D 8 use in memory, never a file, and every fix can be switched off. A Lua addon loads a 32-bit DLL. **No game file is ever changed.** How it works in detail:
[TECHNICAL.md](TECHNICAL.md). One of a suite of six that work alone or together: xihdui, ximap, xirange, xiperf, imguiscale, xikeys.

| Folder | What |
|---|---|
| `addon/` | Lua (LuaJIT): `xiperf.lua` the addon and commands, `xiperf_ui.lua` the settings window |
| `src/` | C: one file per fix or tool; `chain.c` leaving hook chains cleanly, `sbguard.c` the state-block guard |
| `tests/`, `tools/` | the device and code tests, unpacking the game's code, the Direct3D 8 wrappers |
| `xireport.lua`, `xiupdate.lua`, `tests/test_xireport.lua` | shared by the six, the same file in each: changed in xihdui first, then copied to all (`python tools/suite.py sync` there). Don't change them only here |

## Making a change

1. A branch in your fork (the author: a clean folder; other sessions may be working in it, so look at `git status` first and leave
   anyone's uncommitted work alone).
2. Read like the code around it: comment density, names, idiom. Comments say why.
3. Check it (below), and in the game where it can be seen. Say what you checked and what you couldn't.
4. `CHANGELOG.md` and the version are the author's to set as it lands: put the lines in the pull request.

## Checks

| Check | Command | Who |
|---|---|---|
| Lua tests | `bash tests/run.sh` (needs luajit; WSL on Windows) | anyone |
| The DLL compiles | `bash build.sh --no-test` (needs gcc-mingw-w64-i686, python3, luajit) | anyone |
| The DLL and every test it can run: with the game (`XIPERF_GAME` in `local.env`) it checks each fix still finds its code | `bash build.sh` | anyone with the game |

GitHub runs what anyone can, and refuses game files and built files. Installing: `install.ps1`.

## What to know here

- **Code is found by its bytes** (`xi_find`), never by a fixed address: exactly one match, or that fix stays off and nothing is written.
  Uninstalling leaves the code byte-identical; the tests check it.
- Every claim of speed is measured (`/xp bench`, TECHNICAL.md "Measured"), with the fix on and off in the same scene. What was tried and
  dropped is in "Not shipped": read it before trying it again.
- Windows' d3d8, DXVK, d3d8to9 and dgVoodoo2 all have to work. Freed state blocks, stale references and calling into the device inside a
  Release have each crashed the game once.
- It was fastdxt before 2.0. Performance fixes that are not about the interface belong here, not in xihdui.
- An image of the game's code (`unpack.py` makes one) is never committed, uploaded or pasted.

## Never

- Commit or share anything of Square Enix's, a capture, or a built file.
- Write to the game's files, or automate play on the live servers. Game input is for a private test server only.
- Put anyone's name, e-mail, path or chat in the repo. `/xp report` strips them: keep it so.
- Rewrite history, push, publish or release: the author does that.
- Say something works that you didn't run.

## Things that cost us a day

- Backslashes in shell heredocs get eaten. Write scripts to a file.
- Line endings are mixed: keep each file's own. Windows PowerShell 5.1's `Get-Content`/`Set-Content` corrupt UTF-8.
- Every command says what it did, or what it takes; a mistyped one is refused, not ignored.

## Committing

The author's sessions: author and committer both `Claude <noreply@anthropic.com>` (`GIT_AUTHOR_*`, `GIT_COMMITTER_*`). Contributors: your
own name; say in the pull request if AI wrote the code and that you ran it. AI-written code is welcome, and this project says openly that
its own is.
