"""Settings sweep: match TrueFPS frame captures to `/fastdxt mark` labels and compare them.

usage: python sweep.py <marks.log> <truefps frames folder> [skip seconds after a mark, default 5]

Each capture (frames_*.csv, saved by `/truefps frames save`) holds the last ~138 s; only the frames
recorded after the most recent mark before the save (plus the skip) belong to that mark's setting.
"""
import csv, datetime, glob, os, sys

def parse_time(s):
    return datetime.datetime.strptime(s.strip(), '%Y-%m-%d %H:%M:%S')

marks = []
for line in open(sys.argv[1], encoding='utf-8', errors='replace'):
    parts = line.rstrip('\n').split('\t')
    if len(parts) >= 2:
        marks.append((parse_time(parts[0]), parts[1], ' '.join(parts[2:])))
marks.sort()
skip = float(sys.argv[3]) if len(sys.argv) > 3 else 5.0

rows = []
for path in sorted(glob.glob(os.path.join(sys.argv[2], 'frames_*.csv'))):
    saved = None
    lines = []
    for line in open(path, encoding='utf-8', errors='replace'):
        if line.startswith('#'):
            if 'saved ' in line:
                saved = parse_time(line.split('saved ', 1)[1][:19])
        else:
            lines.append(line)
    if saved is None or not marks or saved < marks[0][0]:
        continue
    mark = [m for m in marks if m[0] <= saved][-1]
    start = (saved - mark[0]).total_seconds() - skip   # frames newer than this many seconds_ago
    ft, cpu, draw, upd = [], [], [], []
    for r in csv.DictReader(lines):
        if float(r['seconds_ago']) <= start:
            ft.append(float(r['frame_ms']))
            cpu.append(float(r['cpu_ms'] or 0))
            draw.append(float(r['drawing_ms'] or 0))
            upd.append(float(r['game_update_ms'] or 0))
    if len(ft) < 200:
        continue
    s = sorted(ft)
    n = len(s)
    rows.append((mark[1], mark[2], n, n * 0 + sum(ft) / 1000.0, 1000.0 * n / sum(ft), s[n // 2], s[int(n * .95)], s[int(n * .99)], s[-1],
                 sum(1 for x in ft if x > 25), sum(1 for x in ft if x > 100), sum(cpu) / n, sum(draw) / n, sum(upd) / n, os.path.basename(path)))

print(f"{'setting':28} {'frames':>6} {'secs':>5} {'fps':>6} {'p50':>6} {'p95':>6} {'p99':>6} {'max':>7} {'>25':>4} {'>100':>4} {'cpu':>6} {'draw':>6} {'update':>6}")
for r in rows:
    print(f"{r[0][:28]:28} {r[2]:6} {r[3]:5.0f} {r[4]:6.1f} {r[5]:6.2f} {r[6]:6.2f} {r[7]:6.2f} {r[8]:7.1f} {r[9]:4} {r[10]:4} {r[11]:6.2f} {r[12]:6.2f} {r[13]:6.2f}")
print()
for r in rows:
    print(f"  {r[0]}: {r[1]}  ({r[14]})")
