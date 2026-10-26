#!/bin/bash
# Builds build/fastdxt-<version>.dll (32-bit, for FFXI; the version is addon/fastdxt.lua's) and the test, then
# runs the test against an unpacked FFXiMain.dll image at both load addresses the game uses.
#   bash build.sh [unpacked image]     (default: the xi-interp project's copy; images are never committed)
#   bash build.sh --no-test
set -e
here="$(cd "$(dirname "$0")" && pwd)"
ver="$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/fastdxt.lua")"
[ -n "$ver" ] || { echo "no addon.version in addon/fastdxt.lua"; exit 1; }
out="$here/build"
mkdir -p "$out/fake"
cc=i686-w64-mingw32-gcc
$cc -O2 -msse2 -mfpmath=sse -Wall -shared -static-libgcc -s -o "$out/fastdxt-$ver.dll" "$here/src/fastdxt.c" "$here/src/glare.c" "$here/src/profile.c" -lwinmm -Wl,--kill-at
$cc -O2 -msse2 -mfpmath=sse -o "$out/test.exe" "$here/tests/test.c" -lm
$cc -O1 -shared -o "$out/fake/d3d9.dll" "$here/tests/fake_d3d9.c"
echo "built build/fastdxt-$ver.dll"
[ "$1" = "--no-test" ] && exit 0
img="${1:-$here/../xi-interp/tools/native-selftest/FFXiMain-20261005.unpacked.bin}"
[ -f "$img" ] || { echo "no FFXiMain image at $img: tests skipped"; exit 1; }
win() { if command -v wslpath >/dev/null; then wslpath -w "$1"; else echo "$1"; fi; }   # test.exe is a Windows program
for at in "" 0e8e0000; do
    "$out/test.exe" "$(win "$img")" "$(win "$out/fastdxt-$ver.dll")" $at > "$out/test$at.log" || true
    grep -E "FAIL|failed|faster|cannot" "$out/test$at.log" || true
    grep -q "^0 failed" "$out/test$at.log"
done
# the glare read-back on a real Direct3D 8 device (its own run)
"$out/test.exe" "$(win "$img")" "$(win "$out/fastdxt-$ver.dll")" 10000000 glare > "$out/test_glare.log" || true
grep -E "FAIL" "$out/test_glare.log" || true
grep -q "^0 failed" "$out/test_glare.log"
echo "all tests passed"
