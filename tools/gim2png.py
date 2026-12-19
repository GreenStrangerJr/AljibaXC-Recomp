#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Save every GIM texture found in the game files as PNG (your own data).

    gim2png.py INPUT OUTDIR [--square]

INPUT is a disc image (.iso; res/psp is read from it, no mounting needed), a
folder, or a single file. Textures are found by their magic, so ones inside
.res packs and .gmo models need no unpacking first. Identical images are
written once. --square keeps only images with equal width and height.
Output goes to OUTDIR/<source file>/<name>.png; keep OUTDIR outside the repo.
"""
import hashlib, os, struct, sys, zlib

import iso_extract
import resc

MAGIC = b"MIG.00.1PSP\0"


def pictures(g, start=16, end=None):
    """(image, palette) blocks of each picture; palette is None for direct colour."""
    o, image, palette = start, None, None
    end = len(g) if end is None else end
    while o + 16 <= end:
        cid, _, size, _, header = struct.unpack_from("<HHIII", g, o)
        if size < 16 or o + size > len(g):
            break
        if cid in (2, 3):  # file and picture containers
            yield from pictures(g, o + header, o + size)
        elif cid == 4:
            image = g[o + header:o + size]
        elif cid == 5:  # may come before or after its image
            palette = g[o + header:o + size]
        o += size
    if image is not None:
        yield image, palette


def plane(block):
    """First level and frame of an image or palette block, as linear rows."""
    fmt, order, width, height = struct.unpack_from("<HHHH", block, 4)
    bpp, pitch_align, height_align = struct.unpack_from("<HHH", block, 0x0C)
    start = struct.unpack_from("<I", block, 0x1C)[0]  # first pixel, from the block header
    if fmt > 7 or not width or not height or not bpp:
        raise ValueError(f"unsupported format {fmt}")
    pitch_align = max(pitch_align, 1)
    height_align = max(height_align, 1)
    pitch = (width * bpp + 7) // 8
    pitch = (pitch + pitch_align - 1) // pitch_align * pitch_align
    rows = (height + height_align - 1) // height_align * height_align
    data = block[start:start + pitch * rows]
    if order == 1:  # swizzled: tiles of 16 bytes by 8 rows
        if len(data) < pitch * rows or pitch % 16 or rows % 8:
            raise ValueError("bad swizzled size")
        linear = bytearray(pitch * rows)
        src = 0
        for by in range(0, rows, 8):
            for bx in range(0, pitch, 16):
                for y in range(by, by + 8):
                    linear[y * pitch + bx:y * pitch + bx + 16] = data[src:src + 16]
                    src += 16
        data = bytes(linear)
    if len(data) < pitch * height:
        raise ValueError("truncated pixels")
    return fmt, width, height, bpp, pitch, data


def colour(fmt, data, offset):
    """One direct-colour pixel as RGBA bytes."""
    if fmt == 3:
        return data[offset:offset + 4]
    v = struct.unpack_from("<H", data, offset)[0]
    if fmt == 0:
        r, g, b = v & 31, v >> 5 & 63, v >> 11
        return bytes((r * 255 // 31, g * 255 // 63, b * 255 // 31, 255))
    if fmt == 1:
        r, g, b = v & 31, v >> 5 & 31, v >> 10 & 31
        return bytes((r * 255 // 31, g * 255 // 31, b * 255 // 31, 255 if v >> 15 else 0))
    return bytes(((v >> shift & 15) * 17 for shift in (0, 4, 8, 12)))


def decode(gim):
    """(width, height, RGBA bytes) for each image in a GIM."""
    for image, palette in pictures(gim):
        fmt, width, height, bpp, pitch, data = plane(image)
        out = bytearray()
        if fmt <= 3:
            step = 4 if fmt == 3 else 2
            for y in range(height):
                for x in range(width):
                    out += colour(fmt, data, y * pitch + x * step)
        else:
            if palette is None:
                raise ValueError("indexed image without palette")
            pfmt, count, _, pbpp, _, pdata = plane(palette)
            if pfmt > 3:
                raise ValueError("unsupported palette")
            table = [colour(pfmt, pdata, i * pbpp // 8) for i in range(count)]
            for y in range(height):
                for x in range(width):
                    if fmt == 4:
                        i = data[y * pitch + x // 2] >> (4 * (x & 1)) & 15
                    else:
                        size = bpp // 8
                        at = y * pitch + x * size
                        i = int.from_bytes(data[at:at + size], "little")
                    out += table[i] if i < count else b"\0\0\0\0"
        yield width, height, bytes(out)


def png(width, height, rgba):
    def chunk(tag, body):
        return struct.pack(">I", len(body)) + tag + body + struct.pack(">I", zlib.crc32(tag + body))
    raw = b"".join(b"\0" + rgba[y * width * 4:(y + 1) * width * 4] for y in range(height))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b""))


def iso_files(path, folder="PSP_GAME/USRDIR/res/psp"):
    with open(path, "rb") as f:
        f.seek(16 * iso_extract.SECTOR)
        pvd = f.read(iso_extract.SECTOR)
        if pvd[1:6] != b"CD001":
            sys.exit(f"not an ISO 9660 image: {path}")
        root = (struct.unpack_from("<I", pvd, 158)[0], struct.unpack_from("<I", pvd, 166)[0], True)
        top = iso_extract.lookup(f, root, folder)
        if top is None:
            sys.exit(f"{folder} not found in {path}")
        pending = [("", top)]
        while pending:
            prefix, (lba, size, _) = pending.pop()
            for name, entry in sorted(iso_extract.read_dir(f, lba, size).items()):
                if entry[2]:
                    pending.append((prefix + name + "/", entry))
                else:
                    f.seek(entry[0] * iso_extract.SECTOR)
                    yield prefix + name, f.read(entry[1])


def sources(path):
    if path.lower().endswith(".iso"):
        yield from iso_files(path)
    elif os.path.isdir(path):
        for folder, _, names in os.walk(path):
            for name in sorted(names):
                full = os.path.join(folder, name)
                with open(full, "rb") as f:
                    yield os.path.relpath(full, path), f.read()
    else:
        with open(path, "rb") as f:
            yield os.path.basename(path), f.read()


def textures(data):
    """(name, GIM bytes) for every GIM in a file, named from the RESC index."""
    names = {}
    if data[:4] == b"RESC":
        names = {e["offset"]: e["name"] for e in resc.parse(data)[1]}
    at = data.find(MAGIC)
    while at >= 0:
        size = struct.unpack_from("<I", data, at + 20)[0] if at + 24 <= len(data) else 0
        yield names.get(at, f"at_{at:08x}"), data[at:at + 16 + size]
        at = data.find(MAGIC, at + len(MAGIC))


def main(argv):
    square = "--square" in argv
    args = [a for a in argv[1:] if a != "--square"]
    if len(args) != 2:
        print(__doc__)
        return 2
    source, outdir = args
    seen, written, failed = set(), 0, 0
    for path, data in sources(source):
        for name, gim in textures(data):
            try:
                for index, (width, height, rgba) in enumerate(decode(gim)):
                    if square and width != height:
                        continue
                    key = (width, height, hashlib.sha1(rgba).digest())
                    if key in seen or not any(rgba[3::4]):  # duplicate or fully transparent
                        continue
                    seen.add(key)
                    folder = os.path.join(outdir, path.replace("\\", "/").replace("/", "_"))
                    os.makedirs(folder, exist_ok=True)
                    suffix = f"_{index}" if index else ""
                    with open(os.path.join(folder, f"{name}{suffix}_{width}x{height}.png"), "wb") as f:
                        f.write(png(width, height, rgba))
                    written += 1
            except (ValueError, struct.error, IndexError) as error:
                failed += 1
                print(f"skipped {path}:{name}: {error}")
    print(f"{written} PNG files in {outdir}, {failed} textures skipped")
    return 0 if written else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
