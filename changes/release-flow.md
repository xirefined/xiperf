- For contributors: releases are made on GitHub (Actions, "prepare release"), from main, when the maintainer decides:
  the `changes/` files are gathered into the changelog then, and the version set then. A change or a pull request no
  longer touches the version or CHANGELOG.md (a pull request that does is refused); a test build's third number
  (2.50.3) comes from git when it is built (`tools/xiver.py build`, which `install.ps1` uses). `tools/cut.py` is gone,
  and `tools/ci.sh` runs what GitHub checks (TECHNICAL.md, Releases).
