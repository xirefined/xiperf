"""An xirefined addon's version and changelog: the same file in every repo of the suite (xihdui's tools/suite.py keeps
it so: change it there). Python 3, nothing to install, run from anywhere: python3 tools/xiver.py <command>.

The version in the repo is always a release's: the last one, until the "prepare release" workflow makes the next. No
change and no pull request sets it, and nobody edits CHANGELOG.md for a change: each change says what it does for a
player in a file of its own, changes/<name>.md, and a release gathers those files into the changelog.

  current                the version in the repo: every addon entry's addon.version / _addon.version (addon/ and
                         windower/), which must agree
  build                  this checkout's build: the release when HEAD is its tag (or with no git), else the release and a
                         fourth number, how many commits HEAD has since it (0.18.1.7). Never committed:
                         the installers give it to the DLL's name and the copies they install, so each test build has
                         its own DLL name and sorts between the release and the next (0.18.1 < 0.18.1.7 < 0.18.2)
  stamp V FILE...        V put in the version line of FILE (installed copies of the entries; never the repo's own)
  next [patch|minor|major|X]
                         the next release's version (patch: 0.18.1 -> 0.18.2; a two-number version, 2.50 -> 2.51)
  release X [--date D]   the release made in the files: every changes/*.md gathered, oldest first, under "## X (D)" at
                         the top of CHANGELOG.md, and deleted; X set in every entry. Refuses with nothing to release, or
                         X not after the version now
  notes [X]              version X's changelog section (the version now by default)
  pending                the change files waiting for the next release, oldest first, and their lines
  packable               exit 0 when the checkout is a release as made (nothing waiting, the changelog's newest
                         section is the version); else why not, exit 1. The release scripts pack only that
  check                  the repo follows this (exit 1 with what doesn't): the entries agree, the version is the
                         changelog's newest release, no "## Unreleased", every change file as it should be
  pr BASE                a pull request, from BASE (a commit) to HEAD: it leaves the version and CHANGELOG.md alone, and
                         its change files are as they should be (exit 1 with what isn't)
A change file holds the changelog's lines exactly as they will read, each starting "- " (one only contributors care
about: "- For contributors: "), and nothing else: no heading, no version."""
import datetime, os, re, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ENTRY_DIRS = ('addon', 'windower')
VLINE = re.compile(r"^([ \t]*_?addon\.version[ \t]*=[ \t]*')([^']*)(')", re.M)
VERSION = re.compile(r'^\d+(\.\d+)+$')
HEAD = '# Changelog\n\n'
MOVED = 'changes/landed-before-change-files.md'

def die(s): sys.exit('xiver: ' + s)
def rd(p): return open(os.path.join(ROOT, p), encoding='utf-8', newline='').read()
def wr(p, s): open(os.path.join(ROOT, p), 'w', encoding='utf-8', newline='').write(s)
def key(v): return tuple(int(x) for x in v.split('.'))

def git(*a, ok=False):
    try: r = subprocess.run(['git', '-C', ROOT] + list(a), capture_output=True, text=True, encoding='utf-8', errors='replace')
    except OSError:
        if ok: return None
        die('no git')
    if r.returncode:
        if ok: return None
        die(f"git {' '.join(a)}: {r.stderr.strip()[-500:]}")
    return r.stdout
def in_git(): return git('rev-parse', '--is-inside-work-tree', ok=True) is not None

# ---- the entries and their version

def entries():
    """the addon entries (repo paths): addon/ and windower/'s Lua files with a version line"""
    if in_git(): fs = [f for f in git('ls-files', '--', *ENTRY_DIRS).splitlines() if f.endswith('.lua')]
    else:
        fs = []
        for d in ENTRY_DIRS:
            for r, _, ns in os.walk(os.path.join(ROOT, d)):
                fs += [os.path.relpath(os.path.join(r, n), ROOT).replace(os.sep, '/') for n in ns if n.endswith('.lua')]
    out = [f for f in sorted(fs) if os.path.exists(os.path.join(ROOT, f)) and VLINE.search(rd(f))]
    if not out: die(f'no addon entry (a Lua file in {" or ".join(ENTRY_DIRS)}/ with an addon.version line)')
    return out

