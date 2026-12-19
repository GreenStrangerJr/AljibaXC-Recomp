#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Compare the game's hit boxes between two replays of one recording.

Each replay is run with ALJIBAXC_TRACE_FRAMES=<file> and ALJIBAXC_TRACE_HITBOXES=1
(fps60.cpp writes the boxes of the pool filled last at every real frame). The same
recording replayed with a 60 fps change on and off should give the same boxes, owner
for owner, frame for frame: a box that moved shows how far that change altered the
game's state, and a box found in one run only (an attack that came earlier or later,
an enemy that died in one run) shows that the game logic went another way.

    fps60_compare.py OFF_TRACE ON_TRACE [--tol UNITS] [--from V] [--to V]

Prints, per owner (the object at +0x20 of a box), the largest move and where; then the
first frames with boxes found in one run only. Exit status 1 when boxes were unmatched.
"""
import argparse
import re
import sys
from collections import defaultdict

LINE = re.compile(r'^v(\d+) hitbox pool \d+ \(filled last\) rect (\S+) (\S+) (\S+) (\S+) owner (\w+) attrA (\w+) attrB (\w+)')


def load(path, lo, hi):
    frames = defaultdict(set)
    with open(path, 'rb') as f:
        for raw in f:
            m = LINE.match(raw.decode('latin-1').strip('\0\r\n'))
            if not m:
                continue
            v = int(m.group(1))
            if v < lo or v > hi:
                continue
            rect = tuple(round(float(m.group(i)), 1) for i in range(2, 6))
            key = (m.group(6), int(m.group(7), 16) & 0x1F, m.group(8))
            frames[v].add((key, rect))
    return frames


def dist(a, b):
    return max(abs(x - y) for x, y in zip(a, b))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('off')
    ap.add_argument('on')
    ap.add_argument('--tol', type=float, default=12.0, help='largest move still counted as the same box (world units)')
    ap.add_argument('--from', dest='lo', type=int, default=0)
    ap.add_argument('--to', dest='hi', type=int, default=1 << 31)
    a = ap.parse_args()
    off, on = load(a.off, a.lo, a.hi), load(a.on, a.lo, a.hi)
    worst = {}                       # owner -> (move, v)
    first_move = None                # (v, owner, move): the first box that moved at all
    unmatched = []                   # (v, which, key, rect)
    for v in sorted(set(off) | set(on)):
        for src, dst, which in ((off.get(v, set()), on.get(v, set()), 'off only'), (on.get(v, set()), off.get(v, set()), 'on only')):
            by_key = defaultdict(list)
            for key, rect in dst:
                by_key[key].append(rect)
            for key, rect in src:
                cands = by_key.get(key)
                d = min((dist(rect, r) for r in cands), default=None) if cands else None
                if d is None or d > a.tol:
                    unmatched.append((v, which, key, rect))
                elif which == 'off only':
                    if d > 0.05 and first_move is None:
                        first_move = (v, key[0], d)
                    if d > worst.get(key[0], (0, 0))[0]:
                        worst[key[0]] = (d, v)
    frames = len(set(off) | set(on))
    print(f'{frames} frames compared, tolerance {a.tol} units')
    for owner, (d, v) in sorted(worst.items(), key=lambda t: -t[1][0]):
        print(f'  owner {owner}: largest move {d:.1f} at v{v}')
    if not worst:
        print('  no box moved')
    elif first_move:
        print(f'  first move: v{first_move[0]} owner {first_move[1]} by {first_move[2]:.2f}')
    if unmatched:
        print(f'{len(unmatched)} boxes in one run only; the first:')
        for v, which, key, rect in unmatched[:12]:
            print(f'  v{v} {which}: owner {key[0]} role {key[1]:#x} attrB {key[2]} rect {rect}')
        return 1
    print('every box found in both runs')
    return 0


if __name__ == '__main__':
    sys.exit(main())
