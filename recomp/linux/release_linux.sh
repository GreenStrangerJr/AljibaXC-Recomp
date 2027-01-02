#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds a Linux release: AljibaXC-<version>-linux-x86_64.tar.gz, a portable folder
# (AljibaXC, lib/ with SDL3 and FFmpeg, licenses), checked for game data, with
# SHA-256 checksums - the counterpart of recomp/windows/release_windows.ps1.
#
#   recomp/linux/release_linux.sh --iso /path/to/game.iso --iso-us us.iso [--iso-kr korea.iso] [--jobs N] [--no-container] [--skip-build]
#
# Every release in one package: Europe (disc and PSN), the USA (disc and PSN) and Korea
# (it runs the US code; --iso-kr adds its own SotN overlays). The US and Korean disc
# images can be left out once a build used them (deps/us). --region eu or us packs one
# region only (AljibaXC-<version>-<EU|US>-linux-x86_64.tar.gz; us: --iso-us, no --iso).
#
# The build runs in the Steam Runtime 3 "sniper" SDK container (Debian 11,
# glibc 2.31), as Yakumo's Linux releases do, so the program starts on the Steam
# Deck and on any distribution from about 2021 on. Needs podman (or docker);
# ALJIBAXC_CONTAINER=docker|podman chooses. --no-container builds with this machine's
# own tools instead (for a quick test: the result needs a glibc as new as this
# machine's). --skip-build packs the last build again.
#
# The game code is generated from your disc image inside the build; nothing from
# the disc goes into the package. The checkout must have no uncommitted changes,
# and docs/releases/v<version>.md must exist. Result: dist/release/.
set -euo pipefail
trap 'echo "release_linux: stopped at line $LINENO: $BASH_COMMAND" >&2' ERR
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
ISO=""; ISO_US=""; ISO_KR=""; JOBS=0; CONTAINER=1; BUILD_IT=1; REGION=all
IMAGE=${ALJIBAXC_SDK_IMAGE:-registry.gitlab.steamos.cloud/steamrt/sniper/sdk:latest}
while [ $# -gt 0 ]; do
    case "$1" in
        --iso) ISO=$(realpath "$2"); shift ;;
        --region) REGION=$2; shift ;;
        --iso-kr) ISO_KR=$(realpath "$2"); shift ;;
        --iso-us) ISO_US=$(realpath "$2"); shift ;;
        --iso-us) echo "--iso-us is no longer used: the US release is its own package (--region us --iso <US disc image>)"; exit 2 ;;
        --jobs) JOBS=$2; shift ;;
        --no-container) CONTAINER=0 ;;
        --skip-build) BUILD_IT=0 ;;
        *) echo "unknown option $1"; exit 2 ;;
    esac
    shift
done
case "$REGION" in all|eu|us) ;; *) echo "--region: all, eu or us"; exit 2 ;; esac
EU_TEXT="Europe, ULES00841, version 1.03 (the disc or the PSN image)"
US_TEXT="USA, ULUS10277, version 1.02 (the disc or the PSN image), or Korea, ULKS46155, version 2.00"
if [ "$REGION" = us ]; then
    BUILD_DIR=build-us; DIST_NAME=AljibaXC-US; NAME_REGION=-US
    RELEASES=$US_TEXT; SAVE_FOLDER="ULUS10277 or ULKS46155"
elif [ "$REGION" = eu ]; then
    BUILD_DIR=build; DIST_NAME=AljibaXC; NAME_REGION=-EU
    RELEASES=$EU_TEXT; SAVE_FOLDER=ULES00841
else
    BUILD_DIR=build; DIST_NAME=AljibaXC; NAME_REGION=
    RELEASES="$EU_TEXT, $US_TEXT"; SAVE_FOLDER="ULES00841, ULUS10277 or ULKS46155"
fi
step() { echo; echo "== $*"; }
fail() { echo "release_linux: $*" >&2; exit 1; }

