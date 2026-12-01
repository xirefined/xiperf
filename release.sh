#!/bin/bash
# Builds and tests xiperf (build.sh), then packs two zips for a GitHub release, in build/release/:
#   xiperf-<version>.zip           Ashita v4's: addons/xiperf/xiperf.lua, xiperf_core.lua, xiperf_native.lua, xiperf_ui.lua,
#                                  xiupdate.lua, xireport.lua, xiperf-<version>.dll
#   xiperf-<version>-windower.zip  Windower 4's: addons/xiperf/ the files windower/MANIFEST lists
# each with LICENSE, README.md, TECHNICAL.md, CHANGELOG.md, docs/*.md. Extracted into an Ashita v4 folder or a Windower
# folder, each lands in addons\xiperf. Every file the README links is packed (checked: the
# packing stops on a link to a file not in the zip), so its links work in the addon folder too.
#   bash release.sh [unpacked image]
# Packs only a release as made (by the "prepare release" workflow: TECHNICAL.md, Releases): nothing waiting in
# changes/, and the changelog's newest section this version's (tools/xiver.py packable); main between releases is
# refused. On GitHub's runner (XIREFINED_CI set) there is no game: build.sh skips the tests on the game's code, and says so.
set -e
here="$(cd "$(dirname "$0")" && pwd)"
ver="$(python3 "$here/tools/xiver.py" current)"
python3 "$here/tools/xiver.py" packable || exit 1
XI_VERSION="$ver" bash "$here/build.sh" "$@"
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
