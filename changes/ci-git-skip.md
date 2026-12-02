- For contributors: `tools/ci.sh` says when git can't read the checkout (a worktree made on Windows, run from WSL) and
  it skips the check for files that must not be shared, instead of passing it silently. On GitHub that fails.
