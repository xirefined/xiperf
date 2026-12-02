"""tools/xiver.py's tests, on throwaway git repos in a temporary folder (shared, like xiver.py: xihdui's tools/suite.py
keeps it the same in every repo). python3 tools/test_xiver.py: "xiver tests pass", or what failed (exit 1)."""
import os, shutil, subprocess, sys, tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
fails = 0
def check(ok, what):
    global fails
    if not ok: fails += 1; print('FAIL ', what)

ENV = dict(os.environ, GIT_AUTHOR_NAME='t', GIT_AUTHOR_EMAIL='t@example.com', GIT_COMMITTER_NAME='t',
           GIT_COMMITTER_EMAIL='t@example.com', GIT_CONFIG_NOSYSTEM='1', HOME=tempfile.gettempdir())
ENV.pop('GITHUB_ACTIONS', None)
def sh(d, *a, ok=False):
    r = subprocess.run(list(a), cwd=d, capture_output=True, text=True, env=ENV)
    if r.returncode and not ok: raise RuntimeError(f'{a}: {r.stdout}{r.stderr}')
    return r
def git(d, *a, ok=False): return sh(d, 'git', '-c', 'core.autocrlf=false', '-c', 'init.defaultBranch=main', *a, ok=ok)
def xv(d, *a): return sh(d, sys.executable, os.path.join(d, 'tools', 'xiver.py'), *a, ok=True)
def put(d, p, s):
    p = os.path.join(d, p); os.makedirs(os.path.dirname(p), exist_ok=True)
    open(p, 'w', encoding='utf-8', newline='').write(s)
def get(d, p): return open(os.path.join(d, p), encoding='utf-8', newline='').read()
def commit(d, m): git(d, 'add', '-A'); git(d, 'commit', '-q', '-m', m)

def repo(top, ver='1.2.0', crlf=False):
    d = os.path.join(top, 'r'); os.makedirs(os.path.join(d, 'tools'))
    shutil.copy(os.path.join(HERE, 'xiver.py'), os.path.join(d, 'tools'))
    git(d, 'init', '-q'); git(d, 'symbolic-ref', 'HEAD', 'refs/heads/main')   # (an old git names it master)
    nl = '\r\n' if crlf else '\n'
    put(d, 'addon/x/x.lua', f"addon.name      = 'x';{nl}addon.version   = '{ver}';{nl}")
    put(d, 'windower/x/x.lua', f"_addon.version  = '{ver}';{nl}")
    put(d, 'tests/stub.lua', "addon.version = '9.9.9';\n")            # (not an entry: tests/)
    put(d, 'CHANGELOG.md', f'# Changelog{nl}{nl}## {ver} (2026-01-01){nl}{nl}- First.{nl}')
    commit(d, ver); git(d, 'tag', '-a', f'v{ver}', '-m', ver)
    return d

