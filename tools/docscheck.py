#!/usr/bin/env python3
"""The docs, checked against the repo (the same file in every xirefined repo; changed in xihdui, copied by its
tools/suite.py sync). Python 3 alone, no packages.

  python3 tools/docscheck.py           every check; exit 1 and a line for each fault (tools/ci.sh runs it)
  python3 tools/docscheck.py --hook    for a Claude Code Stop hook: reads the hook's JSON on stdin, checks only when the
                                       repo changed since it was last checked, and exits 2 with the faults on stderr
                                       (Claude Code hands them back to the assistant before it may finish). A fault is
                                       said once, after the change that made it; tools/ci.sh says every one, every time.
  python3 tools/docscheck.py --changed the same as --hook, without stdin (a hook that checks several repos calls this)

The checks:
  links      every relative link and #anchor in the repo's Markdown (research/ left out) leads somewhere
  commands   every command word the addon's code answers is in the docs (README.md, docs/*.md), and every command word
             the docs name is still in the code
  generated  docs made from the code are as the code would make them now (xihdui: tools/gen_commands.lua)
"""
import glob, hashlib, json, os, re, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Each addon: a file that says it is that addon, its command words, where its commands are told apart (a file and the
# variable compared with each word), and command words the docs leave out on purpose (each with why).
ADDONS = {
    'xihdui': dict(marker='addon/xh_app.lua', names=('xh', 'xihdui'), dispatch=[('addon/xh_app.lua', 'cmd')],
                   undocumented={'settings': 'the same as /xh', 'config': 'the same as /xh',
                                 'canvas': 'research', 'canvaslog': 'research', 'fontdump': 'research',
                                 'helplog': 'research', 'log': 'research', 'perf': 'research', 'tune': 'AGENTS.md',
                                 'reload': "the test server's remote control", 'screenshot': "the test server's remote control",
                                 'xitest': "the test server's remote control"}),
    'ximap': dict(marker='addon/ximap/xm_commands.lua', names=('xm', 'ximap'),
                  dispatch=[('addon/ximap/xm_commands.lua', 'c')], undocumented={}),
    'xirange': dict(marker='addon/xirange/xr_app.lua', names=('xr', 'xirange'),
                    dispatch=[('addon/xirange/xr_app.lua', 'c'), ('addon/xirange/xirange.lua', 'c')], undocumented={}),
    'xiperf': dict(marker='addon/xiperf_core.lua', names=('xp', 'xiperf'),
                   dispatch=[('addon/xiperf_core.lua', 'a2')], undocumented={}),
    'xiwide': dict(marker='addon/xiwide.lua', names=('xw', 'xiwide'), dispatch=[('addon/xiwide.lua', 'a2')],
                   undocumented={}),
    'imguiscale': dict(marker='addon/imguiscale/imguiscale.lua', names=('imguiscale',),
                       dispatch=[('addon/imguiscale/imguiscale.lua', 'a')], undocumented={}),
    'xikeys': dict(marker='addon/xikeys/xk_app.lua', names=('xk', 'xikeys'),
                   dispatch=[('addon/xikeys/xk_app.lua', 'a'), ('addon/xikeys/xikeys.lua', 'a')], undocumented={}),
}

def git(*a):
    r = subprocess.run(['git', '-C', ROOT] + list(a), capture_output=True)
    return r.stdout.decode('utf-8', 'replace') if r.returncode == 0 else ''

def read(rel):
    with open(os.path.join(ROOT, rel), encoding='utf-8', errors='replace') as f:
        return f.read().replace('\r\n', '\n')

def md_files():
    fs = [f for f in git('ls-files', '*.md').split('\n') if f]
    if not fs:
        fs = [os.path.relpath(p, ROOT).replace(os.sep, '/') for p in glob.glob(os.path.join(ROOT, '**', '*.md'), recursive=True)]
    return sorted(f for f in fs if not f.startswith(('research/', 'out/', 'build/')) and os.path.exists(os.path.join(ROOT, f)))

def no_code(s):
    """the text with fenced and indented code blocks blanked, lines kept (a link inside code is an example)"""
    s = re.sub(r'^([ \t]*)(```|~~~).*?^[ \t]*\2[^\n]*$', lambda m: '\n' * m.group(0).count('\n'), s, flags=re.M | re.S)
    return re.sub(r'^(?:    |\t)(?![ \t]*[-*+] |[ \t]*\d+\. ).*$', '', s, flags=re.M)

def anchors(s):
    """the #anchors GitHub gives a Markdown file's headings (a heading used twice gets -1, -2, ...)"""
    out, seen = set(), {}
    for h in re.findall(r'^#{1,6}[ \t]+(.+?)[ \t#]*$', no_code(s), re.M):
        h = re.sub(r'\[([^\]]*)\]\([^)]*\)', r'\1', h)          # (a link in a heading: its text)
        a = re.sub(r'[^\w\- ]', '', h.strip().lower()).replace(' ', '-')
        n = seen.get(a, 0); seen[a] = n + 1
        out.add(a if n == 0 else f'{a}-{n}')
    out |= set(re.findall(r'<a\s+(?:name|id)="([^"]+)"', s))
    return out

def check_links():
    faults, cache = [], {}
    def anchors_of(rel):
        if rel not in cache: cache[rel] = anchors(read(rel))
        return cache[rel]
    for f in md_files():
        text = re.sub(r'`+[^`\n]*`+', '', no_code(read(f)))   # (code spans out too)
        for target in re.findall(r'\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)', text):
            if re.match(r'^[a-z][a-z0-9+.-]*:', target, re.I): continue     # (http:, mailto:, ...)
            path, _, frag = target.partition('#')
            rel = os.path.normpath(os.path.join(os.path.dirname(f), path)).replace(os.sep, '/') if path else f
            if path and (rel.startswith('..') or not os.path.exists(os.path.join(ROOT, rel))):
                faults.append(f'links: {f} links to {target}, which is not in the repo'); continue
            if frag and rel.endswith('.md') and os.path.isfile(os.path.join(ROOT, rel)) and frag.lower() not in anchors_of(rel):
                faults.append(f'links: {f} links to {target}, but {rel} has no heading for #{frag}')
    return faults

def which_addon():
    for name, a in ADDONS.items():
        if os.path.exists(os.path.join(ROOT, a['marker'])): return name, a
    return None, None

def check_commands():
    name, a = which_addon()
    if not a: return []
    docs = [os.path.join(ROOT, 'README.md')] + sorted(glob.glob(os.path.join(ROOT, 'docs', '*.md')))
    text = ''.join(open(p, encoding='utf-8', errors='replace').read() + '\n' for p in docs if os.path.exists(p))
    words = '|'.join(re.escape(n) for n in a['names'])
    documented = set(re.findall(rf'(?<![\w/])//?(?:{words}) ((?:[a-z][a-z0-9_]*)|[+\-])(?![\w-])', text))
    answered = set()
    for rel, var in a['dispatch']:
        answered |= set(re.findall(rf"\b{var}\s*==\s*'([^']+)'", read(rel)))
    code = ''
    for p in glob.glob(os.path.join(ROOT, 'addon', '**', '*.lua'), recursive=True) + glob.glob(os.path.join(ROOT, 'windower', '**', '*.lua'), recursive=True):
        with open(p, encoding='utf-8', errors='replace') as f: code += f.read()
    if 'xiupdate' in code: answered.add('update')         # (the suite's update check answers /<addon> update itself)
    faults = []
    for w in sorted(answered - documented - set(a['undocumented'])):
        if w in ('on', 'off') or not re.match(r'^([a-z][a-z0-9_]*|[+\-])$', w): continue
        faults.append(f'commands: the code answers /{a["names"][0]} {w}, but README.md and docs/ never name it '
                      f'(document it, or add it to "undocumented" in tools/docscheck.py, with why)')
    for w in sorted(documented - answered):
        if w in ('+', '-') or re.search(rf"(['\"]){re.escape(w)}\1|\b{re.escape(w)}\s*=|\.{re.escape(w)}\b", code): continue
        faults.append(f'commands: the docs name /{a["names"][0]} {w}, but the code has no "{w}" anymore')
    return faults

def luajit():
    if shutil.which('luajit'): return ['luajit']
    if os.name == 'nt' and shutil.which('wsl'): return ['wsl', '-e', 'luajit']
    return None

def check_generated():
    gen = os.path.join(ROOT, 'tools', 'gen_commands.lua')
    if not os.path.exists(gen): return []
    lj = luajit()
    if not lj:
        print('docscheck: no luajit here, so docs/commands.md was not compared with the code', file=sys.stderr)
        return []
    r = subprocess.run(lj + ['gen_commands.lua', 'check'], cwd=os.path.dirname(gen), capture_output=True, text=True)
    if r.returncode:
        return ['generated: docs/commands.md is not what tools/gen_commands.lua makes from the code now: run it (in '
                'tools/: luajit gen_commands.lua) and commit the result' + (f' ({r.stderr.strip()[:200]})' if r.stderr.strip() else '')]
    return []

def check():
    return check_links() + check_commands() + check_generated()

def state():
    """what the repo holds now: its commit, and a digest of every change not committed"""
    h = hashlib.sha256()
    for part in (git('rev-parse', 'HEAD'), git('status', '--porcelain', '--untracked-files=all'), git('diff')):
        h.update(part.encode('utf-8', 'replace'))
    return h.hexdigest()

def state_file():
    d = git('rev-parse', '--git-dir').strip()
    if not d: return None
    return os.path.join(d if os.path.isabs(d) else os.path.join(ROOT, d), 'docscheck-seen')

def changed_only():
    """nothing if the repo is as it was when last checked; else every check (what was checked is remembered either way,
    so a fault is said once, to whoever changed the repo next)"""
    sf, now = state_file(), state()
    try:
        if sf and open(sf).read().strip() == now: return []
    except OSError: pass
    faults = check()
    if sf:
        try: open(sf, 'w').write(now)
        except OSError: pass
    return faults

def main():
    args = sys.argv[1:]
    if '--hook' in args:
        try: inp = json.load(sys.stdin)
        except Exception: inp = {}
        if inp.get('stop_hook_active'): return 0             # (once a turn: the answer to the faults is not held up again)
        faults = changed_only()
        if faults:
            print(f'docscheck ({which_addon()[0] or os.path.basename(ROOT)}, {ROOT}): the docs disagree with the repo. Fix these before you finish:', file=sys.stderr)
            for f in faults: print('  ' + f, file=sys.stderr)
            return 2
        return 0
    faults = changed_only() if '--changed' in args else check()
    for f in faults: print(f)
    if not faults and '--changed' not in args: print('docscheck: the docs agree with the repo')
    return 1 if faults else 0

if __name__ == '__main__':
    sys.exit(main())
