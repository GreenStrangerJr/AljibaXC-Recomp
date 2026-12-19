#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Overview of a AljibaXC bug report folder (F12): frames in a grid, each with its
present kind from frames.txt (N new game frame, I in-between, R repeat) as a
coloured bar, and the user's clicks (report.txt) marked with red crosses on the
frames they were made on.  usage: report_sheet.py REPORT_DIR OUT.png [every]"""
import os, re, struct, sys, zlib

def read_png(p):
    d = open(p, "rb").read(); w, h = struct.unpack(">II", d[16:24]); ct = d[25]; i = 8; idat = b""
    while i < len(d):
        n = struct.unpack(">I", d[i:i+4])[0]; t = d[i+4:i+8]
        if t == b"IDAT": idat += d[i+8:i+8+n]
        i += 12 + n
    raw = zlib.decompress(idat); b = 4 if ct == 6 else 3; row = w * b + 1; px = []
    prev = bytearray(row - 1)
    for y in range(h):                       # PNG filters 0..4
        f = raw[y*row]; line = bytearray(raw[y*row+1:(y+1)*row])
        for x in range(len(line)):
            a = line[x-b] if x >= b else 0; c = prev[x-b] if x >= b else 0; up = prev[x]
            if f == 1: line[x] = (line[x] + a) & 255
            elif f == 2: line[x] = (line[x] + up) & 255
            elif f == 3: line[x] = (line[x] + (a + up) // 2) & 255
            elif f == 4:
                pa, pb, pc = abs(up - c), abs(a - c), abs(a + up - 2*c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else up if pb <= pc else c)) & 255
        prev = line; px.append(bytes(line[i] for k in range(0, len(line), b) for i in range(k, k+3)))
    return w, h, px

def main():
    d, out = sys.argv[1], sys.argv[2]; every = int(sys.argv[3]) if len(sys.argv) > 3 else 4
    kinds = {}
    for line in open(os.path.join(d, "frames.txt")):
        if line.startswith("#"): continue
        p = line.split(); kinds[int(p[0])] = int(p[2])
    clicks = {}
    if os.path.exists(os.path.join(d, "report.txt")):
        for m in re.finditer(r"frame (\d+): x (-?\d+) y (-?\d+)", open(os.path.join(d, "report.txt")).read()):
            clicks.setdefault(int(m[1]), []).append((int(m[2]), int(m[3])))
    frames = sorted(int(f[1:-4]) for f in os.listdir(d) if re.fullmatch(r"f\d+\.png", f))
    pick = [f for f in frames if f % every == 0 or f in clicks]
    tw, th, cols = 240, 136 + 6, 4
    rows = (len(pick) + cols - 1) // cols
    W, H = tw * cols, th * rows
    img = [bytearray(W * 3) for _ in range(H)]
    colour = {1: (60, 200, 60), 2: (60, 120, 255), 0: (120, 120, 120)}
    for n, f in enumerate(pick):
        w, h, px = read_png(os.path.join(d, f"f{f:03d}.png"))
        ox, oy = (n % cols) * tw, (n // cols) * th
        for y in range(136):
            src = px[y * h // 136]
            for x in range(tw):
                s = (x * w // tw) * 3; img[oy+y][(ox+x)*3:(ox+x)*3+3] = src[s:s+3]
        c = colour.get(kinds.get(f, 0), (0, 0, 0))
        for y in range(136, 142):
            for x in range(tw): img[oy+y][(ox+x)*3:(ox+x)*3+3] = bytes(c)
        for (cx, cy) in clicks.get(f, []):
            X, Y = ox + cx * tw // 480, oy + cy * 136 // 272
            for k in range(-6, 7):
                for (px_, py_) in ((X + k, Y), (X, Y + k)):
                    if 0 <= px_ < W and 0 <= py_ < H: img[py_][px_*3:px_*3+3] = b"\xff\x00\x00"
    raw = b"".join(b"\x00" + bytes(r) for r in img)
    ch = lambda t, dd: struct.pack(">I", len(dd)) + t + dd + struct.pack(">I", zlib.crc32(t + dd) & 0xffffffff)
    open(out, "wb").write(b"\x89PNG\r\n\x1a\n" + ch(b"IHDR", struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)) + ch(b"IDAT", zlib.compress(raw)) + ch(b"IEND", b""))
    print(f"{len(pick)} frames, {sum(len(v) for v in clicks.values())} clicks -> {out} (bars: green new frame, blue in-between, grey repeat)")

main()
