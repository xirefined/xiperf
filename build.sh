#!/bin/bash
# Builds build/xiperf-<version>.dll (32-bit, for FFXI; the version is addon/xiperf.lua's) and the test, then
# runs the test against an unpacked FFXiMain.dll image at both load addresses the game uses.
#   bash build.sh [unpacked image]     (default: $XIPERF_IMAGE, else the installed game's, unpacked; without one, only
#                                       the Lua tests run). The full tests are written for FFXiMain.dll 2026-10-05.
#   bash build.sh --no-test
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
ver="$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")"
[ -n "$ver" ] || { echo "no addon.version in addon/xiperf.lua"; exit 1; }
out="$here/build"
mkdir -p "$out/fake"
cc=i686-w64-mingw32-gcc
$cc -O2 -msse2 -mfpmath=sse -Wall -shared -static-libgcc -s -o "$out/xiperf-$ver.dll" "$here"/src/*.c -lwinmm -Wl,--kill-at
$cc -O2 -msse2 -mfpmath=sse -o "$out/test.exe" "$here/tests/test.c" -lm -lwinmm
$cc -O1 -shared -o "$out/fake/d3d9.dll" "$here/tests/fake_d3d9.c"
$cc -O1 -shared -o "$out/fake/Ashita.dll" "$here/tests/fake_ashita.c" -Wl,--kill-at
echo "built build/xiperf-$ver.dll"
[ "$1" = "--no-test" ] && exit 0
win() { if command -v wslpath >/dev/null; then wslpath -w "$1"; else echo "$1"; fi; }   # test.exe is a Windows program
# the installed game: its FFXiMain.dll unpacked (tools/unpack.py; again when the DLL is newer), and whether every fix
# finds its code in it, going in and out cleanly. This works on any build: after a game update, it says what still works.
gimg=""
if [ -n "$XIPERF_GAME" ] && [ -f "$XIPERF_GAME/FFXiMain.dll" ] && command -v python3 >/dev/null; then
    gimg="$out/game/FFXiMain.unpacked.bin"
    if [ ! -f "$gimg" ] || [ "$XIPERF_GAME/FFXiMain.dll" -nt "$gimg" ]; then
        mkdir -p "$out/game"
        python3 -I "$here/tools/unpack.py" "$XIPERF_GAME/FFXiMain.dll" "$gimg"
    fi
    "$out/test.exe" "$(win "$gimg")" "$(win "$out/xiperf-$ver.dll")" 10000000 check > "$out/test_check.log" || true
    sed 's/^/installed game: /' "$out/test_check.log"
    grep -q "^5 of 5 fixes find their code in this build" "$out/test_check.log"
fi
img="${1:-${XIPERF_IMAGE:-$gimg}}"
if [ -n "$img" ] && [ -f "$img" ]; then
    for at in "" 0e8e0000; do
        "$out/test.exe" "$(win "$img")" "$(win "$out/xiperf-$ver.dll")" $at > "$out/test$at.log" || true
        grep -E "FAIL|failed|faster|cannot" "$out/test$at.log" || true
        grep -q "^0 failed" "$out/test$at.log"
    done
    # the glare read-back on a real Direct3D 8 device (its own run)
    "$out/test.exe" "$(win "$img")" "$(win "$out/xiperf-$ver.dll")" 10000000 glare > "$out/test_glare.log" || true
    grep -E "FAIL" "$out/test_glare.log" || true
    grep -q "^0 failed" "$out/test_glare.log"
    # the same on the game's own DXVK (its d3d8.dll/d3d9.dll next to the test program win the DLL search), when given
    game="$XIPERF_GAME"
    if [ -n "$game" ] && [ -f "$game/d3d8.dll" ] && [ -f "$game/d3d9.dll" ]; then
        mkdir -p "$out/dxvk"
        cp "$game/d3d8.dll" "$game/d3d9.dll" "$out/test.exe" "$out/xiperf-$ver.dll" "$out/dxvk/"
        DXVK_LOG_LEVEL=none WSLENV=DXVK_LOG_LEVEL "$out/dxvk/test.exe" "$(win "$img")" "$(win "$out/dxvk/xiperf-$ver.dll")" 10000000 glare > "$out/test_glare_dxvk.log" || true
        grep -E "FAIL" "$out/test_glare_dxvk.log" | sed 's/^/DXVK: /' || true
        grep -q "^0 failed" "$out/test_glare_dxvk.log"
        echo "DXVK: all passed"
    else
        echo "no DXVK d3d8.dll/d3d9.dll (XIPERF_GAME): the DXVK run skipped"
    fi
else
    echo "no unpacked FFXiMain image (XIPERF_IMAGE): the tests on the game's code skipped"
fi
# the same device test on the other Direct3D 8s players use (d3d8to9, dgVoodoo2 on Direct3D 11 and 12), when their
# files have been downloaded into build/wrappers/dl (see tools/wrappers.sh)
if [ -n "$img" ] && [ -f "$img" ] && [ -d "$out/wrappers/dl" ]; then bash "$here/tools/wrappers.sh" "$img"; fi
# the settings window, with a stand-in imgui
if command -v luajit >/dev/null; then (cd "$here" && luajit tests/test_ui.lua && luajit tests/test_addons.lua); else echo "no luajit: the Lua tests skipped"; fi
echo "all tests passed"
