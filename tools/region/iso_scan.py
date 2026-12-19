# AljibaXC region analysis (docs/REGION_SUPPORT.md). Read-only ISO 9660 reader: lists every file (path, size, SHA-1) into <out>/files.tsv and extracts SYSDIR, the ELFs and PARAM.SFO.
# Usage: python3 -I iso_scan.py IMAGE.iso OUTDIR
"""Read-only ISO 9660 scan: lists every file (path, size, sha1) and extracts the
executables and metadata (SYSDIR *.BIN, PARAM.SFO, *.ELF, *.PRX) of one image.
Usage: iso_scan.py IMAGE OUTDIR"""
import hashlib, os, struct, sys

iso_path, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
SECTOR = 2048
f = open(iso_path, "rb")

def read(lba, size):
    f.seek(lba * SECTOR)
    return f.read(size)

pvd = read(16, SECTOR)
assert pvd[1:6] == b"CD001", "not ISO 9660"
root = pvd[156:156 + 34]

def entries(lba, size):
    data = read(lba, size)
    i = 0
    while i < len(data):
        n = data[i]
        if n == 0:
            i = (i // SECTOR + 1) * SECTOR
            continue
        rec = data[i:i + n]
        elba, esize = struct.unpack_from("<I", rec, 2)[0], struct.unpack_from("<I", rec, 10)[0]
        flags, nlen = rec[25], rec[32]
        name = rec[33:33 + nlen]
        i += n
        if name in (b"\x00", b"\x01"):
            continue
        yield name.decode("ascii", "replace").split(";")[0], elba, esize, bool(flags & 2)

files = []
def walk(lba, size, prefix):
    for name, elba, esize, is_dir in entries(lba, size):
        path = f"{prefix}/{name}" if prefix else name
        if is_dir:
            walk(elba, esize, path)
        else:
            files.append((path, elba, esize))
walk(struct.unpack_from("<I", root, 2)[0], struct.unpack_from("<I", root, 10)[0], "")

EXTRACT = lambda p: (p.startswith("PSP_GAME/SYSDIR/") or p.upper().endswith((".ELF", ".PRX", "PARAM.SFO")))
with open(os.path.join(out, "files.tsv"), "w") as lst:
    for path, lba, size in sorted(files):
        h = hashlib.sha1()
        f.seek(lba * SECTOR)
        left = size
        keep = EXTRACT(path)
        chunks = []
        while left:
            b = f.read(min(left, 1 << 20))
            if not b:
                break
            h.update(b)
            if keep:
                chunks.append(b)
            left -= len(b)
        lst.write(f"{path}\t{size}\t{h.hexdigest()}\n")
        if keep:
            dst = os.path.join(out, "files", path)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, "wb").write(b"".join(chunks))
print(out, len(files), "files")
