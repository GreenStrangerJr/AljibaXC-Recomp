# SPDX-License-Identifier: GPL-2.0-or-later
"""Parser for the game's RESC resource packs (*.res), format version "1.20".

Layout:
  0x00  "RESC"
  0x04  u32 entry count
  0x08  char[8] version ("1.20")
  0x10  entries, 0x20 bytes each:
          +0x00 char[8] name, byte-reversed, NUL-padded
          +0x08 char[4] type, byte-reversed (e.g. "gmo", "gim")
          +0x0C u32 size
          +0x10 u32 offset (from file start)
          +0x14 u32 flags
          +0x18 8 bytes zero
Usage: resc.py list FILE...       list entries with detected payload format
       resc.py info FILE...       per-entry metadata (GIM size/format, GMO counts,
                                  SEPK sound counts, MED header)
       resc.py extract FILE OUTDIR   write entries as NAME.TYPE (your own data)
"""
import os, struct, sys

MAGICS = {
    b"OMG.00.1PSP": "GMO model",
    b"MIG.00.1PSP": "GIM texture",
    b"RESC": "nested RESC pack",
    b"RIFF": "RIFF",
    b"PSMF": "PSMF movie",
    b"VAGp": "VAG audio",
    b"\x89PNG": "PNG",
}

def rev(b):
    return b[::-1].split(b"\0")[0].decode("latin-1") if b[::-1].strip(b"\0") else ""

def parse(data):
    if data[:4] != b"RESC":
        raise ValueError("not a RESC pack")
    count = struct.unpack_from("<I", data, 4)[0]
    ver = data[8:16].split(b"\0")[0].decode()
    entries = []
    for i in range(count):
        o = 0x10 + i * 0x20
        name = data[o:o + 8][::-1].strip(b"\0").decode("latin-1")
        typ = data[o + 8:o + 12][::-1].strip(b"\0").decode("latin-1")
        size, off, flags = struct.unpack_from("<III", data, o + 12)
        entries.append(dict(name=name, type=typ, size=size, offset=off, flags=flags))
    return ver, entries

def detect(data, e):
    head = data[e["offset"]:e["offset"] + 16]
    for m, n in MAGICS.items():
        if head.startswith(m):
            return n
    return "unknown: " + head[:8].hex()

GIM_FMT = {0: "RGBA5650", 1: "RGBA5551", 2: "RGBA4444", 3: "RGBA8888",
           4: "Index4", 5: "Index8", 6: "Index16", 7: "Index32"}

def gim_info(g):
    """GIM chunks: u16 id, u16 pad, u32 size, u32 size again, u32 header offset."""
    out = []
    def walk(o, end):
        while o + 16 <= end:
            cid, _, size, _, hdr = struct.unpack_from("<HHIII", g, o)
            if size == 0:
                break
            if cid in (4, 5):
                fmt, _order, w, h = struct.unpack_from("<HHHH", g, o + hdr + 4)
                out.append(("image" if cid == 4 else "palette", GIM_FMT.get(fmt, fmt), w, h))
            if cid in (2, 3):
                walk(o + hdr, o + size)
            o += size
    walk(16, len(g))
    imgs = [f"{w}x{h} {f}" for k, f, w, h in out if k == "image"]
    return ", ".join(imgs) or "no image block"

def gmo_info(g):
    """GMO chunks: u16 id, u16 header size, u32 total size. Counts per id."""
    ids = {}
    def walk(o, end):
        while o + 8 <= end:
            cid, hsz, size = struct.unpack_from("<HHI", g, o)
            if size < 8 or o + size > end:
                break
            ids[cid] = ids.get(cid, 0) + 1
            if hsz and hsz < size:
                walk(o + hsz, o + size)
            o += size
    walk(16, len(g))
    return (f"bones {ids.get(4, 0)}, motions {ids.get(0xB, 0)}, curves {ids.get(0xC, 0)}, "
            f"embedded GIM {g.count(b'MIG.00.1PSP')}")

def info(data, e):
    b = data[e["offset"]:e["offset"] + e["size"]]
    if b.startswith(b"MIG.00.1PSP"):
        return "GIM " + gim_info(b)
    if b.startswith(b"OMG.00.1PSP"):
        return "GMO " + gmo_info(b)
    if b.startswith(b"SEPK"):
        return f"SEPK sound pack: {struct.unpack_from('<I', b, 8)[0]} entries, {b.count(b'VAGp')} VAG clips"
    if e["type"] == "med":
        n, m = struct.unpack_from("<II", b, 0)
        fl = struct.unpack_from("<3f", b, 0xC)
        return f"MED: {n} motions, second count {m}, floats {fl}"
    if b.startswith(b"HTAT"):
        return f"HTAT {b[4:8].decode()}: {struct.unpack_from('<II', b, 8)}"
    return detect(data, e)

def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    cmd = sys.argv[1]
    if cmd == "list":
        for f in sys.argv[2:]:
            data = open(f, "rb").read()
            ver, ents = parse(data)
            print(f"== {f}: version {ver}, {len(ents)} entries")
            for e in ents:
                print(f"  {e['name']:10} .{e['type']:4} off {e['offset']:#09x} size {e['size']:#08x} flags {e['flags']:#x}  {detect(data, e)}")
    elif cmd == "info":
        for f in sys.argv[2:]:
            data = open(f, "rb").read()
            ver, ents = parse(data)
            print(f"== {f}: version {ver}, {len(ents)} entries")
            for e in ents:
                print(f"  {e['name']:10} .{e['type']:4} {info(data, e)}")
    elif cmd == "extract":
        f, out = sys.argv[2], sys.argv[3]
        data = open(f, "rb").read()
        os.makedirs(out, exist_ok=True)
        for e in parse(data)[1]:
            with open(os.path.join(out, f"{e['name']}.{e['type']}"), "wb") as fp:
                fp.write(data[e["offset"]:e["offset"] + e["size"]])

if __name__ == "__main__":
    main()
