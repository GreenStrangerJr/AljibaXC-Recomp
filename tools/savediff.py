# SPDX-License-Identifier: GPL-2.0-or-later
"""Diff two RAM dumps of the save block and find the code behind each change.

Dump from PSP RAM 0x08B7411C, length 0x20AD0 (g_save at 0x37011C + load base
0x08804000), e.g. with PPSSPP's memory dumper, before and after an event.

Usage: savediff.py before.bin after.bin [--slot N]
Each changed byte is labelled with the known layout and followed by the
functions that reference that address (directly, or as a per-slot offset).
"""
import argparse, glob, os, re, sys

SAVE = 0x37011C            # g_save (module address)
SIZE = 0x20AD0
SLOT_BASE = 0x3701AC       # g_save_slot: index word; records are relative to it
SLOT_SIZE = 0x1FC

GLOBAL = [  # (offset, length, label)
    (0x10, 3, "extras unlocked [PCE, SOTN, PEKE]"),
    (0x13, 2, "options settings (TaskOpening)"),
    (0x25, 2, "options settings (TaskOpening)"),
    (0x40, 49, "progress flags"),
    (0x71, 3, "all-progress reward flags"),
    (0x90, 4, "g_save_slot (current slot index)"),
]
SLOT = [    # offsets from &g_save_slot + slot*0x1FC
    (0x3E, 3, "slot copy: extras unlocked"),
    (0x128, 4, "slot word +0x128"),
    (0x140, 49, "slot copy: progress flags"),
    (0x171, 3, "slot copy: all-progress reward flags"),
    (0x1C0, 4, "file pending/new marker"),
    (0x1C4, 4, "saved player state bytes (incl. sub-weapon at +0x1C6)"),
    (0x1C8, 8, "saved player state words"),
    (0x1D0, 4, "story character (0 Richter, 1 Maria)"),
    (0x1D4, 4, "file setting 2"),
    (0x1D8, 12, "slot words +0x1D8..+0x1E0"),
]

def label(off, slot):
    for o, n, s in GLOBAL:
        if o <= off < o + n:
            return f"{s} [{off - o}]" if n > 1 else s
    rel = off - (SLOT_BASE - SAVE)
    if rel >= 0:
        s_idx, s_off = divmod(rel, SLOT_SIZE)
        for o, n, s in SLOT:
            if o <= s_off < o + n:
                return f"slot {s_idx} +{s_off:#x}: {s}" + (f" [{s_off - o}]" if n > 4 else "")
        return f"slot {s_idx} +{s_off:#x}: (unknown)"
    return "(unknown global)"

SYMS = {}
for _l in open(os.path.join(os.path.dirname(__file__), "..", "config", "symbol_addrs.txt")):
    _m = re.match(r"(\w+) = 0x([0-9A-F]+);", _l)
    if _m: SYMS[_m.group(1)] = int(_m.group(2), 16)

def load_asm():
    funcs, cur = {}, None
    for f in sorted(glob.glob("asm/*.s")):
        for l in open(f):
            if l.startswith(("glabel ", "alabel ")):
                cur = l.split()[1]; funcs[cur] = []
            elif cur:
                funcs[cur].append(l)
    return funcs

def refs(funcs, off):
    """Functions touching this byte: by symbol, or by slot-relative offset."""
    addr = SAVE + off
    names = {f"D_{addr:08X}", f"D_{addr & ~3:08X}"}
    for o, n, _ in GLOBAL:                  # arrays are indexed from their base
        if o <= off < o + n:
            names.add(f"D_{SAVE + o:08X}")
    names |= {k for k, v in SYMS.items() if v in {addr, addr & ~3} or any(
        o <= off < o + n and v == SAVE + o for o, n, _ in GLOBAL)}
    sym = re.compile(r"%lo\((" + "|".join(sorted(names)) + r")\)")
    out = set()
    rel = off - (SLOT_BASE - SAVE)
    slot_pat = None
    if rel >= 0:
        s_off = rel % SLOT_SIZE
        slot_pat = re.compile(rf"\b(?:l|s)[bhw]u?\s+\$\w+, {s_off:#X}\(\$\w+\)".replace("0X", "0x"))
    for name, body in funcs.items():
        text = "".join(body)
        if sym.search(text):
            out.add(name)
        elif slot_pat and "g_save_slot" in text and slot_pat.search(text):
            out.add(name + " (slot-relative)")
    return sorted(out)

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("before"); ap.add_argument("after")
    a = ap.parse_args()
    b, c = open(a.before, "rb").read(), open(a.after, "rb").read()
    if len(b) < SIZE or len(c) < SIZE:
        sys.exit(f"dumps must be at least {SIZE:#x} bytes (got {len(b):#x}, {len(c):#x})")
    diffs = [i for i in range(SIZE) if b[i] != c[i]]
    print(f"{len(diffs)} changed bytes")
    funcs = load_asm()
    for i in diffs[:200]:
        print(f"save+{i:#07x} (ram {0x08804000 + SAVE + i:#010x}): {b[i]:#04x} -> {c[i]:#04x}  {label(i, None)}")
        for r in refs(funcs, i)[:8]:
            print(f"        used by {r}")
    if len(diffs) > 200:
        print(f"... {len(diffs) - 200} more")

if __name__ == "__main__":
    main()
