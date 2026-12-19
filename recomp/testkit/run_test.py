#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run AljibaXC with full diagnostics and print a short report to paste back.

  python run_test.py --host path/to/AljibaXC[.exe] --iso game.iso [--boot BOOT.BIN]
                     [--frames 3600] [--window] [--out test_run]

Headless by default (fast, no window): add --window to play with the SDL window.
Writes OUT/host.log, OUT/report.txt, screenshots at several frames, and the
audio channels as WAV files.
"""
import argparse, collections, os, re, subprocess, sys, time

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", required=True)
    ap.add_argument("--boot", default="BOOT.BIN")                # if missing, the host reads it from the ISO
    ap.add_argument("--iso", required=True, help="disc image (.iso)")
    ap.add_argument("--frames", type=int, default=3600)        # one minute of game time
    ap.add_argument("--window", action="store_true")
    ap.add_argument("--out", default="test_run")
    ap.add_argument("--extra", nargs=argparse.REMAINDER, default=[])
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    ms = os.path.join(a.out, "memstick")
    cmd = [a.host, a.boot, "--iso", a.iso, "--ms", ms, "--verbose", "--dump-index", "--frames", str(a.frames)]
    if not a.window:
        shot = max(1, min(600, a.frames // 2))
        cmd += ["--headless", "--dump-audio", os.path.join(a.out, "audio")]
        cmd += ["--screenshot", os.path.join(a.out, f"frame_{shot}.png"), str(shot)]
    cmd += a.extra
    log_path = os.path.join(a.out, "host.log")
    print("running:", " ".join(cmd))
    t0 = time.time()
    with open(log_path, "w", encoding="utf-8", errors="replace") as log:
        proc = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT)
    elapsed = time.time() - t0
    report = summarize(open(log_path, encoding="utf-8", errors="replace").read(), elapsed, proc.returncode)
    open(os.path.join(a.out, "report.txt"), "w").write(report)
    print(report)
    print(f"(full log: {log_path})")

def summarize(log, elapsed, rc):
    lines = log.splitlines()
    out = [f"== AljibaXC test report ==", f"exit code {rc}, wall time {elapsed:.0f} s"]
    def grab(prefix):
        return [l for l in lines if l.startswith(prefix)]
    for l in grab("[host] disc image") + grab("[host] BOOT.BIN") + grab("[host] 212 imports"): out.append(l)
    out += grab("[host] fatal")
    stop = grab("[host] stopped after")
    if stop:
        out.append(stop[-1])
        m = re.search(r"after (\d+) frames", stop[-1])
        if m and elapsed > 0:
            out.append(f"speed: {int(m.group(1)) / elapsed:.1f} frames per wall-clock second (60 = full speed; "
                       "only meaningful during gameplay - idle waits run faster)")
    for l in grab("[host] exception"):
        i = lines.index(l); out += lines[i:i + 2]
    out += grab("[host] GE:")
    out += grab("[ge] ")
    out += [l for l in grab("[host] audio")]
    missing = collections.Counter(re.sub(r" \(iso\)", "", l.split(" -> ")[0].replace("[io] open ", ""))
                                  for l in lines if l.startswith("[io] open") and "not found" in l)
    if missing:
        out.append(f"files not found ({len(missing)} distinct):")
        out += [f"  {n:5}x {p}" for p, n in missing.most_common(10)]
    opened = [l for l in lines if l.startswith("[io] open") and l.endswith("ok")]
    out.append(f"files opened: {len(opened)} (last: {opened[-1].split('open ')[1].split(' (')[0] if opened else '-'})")
    unimpl = grab("[unimplemented]")
    if unimpl:
        out.append("unimplemented calls hit:"); out += ["  " + l for l in unimpl[:10]]
    for tag in ("[atrac]", "[mpeg]", "[save]", "[msg]", "[vfpu_ext]", "[sdl]", "[mem] alloc"):
        hits = [l for l in lines if l.startswith(tag)]
        if hits:
            out.append(f"{tag} ({len(hits)} lines):"); out += ["  " + l for l in hits[:6]]
    if "[host] resource index" in log:
        idx = [l for l in lines if re.match(r"\s+\S+;?\s+size", l)]
        out.append(f"resource index: {len(idx)} files indexed")
    threads = [l for l in lines if re.match(r"\s+\[[0-9a-f]+\] ", l)]
    if threads:
        out.append("threads at exit:"); out += threads[:12]
    return "\n".join(out) + "\n"

if __name__ == "__main__":
    main()
