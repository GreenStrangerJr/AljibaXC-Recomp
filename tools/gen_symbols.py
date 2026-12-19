# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate config/symbol_addrs.txt from a PSP PRX.

- Names syscall stubs from tools/nids.json (unknown NIDs -> Lib_XXXXXXXX)
- Marks every R_MIPS_26 (jal/j) relocation target in .text as a function
- Names module_start and the module info / lib tables
"""
import json, os, struct, sys
sys.path.insert(0, os.path.dirname(__file__))
from prx import Prx

R_MIPS_32, R_MIPS_26 = 2, 4

def main(elf, out):
    p = Prx(elf)
    db = json.load(open(os.path.join(os.path.dirname(__file__), "nids.json")))
    text = p.sec(".text")
    syms = {}  # vram -> (name, type)

    for imp in p.imports():
        for vram, nid in imp.stubs:
            name = db.get(imp.lib, {}).get(f"{nid:08X}") or f"{imp.lib}_{nid:08X}"
            syms[vram] = (name, "func")

    funcs = set()
    for sec, off, ty, _, _ in p.relocs():
        if sec == ".text" and ty == R_MIPS_26:
            ins = struct.unpack_from("<I", p.data, p.v2o(off))[0]
            if ins >> 26 == 3:  # jal only; plain j may be a tail branch
                tgt = (ins & 0x3FFFFFF) << 2
                if text.addr <= tgt < text.addr + text.size:
                    funcs.add(tgt)
    funcs.add(p.e_entry)
    for f in funcs:
        syms.setdefault(f, (f"func_{f:08X}", "func"))
    syms[p.e_entry] = ("module_start", "func")

    # Hand-curated / analysis-derived names override auto names
    for extra in ("config/subsystems.txt", "config/symbols_manual.txt"):
      if not os.path.exists(extra): continue
      for l in open(extra):
            if not l.strip() or l.lstrip().startswith("//"): continue
            n, a = l.split("=")[0].strip(), int(l.split("=")[1].split(";")[0], 16)
            syms[a] = (n, "func" if "type:func" in l else "data")

    mi = p.sec(".rodata.sceModuleInfo")
    syms[mi.addr] = ("module_info", "data")

    with open(out, "w") as fp:
        for v in sorted(syms):
            n, t = syms[v]
            fp.write(f"{n} = 0x{v:08X};" + (" // type:func" if t == "func" else "") + "\n")
    nstub = sum(len(i.stubs) for i in p.imports())
    print(f"{out}: {len(funcs)} functions, {nstub} stubs")
    unnamed = [n for n, _ in syms.values() if "_" in n and n.split("_")[-1].isalnum() and n.startswith(tuple(i.lib for i in p.imports()))]
    print(f"  {nstub - len(unnamed)}/{nstub} stubs named from NID db")

if __name__ == "__main__":
    os.makedirs("config", exist_ok=True)
    main(sys.argv[1] if len(sys.argv) > 1 else "BOOT.BIN", "config/symbol_addrs.txt")
