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

**Using an AI assistant?** It reads [AGENTS.md](AGENTS.md) (Claude Code through CLAUDE.md; most others by themselves;
else point it there).

Open an issue before anything bigger than a fix, so no one's work is wasted. The maintainer reads every issue and pull
request; a reply within a week is normal. How the code works, and where each part lives: [TECHNICAL.md](TECHNICAL.md).

### Your first pull request

1. Fork the repository on GitHub, clone your fork, and make a branch for your change. Only the maintainer can push
   to the repository itself, so changes come from a fork. For a small fix you can skip the clone: edit the file on
   GitHub's website, and GitHub makes the fork for you and offers to open the pull request.
2. Install the tools, in Linux or WSL (Ubuntu): `sudo apt install gcc-mingw-w64-i686 luajit python3`.
3. Run the tests: `bash tools/ci.sh`. It runs every check, and none needs the game.
4. Make your change. `bash build.sh` builds the DLLs and runs the tests on the game's code, which need the game: set
   `XIPERF_GAME` (its folder, a WSL path) in `local.env` beside the README (not committed). `bash build.sh --no-test`
   only builds.
5. Try it in game: `.\install.ps1 -Ashita <your Ashita folder>` builds, tests and copies xiperf into `addons\xiperf`
   (add `-Windower <folder>` for Windower too). Then `/addon reload xiperf`, and check `/xp status` names the build you
   installed. `XIPERF_ASHITA=<folder>` in `local.env` saves typing the folder; with `XIPERF_WINDOWER=<folder>` there
   too, one run installs both loaders (`-AshitaOnly` for Ashita's alone) ([TECHNICAL.md](TECHNICAL.md#build-test-install)).
6. Say what changes for players in a small file of its own, `changes/<name>.md`: the changelog's lines as they should
   read ([how](changes/README.md)). Lines only contributors care about start `- For contributors:`. Leave CHANGELOG.md
   and the version alone: a release writes them, and a pull request that touches either is refused.
7. Open a pull request saying what it fixes or does better, and how you checked it. GitHub runs the tests on it.

For a change to the Lua alone, there's a quicker loop: edit the files in your game's `addons\xiperf` folder, type
`/addon reload xiperf` (`//lua reload xiperf` on Windower), then copy the files back to your clone.

AI-written code is accepted if it is stated and has been run.

Releases are made by the maintainer now and then, not with each change ([how](TECHNICAL.md#releases)).

## Licence

Code you contribute is MIT, as the project.