def main():
    top = tempfile.mkdtemp(prefix='xiver-test-')
    try:
        d = repo(top)
        check(xv(d, 'current').stdout.strip() == '1.2.0', 'current')
        check(xv(d, 'build').stdout.strip() == '1.2.0', 'build at the release tag')
        check(xv(d, 'check').returncode == 0, 'check on a release: ' + xv(d, 'check').stdout)
        check(xv(d, 'packable').returncode == 0, 'a release as made is packable')
        put(d, 'addon/x/a.lua', '-- a\n'); commit(d, 'a')
        put(d, 'changes/b-later.md', '- B, added first.\n'); commit(d, 'b')
        check(xv(d, 'build').stdout.strip() == '1.2.0.2', 'build: two commits after the release: ' + xv(d, 'build').stdout)
        # (a branch of four commits merged: each of them counts, and the merge)
        git(d, 'checkout', '-q', '-b', 'f')
        for i in range(3): put(d, f'addon/x/f{i}.lua', '--\n'); commit(d, f'f{i}')
        put(d, 'changes/a-sooner.md', '- A, added second.\n  Its second line.\n'); commit(d, 'a change')
        check(xv(d, 'build').stdout.strip() == '1.2.0.6', 'build on a branch counts its commits: ' + xv(d, 'build').stdout)
        git(d, 'checkout', '-q', 'main'); git(d, 'merge', '-q', '--no-ff', '-m', 'merge f', 'f')
        check(xv(d, 'build').stdout.strip() == '1.2.0.7', 'build: a merge counts the branch and itself: ' + xv(d, 'build').stdout)
        # (a landing as work.py makes it: main moves on, the branch merges main, main fast-forwards to it; the number
        # must grow past every build main had, never repeat one)
        git(d, 'checkout', '-q', '-b', 'land'); put(d, 'addon/x/l.lua', '--\n'); commit(d, 'l')
        git(d, 'checkout', '-q', 'main')
        for i in range(3): put(d, f'addon/x/m{i}.lua', '--\n'); commit(d, f'm{i}')
        before = xv(d, 'build').stdout.strip()
        git(d, 'checkout', '-q', 'land'); git(d, 'merge', '-q', '--no-ff', '-m', 'main in', 'main')
        git(d, 'checkout', '-q', 'main'); git(d, 'merge', '-q', '--ff-only', 'land')
        after = xv(d, 'build').stdout.strip()
        check(int(after.split('.')[-1]) > int(before.split('.')[-1]), f'build: a landing grows it ({before} then {after})')
        check(xv(d, 'packable').returncode == 1, 'change files waiting: not packable')
        check(xv(d, 'check').returncode == 0, 'check with change files waiting: ' + xv(d, 'check').stdout)
        p = xv(d, 'pending').stdout
        check(p.index('b-later') < p.index('a-sooner'), 'pending: in the order they came onto main, not by name')
        # next
        check(xv(d, 'next').stdout.strip() == '1.2.1', 'next patch')
        check(xv(d, 'next', 'minor').stdout.strip() == '1.3.0', 'next minor')
        check(xv(d, 'next', 'major').stdout.strip() == '2.0.0', 'next major')
        check(xv(d, 'next', '1.4.0').stdout.strip() == '1.4.0', 'next exact')
        check(xv(d, 'next', '1.1.9').returncode != 0, 'next: not before the version now')
        # the pull-request check
        base = git(d, 'rev-parse', 'HEAD').stdout.strip()
        git(d, 'checkout', '-q', '-b', 'pr')
        put(d, 'addon/x/g.lua', '--\n'); put(d, 'changes/g.md', '- G.\n'); commit(d, 'g')
        r = xv(d, 'pr', base); check(r.returncode == 0, 'pr: a good one passes: ' + r.stdout + r.stderr)
        put(d, 'addon/x/h.lua', '--\n'); commit(d, 'h')
        r = xv(d, 'pr', base); check(r.returncode == 0 and 'notice' not in r.stdout, 'pr: code with a change file, no notice')
        s = get(d, 'addon/x/x.lua'); put(d, 'addon/x/x.lua', s.replace('1.2.0', '1.2.0.9')); commit(d, 'v')
        r = xv(d, 'pr', base); check(r.returncode == 1 and 'version changed' in r.stdout, 'pr: a version change refused: ' + r.stdout)
        git(d, 'reset', '-q', '--hard', 'HEAD~1')
        put(d, 'CHANGELOG.md', get(d, 'CHANGELOG.md') + '- More.\n'); commit(d, 'cl')
        r = xv(d, 'pr', base); check(r.returncode == 1 and 'CHANGELOG.md changed' in r.stdout, 'pr: a changelog edit refused')
        git(d, 'reset', '-q', '--hard', 'HEAD~1')
        put(d, 'changes/bad.md', '## 1.3.0\n- x\n'); commit(d, 'bad')
        r = xv(d, 'pr', base); check(r.returncode == 1 and 'changes/bad.md' in r.stdout, 'pr: a bad change file refused')
        git(d, 'checkout', '-q', 'main'); git(d, 'branch', '-q', '-D', 'pr')
        r = sh(d, 'git', 'checkout', '-q', '-b', 'pr2'); put(d, 'README.md', 'x\n'); commit(d, 'docs')
        r = xv(d, 'pr', base); check(r.returncode == 0 and 'notice' not in r.stdout, 'pr: docs alone need no change file')
        put(d, 'addon/x/i.lua', '--\n'); commit(d, 'i')
        r = xv(d, 'pr', base); check(r.returncode == 0 and '::notice::' in r.stdout, 'pr: code without a change file: a notice only')
        git(d, 'checkout', '-q', 'main')
        # the release
        check(xv(d, 'release', '1.2.0').returncode != 0, 'release: not the version now')
        r = xv(d, 'release', '1.3.0', '--date', '2026-02-02'); check(r.returncode == 0, 'release: ' + r.stdout + r.stderr)
        cl = get(d, 'CHANGELOG.md')
        check(cl.startswith('# Changelog\n\n## 1.3.0 (2026-02-02)\n\n- B, added first.\n- A, added second.\n  Its second line.\n\n## 1.2.0 (2026-01-01)\n'), 'release: the changelog: ' + repr(cl[:200]))
        check("addon.version   = '1.3.0';" in get(d, 'addon/x/x.lua') and "'1.3.0'" in get(d, 'windower/x/x.lua'), 'release: both entries set')
        check("'9.9.9'" in get(d, 'tests/stub.lua'), 'release: tests/ left alone')
        check(not [n for n in os.listdir(os.path.join(d, 'changes'))], 'release: the change files deleted')
        check(xv(d, 'notes', '1.3.0').stdout.startswith('- B, added first.'), 'notes')
        commit(d, '1.3.0: release'); git(d, 'tag', '-a', 'v1.3.0', '-m', '1.3.0')
        check(xv(d, 'build').stdout.strip() == '1.3.0', 'build at the new release')
        check(xv(d, 'packable').returncode == 0, 'the release is packable')
        check(xv(d, 'release', '1.3.1').returncode != 0, 'release: nothing to release')
        # (without the tag: every commit in the history, so the number never falls below one counted from the tag)
        with_tag = int(xv(d, 'build').stdout.strip().split('.')[3]) if xv(d, 'build').stdout.strip().count('.') == 3 else 0
        git(d, 'tag', '-d', 'v1.3.0'); put(d, 'addon/x/j.lua', '--\n'); commit(d, 'j')
        every = int(git(d, 'rev-list', '--count', 'HEAD').stdout.strip())
        check(xv(d, 'build').stdout.strip() == f'1.3.0.{every}', 'build without the tag: every commit: ' + xv(d, 'build').stdout)
        check(every > with_tag + 1, 'build without the tag: above what the tag gave')
        # (and it goes on growing: a line that reads the version changes nothing about that)
        put(d, 'addon/x/x.lua', get(d, 'addon/x/x.lua') + "local shown = addon.version;\n"); commit(d, 'reads it')
        check(xv(d, 'build').stdout.strip() == f'1.3.0.{every + 1}', 'build without the tag, one commit on: ' + xv(d, 'build').stdout)
        # stamp, an installed copy
        cp = os.path.join(top, 'x.lua'); shutil.copy(os.path.join(d, 'addon/x/x.lua'), cp)
        r = xv(d, 'stamp', '1.3.0.1', cp)
        check(r.returncode == 0 and "addon.version   = '1.3.0.1';" in open(cp).read(), 'stamp')
        check("'1.3.0'" in get(d, 'addon/x/x.lua'), 'stamp: the repo\'s own left alone')
        # the flow's faults
        put(d, 'addon/x/x.lua', get(d, 'addon/x/x.lua').replace('1.3.0', '1.3.0.4'))
        check(xv(d, 'check').returncode == 1, 'check: entries that differ')
        put(d, 'windower/x/x.lua', get(d, 'windower/x/x.lua').replace('1.3.0', '1.3.0.4'))
        r = xv(d, 'check'); check(r.returncode == 1 and 'only a release sets the version' in r.stdout, 'check: a version that is not a release')
        git(d, 'checkout', '-q', '--', '.')
        put(d, 'CHANGELOG.md', get(d, 'CHANGELOG.md').replace('# Changelog\n\n', '# Changelog\n\n## Unreleased\n\n- Old.\n\n'))
        r = xv(d, 'check'); check(r.returncode == 1 and 'Unreleased' in r.stdout, 'check: "## Unreleased" is a fault')
        put(d, 'changes/n.md', '- N.\n'); commit(d, 'n')
        r = xv(d, 'release', '1.4.0', '--date', '2026-03-03'); check(r.returncode == 0, 'release with old Unreleased lines')
        check(get(d, 'CHANGELOG.md').startswith('# Changelog\n\n## 1.4.0 (2026-03-03)\n\n- Old.\n- N.\n\n## 1.3.0'), 'release: the old lines first, the heading gone: ' + repr(get(d, 'CHANGELOG.md')[:120]))
        # (a name used before, by a change released since: it counts from when it came again)
        commit(d, '1.4.0: release')
        put(d, 'changes/q.md', '- Q.\n'); commit(d, 'q')
        put(d, 'changes/n.md', '- N again.\n'); commit(d, 'n again')
        p = xv(d, 'pending').stdout
        check(p.index('changes/q.md') < p.index('changes/n.md'), 'pending: a name used before counts from its last coming')
        put(d, 'changes/landed-before-change-files.md', '- Moved.\n'); commit(d, 'moved, put back last')
        p = xv(d, 'pending').stdout
        check(p.index('landed-before-change-files') < p.index('changes/q.md'), 'pending: the lines moved from "## Unreleased" first')
        # a two-number version, CRLF files
        shutil.rmtree(d, onerror=lambda f, p, e: (os.chmod(p, 0o700), f(p)))
        d = repo(top, '2.50', crlf=True)
        check(xv(d, 'next').stdout.strip() == '2.51' and xv(d, 'next', 'major').stdout.strip() == '3.0', 'a two-number version')
        put(d, 'changes/c.md', '- C.\r\n'); commit(d, 'c')
        check(xv(d, 'build').stdout.strip() == '2.50.1', 'a two-number version\'s build')
        r = xv(d, 'release', '2.51', '--date', '2026-04-04'); check(r.returncode == 0, 'release 2.51')
        cl = get(d, 'CHANGELOG.md')
        check(cl.startswith('# Changelog\r\n\r\n## 2.51 (2026-04-04)\r\n\r\n- C.\r\n\r\n## 2.50') and '\n' not in cl.replace('\r\n', ''), 'CRLF kept: ' + repr(cl[:80]))
        check(get(d, 'addon/x/x.lua').endswith("addon.version   = '2.51';\r\n"), 'CRLF entry kept')
    finally:
        shutil.rmtree(top, onerror=lambda f, p, e: (os.chmod(p, 0o700), f(p)))
    print('xiver tests pass' if not fails else f'xiver tests: {fails} failed')
    return 1 if fails else 0

if __name__ == '__main__': sys.exit(main())
