#!/bin/bash
# What can be checked without the game, on Linux or in WSL (luajit, gcc-mingw-w64-i686, python3): the DLLs compile,
# the Lua tests pass, the Python parses, and nothing that must not be shared was added. .github/workflows/checks.yml
# runs it on every push and pull request, and "prepare release" on the release it makes. The tests on the game's code
# and on a real Direct3D 8 device need the game: bash build.sh runs them.
#   bash tools/ci.sh
set -e
cd "$(dirname "$0")/.."
step() { echo "== $1"; }
step 'The DLL compiles'; bash build.sh --no-test
step 'Lua tests'; bash tests/run.sh
step 'Python parses'; python3 -m compileall -q tools tests
step 'The docs agree with the repo'; python3 -I tools/docscheck.py
step 'Nothing that must not be shared'
# (git must read the checkout to list its files: a worktree made on Windows and run from WSL has a Windows path in
# .git it cannot follow. Then this check is skipped and says so, and on GitHub, where it must run, fails.)
skipped=''
if files=$(git ls-files 2>/dev/null); then
    bad=$(echo "$files" | grep -iE '\.(tex|bin|dat|dll|exe|npz|bmp|log|ttf|otf|ttc)$' || true)
    if [ -n "$bad" ]; then echo "$bad"; exit 1; fi
elif [ -n "$GITHUB_ACTIONS" ]; then
    echo "ci: git can't read this checkout, so the files can't be checked"; exit 1
else
    skipped='nothing that must not be shared'
    echo "skipped: git can't read this checkout (a worktree made on Windows, run from WSL?); run it where git can"
fi
if [ -n "$skipped" ]; then echo "ci: every check that ran passed; skipped: $skipped"; else echo "ci: every check passed"; fi
