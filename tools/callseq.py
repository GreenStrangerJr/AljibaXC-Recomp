# SPDX-License-Identifier: GPL-2.0-or-later
"""Condensed view of a function: labels, branches, calls with argument
setup (a0-a3 constants/symbols tracked through lui/addiu/ori/addu), and
global loads/stores. Usage: callseq.py <func_name>"""
import glob, re, sys

def body(name):
    out, on = [], False
    for f in sorted(glob.glob("asm/*.s")):
        for l in open(f):
            if re.match(rf"^glabel {re.escape(name)}$", l): on = True; continue
            if on and l.startswith(f"endlabel {name}"): return out
            if on: out.append(l.rstrip())
    return out

INS = re.compile(r"^\s*/\* [0-9A-F]+ ([0-9A-F]{8}) [0-9A-F]+ \*/\s+(\S+)\s*(.*)$")
def main(name):
    regs = {}
    for l in body(name):
        if l.lstrip().startswith((".L", "alabel")):
            print(l.strip()); continue
        m = INS.match(l)
        if not m: continue
        addr, op, args = m.groups()
        args = args.split("#")[0].strip()
        a = [x.strip() for x in args.split(",")]
        if op == "lui":
            regs[a[0]] = a[1].replace("%hi(", "").rstrip(")") if "%hi" in a[1] else a[1]
        elif op in ("addiu", "ori") and len(a) == 3:
            if a[1] == "$zero": regs[a[0]] = a[2]
            elif "%lo(" in a[2]: regs[a[0]] = "&" + a[2].split("%lo(")[1].rstrip(")")
            elif a[1] in regs and op == "ori": regs[a[0]] = f"{regs[a[1]]}|{a[2]}"
            else: regs[a[0]] = f"{a[1]}+{a[2]}"
        elif op == "addu" and len(a) == 3:
            regs[a[0]] = regs.get(a[1] if a[2] == "$zero" else a[2], a[1] if a[2] == "$zero" else f"{a[1]}+{a[2]}") if "$zero" in a[1:] else f"{a[1]}+{a[2]}"
            if a[1:] == ["$zero", "$zero"]: regs[a[0]] = "0"
        elif op in ("lw", "lbu", "lb", "lhu", "lh") and "%lo(" in args:
            regs[a[0]] = f"[{a[1].split('%lo(')[1].split(')')[0]}]"
            print(f"  {addr}  {a[0]} = {op} {regs[a[0]]}")
        elif op in ("sw", "sb", "sh") and "%lo(" in args:
            print(f"  {addr}  {op} {regs.get(a[0], a[0])} -> {a[1].split('%lo(')[1].split(')')[0]}")
        elif op in ("lw", "lbu", "lb") :
            regs[a[0]] = f"*({a[1]})"
        if op in ("jal", "j", "jalr"):
            pend = (addr, op, a[0])
            continue
        if op.startswith("b") or op in ("jr",):
            print(f"  {addr}  {op} {args}")
        if 'pend' in dir() and pend:
            pass
    return

# second pass for calls: delay slot handled by recording call after next ins
def calls(name):
    regs, lines, pend = {}, body(name), None
    out = []
    for l in lines:
        m = INS.match(l)
        if not m:
            if l.lstrip().startswith((".L", "alabel")): out.append(l.strip())
            continue
        addr, op, args = m.groups()
        a = [x.strip() for x in args.split("#")[0].split(",")]
        def setr(r, v): regs[r] = v
        if op == "lui": setr(a[0], a[1].replace("%hi(", "").replace(">> 16)", "").strip("( )") if "%hi" not in a[1] else "hi:" + a[1][4:-1])
        elif op in ("addiu", "ori") and len(a) == 3:
            if "%lo(" in a[2]: setr(a[0], "&" + a[2].split("%lo(")[1].rstrip(")"))
            elif a[1] == "$zero": setr(a[0], a[2])
            elif op == "ori" and a[1] in regs: setr(a[0], a[2].split("&")[0].strip("( "))
            else: setr(a[0], f"{a[1]}+{a[2]}")
        elif op == "addu" and len(a) == 3:
            if a[1:] == ["$zero", "$zero"]: setr(a[0], "0")
            elif a[2] == "$zero": setr(a[0], regs.get(a[1], a[1]))
            else: setr(a[0], f"{a[1]}+{a[2]}")
        elif op in ("lw", "lbu", "lb", "lhu", "lh"):
            setr(a[0], f"[{a[1].split('%lo(')[1].split(')')[0]}]" if "%lo(" in a[1] else f"*{a[1]}")
            if "%lo(" in a[1]: out.append(f"  {addr}  {a[0]} = {regs[a[0]]}")
        elif op in ("sw", "sb", "sh") and "%lo(" in a[1]:
            out.append(f"  {addr}  {a[1].split('%lo(')[1].split(')')[0]} = {regs.get(a[0], a[0])}  ({op})")
        elif op.startswith("b") and op not in ("break",):
            out.append(f"  {addr}  {op} {', '.join(regs.get(x, x) if x.startswith('$') else x for x in a)}")
        elif op == "jr" and a[0] == "$ra":
            out.append(f"  {addr}  return v0={regs.get('$v0','?')}")
        if pend:
            paddr, pop, tgt = pend
            argv = [regs.get(r, r) for r in ("$a0", "$a1", "$a2", "$a3")]
            out.append(f"  {paddr}  {'CALL' if pop!='j' else 'TAIL'} {tgt}({', '.join(argv)})")
            for r in ("$v0", "$v1", "$a0", "$a1", "$a2", "$a3", "$t0", "$t1", "$t2", "$t3"):
                regs.pop(r, None)
            regs["$v0"] = f"ret({tgt})"
            pend = None
        if op in ("jal", "j", "jalr"):
            pend = (addr, op, a[0])
    return out

if __name__ == "__main__":
    print("\n".join(calls(sys.argv[1])))
