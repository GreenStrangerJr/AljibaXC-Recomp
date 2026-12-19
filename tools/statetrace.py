# SPDX-License-Identifier: GPL-2.0-or-later
"""Ordered event trace of a state-machine method: state writes, stores to
named globals, calls to named functions, task spawns (size/name/args).
Usage: statetrace.py <func> [state_offset=0x30] [self_reg=auto]"""
import glob, re, sys
sys.path.insert(0, __import__("os").path.dirname(__file__))
from prx import Prx

def body(name):
    out, on = [], False
    for f in sorted(glob.glob("asm/*.s")):
        for l in open(f):
            if l.startswith(f"glabel {name}\n"): on = True; continue
            if on and l.startswith(f"endlabel {name}"): return out
            if on:
                l = re.sub(r"/\* [0-9A-F]+ ([0-9A-F]+) [0-9A-F]+ \*/", r"\1", l).strip()
                if l and not l.startswith("nonmatching"): out.append(l)
    return out

def main(name, off="0x30", selfreg=None):
    p = Prx("BOOT.BIN")
    L = body(name)
    if not selfreg:  # the s-register that receives $a0 in the prologue
        for l in L[:30]:
            m = re.search(r"addu +(\$s\d), \$a0, \$zero", l)
            if m: selfreg = m.group(1); break
    regs, out = {}, []
    for i, l in enumerate(L):
        m = re.match(r"([0-9A-F]{8})\s+(\S+)\s*(.*)", l)
        if not m:
            continue
        a, op, args = m.groups()
        args = args.split("#")[0].strip()
        if op in ("addiu", "ori") and "$zero" in args.split(",")[1:2][0] if "," in args else False:
            r, _, v = [x.strip() for x in args.split(",")]; regs[r] = v
        if op == "sw" and f"{off}({selfreg})" in args:
            r = args.split(",")[0].strip(); out.append(f"{a}  state = {regs.get(r, r)}")
        elif op in ("sw", "sb", "sh") and "%lo(" in args:
            g = args.split("%lo(")[1].split(")")[0]; r = args.split(",")[0].strip()
            if not g.startswith("D_"): out.append(f"{a}  {g} = {regs.get(r, r)}")
        elif op == "jal" and not args.startswith("func_"):
            extra = ""
            if args == "task_add":
                for k in L[max(0, i - 12):i + 2]:
                    mm = re.search(r"%lo\((D_[0-9A-F]{8})\)", k)
                    if mm and "$a3" in k:
                        extra = " name=" + repr(p.vstr(int(mm.group(1)[2:], 16)))
            if args == "operator_new":
                for k in L[i:i + 2]:
                    mm = re.search(r"(?:addiu|ori) +\$a0, \$zero, (0x[0-9A-F]+)", k)
                    if mm: extra = " size=" + mm.group(1)
            out.append(f"{a}  call {args}{extra}")
    print("\n".join(out))

if __name__ == "__main__":
    main(*sys.argv[1:])
