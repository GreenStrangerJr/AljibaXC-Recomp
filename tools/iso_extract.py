#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Extract files from a PSP disc image (ISO 9660) without mounting it.

    iso_extract.py game.iso PSP_GAME/SYSDIR/BOOT.BIN out/BOOT.BIN [more pairs...]

A source path ending in "/" is a directory: its files (not subdirectories) go
into the destination directory. Paths are matched case-insensitively. Exit code 1 if any requested file is missing;
files that exist are still extracted.
"""
import struct, sys

SECTOR = 2048

def read_dir(f, lba, size):
    entries = {}
    f.seek(lba * SECTOR)
    data = f.read(size)
    o = 0
    while o < len(data):
        n = data[o]
        if n == 0:                                   # records never cross a sector boundary
            o = (o // SECTOR + 1) * SECTOR
            continue
        rec = data[o:o + n]
        e_lba = struct.unpack_from("<I", rec, 2)[0]
        e_size = struct.unpack_from("<I", rec, 10)[0]
        flags = rec[25]
        name_len = rec[32]
        name = rec[33:33 + name_len]
        if name not in (b"\x00", b"\x01"):
            nm = name.decode("ascii", "replace").split(";")[0].rstrip(".")
            entries[nm.upper()] = (e_lba, e_size, bool(flags & 2))
        o += n
    return entries

def lookup(f, root, path):
    lba, size, is_dir = root
    for part in [p for p in path.replace("\\", "/").split("/") if p]:
        if not is_dir:
            return None
        ents = read_dir(f, lba, size)
        hit = ents.get(part.upper())
        if hit is None:
            return None
        lba, size, is_dir = hit
    return (lba, size, is_dir)

def main(argv):
    if len(argv) < 4 or len(argv) % 2:
        print(__doc__)
        return 2
    missing = 0
    with open(argv[1], "rb") as f:
        f.seek(16 * SECTOR)
        pvd = f.read(SECTOR)
        if pvd[1:6] != b"CD001":
            print("not an ISO 9660 image:", argv[1])
            return 2
        rec = pvd[156:156 + 34]
        root = (struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0], True)
        pairs = list(zip(argv[2::2], argv[3::2]))
        for src, dst in list(pairs):
            if not src.endswith("/"):
                continue
            pairs.remove((src, dst))
            hit = lookup(f, root, src)
            if not hit or not hit[2]:
                print("not found on the disc:", src)
                missing += 1
                continue
            import os
            os.makedirs(dst, exist_ok=True)
            for nm, (e_lba, e_size, e_dir) in sorted(read_dir(f, hit[0], hit[1]).items()):
                if not e_dir:
                    pairs.append((src + nm, os.path.join(dst, nm)))
        for src, dst in pairs:
            hit = lookup(f, root, src)
            if not hit or hit[2]:
                print("not found on the disc:", src)
                missing += 1
                continue
            lba, size, _ = hit
            f.seek(lba * SECTOR)
            with open(dst, "wb") as out:
                left = size
                while left:
                    chunk = f.read(min(left, 1 << 20))
                    out.write(chunk)
                    left -= len(chunk)
            if len(pairs) < 20:
                print(f"{src} -> {dst} ({size} bytes)")
    return 1 if missing else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv))
