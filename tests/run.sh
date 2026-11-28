#!/bin/bash
# The Lua tests and a syntax check of every addon file, Ashita's build and Windower's (Linux and WSL: needs luajit)
cd "$(dirname "$0")/.."
fail=0
files=$(git ls-files 'addon/*.lua' 'windower/*.lua' 2>/dev/null)
[ -n "$files" ] || files=$(find addon windower -name '*.lua')   # (a copy git cannot read here: a worktree made on Windows)
for f in $files; do luajit -e "assert(loadfile([[$f]]))" || fail=1; done
for t in test_ui test_addons test_windower; do luajit tests/$t.lua || fail=1; done
cd tests && luajit lua51_check.lua && luajit test_xireport.lua || fail=1
exit $fail
