#!/bin/bash
# Builds and tests xiperf (build.sh), then packs build/release/xiperf-<version>.zip for a GitHub release:
#   addons/xiperf/xiperf.lua, xiperf_ui.lua, xiperf-<version>.dll, LICENSE, README.md, TECHNICAL.md
# Extracted into an Ashita v4 folder, it lands in addons\xiperf.
#   bash release.sh [unpacked image]
set -e
here="$(cd "$(dirname "$0")" && pwd)"
bash "$here/build.sh" "$@"
ver="$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")"
mkdir -p "$here/build/release"
zip="$here/build/release/xiperf-$ver.zip"
python3 - "$here" "$ver" "$zip" <<'EOF'
import sys, zipfile
here, ver, out = sys.argv[1:]
files = [('addon/xiperf.lua', 'xiperf.lua'), ('addon/xiperf_ui.lua', 'xiperf_ui.lua'),
         (f'build/xiperf-{ver}.dll', f'xiperf-{ver}.dll'), ('LICENSE', 'LICENSE'), ('README.md', 'README.md'), ('TECHNICAL.md', 'TECHNICAL.md')]
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for src, name in files:
        z.write(f'{here}/{src}', f'addons/xiperf/{name}')
EOF
echo "packed build/release/xiperf-$ver.zip"