step "checks"
VERSION=$(python3 "$ROOT/tools/release_check.py" version "$ROOT") || exit 1
dirty=$(git -C "$ROOT" status --porcelain --untracked-files=no)
[ -z "$dirty" ] || fail "the checkout has uncommitted changes; a release is built from committed source only:
$dirty"
NOTES=$ROOT/docs/releases/v$VERSION.md
[ -f "$NOTES" ] || fail "no release notes: $NOTES"
git -C "$ROOT" tag --points-at HEAD | grep -qx "v$VERSION" || echo "note: HEAD is not tagged v$VERSION yet (tag it when you publish)"
echo "version $VERSION"

if [ $BUILD_IT = 1 ]; then
    if [ "$REGION" != us ]; then
        [ -n "$ISO" ] || fail "--iso <your European disc image> is needed to generate the game code"
        [ -f "$ISO" ] || fail "$ISO not found"
    fi
    if [ "$REGION" != eu ] && [ -z "$ISO_US" ] && [ ! -f "$ROOT/deps/us/BOOT.BIN" ]; then
        fail "--iso-us <your US disc image> is needed (the first time) for the US release's code"
    fi
    ARGS=(--region "$REGION" --aot); [ "$REGION" = us ] || ARGS+=(--iso "$ISO"); [ "$JOBS" -gt 0 ] && ARGS+=(--jobs "$JOBS")
    if [ -n "$ISO_US" ]; then [ -f "$ISO_US" ] || fail "$ISO_US not found"; ARGS+=(--iso-us "$ISO_US"); fi
    if [ -n "$ISO_KR" ]; then [ -f "$ISO_KR" ] || fail "$ISO_KR not found"; ARGS+=(--iso-kr "$ISO_KR"); fi
    if [ $CONTAINER = 1 ]; then
        step "build in the Steam Runtime sniper SDK ($IMAGE)"
        if [ -n "${ALJIBAXC_CONTAINER:-}" ]; then ENGINE=$ALJIBAXC_CONTAINER
        elif command -v podman >/dev/null; then ENGINE=podman
        elif command -v docker >/dev/null; then ENGINE=docker
        else fail "podman or docker is needed (or --no-container)"; fi
        if [ "$ENGINE" = podman ]; then USERARGS=(--userns=keep-id); else USERARGS=(--user "$(id -u):$(id -g)"); fi
        # The checkout at /src/aljibaxc and the disc image at /src/disc.iso: build paths
        # end up inside the libraries (FFmpeg's configuration, the Vulkan loader's
        # folders), and these name nobody (a path in the home folder names its
        # owner). HOME in the checkout's deps/ so pip and vcpkg caches stay with it.
        CROOT=/src/aljibaxc
        CARGS=(--region "$REGION" --aot); MOUNTS=(); [ "$JOBS" -gt 0 ] && CARGS+=(--jobs "$JOBS")
        if [ "$REGION" != us ]; then CARGS+=(--iso /src/disc.iso); MOUNTS+=(-v "$ISO:/src/disc.iso:ro"); fi
        if [ -n "$ISO_US" ]; then CARGS+=(--iso-us /src/disc-us.iso); MOUNTS+=(-v "$ISO_US:/src/disc-us.iso:ro"); fi
        if [ -n "$ISO_KR" ]; then CARGS+=(--iso-kr /src/disc-kr.iso); MOUNTS+=(-v "$ISO_KR:/src/disc-kr.iso:ro"); fi
        mkdir -p "$ROOT/deps/sdk-home"
        "$ENGINE" run --rm "${USERARGS[@]}" -v "$ROOT:$CROOT" "${MOUNTS[@]}" -w "$CROOT" \
            -e HOME="$CROOT/deps/sdk-home" -e ALJIBAXC_CLEAN_RPATH=ON "$IMAGE" bash -c '
                set -e
                args=("$@")
                # CMake 3.20 or newer and ninja: the SDK'"'"'s own when new enough, else from pip.
                need=0; v=$(cmake --version 2>/dev/null | sed -n "1s/[^0-9]*\([0-9]*\)\.\([0-9]*\).*/\1 \2/p")
                set -- $v; if [ -z "$v" ] || [ "$1" -lt 3 ] || { [ "$1" -eq 3 ] && [ "$2" -lt 20 ]; }; then need=1; fi
                if [ $need = 1 ] || ! command -v ninja >/dev/null; then
                    python3 -m pip install --user --quiet cmake ninja
                    export PATH=$HOME/.local/bin:$PATH
                fi
                # Python 3.10 or newer (vcpkg builds meson for SDL3 and needs it; the
                # SDK has 3.9): a standalone one fetched by uv, kept in deps/sdk-home.
                if ! python3 -c "import sys; sys.exit(sys.version_info < (3, 10))"; then
                    export PATH=$HOME/.local/bin:$PATH
                    command -v uv >/dev/null || python3 -m pip install --user --quiet uv \
                        || curl -LsSf https://astral.sh/uv/install.sh | env UV_NO_MODIFY_PATH=1 sh
                    uv python install --quiet 3.12
                    export PATH="$(dirname "$(uv python find 3.12)"):$PATH"
                fi
                echo "python: $(python3 --version)"
                # nasm for FFmpeg'"'"'s assembly (not in the SDK): Debian 11'"'"'s package,
                # built for the same glibc as the SDK, unpacked into deps/sdk-home.
                if ! command -v nasm >/dev/null; then
                    if [ ! -x "$HOME/nasm/usr/bin/nasm" ]; then
                        curl -LsSf -o "$HOME/nasm.deb" https://deb.debian.org/debian/pool/main/n/nasm/nasm_2.15.05-1_amd64.deb
                        dpkg-deb -x "$HOME/nasm.deb" "$HOME/nasm"; rm -f "$HOME/nasm.deb"
                    fi
                    export PATH=$HOME/nasm/usr/bin:$PATH
                fi
                echo "nasm: $(nasm -v)"
                # The SDK'"'"'s default g++ is 10 (no std::bit_cast); it also has newer
                # ones. The C++ runtime is linked in, so the program needs only the
                # glibc of the SDK, not its newer libstdc++.
                CXX=""
                for v in 14 13 12 11; do
                    if command -v g++-$v >/dev/null; then export CC=gcc-$v CXX=g++-$v; break; fi
                done
                [ -n "$CXX" ] || { echo "no g++ 11 or newer in the SDK image"; exit 1; }
                export LDFLAGS="-static-libstdc++ -static-libgcc"
                echo "compiler: $($CXX --version | head -1)"
                # Builds made at another path (before the build moved to /src/aljibaxc)
                # start over, libraries included: their files hold that path.
                if [ "$(cat build/.built_at 2>/dev/null)" != "$PWD" ]; then
                    echo "the last build was made elsewhere: building everything again at $PWD (once; takes long)"
                    rm -rf build deps/psprecomp-build deps/sotn-tool-build \
                        deps/vcpkg/buildtrees deps/vcpkg/packages "$HOME/.cache/vcpkg/archives"
                    mkdir -p build; echo "$PWD" > build/.built_at
                fi
                # Builds configured earlier with another compiler start over.
                for d in deps/psprecomp-build deps/sotn-tool-build build build-us; do
                    c=$d/CMakeCache.txt
                    if [ -f "$c" ] && ! grep -q "^CMAKE_CXX_COMPILER:[A-Z]*=.*/$CXX\$" "$c"; then
                        echo "$d was configured with another compiler: configuring again"
                        rm -rf "$c" "$d/CMakeFiles"
                    fi
                done
                bash recomp/linux/build_linux.sh "${args[@]}"' _ "${CARGS[@]}"
    else
        step "build with this machine's tools (--no-container)"
        bash "$ROOT/recomp/linux/build_linux.sh" "${ARGS[@]}"
    fi
