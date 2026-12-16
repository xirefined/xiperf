#!/bin/bash
# Builds build/xiperf-<version>.dll (32-bit, for FFXI; the version is XI_VERSION, else addon/xiperf.lua's) and the test, then
# runs the test against an unpacked FFXiMain.dll image at both load addresses the game uses.
#   bash build.sh [--force] [unpacked image]   (default: $XIPERF_IMAGE, else the installed game's, unpacked; without
#                                              one, only the Lua tests run). The full tests are written for
#                                              FFXiMain.dll 2026-10-05.
#   bash build.sh --no-test
# Only what changed is built again (an output older than one of its sources), and the tests run only when something
# they use changed since they last all passed (build/.passed-<version>); --force builds and tests everything. The test
# runs are independent and run at once, each with its own folder and log. A build started while another is running
# waits for it (build/.lock).
# Settings for this machine can go in local.env (not committed), e.g.:
#   XIPERF_IMAGE=/path/to/FFXiMain.unpacked.bin     the game's code, unpacked (never committed)
#   XIPERF_GAME=/path/to/FINAL FANTASY XI           the game: its FFXiMain.dll checked (below), and its DXVK
#                                                   d3d8.dll/d3d9.dll, if there, for the DXVK run
#   XIPERF_ASHITA=C:\path\to\ashita                 for install.ps1
set -e
here="$(cd "$(dirname "$0")" && pwd)"
if [ -f "$here/local.env" ]; then   # KEY=value lines, read as written (values may hold spaces)
    while IFS='=' read -r k v; do v="${v%$'\r'}"; case "$k" in XIPERF_*) [ -z "${!k}" ] && export "$k=$v";; esac; done < "$here/local.env"
