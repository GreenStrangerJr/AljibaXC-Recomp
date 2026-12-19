#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the game's own camera between a 30 fps run and a 60 fps run.

Both runs are frame traces (ALJIBAXC_TRACE_FRAMES): the 30 fps one has a
"vN 30 fps frame: cam0 x y z cam1 x y z" line per frame, the 60 fps one a block
per extra frame whose cam0/cam1 lines give tick 1's camera ("tick1 x y z"), the
camera the real frame was drawn with. The runs start at different vblanks, so
they are lined up at camera cuts (a jump of more than --cut units): for each cut
of the 30 fps run, the 60 fps cut landing nearest the same place. From there the
two camera paths are printed side by side, real frame by real frame, with the
difference; the first frame differing by more than --tol is marked.

Also lists the 60 fps run's frames whose extra draw blocked ("LOCK BROKEN") and
the system calls made while extra frames were built.

    python3 compare_traces.py trace_30fps.txt trace_60fps.txt [--frames 20] [--tol 0.5] [--cut 500]
"""
import argparse, math, re, sys

def read_30(path):
    out = []
    rx = re.compile(r'^v(\d+) 30 fps frame: cam0 (\S+) (\S+) (\S+) cam1 (\S+) (\S+) (\S+)')
    with open(path, errors='replace') as f:
        for line in f:
            m = rx.match(line)
            if m:
                v = [float(x) for x in m.groups()[1:]]
                out.append((int(m.group(1)), tuple(v[:3]), tuple(v[3:])))
    return out

def read_60(path):
    frames, locks, calls = [], [], {}
    head = re.compile(r'^v(\d+) extra frame')
    cam = re.compile(r'^  cam([01]) .*?tick1 (\S+) (\S+) (\S+)')
    cur = None
    with open(path, errors='replace') as f:
        for line in f:
            m = head.match(line)
            if m:
                if cur and cur[1] and cur[2]: frames.append(cur)
                cur = [int(m.group(1)), None, None]
                continue
            if cur is None: continue
            m = cam.match(line)
            if m:
                cur[1 + int(m.group(1))] = tuple(float(x) for x in m.groups()[1:])
            elif line.startswith('  LOCK BROKEN'):
                locks.append((cur[0], line.strip()))
            elif line.startswith('  system calls during the extra frame:'):
                for name, n in re.findall(r' (\S+(?: \[[^\]]*\])?) x(\d+)', line.split(':', 1)[1]):
                    calls[name] = calls.get(name, 0) + int(n)
    if cur and cur[1] and cur[2]: frames.append(cur)
    return [(v, c0, c1) for v, c0, c1 in frames], locks, calls

def dist(a, b): return math.sqrt(sum((x - y) ** 2 for x, y in zip(a, b)))

def cuts(seq, limit):
    return [i for i in range(1, len(seq)) if dist(seq[i][1], seq[i - 1][1]) > limit]

def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('trace30'); ap.add_argument('trace60')
    ap.add_argument('--frames', type=int, default=20, help='real frames shown after each cut')
    ap.add_argument('--before', type=int, default=3, help='real frames shown before each cut')
    ap.add_argument('--tol', type=float, default=0.5, help='difference counted as a divergence')
    ap.add_argument('--cut', type=float, default=500.0, help='a camera jump larger than this is a cut')
    a = ap.parse_args()
    s30 = read_30(a.trace30)
    s60, locks, calls = read_60(a.trace60)
    print(f'30 fps: {len(s30)} frames; 60 fps: {len(s60)} real frames')
    if not s30 or not s60: sys.exit('a trace has no camera lines (was the framerate right in each run?)')
    c30, c60 = cuts(s30, a.cut), cuts(s60, a.cut)
    print(f'cuts: 30 fps {len(c30)}, 60 fps {len(c60)}')
    for i in c30:
        j = min(c60, key=lambda j: dist(s60[j][1], s30[i][1]), default=None)
        if j is None or dist(s60[j][1], s30[i][1]) > a.cut:
            print(f'\n30 fps cut at v{s30[i][0]} to {s30[i][1]}: no matching 60 fps cut'); continue
        print(f'\ncut: 30 fps v{s30[i][0]}, 60 fps v{s60[j][0]} (cam0, eye position; d = 60 fps minus 30 fps)')
        first = None
        for k in range(-a.before, a.frames):
            p, q = i + k, j + k
            if p < 0 or q < 0 or p >= len(s30) or q >= len(s60): break
            d0, d1 = dist(s30[p][1], s60[q][1]), dist(s30[p][2], s60[q][2])
            mark = ''
            if k >= 0 and first is None and max(d0, d1) > a.tol: first = k; mark = '  <-- first difference'
            print(f'  {k:+3d}  30: {s30[p][1][0]:9.2f} {s30[p][1][1]:8.2f} {s30[p][1][2]:9.2f}   '
                  f'60: {s60[q][1][0]:9.2f} {s60[q][1][1]:8.2f} {s60[q][1][2]:9.2f}   d cam0 {d0:7.2f} cam1 {d1:7.2f}{mark}')
        print('  the same in every frame shown' if first is None else f'  first difference {first} real frames after the cut')
    print(f'\n60 fps frames whose extra draw blocked: {len(locks)}')
    for v, line in locks[:20]: print(f'  v{v}: {line}')
    if calls:
        print('\nsystem calls made while extra frames were built (total counts):')
        for name, n in sorted(calls.items(), key=lambda x: -x[1])[:40]: print(f'  {n:7d}  {name}')

if __name__ == '__main__':
    main()
