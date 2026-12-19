# SPDX-License-Identifier: GPL-2.0-or-later
"""Function table + call graph for BOOT.BIN (writes build/funcs.json).

Function starts come from splat's glabel/alabel output; calls are decoded
from jal instructions. Each function records direct callees and the system
libraries (via .sceStub.text) it calls directly.
"""
import json, os, re, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from prx import Prx

def load(elf="BOOT.BIN"):
    import glob
    asm_files = sorted(glob.glob("asm/text_*.s")) + ["asm/game_text.s"] if os.path.exists("asm/game_text.s") else ["asm/main_text.s"]
    p = Prx(elf)
    starts = {}
    pat = re.compile(r"^\s*/\* [0-9A-F]+ ([0-9A-F]{8}) ")
    cur = None
    lines = (l for f in asm_files for l in open(f))
    for line in lines:
        if line.startswith(("glabel ", "alabel ")):
            cur = line.split()[1]
        elif cur:
            m = pat.match(line)
            if m:
                starts[int(m.group(1), 16)] = cur
                cur = None
    text = p.sec(".text")
    stubs = {}
    for imp in p.imports():
        for v, nid in imp.stubs:
            stubs[v] = imp.lib
    names = {}
    for l in open("config/symbol_addrs.txt"):
        n, a = l.split("=")[0].strip(), int(l.split("=")[1].split(";")[0], 16)
        names[a] = n
    addrs = sorted(starts)
    funcs = []
    for i, a in enumerate(addrs):
        end = addrs[i + 1] if i + 1 < len(addrs) else text.addr + text.size
        calls, libs, nops_tail = set(), set(), 0
        words = struct.unpack_from(f"<{(end - a)//4}I", p.data, p.v2o(a))
        for w in words:
            if w >> 26 == 3:
                t = (w & 0x3FFFFFF) << 2
                calls.add(t)
                if t in stubs:
                    libs.add(stubs[t])
        for w in reversed(words):
            if w: break
            nops_tail += 1
        funcs.append(dict(addr=a, end=end, size=end - a, name=starts[a],
                          calls=sorted(calls), libs=sorted(libs), pad=nops_tail))
    return p, funcs, stubs, names

if __name__ == "__main__":
    p, funcs, stubs, names = load()
    os.makedirs("build", exist_ok=True)
    json.dump(funcs, open("build/funcs.json", "w"))
    sizes = [f["size"] for f in funcs]
    print(len(funcs), "functions; median size", sorted(sizes)[len(sizes)//2], "max", max(sizes))
    print("direct syscall users:", sum(1 for f in funcs if f["libs"]))
    import collections
    print("start alignment (mod 16):", collections.Counter(f["addr"] % 16 for f in funcs).most_common())
    print("padding words after function:", collections.Counter(f["pad"] for f in funcs).most_common(8))