def versions_in(text): return [m.group(2) for m in VLINE.finditer(text)]

def current():
    found = {f: versions_in(rd(f)) for f in entries()}
    vs = {v for x in found.values() for v in x}
    if len(vs) != 1: die('the entries give different versions: ' + ', '.join(f'{f} {"/".join(x)}' for f, x in found.items()))
    v = vs.pop()
    if not VERSION.match(v): die(f'{v} is not a version (numbers and dots)')
    return v

def put_version(path, ver, full=None):
    """ver written into the version line(s) of a file (full: its path as given, for the installers' copies)"""
    p = full or os.path.join(ROOT, path)
    s = open(p, encoding='utf-8', newline='').read()
    t, n = VLINE.subn(lambda m: m.group(1) + ver + m.group(3), s)
    if not n: die(f'{path}: no addon.version line')
    if t != s: open(p, 'w', encoding='utf-8', newline='').write(t)

def build():
    v = current()
    if not in_git(): return v
    base = None
    if git('rev-parse', '-q', '--verify', f'refs/tags/v{v}^{{commit}}', ok=True): base = f'v{v}'
    else:            # (no tag here, a clone without tags: where the version was last set, which is the release's commit.
                     # Only a line that sets it: one that reads it, "version = addon.version", is not a release)
        base = (git('log', '-1', '--format=%H', '-G', r'^[[:blank:]]*_?addon\.version[[:blank:]]*=', '--', *entries(), ok=True) or '').strip() or None
        if sys.stderr.isatty():      # (said only to a person: an installer that reads the answer from a pipe is left alone)
            print(f'xiver: no tag v{v} here: counted from the commit that set the version ({(base or "none")[:10]}); '
                  'git fetch --tags gives the release\'s own count', file=sys.stderr)
    if not base: return v
    # (every commit since the release, not main's first-parent line: a landing merges main into its branch and main
    # moves to it, so that line can run through the branch and count fewer; all of them only ever grows on main)
    n = int(git('rev-list', '--count', f'{base}..HEAD').strip() or 0)
    return v if n == 0 else f'{v}.{n}'

def next_version(what):
    v = current(); p = list(key(v))
    if what in ('patch', None): p[-1] += 1
    elif what == 'minor': p = [p[0], p[1] + 1] + [0] * (len(p) - 2)
    elif what == 'major': p = [p[0] + 1] + [0] * (len(p) - 1)
    else:
        if not VERSION.match(what): die(f'{what}: patch, minor, major or a version')
        if key(what) <= key(v): die(f'{what} is not after {v}')
        return what
    return '.'.join(map(str, p))

# ---- the changelog and the change files

def changelog():
    s = rd('CHANGELOG.md'); nl = '\r\n' if '\r\n' in s else '\n'; s = s.replace('\r\n', '\n')
    if not s.startswith(HEAD): die('CHANGELOG.md does not start "# Changelog" and a blank line')
    return s, nl

def sections(s):
    """[(heading's version or name, date or None, start of heading, end of section)] in order"""
    ms = list(re.finditer(r'^## (\S+)(?: \(([^)\n]*)\))?[ \t]*$', s, re.M))
    return [(m.group(1), m.group(2), m.start(), ms[i + 1].start() if i + 1 < len(ms) else len(s)) for i, m in enumerate(ms)]

def newest_release(s):
    return next((x for x in sections(s) if VERSION.match(x[0])), None)

def unreleased(s):
    """the old "## Unreleased" section's lines (from before change files), and its span"""
    x = next((x for x in sections(s) if x[0] == 'Unreleased'), None)
    if not x: return '', None
    body = s[x[2]:x[3]].split('\n', 1)[1] if '\n' in s[x[2]:x[3]] else ''
    return body.strip(), (x[2], x[3])

