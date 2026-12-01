#!/bin/bash
# Runs xiperf's real-device test (the glare read-back, texture reuse, model buffers) on other Direct3D 8
# implementations players use, each in a folder of its own beside a copy of test.exe and the DLL (a d3d8.dll next to
# the program wins the DLL search):
#   d3d8to9    crosire's d3d8to9: Direct3D 8 on Windows' Direct3D 9
#   dgv-d3d11  dgVoodoo2's D3D8.dll with its output on Direct3D 11
#   dgv-d3d12  dgVoodoo2's D3D8.dll with its output on Direct3D 12
# Their files are downloaded by hand into build/wrappers/dl (not committed): d3d8to9.dll (d3d8to9's d3d8.dll),
# dgv_D3D8.dll and dgVoodoo.conf (dgVoodoo2's MS/x86/D3D8.dll and dgVoodoo.conf). Run after build.sh.
#   bash tools/wrappers.sh [unpacked FFXiMain image]     (default: $XIPERF_IMAGE, as build.sh)
set -e
here="$(cd "$(dirname "$0")/.." && pwd)"
if [ -f "$here/local.env" ]; then
    while IFS='=' read -r k v; do v="${v%$'\r'}"; case "$k" in XIPERF_*) [ -z "${!k}" ] && export "$k=$v";; esac; done < "$here/local.env"
fi
img="${1:-$XIPERF_IMAGE}"
[ -f "$img" ] || { echo "no unpacked FFXiMain image (XIPERF_IMAGE)"; exit 1; }
ver="${XI_VERSION:-$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")}"   # (build.sh's)
out="$here/build"; dl="$out/wrappers/dl"
win() { if command -v wslpath >/dev/null; then wslpath -w "$1"; else echo "$1"; fi; }
fails=0; names=(); pids=()
run() {   # name, then the files to put beside the program as name=source pairs; started, not waited for
    local name="$1"; shift
    local d="$out/wrappers/$name"
    rm -rf "$d"; mkdir -p "$d"
    for pair in "$@"; do cp "${pair#*=}" "$d/${pair%%=*}" || { echo "$name: missing ${pair#*=}: skipped"; return; }; done
    cp "$out/test.exe" "$out/xiperf-$ver.dll" "$d/"
    "$d/test.exe" "$(win "$img")" "$(win "$d/xiperf-$ver.dll")" 10000000 glare > "$d/test.log" 2>&1 &
    names+=("$name"); pids+=($!)
}
conf() {  # dgVoodoo.conf with its output API set, windowed, no watermark
    sed -e "s/^OutputAPI *=.*/OutputAPI                            = $1/" -e "s/^FullScreenMode *=.*/FullScreenMode                       = false/" \
        -e "s/^dgVoodooWatermark *=.*/dgVoodooWatermark                   = false/" "$dl/dgVoodoo.conf" > "$out/wrappers/dgVoodoo-$1.conf"
    echo "$out/wrappers/dgVoodoo-$1.conf"
}
run d3d8to9 "d3d8.dll=$dl/d3d8to9.dll"
[ -f "$dl/dgVoodoo.conf" ] && run dgv-d3d11 "D3D8.dll=$dl/dgv_D3D8.dll" "dgVoodoo.conf=$(conf d3d11_fl11_0)"
[ -f "$dl/dgVoodoo.conf" ] && run dgv-d3d12 "D3D8.dll=$dl/dgv_D3D8.dll" "dgVoodoo.conf=$(conf d3d12_fl11_0)"
for p in "${pids[@]}"; do wait "$p" || true; done   # (all at once, each in its own folder)
for name in "${names[@]}"; do
    d="$out/wrappers/$name"
    if grep -q "^0 failed" "$d/test.log"; then echo "$name: all passed ($(grep -c '^ok' "$d/test.log") checks)"
    else echo "$name: FAILED"; grep -E "FAIL|cannot|failed" "$d/test.log" | sed "s/^/  /" | head -20; fails=$((fails + 1)); fi
done
[ $fails -eq 0 ] && echo "wrappers: all passed" || { echo "wrappers: $fails failed"; exit 1; }
