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
- **Tests:** `bash tests/run.sh` (LuaJIT). `bash tools/ci.sh` runs everything GitHub runs on every pull request (them,
  the DLL build, nothing that must not be shared).
- A pull request says what it fixes or does better and how it was checked, and what it does for a player in a file of
  its own, `changes/<name>.md` ([how](changes/README.md)). Leave the version and CHANGELOG.md alone: a release writes
  them, and a pull request that touches either is refused. AI-written code is accepted if it is stated and has been run.
- **Releases** are made now and then by the maintainer, on GitHub, not with each change; a build between them is the
  release and one more number from git (2.50.3). How: [TECHNICAL.md](TECHNICAL.md#releases).

## Licence

Code you contribute is MIT, as the project.