def change_files():
    """changes/*.md but its README, oldest first: in the order they came onto main's line (a branch's when it was
    merged), those not yet committed last. The move to change files' own (MOVED: the lines that were under
    "## Unreleased") always comes first, however often it was put back"""
    d = os.path.join(ROOT, 'changes')
    fs = sorted(f'changes/{n}' for n in os.listdir(d) if n.endswith('.md') and n.lower() != 'readme.md') if os.path.isdir(d) else []
    when, i = {}, 0
    if fs and in_git():
        for l in (git('log', '--first-parent', '-m', '--reverse', '--diff-filter=A', '--format=@@%h', '--name-only', '--', 'changes', ok=True) or '').splitlines():
            if l.startswith('@@'): i += 1
            elif l.strip(): when[l.strip()] = i          # (its last coming: a name used before, by a change released)
    return sorted(fs, key=lambda f: (f != MOVED, when.get(f, float('inf')), f))

def change_faults(name, s):
    """what is wrong with a change file's text (a list)"""
    bad = []; t = s.replace('\r\n', '\n')
    if not t.strip(): return [f'{name} is empty']
    if not t.lstrip().startswith('- '): bad.append(f'{name}: the changelog\'s lines, each starting "- "')
    if any(ord(c) < 32 and c not in '\n\t' for c in t): bad.append(f'{name} holds a control character (a path whose backslash was eaten?)')
    if any(l.startswith(('<<<<<<<', '=======', '>>>>>>>', '#')) for l in t.split('\n')): bad.append(f'{name}: only the lines, no heading (and no merge marks)')
    return bad

def pending_text():
    fs = change_files(); bad = []
    for f in fs: bad += change_faults(f, rd(f))
    if bad: die('\n  '.join(['the change files:'] + bad))
    return fs, [rd(f).replace('\r\n', '\n').strip() for f in fs]

def release(ver, date):
    v = current()
    if not VERSION.match(ver) or key(ver) <= key(v): die(f'{ver} is not a version after {v}')
    if git('rev-parse', '-q', '--verify', f'refs/tags/v{ver}', ok=True): die(f'v{ver} is tagged already')
    s, nl = changelog()
    if any(x[0] == ver for x in sections(s)): die(f'CHANGELOG.md has a "## {ver}" section already')
    old, span = unreleased(s)
    fs, texts = pending_text()
    lines = ([old] if old else []) + texts
    if not lines: die('nothing to release: no changes/*.md (and nothing under "## Unreleased")')
    if span: s = s[:span[0]] + s[span[1]:]
    body = '\n'.join(lines)
    s = HEAD + f'## {ver} ({date})\n\n{body}\n\n' + s[len(HEAD):].lstrip('\n')
    wr('CHANGELOG.md', s.replace('\n', nl))
    for f in entries(): put_version(f, ver)
    for f in fs: os.remove(os.path.join(ROOT, f))
    return len(fs) + (1 if old else 0)

def notes(ver):
    s, _ = changelog()
    x = next((x for x in sections(s) if x[0] == ver), None)
    if not x: die(f'CHANGELOG.md has no "## {ver}" section')
    return s[x[2]:x[3]].split('\n', 1)[1].strip() if '\n' in s[x[2]:x[3]] else ''

def faults():
    """what keeps the repo from following the flow (a list)"""
    bad = []
    try: v = current()
    except SystemExit as e: return [str(e).replace('xiver: ', '')]
    s, _ = changelog()
    r = newest_release(s)
    if not r: bad.append('CHANGELOG.md has no released section ("## <version> (<date>)")')
    elif r[0] != v: bad.append(f'the version is {v}, the changelog\'s newest release {r[0]}: only a release sets the version')
    old, _ = unreleased(s)
    if any(x[0] == 'Unreleased' for x in sections(s)): bad.append('CHANGELOG.md has "## Unreleased"' + (': its lines belong in a changes/ file' if old else ': remove the heading'))
    for f in change_files(): bad += change_faults(f, rd(f))
    return bad

# ---- a pull request

def show(rev, f):
    r = subprocess.run(['git', '-C', ROOT, 'show', f'{rev}:{f}'], capture_output=True)
    return r.stdout.decode('utf-8', 'replace') if r.returncode == 0 else None

