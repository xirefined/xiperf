**What this changes, and why**

**How it was checked** (`bash tools/ci.sh`, in game, `install.ps1`)

- [ ] What changes for a player is in a file in `changes/` (how: changes/README.md); the version and CHANGELOG.md are
      left alone
- [ ] The docs say the new thing wherever they state what changed: the README, docs/commands.md, TECHNICAL.md (AGENTS.md has
      the list). `bash tools/ci.sh` checks the links and the commands
- [ ] If written with AI: stated here, and run
- [ ] No game file, capture, built file or anything of Square Enix's is added
