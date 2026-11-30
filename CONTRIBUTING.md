# Contributing to xiperf

Bug reports, screenshots of something wrong, fixes and ideas are accepted.

## How things work here

- **The code is written with AI (Claude) and tested in game.** How it works and where its numbers come from: [TECHNICAL.md](TECHNICAL.md).
- **Nothing of Square Enix's is added**, and no file of the game's is changed.
- One of seven: xihdui, ximap, xirange, xiperf, xiwide, imguiscale, xikeys. A change that another one sees (a shared file, what they say to each other)
  is made in both.

## Bugs and ideas

`/xp report` copies what a bug report needs; paste it into a [new issue](https://github.com/xirefined/xiperf/issues/new/choose). Ideas have a
form there too.

## Code

**Using an AI assistant?** It reads [AGENTS.md](AGENTS.md) (Claude Code through CLAUDE.md; most others by themselves; else point it there).

- **The addon** is Lua: edit it in Ashita's folder or copy it there, then `/addon reload xiperf`.
- **The DLL:** `bash build.sh --no-test` on Linux or WSL (needs gcc-mingw-w64-i686, python3, luajit). TECHNICAL.md says what else a full build takes.
- **Tests:** `bash tests/run.sh` (LuaJIT). GitHub runs them and the DLL build on every pull request.
- A pull request says what it fixes or does better and how it was checked, and adds its lines at the end of `## Unreleased` in
  CHANGELOG.md. AI-written code is accepted if it is stated and has been run.
- **Releases** are made now and then by the maintainer, not with each change; between them the version has one more number
  (2.49.1). How: [TECHNICAL.md](TECHNICAL.md#releases).

## Licence

Code you contribute is MIT, as the project.