fi
force=0; notest=0
while [ $# -gt 0 ]; do case "$1" in --force) force=1;; --no-test) notest=1;; *) break;; esac; shift; done
# on GitHub's runner (XIREFINED_CI set: tools/ci.sh, release.sh) there is no game: its tests are skipped
[ -n "$XIREFINED_CI" ] && unset XIPERF_GAME XIPERF_IMAGE
# the version the DLLs are named by: XI_VERSION when given (install.ps1 gives this checkout's build, from
# tools/xiver.py build: 2.50.3 between releases), else the committed one, addon/xiperf.lua's
ver="${XI_VERSION:-$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")}"
[ -n "$ver" ] || { echo "no addon.version in addon/xiperf.lua"; exit 1; }
[[ "$ver" =~ ^[0-9]+(\.[0-9]+)+$ ]] || { echo "XI_VERSION=$ver is not a version"; exit 1; }
export XI_VERSION="$ver"   # (tools/wrappers.sh takes the same DLL)
out="$here/build"
mkdir -p "$out/fake"
exec 9>"$out/.lock"
if command -v flock >/dev/null; then flock 9; fi
# to make again: missing, older than one of its sources, or --force
stale() { local o="$1"; shift; [ $force = 1 ] || [ ! -e "$o" ] && return 0; for s in "$@"; do [ -e "$s" ] && [ "$s" -nt "$o" ] && return 0; done; return 1; }
cc=i686-w64-mingw32-gcc
dll="$out/xiperf-$ver.dll"
# the sources: src/*.c but the suite's xi_chain.c, which chain.c includes (it is not built alone)
srcs=(); for f in "$here"/src/*.c; do [ "$(basename "$f")" = xi_chain.c ] || srcs+=("$f"); done
srcs+=("$here/src/x87sse/x87sse.c")   # (vendored: src/x87sse/README.md)
stale "$dll" "$here"/src/*.c "$here"/src/*.h "$here"/src/x87sse/* && $cc -O2 -msse2 -mfpmath=sse -Wall -Wno-misleading-indentation -shared -static-libgcc -s -Wl,--no-insert-timestamp -o "$dll" "${srcs[@]}" -lwinmm -Wl,--kill-at
# Windower 4's: the same code, as a Lua C module (src/windower/lua_module.c) calling Lua through Windower's LuaCore.dll,
# by an import library made from src/windower/luacore.def
wdll="$out/xiperf-$ver-windower.dll"
if stale "$wdll" "$here"/src/*.c "$here"/src/*.h "$here"/src/windower/* "$here"/src/x87sse/*; then
    i686-w64-mingw32-dlltool -d "$here/src/windower/luacore.def" -l "$out/libluacore.a" -D LuaCore.dll
    $cc -O2 -msse2 -mfpmath=sse -Wall -Wno-misleading-indentation -shared -static-libgcc -s -Wl,--no-insert-timestamp -o "$wdll" "${srcs[@]}" "$here/src/windower/lua_module.c" "$out/libluacore.a" -lwinmm -Wl,--kill-at
fi
stale "$out/test.exe" "$here/tests/test.c" && $cc -O2 -msse2 -mfpmath=sse -o "$out/test.exe" "$here/tests/test.c" -lm -lwinmm
# the suite's render-thread calls (src/render_call.h, shared) on a vtable of their own: no game, no device
stale "$out/test_render_call.exe" "$here/tests/test_render_call.c" "$here/src/render_call.h" && $cc -O1 -Wall -I"$here/src" -o "$out/test_render_call.exe" "$here/tests/test_render_call.c"
stale "$out/fake/d3d9.dll" "$here/tests/fake_d3d9.c" && $cc -O1 -shared -o "$out/fake/d3d9.dll" "$here/tests/fake_d3d9.c"
stale "$out/fake/Ashita.dll" "$here/tests/fake_ashita.c" && $cc -O1 -shared -o "$out/fake/Ashita.dll" "$here/tests/fake_ashita.c" -Wl,--kill-at
# the x87 conversion beside the loaders (tests/test_x87.c), with a stand-in plugin whose text has a pattern
stale "$out/test_x87.exe" "$here/tests/test_x87.c" && $cc -O1 -msse2 -mfpmath=sse -Wall -o "$out/test_x87.exe" "$here/tests/test_x87.c"
stale "$out/fake/plugin.dll" "$here/tests/fake_plugin.c" && $cc -O1 -shared -DFAKE_PATTERN='"83 EC 1C 56 8B F1 8D 4C 24 10 E8 ?? ?? ?? ??"' -o "$out/fake/plugin.dll" "$here/tests/fake_plugin.c"
# (one with gaps between its sections, and a pattern for another function)
stale "$out/fake/gaps.dll" "$here/tests/fake_plugin.c" && $cc -O1 -shared -Wl,--section-alignment,65536 -DFAKE_PATTERN='"83 EC 10 56 57 8B F9 8B 54 24"' -o "$out/fake/gaps.dll" "$here/tests/fake_plugin.c"
echo "built build/xiperf-$ver.dll and xiperf-$ver-windower.dll"
[ $notest = 1 ] && exit 0
win() { if command -v wslpath >/dev/null; then wslpath -w "$1"; else echo "$1"; fi; }   # test.exe is a Windows program
game="$XIPERF_GAME"
# the installed game: its FFXiMain.dll unpacked (tools/unpack.py; again when the DLL is newer)
gimg=""
if [ -n "$game" ] && [ -f "$game/FFXiMain.dll" ] && command -v python3 >/dev/null; then
    gimg="$out/game/FFXiMain.unpacked.bin"
    if stale "$gimg" "$game/FFXiMain.dll"; then mkdir -p "$out/game"; python3 -I "$here/tools/unpack.py" "$game/FFXiMain.dll" "$gimg"; fi
fi
img="${1:-${XIPERF_IMAGE:-$gimg}}"
[ -n "$img" ] && [ ! -f "$img" ] && img=""
dxvk=0; [ -n "$img" ] && [ -n "$game" ] && [ -f "$game/d3d8.dll" ] && [ -f "$game/d3d9.dll" ] && dxvk=1
wrap=0; [ -n "$img" ] && [ -d "$out/wrappers/dl" ] && wrap=1
# nothing the tests use changed since they last all passed: not run again
stamp="$out/.passed-$ver"
if ! stale "$stamp" "$dll" "$out/test.exe" "$out/test_render_call.exe" "$out/test_x87.exe" "$out"/fake/*.dll "$here"/addon/*.lua "$here"/tests/*.lua "$here/build.sh" \
        "$here/tools/wrappers.sh" "$here"/windower/xiperf/*.lua "$img" "$gimg" "$game/d3d8.dll" "$game/d3d9.dll" "$out"/wrappers/dl/*; then
    echo "the tests all passed on this build before, and nothing they use has changed (--force to run them again)"
    exit 0
fi
rm -f "$stamp"

# The test runs, all at once (each with its own log, folder and temporary files):
#   the installed game's build: whether every fix finds its code in it, going in and out cleanly (any build: after a
#   game update, it says what still works); the full test at both load addresses; the glare read-back on a real
#   Direct3D 8 device; the same on the game's DXVK (its d3d8.dll/d3d9.dll beside a copy of the program win the DLL
#   search); on the other Direct3D 8s players use (tools/wrappers.sh, when their files are in build/wrappers/dl); the
#   Lua tests (the settings window with a stand-in imgui, the addon test, the benchmark)
pids=()
oswin=0; { command -v wslpath >/dev/null || [ "$OS" = Windows_NT ]; } && oswin=1   # (the test programs are Windows')
[ $oswin = 1 ] && { "$out/test_render_call.exe" > "$out/test_render_call.log" 2>&1 & pids+=($!); }
[ -n "$gimg" ] && { "$out/test.exe" "$(win "$gimg")" "$(win "$dll")" 10000000 check > "$out/test_check.log" 2>&1 & pids+=($!); }
if [ -n "$img" ]; then
    # (the two full runs one after the other: their speed checks time the encoders, and two at once slow each other)
    { for at in "" 0e8e0000; do "$out/test.exe" "$(win "$img")" "$(win "$dll")" $at > "$out/test$at.log" 2>&1; done; } & pids+=($!)
    "$out/test.exe" "$(win "$img")" "$(win "$dll")" 10000000 glare > "$out/test_glare.log" 2>&1 & pids+=($!)
    # (the x87 conversion beside the loaders, at both load addresses)
    { for at in 10000000 0e8e0000; do "$out/test_x87.exe" "$(win "$img")" "$(win "$dll")" "$(win "$out/fake/plugin.dll")" "$(win "$out/fake/gaps.dll")" $at > "$out/test_x87_$at.log" 2>&1; done; } & pids+=($!)
fi
# (and on the installed game's build)
[ -n "$gimg" ] && { "$out/test_x87.exe" "$(win "$gimg")" "$(win "$dll")" "$(win "$out/fake/plugin.dll")" "$(win "$out/fake/gaps.dll")" > "$out/test_x87_game.log" 2>&1 & pids+=($!); }
if [ $dxvk = 1 ]; then
    mkdir -p "$out/dxvk"
    cp "$game/d3d8.dll" "$game/d3d9.dll" "$out/test.exe" "$dll" "$out/dxvk/"
    DXVK_LOG_LEVEL=none WSLENV=DXVK_LOG_LEVEL "$out/dxvk/test.exe" "$(win "$img")" "$(win "$out/dxvk/xiperf-$ver.dll")" 10000000 glare > "$out/test_glare_dxvk.log" 2>&1 & pids+=($!)
fi
[ $wrap = 1 ] && { bash "$here/tools/wrappers.sh" "$img" > "$out/wrappers.log" 2>&1 & pids+=($!); }
# Ashita's addons plugin (XIPERF_ASHITA, a Windows path): the addon events fix finds its four slots in it
addons=""; [ -n "$XIPERF_ASHITA" ] && [ $oswin = 1 ] && addons="${XIPERF_ASHITA%\\}\\plugins\\addons.dll"
[ -n "$addons" ] && { "$out/test.exe" events "$(win "$dll")" "$addons" > "$out/test_events.log" 2>&1 & pids+=($!); }
if command -v luajit >/dev/null; then (cd "$here" && luajit tests/test_ui.lua && luajit tests/test_addons.lua && luajit tests/test_windower.lua && (cd tests && luajit lua51_check.lua && luajit test_xireport.lua)) > "$out/lua.log" 2>&1 & pids+=($!); fi
for p in "${pids[@]}"; do wait "$p" || true; done

# the results, in a fixed order
bad=0
passed() { grep -q "^0 failed" "$1"; }
if [ $oswin = 1 ]; then grep -E "FAIL|all passed" "$out/test_render_call.log" || true; grep -q "all passed" "$out/test_render_call.log" || bad=1; fi
if [ -n "$gimg" ]; then
    sed 's/^/installed game: /' "$out/test_check.log"
    tr -d '\r' < "$out/test_check.log" | grep -qx "8 of 8 fixes find their code in this build" || bad=1   # (the whole line: a fix that left the code changed adds "; FAIL: ...")
fi
rm -f "$out"/test_x87_patches_*.dll "$out"/test_x87_plugin_*.dll "$out"/test_x87_second_*.dll   # (the copies the tests made)
x87_passed() { grep -E "FAIL|not found" "$1" | sed "s/^/x87, $2: /" || true; if passed "$1"; then echo "x87 conversion, $2: all passed"; else bad=1; fi; }
[ -n "$gimg" ] && x87_passed "$out/test_x87_game.log" "installed game"
if [ -n "$img" ]; then
    for at in 10000000 0e8e0000; do x87_passed "$out/test_x87_$at.log" "loaded at $at"; done
    for at in "" 0e8e0000; do grep -E "FAIL|failed|faster|cannot" "$out/test$at.log" || true; passed "$out/test$at.log" || bad=1; done
    grep -E "FAIL" "$out/test_glare.log" || true; passed "$out/test_glare.log" || bad=1
    if [ $dxvk = 1 ]; then
        grep -E "FAIL" "$out/test_glare_dxvk.log" | sed 's/^/DXVK: /' || true
        if passed "$out/test_glare_dxvk.log"; then echo "DXVK: all passed"; else bad=1; fi
    else
        echo "no DXVK d3d8.dll/d3d9.dll (XIPERF_GAME): the DXVK run skipped"
    fi
else
    echo "no unpacked FFXiMain image (XIPERF_IMAGE): the tests on the game's code skipped"
fi
if [ -n "$addons" ]; then grep "addon events" "$out/test_events.log" || true; passed "$out/test_events.log" || bad=1
else echo "no Ashita folder (XIPERF_ASHITA): the addon events finder test skipped"; fi
if [ $wrap = 1 ]; then cat "$out/wrappers.log"; grep -q "^wrappers: all passed" "$out/wrappers.log" || bad=1; fi
if command -v luajit >/dev/null; then
    cat "$out/lua.log"
    [ "$(grep -c ', 0 failed' "$out/lua.log")" = 3 ] && grep -q 'plain Lua 5.1' "$out/lua.log" && grep -q 'xireport: all checks pass' "$out/lua.log" || bad=1
else
    echo "no luajit: the Lua tests skipped"
fi
[ $bad = 0 ] || { echo "tests FAILED"; exit 1; }
touch "$stamp"
echo "all tests passed"
