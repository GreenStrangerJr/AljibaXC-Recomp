#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Unpacks the newest test build on a Linux device (the Steam Deck) and starts it:
# the counterpart of ALJIBAXC_BUILDS_DIR in release_linux.sh (docs/RELEASING.md).
#
#   unpack_build.sh [--no-run] [DIR]
#
# DIR (default ~/Desktop/dev) is where the builds arrive, e.g. by LocalSend:
# AljibaXC-<version>-linux-x86_64-<commit>.tar.gz and its .sha256. The newest one is
# checked and unpacked into DIR/<its name>/, a folder of its own, then:
#   - the disc image: DIR/game.iso (any *.iso in DIR) is linked into its game
#     folder (a hard link: no copy, no extra space);
#   - the saves: copied from the newest earlier build in DIR, else from DIR/saves;
#   - settings.ini is not copied: each build starts with the defaults.
# Then it starts the game, its output also in run.txt (--no-run: unpack only).
set -euo pipefail
RUN=1; DIR=$HOME/Desktop/dev
for a in "$@"; do
    case "$a" in
        --no-run) RUN=0 ;;
        -h|--help) sed -n '3,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) DIR=$a ;;
    esac
done
fail() { echo "unpack_build: $*" >&2; exit 1; }
[ -d "$DIR" ] || fail "$DIR not found"
cd "$DIR"

TAR=$(ls -t AljibaXC-*-linux-x86_64*.tar.gz 2>/dev/null | head -1 || true)
[ -n "$TAR" ] || fail "no AljibaXC-*-linux-x86_64*.tar.gz in $DIR"
NAME=${TAR%.tar.gz}
echo "build: $TAR"
if [ -f "$TAR.sha256" ]; then
    sha256sum -c "$TAR.sha256" || fail "$TAR does not match $TAR.sha256: send it again"
else
    echo "note: no $TAR.sha256 next to it: not checked"
fi
[ ! -e "$NAME" ] || fail "$DIR/$NAME exists already: this build was unpacked before (remove that folder to unpack it again)"

# The newest earlier build (for its saves), before the new folder exists.
PREV=$(ls -td AljibaXC-*-linux-x86_64*/ 2>/dev/null | head -1 || true); PREV=${PREV%/}

mkdir "$NAME"
tar -xzf "$TAR" -C "$NAME" --strip-components=1
[ -x "$NAME/AljibaXC" ] || fail "$TAR holds no AljibaXC"

ISO=$(ls game.iso 2>/dev/null || ls -- *.iso 2>/dev/null | head -1 || true)
if [ -n "$ISO" ]; then
    ln "$ISO" "$NAME/game/$ISO" 2>/dev/null || cp "$ISO" "$NAME/game/$ISO"
    echo "disc image: $DIR/$ISO"
else
    echo "note: no disc image in $DIR: put it there as game.iso (once), or into $NAME/game"
fi

if [ -n "$PREV" ] && [ -d "$PREV/saves/PSP" ]; then SAVES=$PREV/saves/PSP
elif [ -d saves/PSP ]; then SAVES=saves/PSP
else SAVES=""; fi
if [ -n "$SAVES" ]; then
    cp -r "$SAVES" "$NAME/saves/"
    echo "saves: copied from $DIR/$SAVES"
else
    echo "note: no saves to copy (none in an earlier build or in $DIR/saves/PSP)"
fi

echo "unpacked: $DIR/$NAME"
[ $RUN = 1 ] || exit 0
cd "$NAME"
echo "starting; the output also goes to $DIR/$NAME/run.txt"
./AljibaXC 2>&1 | tee run.txt
