# SPDX-License-Identifier: GPL-2.0-or-later
"""Guess translation-unit (source file) boundaries in .text.

Signals, per gap between consecutive functions:
  - pad:   zero words beyond the jr-ra delay slot (linker alignment) -> strong
  - xcall: short-range call edges crossing the gap (static helpers stay
           inside their file) -> low means likely boundary
  - data:  shift in which .data region neighbouring functions reference
           (each object's .data is contiguous) -> big jump means boundary
Writes build/boundaries.txt. These are hints for a human, not ground truth.
"""
import bisect, json, re, statistics, sys
WINDOW = 0x4000  # only count calls spanning <16KB as "local"

funcs = json.load(open("build/funcs.json"))
addrs = [f["addr"] for f in funcs]
idx = {a: i for i, a in enumerate(addrs)}
JR_RA = 0x03E00008

# --- data references per function from the disassembly
ref = re.compile(r"%(?:hi|lo|gp_rel)\((D_[0-9A-F]{8})")
fstart = re.compile(r"^\s*/\* [0-9A-F]+ ([0-9A-F]{8}) ")
drefs = [[] for _ in funcs]
cur = -1
import glob, os
asm_files = sorted(glob.glob("asm/text_*.s")) + ["asm/game_text.s"] if os.path.exists("asm/game_text.s") else ["asm/main_text.s"]
for line in (l for f in asm_files for l in open(f)):
    m = fstart.match(line)
    if m:
        a = int(m.group(1), 16)
        if a in idx: cur = idx[a]
    for d in ref.findall(line):
        if cur >= 0: drefs[cur].append(int(d[2:], 16))
med = [statistics.median(r) if r else None for r in drefs]

# --- crossing local calls
n = len(funcs)
cross = [0] * (n + 1)  # cross[i] = edges crossing gap before function i
for i, f in enumerate(funcs):
    for t in f["calls"]:
        j = idx.get(t)
        if j is None or abs(t - f["addr"]) > WINDOW or j == i: continue
        lo, hi = sorted((i, j))
        cross[lo + 1] += 1; cross[hi + 1] -= 1
for i in range(1, n + 1): cross[i] += cross[i - 1]

def data_jump(i, k=4):
    before = [m for m in med[max(0, i - k):i] if m is not None]
    after = [m for m in med[i:i + k] if m is not None]
    if not before or not after: return 0
    return abs(statistics.median(after) - statistics.median(before))

# padding: real zero words after the delay slot
import struct
blob = open("BOOT.BIN", "rb").read()
def real_pad(f):
    words = struct.unpack_from(f"<{f['size']//4}I", blob, f["addr"] + 0x60)
    k = len(words)
    while k and words[k - 1] == 0: k -= 1
    zeros = len(words) - k
    # the last real instruction's delay slot accounts for one zero
    if k and is_jump(words[k - 1]): zeros -= 1
    return max(zeros, 0)

def is_jump(w):
    op = w >> 26
    if op == 0 and (w & 0x3F) in (0x08, 0x09): return True     # jr / jalr
    if op in (2, 3): return True                                # j / jal
    if op in (4, 5, 6, 7, 0x14, 0x15, 0x16, 0x17): return True  # beq.. / beql..
    if op == 1: return True                                     # bltz/bgez family
    if op == 0x11 and ((w >> 21) & 0x1F) == 8: return True      # bc1x
    return False

out = []
for i in range(1, n):
    pad = real_pad(funcs[i - 1])
    dj = data_jump(i)
    score = (10 if pad > 0 else 0) + (3 if cross[i] == 0 else 0) + (2 if (cross[i] == 0 and dj > 0x2000) else 0)
    out.append((score, i, pad, cross[i], dj))

strong = sorted([o for o in out if o[0] >= 5], key=lambda o: o[1])
with open("build/boundaries.txt", "w") as fp:
    fp.write("# vram      score pad xcall data_jump  (score>=5 shown; pad=10, no-xcall=3, data=2)\n")
    for s, i, pad, x, dj in strong:
        fp.write(f"0x{addrs[i]:08X}  {s:2}  {pad:3}  {x:3}  0x{int(dj):06X}\n")
print(f"{len(strong)} candidate boundaries (pad-backed: {sum(1 for o in strong if o[2]>0)})")
print("gaps with zero crossing local calls:", sum(1 for o in out if o[3] == 0), "of", len(out))
