#!/bin/bash
# Builds and tests xiperf (build.sh), then packs build/release/xiperf-<version>.zip for a GitHub release:
#   addons/xiperf/xiperf.lua, xiperf_ui.lua, xiupdate.lua, xireport.lua, xiperf-<version>.dll, LICENSE, README.md, TECHNICAL.md, CHANGELOG.md,
#   docs/*.md
# Extracted into an Ashita v4 folder, it lands in addons\xiperf. Every file the README links is packed (checked: the
# packing stops on a link to a file not in the zip), so its links work in the addon folder too.
#   bash release.sh [unpacked image]
set -e
here="$(cd "$(dirname "$0")" && pwd)"
bash "$here/build.sh" "$@"
ver="$(sed -n "s/^addon.version *= *'\([^']*\)'.*/\1/p" "$here/addon/xiperf.lua")"
mkdir -p "$here/build/release"
zip="$here/build/release/xiperf-$ver.zip"
python3 - "$here" "$ver" "$zip" <<'EOF'
import glob, os, re, sys, zipfile
here, ver, out = sys.argv[1:]
files = [('addon/xiperf.lua', 'xiperf.lua'), ('addon/xiperf_ui.lua', 'xiperf_ui.lua'), ('addon/xiupdate.lua', 'xiupdate.lua'),
         ('addon/xireport.lua', 'xireport.lua'), (f'build/xiperf-{ver}.dll', f'xiperf-{ver}.dll'), ('LICENSE', 'LICENSE'), ('README.md', 'README.md'),
         ('TECHNICAL.md', 'TECHNICAL.md'), ('CHANGELOG.md', 'CHANGELOG.md')]
files += [(os.path.relpath(p, here).replace(os.sep, '/'),) * 2 for p in sorted(glob.glob(f'{here}/docs/*.md'))]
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
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED) as z:
    for src, name in files:
        z.write(f'{here}/{src}', f'addons/xiperf/{name}')
EOF
echo "packed build/release/xiperf-$ver.zip"
