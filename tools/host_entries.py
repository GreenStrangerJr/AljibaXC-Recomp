# SPDX-License-Identifier: GPL-2.0-or-later
"""The BOOT.BIN code addresses the host uses, as entries of the generated code.

    python3 tools/host_entries.py [--release eu|us]

Prints them comma-separated, for PSPRECOMP_ENTRIES (generator patch 07). With sparse
entries only real resume points can be entered in the generated code; the host also
enters it where its hooks continue (ctx.pc = ...), at the addresses it hooks or calls,
and those must be entries too, or the code there runs in the interpreter (and a hook
that needs the code there, as native_menu.cpp's, is left out). The addresses are read
from recomp/host: A(0x...) and kBase + 0x... (offsets in BOOT.BIN, European) and
absolute 0x088.../0x08A... values. Taking every such number in is harmless: the
generator keeps only those that are instruction words. --release us translates them
with release.cpp's kUsaBoot table (addresses outside it have no US counterpart the
host uses).
"""
import argparse
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE = 0x08804000
LIMIT = 0x08C00000          # BOOT.BIN's image ends below this


def eu_addresses(host):
    found = set()
    for dirpath, dirs, files in os.walk(host):
        dirs[:] = [d for d in dirs if d not in ("third_party",)]
        for name in files:
            if not name.endswith((".cpp", ".hpp", ".inc")):
                continue
            text = open(os.path.join(dirpath, name), encoding="utf-8", errors="replace").read()
            for m in re.finditer(r"\bA\(\s*0x([0-9A-Fa-f]+)", text):
                found.add(BASE + int(m.group(1), 16))
            for m in re.finditer(r"\bkBase\s*\+\s*0x([0-9A-Fa-f]+)", text):
                found.add(BASE + int(m.group(1), 16))
            for m in re.finditer(r"\b0x(08[89ABab][0-9A-Fa-f]{5})\b", text):
                found.add(int(m.group(1), 16))
    return {a for a in found if BASE <= a < LIMIT and a % 4 == 0}


def usa_ranges(release_cpp):
    text = open(release_cpp, encoding="utf-8").read()
    m = re.search(r"constexpr Range kUsaBoot\[\] = \{(.*?)\n\};", text, re.S)
    if not m:
        sys.exit("host_entries: kUsaBoot not found in " + release_cpp)
    ranges = []
    for lo, hi, delta in re.findall(r"\{\s*0x([0-9A-Fa-f]+)u?,\s*0x([0-9A-Fa-f]+)u?,\s*(-?0x[0-9A-Fa-f]+)\s*\}", m.group(1)):
        ranges.append((int(lo, 16), int(hi, 16), int(delta, 16)))
    return ranges


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--release", choices=("eu", "us"), default="eu")
    a = ap.parse_args()
    host = os.path.join(ROOT, "recomp", "host")
    addrs = eu_addresses(host)
    if a.release == "us":
        ranges = usa_ranges(os.path.join(host, "release.cpp"))
        addrs = {x + d for x in addrs for lo, hi, d in ranges if lo <= x < hi}
    print(",".join(f"0x{x:08X}" for x in sorted(addrs)))


if __name__ == "__main__":
    main()
