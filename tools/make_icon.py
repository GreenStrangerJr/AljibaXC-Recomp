#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Make the program icon from a texture on your own disc image.

    make_icon.py GAME.ISO [PACK TEXTURE]

Writes recomp/android/icon.png (ignored by git). NOT USED any more: the builds
take the project's own icon, recomp/icon/aljibaxc_icon.png. Default: the moon, texture "moon" in ST/PACK_S7A1.RES.
"""
import os, sys

import gim2png

ICON = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "recomp", "android", "icon.png")


def main(argv):
    if len(argv) not in (2, 4):
        print(__doc__)
        return 2
    pack, texture = argv[2:] if len(argv) == 4 else ("ST/PACK_S7A1.RES", "moon")
    for path, data in gim2png.iso_files(argv[1]):
        if path.replace("/", "_").upper() != pack.replace("/", "_").upper():
            continue
        for name, gim in gim2png.textures(data):
            if name == texture:
                width, height, rgba = next(gim2png.decode(gim))
                with open(ICON, "wb") as f:
                    f.write(gim2png.png(width, height, rgba))
                print(f"{os.path.normpath(ICON)}: {pack} {texture}, {width}x{height}")
                return 0
    print(f"texture {texture} in {pack} not found")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