def pr(base):
    if not git('rev-parse', '-q', '--verify', base + '^{commit}', ok=True): die(f'{base}: no such commit here (fetch it first)')
    changed = [l.split('\t') for l in git('diff', '--name-status', '--no-renames', base, 'HEAD').splitlines() if l]
    bad, files = [], {p[-1]: p[0] for p in changed}
    for f in files:
        if f.startswith(tuple(d + '/' for d in ENTRY_DIRS)) and f.endswith('.lua'):
            a, b = show(base, f), show('HEAD', f)
            if versions_in(a or '') != versions_in(b or '') and (a is not None and versions_in(a)):
                bad.append(f'{f}: its version changed ({"/".join(versions_in(a))} to {"/".join(versions_in(b or "")) or "none"}): only a release sets it')
            elif a is None and b is not None and versions_in(b) and versions_in(b) != [current()]:
                bad.append(f'{f}: a new entry with version {"/".join(versions_in(b))}, not {current()}')
    if 'CHANGELOG.md' in files:
        bad.append('CHANGELOG.md changed: say what changes in changes/<name>.md instead (a release gathers those);'
                   ' a fix to an old section\'s wording is the maintainer\'s to merge as it is')
    for f, st in files.items():
        if f.startswith('changes/') and f.endswith('.md') and f.lower() != 'changes/readme.md' and st != 'D':
            bad += change_faults(f, show('HEAD', f) or '')
    code = [f for f in files if not f.endswith('.md') and not f.startswith(('.github/', 'changes/', 'docs/'))]
    added = [f for f, st in files.items() if f.startswith('changes/') and st != 'D' and f.lower() != 'changes/readme.md']
    if code and not added:
        print('::notice::no changes/<name>.md: if players would notice this, say what it does there (CONTRIBUTING.md)')
    return bad

# ----

def main(argv):
    if not argv or argv[0] in ('-h', '--help', 'help'): print(__doc__); return 0
    do, a = argv[0], argv[1:]
    if do == 'current': print(current())
    elif do == 'build': print(build())
    elif do == 'stamp':
        if len(a) < 2 or not VERSION.match(a[0]): die('stamp <version> <file>...')
        for f in a[1:]: put_version(f, a[0], full=os.path.abspath(f))
    elif do == 'next': print(next_version(a[0] if a else None))
    elif do == 'release':
        if not a: die('release <version> [--date YYYY-MM-DD]')
        date = a[a.index('--date') + 1] if '--date' in a else datetime.date.today().isoformat()
        n = release(a[0], date)
        print(f'{a[0]} ({date}): {n} change file(s) gathered into CHANGELOG.md, the version set in ' + ', '.join(entries()))
    elif do == 'notes': print(notes(a[0] if a else current()))
    elif do == 'pending':
        fs, texts = pending_text()
        s, _ = changelog(); old, _ = unreleased(s)
        if old: print('(CHANGELOG.md, "## Unreleased")\n' + old + '\n')
        for f, t in zip(fs, texts): print(f'({f})\n{t}\n')
        if not fs and not old: print('nothing waiting for the next release')
    elif do == 'packable':
        bad = faults()
        fs = change_files()
        if fs: bad.append(f'{len(fs)} change file(s) waiting for the next release ({", ".join(fs[:3])}): this is not a release as made')
        if bad: print('not packed: ' + '; '.join(bad)); return 1
    elif do == 'check':
        bad = faults()
        for b in bad: print('xiver: ' + b)
        if bad: return 1
        print(f'{current()}, {len(change_files())} change(s) waiting for the next release; builds here are {build()}')
    elif do == 'pr':
        if not a: die('pr <base commit>')
        bad = pr(a[0])
        for b in bad: print('::error::' + b if os.environ.get('GITHUB_ACTIONS') else 'xiver: ' + b)
        if bad: return 1
        print('the pull request leaves the version and the changelog to the release')
    else: print(__doc__); return 2
    return 0

if __name__ == '__main__': sys.exit(main(sys.argv[1:]))
