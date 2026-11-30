#!/usr/bin/env python3
"""The release step: makes a release of what is on main. Run it only when a release is wanted.

  py -3 tools/cut.py [--minor | --major | --version X] [--dry-run]

Between releases the version is the last release and one more number (2.49.1, 2.49.2, ...), raised by each change
that lands; CHANGELOG.md's `## Unreleased` gathers those changes' lines. This step:
  1. stops if the working tree has changes, or `## Unreleased` has no lines;
  2. picks the release: the last release's last number plus one (2.49 -> 2.50); --minor and --major raise those
     numbers instead; --version X sets it (it must be newer than the last release);
  3. renames `## Unreleased` to `## X (date)` and sets X in every file that holds the version;
  4. runs every test (WSL), and puts everything back if one fails;
  5. commits "X: release" and tags vX (annotated), with the git identity of the environment.
Nothing is pushed or published. Then pack the zips from the tag (README: Contributing; TECHNICAL: Releases).
--dry-run says what it would do and changes nothing.
"""
import argparse, datetime, os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
MOD = 'xiperf'
PARTS = 2   # numbers in a release (2.50); a build between releases has one more (2.50.1)
VERSION_FILES = [('addon/xiperf.lua', r"^(addon\.version\s*=\s*')([^']+)(')"),
                 ('windower/xiperf/xiperf.lua', r"^(_addon\.version\s*=\s*')([^']+)(')")]
TESTS = 'bash build.sh --force'   # (run in WSL, in the repository)


def die(msg):
    sys.exit(f'cut: {msg}')


def git(*args, check=True):
    r = subprocess.run(['git', '-C', ROOT, *args], capture_output=True, text=True)
    if check and r.returncode:
        die(f'git {" ".join(args)} failed: {r.stderr.strip()}')
    return r.stdout


def read(rel):
    with open(os.path.join(ROOT, rel), encoding='utf-8', newline='') as f:
        return f.read()


def write(rel, text):
    with open(os.path.join(ROOT, rel), 'w', encoding='utf-8', newline='') as f:
        f.write(text)


def nums(v):
    if not re.fullmatch(r'\d+(\.\d+)*', v):
        die(f'"{v}" is not a version')
    return [int(x) for x in v.split('.')]


def versions():
    found = []
    for rel, pat in VERSION_FILES:
        m = re.search(pat, read(rel), re.M)
        if not m:
            die(f'no version in {rel}')
        found.append(m.group(2))
    if len(set(found)) != 1:
        die('the versions differ: ' + ', '.join(f'{rel} {v}' for (rel, _), v in zip(VERSION_FILES, found)))
    return found[0]


def unreleased(text):
    m = re.search(r'^## Unreleased[ \t]*\r?\n(.*?)(?=^## |\Z)', text, re.M | re.S)
    if not m:
        die('CHANGELOG.md has no "## Unreleased" heading')
    return m


def wsl_path(p):
    p = os.path.abspath(p).replace('\\', '/')
    return f'/mnt/{p[0].lower()}{p[2:]}' if re.match(r'[A-Za-z]:/', p) else p


def main():
    ap = argparse.ArgumentParser(description='Make a release of main (see the top of this file).')
    g = ap.add_mutually_exclusive_group()
    g.add_argument('--minor', action='store_true')
    g.add_argument('--major', action='store_true')
    g.add_argument('--version')
    ap.add_argument('--dry-run', action='store_true')
    a = ap.parse_args()

    if not a.dry_run and git('status', '--porcelain').strip():
        die('the working tree has changes: commit or put them aside first')
    now = versions()
    last = nums(now)[:PARTS]
    if a.version:
        new = nums(a.version)
        if len(new) != PARTS:
            die(f'a release has {PARTS} numbers, not "{a.version}"')
        if new <= last:
            die(f'{a.version} is not newer than the last release, {".".join(map(str, last))}')
    else:
        i = 0 if a.major else 1 if (a.minor and PARTS > 2) else PARTS - 1
        new = last[:i] + [last[i] + 1] + [0] * (PARTS - i - 1)
    x = '.'.join(map(str, new))
    log = read('CHANGELOG.md')
    m = unreleased(log)
    if not m.group(1).strip():
        die('nothing under "## Unreleased" in CHANGELOG.md: no release to make')
    if re.search(rf'^## {re.escape(x)} ', log, re.M) or x in git('tag', '-l', f'v{x}').split():
        die(f'{x} is released already')
    date = datetime.date.today().isoformat()
    print(f'{MOD}: {now} -> release {x} ({date}); {len(m.group(1).strip().splitlines())} changelog lines')
    if a.dry_run:
        print('dry run: nothing changed')
        return
    # the changelog and the versions
    nl = '\r\n' if '\r\n' in log else '\n'
    write('CHANGELOG.md', log[:m.start()] + f'## {x} ({date}){nl}' + log[m.start():].split('\n', 1)[1])
    for rel, pat in VERSION_FILES:
        write(rel, re.sub(pat, lambda mm: mm.group(1) + x + mm.group(3), read(rel), count=1, flags=re.M))
    changed = ['CHANGELOG.md'] + [rel for rel, _ in VERSION_FILES]
    # every test, on the release's files
    print(f'testing ({TESTS}) ...', flush=True)
    r = subprocess.run(['wsl', '-e', 'bash', '-c', f'cd "{wsl_path(ROOT)}" && {TESTS}'])
    if r.returncode:
        git('checkout', '--', *changed)
        die('a test failed: nothing released (the files are as they were)')
    git('add', *changed)
    git('commit', '-q', '-m', f'{x}: release')
    git('tag', '-a', f'v{x}', '-m', f'{MOD} {x}')
    print(f'released {x}: commit {git("rev-parse", "--short", "HEAD").strip()}, tag v{x} (local; nothing pushed).')
    print('Next: pack the zips from the tag (bash release.sh in a fresh clone), then publishing is the maintainer\'s.')


if __name__ == '__main__':
    main()