fi

DIST=$ROOT/$BUILD_DIR/dist/$DIST_NAME
EXE=$DIST/AljibaXC
[ -x "$EXE" ] || fail "$EXE not found: build first (without --skip-build)"
MB=$(( $(stat -c %s "$EXE") / 1048576 ))
[ $MB -ge 40 ] || fail "AljibaXC is only $MB MB: not an AOT build (the game code is missing)"
readelf -d "$EXE" | grep -q 'R.*PATH.*\$ORIGIN/lib' || fail "AljibaXC does not look for its libraries in \$ORIGIN/lib"
GLIBC=$(objdump -T "$EXE" "$DIST"/lib/*.so* 2>/dev/null | grep -o 'GLIBC_[0-9.]*' | sort -V | tail -1)
echo "AljibaXC $MB MB, needs $GLIBC or newer"
# SDL3 must be able to reach the desktop's sound and displays (build_linux.sh
# builds it so; without the headers in the SDK image they would be left out).
SDL=$(ls "$DIST"/lib/libSDL3.so* | head -1)
for need in libpipewire libpulse libudev libXrandr libXi; do
    grep -aq "$need" "$SDL" || fail "$(basename "$SDL") cannot load $need: built without it (no sound, gamepads or display modes)"
done
echo "SDL3: PipeWire, PulseAudio, udev, XRandR, XInput2"
# The Vulkan loader comes from the player's system, as in Yakumo's releases: a
# bundled one may not fit the system's drivers and window systems (vcpkg's could
# not open a window on Wayland, so the game fell back to the software renderer).
if ls "$DIST"/lib/libvulkan* >/dev/null 2>&1; then
    fail "lib/ holds a Vulkan loader ($(cd "$DIST/lib" && ls libvulkan*)): the system's must be used (build_linux.sh leaves it out)"
fi
# Every other library must come from lib/ or from the system (checked as Yakumo
# does). libvulkan.so.1 is left out of this check: it is the system's, and this
# machine may have no Vulkan driver.
missing=$(LD_LIBRARY_PATH='' ldd "$EXE" | grep 'not found' | grep -v 'libvulkan\.so\.1' || true)
[ -z "$missing" ] || fail "libraries not found from lib/ or the system:
$missing"
# The C++ runtime is linked in (LDFLAGS in the container): no libstdc++.so may be needed.
stdcxx=$(objdump -p "$EXE" "$DIST"/lib/*.so* | awk '$1 == "NEEDED" && $2 ~ /^libstdc\+\+/ {print $2}')
[ -z "$stdcxx" ] || fail "a packed binary needs $stdcxx"
echo "libraries: all from lib/ or the system; Vulkan loader from the system"

step "staging"
NAME=AljibaXC-$VERSION$NAME_REGION-linux-x86_64
OUT=$ROOT/dist/release
WORK=$ROOT/build/release-linux
STAGE=$WORK/$NAME
rm -rf "$WORK"; mkdir -p "$STAGE/lib" "$STAGE/game" "$STAGE/saves" "$STAGE/textures" "$STAGE/licenses/third-party" "$OUT"
cp "$EXE" "$STAGE/"
cp -a "$DIST"/lib/. "$STAGE/lib/"
cp "$DIST/README.txt" "$STAGE/"
cp "$ROOT/recomplauncher.json" "$STAGE/"            # for RecompLauncher
cp "$DIST/aljibaxc_icon.png" "$STAGE/"
echo "Put your disc image (.iso) of Castlevania: The Dracula X Chronicles ($RELEASES) in this folder. Any file name works." > "$STAGE/game/PUT YOUR ISO HERE.txt"
echo "Your saves are kept here (PSP/SAVEDATA/$SAVE_FOLDER). Saves from a real PSP can be copied in." > "$STAGE/saves/SAVES GO HERE.txt"
echo "Put an HD texture pack (PPSSPP format) here, in a folder named after your disc ID: ULES00841 (Europe), ULUS10277 (USA) or ULKS46155 (Korea), with the pack's textures.ini directly inside it. OPTIONS > EXTRA > TEXTURE PACK turns it on or off." > "$STAGE/textures/PUT TEXTURE PACKS HERE.txt"
cp "$ROOT/LICENSE" "$STAGE/LICENSE.txt"
cp "$ROOT/CREDITS.md" "$STAGE/licenses/"
cp "$ROOT"/licenses/* "$STAGE/licenses/"
n3=0
for d in "$ROOT"/build/vcpkg_installed/x64-linux-dynamic/share/*/; do
    [ -f "$d/copyright" ] || continue
    [ "$(basename "$d")" = vulkan-loader ] && continue      # not packed: the system's is used
    cp "$d/copyright" "$STAGE/licenses/third-party/$(basename "$d").txt"; n3=$((n3 + 1))
done
[ $n3 -gt 0 ] || fail "no third-party licenses found in build/vcpkg_installed"
URL=$(git -C "$ROOT" remote get-url origin 2>/dev/null | sed -e 's#^git@github.com:#https://github.com/#' -e 's#\.git$##')
cat > "$STAGE/SOURCE.txt" <<EOF
AljibaXC - a recompilation of Castlevania: The Dracula X Chronicles, version $VERSION

Source code of this release (GNU GPL v3; the project is GPL v2 or later, PPSSPP's KIRK code in it GPL v3 or later): ${URL:+$URL/tree/v$VERSION}
Commit: $(git -C "$ROOT" rev-parse HEAD)

FFmpeg (lib/libavcodec.so*, lib/libavutil.so*) is used under the LGPL 2.1 or
later (licenses/third-party/ffmpeg.txt); its source is at https://ffmpeg.org/ and
the build recipe in vcpkg (https://github.com/microsoft/vcpkg, ports/ffmpeg).
You may replace those libraries with your own build of the same FFmpeg version.

This package contains no game data. It contains the game's program code
recompiled to run natively; the game itself runs from your own disc image.
Built in the Steam Runtime 3 "sniper" SDK; needs $GLIBC or newer.
EOF
python3 "$ROOT/tools/release_check.py" check "$STAGE"

step "packing"
TAR=$OUT/$NAME.tar.gz
EPOCH=$(git -C "$ROOT" log -1 --format=%ct)
tar --sort=name --owner=0 --group=0 --numeric-owner --mtime="@$EPOCH" -C "$WORK" -cf - "$NAME" | gzip -9n > "$TAR"
# Unpack it again and check what a player will get.
AGAIN=$WORK/unpacked; mkdir -p "$AGAIN"
tar -xzf "$TAR" -C "$AGAIN"
python3 "$ROOT/tools/release_check.py" check "$AGAIN/$NAME"
[ "$(find "$AGAIN/$NAME" -type f | wc -l)" = "$(find "$STAGE" -type f | wc -l)" ] || fail "the tarball and the staging folder differ"
rm -rf "$WORK"
cp "$NOTES" "$OUT/release-notes.md"

step "checksums"
python3 "$ROOT/tools/release_check.py" sums "$OUT" "$TAR"
echo
echo "Release: $TAR ($(( $(stat -c %s "$TAR") / 1048576 )) MB)"
echo "         $OUT/SHA256SUMS.txt"

# A copy for testing on devices, when ALJIBAXC_BUILDS_DIR names the folder that holds
# android/, linux/ and windows/: linux/<name>-<commit>.tar.gz
# and its .sha256, ready to send to the device (recomp/linux/unpack_build.sh).
if [ -n "${ALJIBAXC_BUILDS_DIR:-}" ]; then
    [ -d "$ALJIBAXC_BUILDS_DIR/linux" ] || fail "ALJIBAXC_BUILDS_DIR is $ALJIBAXC_BUILDS_DIR, which has no linux folder"
    COPY=$NAME-$(git -C "$ROOT" rev-parse --short=7 HEAD).tar.gz
    cp "$TAR" "$ALJIBAXC_BUILDS_DIR/linux/$COPY"
    (cd "$ALJIBAXC_BUILDS_DIR/linux" && sha256sum "$COPY" > "$COPY.sha256")
    echo "For testing: $ALJIBAXC_BUILDS_DIR/linux/$COPY (and .sha256)"
fi
