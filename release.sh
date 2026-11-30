#!/bin/bash
# Builds and tests xiperf (build.sh), then packs two zips for a GitHub release, in build/release/:
#   xiperf-<version>.zip           Ashita v4's: addons/xiperf/xiperf.lua, xiperf_core.lua, xiperf_native.lua, xiperf_ui.lua,
#                                  xiupdate.lua, xireport.lua, xiperf-<version>.dll
#   xiperf-<version>-windower.zip  Windower 4's: addons/xiperf/ the files windower/MANIFEST lists
# each with LICENSE, README.md, TECHNICAL.md, CHANGELOG.md, docs/*.md. Extracted into an Ashita v4 folder or a Windower
# folder, each lands in addons\xiperf. Every file the README links is packed (checked: the
# packing stops on a link to a file not in the zip), so its links work in the addon folder too.
#   bash release.sh [unpacked image]
# Packs only a release (two numbers, as tools/cut.py makes it, with its CHANGELOG section and nothing left under
# "## Unreleased"): a build between releases (2.49.1) is refused.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
ver="$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")"
wver="$(sed -n "s/^_addon.version *= *'\([^']*\)'.*/\1/p" "$here/windower/xiperf/xiperf.lua")"
[ "$ver" = "$wver" ] || { echo "the versions differ: Ashita's $ver, Windower's $wver"; exit 1; }
[[ "$ver" =~ ^[0-9]+\.[0-9]+$ ]] || { echo "$ver is a build, not a release: make one with py -3 tools/cut.py"; exit 1; }
grep -q "^## $ver " "$here/CHANGELOG.md" || { echo "CHANGELOG.md has no section for $ver"; exit 1; }
if awk '/^## Unreleased/{u=1; next} /^## /{u=0} u && NF' "$here/CHANGELOG.md" | grep -q .; then
    echo "CHANGELOG.md has lines under ## Unreleased: release them first (py -3 tools/cut.py)"; exit 1
fi
bash "$here/build.sh" "$@"
mkdir -p "$here/build/release"
python3 - "$here" "$ver" <<'EOF'
import glob, os, re, sys, zipfile
here, ver = sys.argv[1:]
docs = [('LICENSE', 'LICENSE'), ('README.md', 'README.md'), ('TECHNICAL.md', 'TECHNICAL.md'), ('CHANGELOG.md', 'CHANGELOG.md')]
docs += [(os.path.relpath(p, here).replace(os.sep, '/'),) * 2 for p in sorted(glob.glob(f'{here}/docs/*.md'))]
ashita = [('addon/xiperf.lua', 'xiperf.lua'), ('addon/xiperf_core.lua', 'xiperf_core.lua'), ('addon/xiperf_native.lua', 'xiperf_native.lua'),
          ('addon/xiperf_ui.lua', 'xiperf_ui.lua'), ('addon/xiupdate.lua', 'xiupdate.lua'), ('addon/xireport.lua', 'xireport.lua'),
          (f'build/xiperf-{ver}.dll', f'xiperf-{ver}.dll')]
windower = [(p, os.path.basename(p)) for p in open(f'{here}/windower/MANIFEST').read().replace('{ver}', ver).split()]
files = ashita + docs
names = {n for _, n in files}
# every relative link in the packed Markdown files resolves to a packed file
for src, name in files:
    if not name.endswith('.md'):
        continue
    base = os.path.dirname(name)
    for link in re.findall(r'\]\(([^)#\s]+)', open(f'{here}/{src}', encoding='utf-8').read()):
        if re.match(r'[a-z]+:', link):
            continue
        target = os.path.normpath(os.path.join(base, link)).replace(os.sep, '/')
        if target not in names:
            sys.exit(f'{name} links {link}, which is not in the zip')
for zname, fs in ((f'xiperf-{ver}.zip', ashita), (f'xiperf-{ver}-windower.zip', windower)):
    with zipfile.ZipFile(f'{here}/build/release/{zname}', 'w', zipfile.ZIP_DEFLATED) as z:
        for src, name in fs + docs:
            z.write(f'{here}/{src}', f'addons/xiperf/{name}')
EOF
echo "packed build/release/xiperf-$ver.zip and xiperf-$ver-windower.zip"
