#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Summarizes per-frame performance logs (settings.ini [debug] perf_csv=1, or
ALJIBAXC_PERF_CSV=<file>): mean, p50, p95, p99 and max of each time, per file.

    perf_summary.py run.csv [other.csv ...] [--skip SECONDS] [--from FRAME] [--to FRAME]

Columns (milliseconds per presented frame):
  frame_ms   time between two presents
  guest_ms   recompiled game code, HLE, kernel, input (the rest of the frame)
  render_ms  turning display lists into Vulkan commands, recording the present
  wait_ms    blocked on the GPU: frame fence, swapchain acquire, submit, present
  pacing_ms  sleeping to hold the game to real time (or to the display)
  gpu_ms     GPU time of the frame (timestamps; empty where unavailable)
  cpu_ms     CPU time of the whole process in the frame, all threads (driver too)
  draws      draws recorded

"cores busy" = CPU time / wall time: how much processor the game keeps busy
at its frame rate (1.00 = one core all the time). With two or more files the
last column compares each to the first.
"""

import csv
import sys


def load(path, skip_s, first, last):
    rows = []
    with open(path, newline="") as f:
        for r in csv.DictReader(f):
            try:
                n = int(r["frame"])
            except (KeyError, ValueError):
                continue
            if first is not None and n < first:
                continue
            if last is not None and n > last:
                continue
            rows.append(r)
    # The first seconds (loading, shader and texture creation) apart.
    t, start = 0.0, 0
    for i, r in enumerate(rows):
        if t >= skip_s * 1000.0:
            start = i
            break
        t += float(r["frame_ms"] or 0)
    else:
        start = len(rows)
    return rows[start:]


def pct(sorted_values, p):
    if not sorted_values:
        return float("nan")
    k = min(len(sorted_values) - 1, max(0, int(round(p / 100.0 * (len(sorted_values) - 1)))))
    return sorted_values[k]


def stats(rows, col):
    v = sorted(float(r[col]) for r in rows if r.get(col) not in (None, ""))
    if not v:
        return None
    return {"mean": sum(v) / len(v), "p50": pct(v, 50), "p95": pct(v, 95), "p99": pct(v, 99), "max": v[-1], "n": len(v)}


COLS = ["frame_ms", "guest_ms", "render_ms", "wait_ms", "pacing_ms", "gpu_ms", "cpu_ms", "draws"]


def main(argv):
    files, skip, first, last = [], 5.0, None, None
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--skip":
            skip = float(argv[i + 1]); i += 2
        elif a == "--from":
            first = int(argv[i + 1]); i += 2
        elif a == "--to":
            last = int(argv[i + 1]); i += 2
        elif a.startswith("-"):
            print(__doc__.strip()); return 2
        else:
            files.append(a); i += 1
    if not files:
        print(__doc__.strip()); return 2
    base = None
    for path in files:
        rows = load(path, skip, first, last)
        if not rows:
            print(f"{path}: no frames after the first {skip:g} s"); continue
        wall = sum(float(r["frame_ms"]) for r in rows)
        cpu = sum(float(r["cpu_ms"] or 0) for r in rows)
        print(f"\n{path}: {len(rows)} frames, {wall / 1000.0:.1f} s, {len(rows) * 1000.0 / wall:.1f} fps, "
              f"cores busy {cpu / wall:.2f}")
        print(f"  {'':10} {'mean':>7} {'p50':>7} {'p95':>7} {'p99':>7} {'max':>7}" + ("   mean vs first" if base else ""))
        here = {}
        for c in COLS:
            s = stats(rows, c)
            if s is None:
                print(f"  {c:10} {'n/a':>7}"); continue
            here[c] = s
            line = f"  {c:10} {s['mean']:7.2f} {s['p50']:7.2f} {s['p95']:7.2f} {s['p99']:7.2f} {s['max']:7.2f}"
            if base and c in base and base[c]["mean"] > 0:
                line += f"   {100.0 * (s['mean'] / base[c]['mean'] - 1.0):+6.1f}%"
            print(line)
        if base is None:
            base = here
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
