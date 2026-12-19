# SPDX-License-Identifier: GPL-2.0-or-later
"""Rewrite instructions GNU as can't assemble (PSP VFPU etc.) as raw .word.

spimdisasm prints each instruction as:
    /* ROM VRAM BYTES */  mnemonic operands
where BYTES is the 4 instruction bytes in file (little-endian) order.
We assemble each file, collect the lines GNU as rejects, and replace exactly
those with `.word 0x........ /* original text */`. Repeats until clean.
"""
import re, subprocess, sys, tempfile, os

FLOAT = re.compile(r"^(\s*)/\* ([0-9A-F]+) ([0-9A-F]+) ([0-9A-F]{8}|[0-9A-F]{16}) \*/\s+\.(float|double)\s+(.*)$")
LINE = re.compile(r"^(\s*)/\* ([0-9A-F]+) ([0-9A-F]+) ([0-9A-F]{8}) \*/\s+(.*)$")
ERR = re.compile(r"^[^:]+:(\d+): Error:")
AS = os.environ.get("AS", "mips-linux-gnu-as")
ASFLAGS = ["-EL", "-march=allegrex", "-G0", "-I", "include"]

def bad_lines(path):
    with tempfile.NamedTemporaryFile(suffix=".o") as t:
        r = subprocess.run([AS, *ASFLAGS, "-o", t.name, path], capture_output=True, text=True)
    return {int(m.group(1)) for m in map(ERR.match, r.stderr.splitlines()) if m}

def fix(path):
    src = open(path).read()
    if ".set gp=64" in src:  # splat's N64 default; Allegrex is 32-bit
        open(path, "w").write(src.replace(".set gp=64\n", ""))
    # Float literals (esp. NaN payloads) don't round-trip through GNU as:
    # emit them as their exact little-endian words.
    lines, nf = src.replace(".set gp=64\n", "").split("\n"), 0
    for i, l in enumerate(lines):
        m = FLOAT.match(l)
        if m:
            ind, rom, vram, b, kind, val = m.groups()
            raw = bytes.fromhex(b)
            words = [int.from_bytes(raw[j:j + 4], "little") for j in range(0, len(raw), 4)]
            lines[i] = f"{ind}/* {rom} {vram} {b} */ .word " + ", ".join(f"0x{w:08X}" for w in words) + f"  # .{kind} {val}"
            nf += 1
    open(path, "w").write("\n".join(lines))
    if nf:
        print(f"{path}: {nf} float literals emitted as .word")
    total = 0
    for _ in range(4):
        bad = bad_lines(path)
        if not bad:
            break
        lines = open(path).read().split("\n")
        for n in bad:
            m = LINE.match(lines[n - 1])
            if not m:
                sys.exit(f"{path}:{n}: unsupported line without raw bytes: {lines[n-1]!r}")
            ind, rom, vram, b, text = m.groups()
            word = int.from_bytes(bytes.fromhex(b), "little")
            text = text.replace("/*", "").replace("*/", "").strip()
            lines[n - 1] = f"{ind}/* {rom} {vram} {b} */  .word 0x{word:08X}  # {text}"
        open(path, "w").write("\n".join(lines))
        total += len(bad)
    if bad_lines(path):
        sys.exit(f"{path}: still has unassemblable lines")
    return total

if __name__ == "__main__":
    for f in sys.argv[1:]:
        n = fix(f)
        if n:
            print(f"{f}: {n} instructions emitted as .word")
