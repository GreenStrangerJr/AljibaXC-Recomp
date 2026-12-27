#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Release checks shared by the Linux release script (recomp/linux/release_linux.sh);
the same rules as recomp/release/release_common.ps1 (Windows, Android).

    release_check.py check <folder>            refuse game data and the build machine's traces
    release_check.py sums <dist> <file>...     add or replace lines of <dist>/SHA256SUMS.txt
    release_check.py version <root>            print VERSION (MAJOR.MINOR.PATCH)

`check` refuses any file named like game data or player files (disc images, PSP
executables, BOOT.BIN, PARAM.SFO, saves, settings, captures), shaped like it by
content (a MIPS ELF, a PBP, an encrypted PSP module, a PARAM.SFO, an ISO 9660 or
CSO image), or holding this machine's home folder, project folder, user name or git e-mail
address (as UTF-8 or UTF-16), or a program that names a local folder. It prints what it refused and exits 1.
"""

import hashlib
import os
import re
import subprocess
import sys

BAD_NAMES = re.compile(
    r"(^|/)(EBOOT[^/]*|BOOT\.BIN|DATA\.BIN|PARAM\.SFO|[^/]*\.(iso|cso|pbp|prx|elf|bin|sfo|res|pmf|at3|umd))$"
    r"|(^|/)(SAVEDATA|ULES00841|ULUS10277|memstick|ms0|PSP_GAME|USRDIR|captures)(/|$)"
    r"|(^|/)(settings\.ini|aljibaxc\.log)$", re.IGNORECASE)


# A path with a drive letter in a program or library (not the Windows folder), or a
# Windows drive mounted in WSL.
LOCAL_PATH = re.compile(
    rb"[A-Za-z]:(?:/(?!/)|\\+)(?!(?i:windows)[\\/]|build//)[A-Za-z0-9_. ()-]{2,}[\\/]+[A-Za-z0-9_. ()-]{2,}"
    rb"|(?<![A-Za-z0-9_./-])/mnt/[a-z]/[A-Za-z0-9_. -]{2,}"
    rb"|[A-Za-z]\x00:\x00(?:/\x00(?!/)|(?:\\\x00)+)(?!(?i:w\x00i\x00n\x00d\x00o\x00w\x00s\x00)[\\/]|b\x00u\x00i\x00l\x00d\x00/\x00/)"
    rb"(?:[A-Za-z0-9_. ()-]\x00){2,}(?:[\\/]\x00)+(?:[A-Za-z0-9_. ()-]\x00){2,}")


def private_needles():
    texts = set()
    user = os.environ.get("USER") or os.environ.get("LOGNAME") or ""
    home = os.path.expanduser("~")
    if user and user != "root":
        texts.update({f"/home/{user}/", f"\\Users\\{user}\\", f"/Users/{user}/", f"/mnt/c/Users/{user}/"})
    if home and home not in ("/", "/root"):
        texts.add(home.rstrip("/") + "/")
    # This project's folder.
    texts.add(os.path.dirname(os.path.dirname(os.path.abspath(__file__))) + "/")
    try:
        mail = subprocess.run(["git", "config", "user.email"], capture_output=True, text=True).stdout.strip()
        if mail:
            texts.add(mail)
    except OSError:
        pass
    needles = []
    for t in sorted(texts):
        needles.append((t.encode("utf-8"), f"'{t}'"))
        needles.append((t.encode("utf-16-le"), f"'{t}' (UTF-16)"))
    return needles


def find_any(path, needles):
    longest = max((len(n) for n, _ in needles), default=1)
    keep = b""
    with open(path, "rb") as f:
        while True:
            block = f.read(4 << 20)
            if not block:
                return None
            data = keep + block
            for n, label in needles:
                if n in data:
                    return label
            keep = data[-(longest - 1):] if longest > 1 else b""


def check(folder):
    folder = os.path.abspath(folder)
    needles = private_needles()
    problems, count = [], 0
    for top, dirs, files in os.walk(folder):
        for name in files:
            path = os.path.join(top, name)
            rel = os.path.relpath(path, folder).replace(os.sep, "/")
            count += 1
            if os.path.islink(path):
                continue
            if BAD_NAMES.search(rel):
                problems.append(f"{rel}: named like game data or player files")
                continue
            with open(path, "rb") as f:
                head = f.read(0x8006)
            if len(head) >= 20 and head[:4] == b"\x7fELF" and head[18] == 8 and head[19] == 0:
                problems.append(f"{rel}: a MIPS ELF (a PSP executable)")
                continue
            if head[:4] in (b"\0PBP", b"~PSP", b"\0PSF", b"CISO", b"PSAR"):
                problems.append(f"{rel}: a PSP file ({head[:4]!r})")
                continue
            if len(head) >= 0x8006 and head[0x8001:0x8006] == b"CD001":
                problems.append(f"{rel}: a disc image (ISO 9660)")
                continue
            label = find_any(path, needles) if needles else None
            if label:
                problems.append(f"{rel}: contains {label} (the build machine's folders or account)")
                continue
            if head[:4] == b"\x7fELF" or head[:2] == b"MZ":
                with open(path, "rb") as f:
                    if LOCAL_PATH.search(f.read()):
                        problems.append(f"{rel}: names a local folder")
    if problems:
        print("the package was refused:\n  " + "\n  ".join(problems), file=sys.stderr)
        return 1
    print(f"{count} files checked: no game data, nothing of this machine")
    return 0


def sums(dist, files):
    out = os.path.join(dist, "SHA256SUMS.txt")
    entries = {}
    if os.path.exists(out):
        for line in open(out, encoding="utf-8"):
            m = re.match(r"^([0-9a-f]{64})  (.+)$", line.rstrip("\r\n"))
            if m:
                entries[m.group(2)] = m.group(1)
    for f in files:
        h = hashlib.sha256()
        with open(f, "rb") as data:
            for block in iter(lambda: data.read(1 << 20), b""):
                h.update(block)
        entries[os.path.basename(f)] = h.hexdigest()
    lines = [f"{h}  {n}" for n, h in entries.items() if os.path.exists(os.path.join(dist, n))]
    with open(out, "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    for line in lines:
        print("  " + line)
    return 0


def version(root):
    v = open(os.path.join(root, "VERSION"), encoding="utf-8").readline().strip()
    if not (re.fullmatch(r"\d+\.\d+\.\d+", v) or re.fullmatch(r"\d+\.\d{2}", v)):
        print(f"VERSION must be MAJOR.MINOR.PATCH (0.10.1) or MAJOR.NN (1.00, 1.01, ...), not '{v}'", file=sys.stderr)
        return 1
    print(v)
    return 0


def main(argv):
    if len(argv) >= 3 and argv[1] == "check":
        return check(argv[2])
    if len(argv) >= 4 and argv[1] == "sums":
        return sums(argv[2], argv[3:])
    if len(argv) == 3 and argv[1] == "version":
        return version(argv[2])
    print(__doc__.strip(), file=sys.stderr)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
