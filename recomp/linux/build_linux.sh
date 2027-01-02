#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-or-later
# Builds the Linux host and a portable folder (build/dist/AljibaXC), the counterpart of
# recomp/windows/build_windows.ps1.
#
#   recomp/linux/build_linux.sh [--aot --iso game.iso [--iso-us us.iso] [--iso-kr korea.iso]] [--region all|eu|us] [--jobs N] [--debug]
#
# --aot generates and compiles the game's code (BOOT.BIN, and PCE.ELF / PEKE.ELF when
# the disc has them) from your disc image: needed once, and again after updates that
# change recomp/patches. Without --aot only the host is rebuilt (AOT code is reused).
# --iso-us adds the US release's code (tools/release_aot.py; Korea runs it, and --iso-kr
# adds the Korean disc's own SotN overlays): needed once, later builds keep it. --region
# eu or us builds one region only, for quicker tests (us: in build-us/, dist AljibaXC-US).
# Needs: git, cmake, ninja, python3, a C++20 compiler, and the tools vcpkg needs to
# build SDL3 and FFmpeg (pkg-config, nasm, autoconf, libtool, make). The X11/Wayland
# and ALSA/PulseAudio development packages give SDL3 its video and audio back ends.
set -euo pipefail
trap 'echo "build_linux: stopped at line $LINENO: $BASH_COMMAND" >&2' ERR
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
DEPS=$ROOT/deps
BUILD=$ROOT/build
AOT=0; ISO=""; ISO_US=""; ISO_KR=""; JOBS=0; CONFIG=Release; REGION=all
PSPRECOMP_REPO=https://github.com/TeamGDB/Yakumo.git
while [ $# -gt 0 ]; do
    case "$1" in
        --aot) AOT=1 ;;
        --iso) ISO=$(realpath "$2"); shift ;;
        --region) REGION=$2; shift ;;
        --iso-kr) ISO_KR=$(realpath "$2"); shift ;;
        --iso-us) ISO_US=$(realpath "$2"); shift ;;
        --jobs) JOBS=$2; shift ;;
        --debug) CONFIG=Debug ;;
        *) echo "unknown option $1"; exit 2 ;;
    esac
    shift
done
case "$REGION" in all|eu|us) ;; *) echo "--region: all, eu or us"; exit 2 ;; esac
[ -z "$ISO_US$ISO_KR" ] || [ "$REGION" != eu ] || { echo "--iso-us and --iso-kr go with --region all or us"; exit 2; }
[ "$REGION" != us ] || [ -z "$ISO" ] || { echo "--region us takes the US disc image as --iso-us"; exit 2; }
if [ "$REGION" = us ]; then BUILD=$ROOT/build-us; DIST_NAME=AljibaXC-US; else DIST_NAME=AljibaXC; fi
step() { echo; echo "== $*"; }
# A build folder copied from elsewhere keeps a CMake cache naming the old path,
# which CMake refuses; discard such a stale cache (objects are reused where valid).
reset_stale_cache() {
    local dir=$1 cache=$1/CMakeCache.txt old
    [ -f "$cache" ] || return 0
    old=$(sed -n 's/^CMAKE_CACHEFILE_DIR:INTERNAL=//p' "$cache" | head -1)
    if [ -n "$old" ] && [ "$(realpath -m "$old")" != "$(realpath -m "$dir")" ]; then
        echo "$dir was moved from $old: discarding its CMake cache"
        rm -rf "$cache" "$dir/CMakeFiles"
    fi
}

for t in git cmake ninja python3; do command -v $t >/dev/null || { echo "missing tool: $t"; exit 1; }; done
mkdir -p "$DEPS"

step "PSPRecomp"
PSPRECOMP=$DEPS/PSPRecomp
# Only the version the patches are made for (recomp/patches/PSPRECOMP_COMMIT), not the newest.
PIN=$(tr -d '[:space:]' < "$ROOT/recomp/patches/PSPRECOMP_COMMIT")
if [ ! -f "$PSPRECOMP/CMakeLists.txt" ]; then
    git init -q "$PSPRECOMP"
    git -C "$PSPRECOMP" config core.autocrlf false
    git -C "$PSPRECOMP" fetch --depth 1 "$PSPRECOMP_REPO" "$PIN"
    git -C "$PSPRECOMP" -c advice.detachedHead=false checkout -q --detach FETCH_HEAD
elif [ -e "$PSPRECOMP/.git" ]; then
    head=$(git -C "$PSPRECOMP" rev-parse HEAD)
    [ "$head" = "$PIN" ] || echo "WARNING: $PSPRECOMP is at $head, the patches are made for $PIN. If one fails, rename that folder and build again."
fi
for p in "$ROOT"/recomp/patches/*.patch; do
    if git -C "$PSPRECOMP" apply --check --reverse --ignore-whitespace "$p" 2>/dev/null; then
        echo "$(basename "$p") already applied"
    else
        git -C "$PSPRECOMP" apply --ignore-whitespace "$p"; echo "$(basename "$p") applied"
    fi
done

step "vcpkg"
VCPKG=$DEPS/vcpkg
# A folder left over from a move or an interrupted download may be incomplete.
if [ -d "$VCPKG" ] && [ ! -f "$VCPKG/bootstrap-vcpkg.sh" ]; then
    if [ -n "$(ls -A "$VCPKG")" ]; then echo "$VCPKG is incomplete (no bootstrap-vcpkg.sh): delete it and run again"; exit 1; fi
    rmdir "$VCPKG"
fi
[ -d "$VCPKG" ] || git -c core.autocrlf=false clone --depth 1 https://github.com/microsoft/vcpkg.git "$VCPKG"
[ -x "$VCPKG/vcpkg" ] || "$VCPKG/bootstrap-vcpkg.sh" -disableMetrics

AOT_ARGS=()
if [ $AOT = 1 ]; then
    [ -n "$ISO" ] || [ "$REGION" = us ] || { echo "--aot needs --iso <your disc image>"; exit 2; }
    step "psp_recomp (framework tools)"
    FW=$DEPS/psprecomp-build
    reset_stale_cache "$FW"
    cmake -S "$PSPRECOMP" -B "$FW" -G Ninja -DCMAKE_BUILD_TYPE=$CONFIG -DPSPRECOMP_PROFILE= -DPSPRECOMP_BUILD_TESTS=OFF
    cmake --build "$FW" --target psp_recomp
    # 16 KiB units (generator patch 08): GCC optimises them; they run as fast as the 4 KiB
    # units the MSVC build needs (equal within ~1%).
    export PSPRECOMP_UNIT_SPAN=0x4000
fi
if [ $AOT = 1 ] && [ "$REGION" != us ]; then
    step "programs from the disc image"
    python3 "$ROOT/tools/iso_extract.py" "$ISO" PSP_GAME/SYSDIR/BOOT.BIN "$DEPS/BOOT.BIN"
    # Only the supported release can be recompiled: EU ULES00841 v1.03 (config/boot.sha1).
    want=$(cut -d' ' -f1 "$ROOT/config/boot.sha1"); have=$(sha1sum "$DEPS/BOOT.BIN" | cut -d' ' -f1)
    if [ "$have" != "$want" ]; then
        echo "This BOOT.BIN (SHA-1 $have) is not the supported release."
        echo "Supported: Castlevania: The Dracula X Chronicles, EU ULES00841 v1.03 (BOOT.BIN SHA-1 $want)."
        exit 1
    fi
    echo "BOOT.BIN verified: EU ULES00841 v1.03"
    python3 "$ROOT/tools/iso_extract.py" "$ISO" PSP_GAME/USRDIR/res/pce/PCE.ELF "$DEPS/PCE.ELF" || rm -f "$DEPS/PCE.ELF"
    python3 "$ROOT/tools/iso_extract.py" "$ISO" PSP_GAME/USRDIR/res/peke/PEKE.ELF "$DEPS/PEKE.ELF" || rm -f "$DEPS/PEKE.ELF"
    # Generate a program's code unless the same program and tools generated it already.
    gen() {   # gen <elf> <dir> <prefix or ""> <hooks or ""> <sparse: 1 or ""> <entries or "">
        local elf=$1 dir=$2 prefix=$3 hooks=$4 sparse=${5:-} entries=${6:-}
        local stamp=$dir/gen/program.sha256
        local hash; hash="$(sha256sum "$elf" | cut -d' ' -f1)$(sha256sum "$FW/psp_recomp" | cut -d' ' -f1)$hooks${sparse:+|sparse-entries}|span0x4000|$entries"
        if [ -f "$stamp" ] && [ "$(cat "$stamp")" = "$hash" ]; then echo "AOT code for $(basename "$elf") already generated; reusing it"; return; fi
        step "generating AOT C++ from $(basename "$elf")"
        mkdir -p "$dir"
        ( cd "$dir" && PSPRECOMP_HOOKS="$hooks" PSPRECOMP_SPARSE_ENTRIES="$sparse" PSPRECOMP_ENTRIES="$entries" "$FW/psp_recomp" "$elf" --auto gen ${prefix:+--prefix $prefix} )
        echo "$hash" > "$stamp"
    }
    # Host hooks: config/boot_hooks_eu.txt (60 fps, actor tick-2 skip, OPTIONS: fps60.cpp, native_menu.cpp).
    BOOT_HOOKS=$(grep -v '^#' "$ROOT/config/boot_hooks_eu.txt" | tr -d '\r' | grep . | paste -sd, -)
    # Sparse entries (generator patch 07): only function starts, call continuations and the
    # hooks are entry points into BOOT.BIN's generated code; anything else is interpreted.
    # The code addresses the host enters besides the hooks (where hooks continue, what it
    # calls): entries of the sparse code too (tools/host_entries.py).
    gen "$DEPS/BOOT.BIN" "$DEPS/aot" "" "$BOOT_HOOKS" 1 "$(python3 "$ROOT/tools/host_entries.py" --release eu)"
    AOT_ARGS+=("-DALJIBAXC_AOT_DIR=$DEPS/aot/gen")
    for x in pce:PCE.ELF peke:PEKE.ELF; do
        name=${x%%:*}; file=${x##*:}
        [ -f "$DEPS/$file" ] || continue
        gen "$DEPS/$file" "$DEPS/aot_$name" "$name" ""
        AOT_ARGS+=("-DALJIBAXC_AOT_${name^^}_DIR=$DEPS/aot_$name/gen")
    done
    # Symphony of the Night: PS.ELF and its ~180 overlays (res/ps/PSPBIN), each
    # wrapped in an ELF by tools/sotn/sotn_overlays and generated with its own prefix.
    mkdir -p "$DEPS/ps"
    if python3 "$ROOT/tools/iso_extract.py" "$ISO" PSP_GAME/USRDIR/res/ps/PS.ELF "$DEPS/ps/PS.ELF" PSP_GAME/USRDIR/res/ps/PSPBIN/ "$DEPS/ps/PSPBIN"; then
        cmake -S "$ROOT/recomp/tools/sotn" -B "$DEPS/sotn-tool-build" -G Ninja -DCMAKE_BUILD_TYPE=Release
        cmake --build "$DEPS/sotn-tool-build"
        PSGEN=$DEPS/aot_ps
        # The overlays as found (upper or lower case); a pattern with no match
        # would make sha256sum fail and stop the build without a message.
        mapfile -t psbins < <(find "$DEPS/ps/PSPBIN" -maxdepth 1 -type f -iname '*.bin' | sort)
        pshash="$(sha256sum "$DEPS/ps/PS.ELF" "$FW/psp_recomp" "$ROOT/recomp/tools/sotn/sotn_overlays.cpp" "${psbins[@]}" | cut -d' ' -f1 | tr -d '\n')"
        if [ -f "$DEPS/aot_ps.sha256" ] && [ "$(cat "$DEPS/aot_ps.sha256")" = "$pshash" ] && [ -f "$PSGEN/sotn_overlays.inc" ]; then
            echo "AOT code for Symphony of the Night already generated; reusing it"
        else
            step "generating AOT C++ for Symphony of the Night (PS.ELF and its overlays)"
            # In place: psp_recomp leaves unchanged files alone, so nothing is compiled again
            # when the generated code comes out the same (a new generator, the same game).
            rm -rf "$DEPS/sotn-prep"; mkdir -p "$PSGEN/ovl"
            "$DEPS/sotn-tool-build/sotn_overlays" "$DEPS/ps/PSPBIN" "$DEPS/sotn-prep"
            cp "$DEPS/sotn-prep/sotn_overlays.inc" "$PSGEN/"
            "$FW/psp_recomp" "$DEPS/ps/PS.ELF" --auto "$PSGEN/main" --prefix ps_main > /dev/null
            for e in "$DEPS/sotn-prep/elf/"*.elf; do
                name=$(basename "$e" .elf); ident=ps_$(echo "$name" | tr -c 'A-Za-z0-9\n' '_')
                echo "  $name"
                "$FW/psp_recomp" "$e" --auto "$PSGEN/ovl/$name" --prefix "$ident" > /dev/null
            done
            for d in "$PSGEN/ovl/"*/; do [ -f "$DEPS/sotn-prep/elf/$(basename "$d").elf" ] || rm -rf "$d"; done
            rm -rf "$DEPS/sotn-prep"
            echo "$pshash" > "$DEPS/aot_ps.sha256"
        fi
        AOT_ARGS+=("-DALJIBAXC_AOT_PS_DIR=$PSGEN")
    fi
fi
# The US release: its programs and code under deps/us,
# generated by tools/release_aot.py from the disc image, or again from the programs
# it copied out the first time.
US_INCLUDED=0
if [ $AOT = 1 ] && [ "$REGION" != eu ] && [ -z "$ISO_US" ] && [ ! -f "$DEPS/us/BOOT.BIN" ]; then
    [ "$REGION" != us ] || { echo "The US build needs the US disc image the first time: --region us --aot --iso-us <US disc image>"; exit 2; }
    echo "US release: no US disc image given (--iso-us) and none used before: this program runs Europe only"
elif [ $AOT = 1 ] && [ "$REGION" != eu ]; then
    US_INCLUDED=1
    if [ -n "$ISO_US" ]; then FROM=(--iso "$ISO_US"); else FROM=(--from-deps us); fi
    [ -z "$ISO_KR" ] || FROM+=(--korea-iso "$ISO_KR")
    reset_stale_cache "$DEPS/sotn-tool-build"
    cmake -S "$ROOT/recomp/tools/sotn" -B "$DEPS/sotn-tool-build" -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build "$DEPS/sotn-tool-build"
    step "the US release's code (tools/release_aot.py)"
    python3 "$ROOT/tools/release_aot.py" "${FROM[@]}" --deps "$DEPS" --psp-recomp "$FW/psp_recomp" \
        --sotn-tool "$DEPS/sotn-tool-build/sotn_overlays" --cmake-args "$DEPS/us/cmake_args.txt"
    mapfile -t us_args < <(grep . "$DEPS/us/cmake_args.txt")
    AOT_ARGS+=("${us_args[@]}")
fi
if [ $AOT = 1 ]; then
    # Sets left out are named empty: CMake keeps them in its cache otherwise.
    [ "$REGION" != us ] || AOT_ARGS+=(-DALJIBAXC_AOT_DIR= -DALJIBAXC_AOT_PCE_DIR= -DALJIBAXC_AOT_PEKE_DIR= -DALJIBAXC_AOT_PS_DIR=)
    [ $US_INCLUDED = 1 ] || AOT_ARGS+=(-DALJIBAXC_AOT_US_DIR= -DALJIBAXC_AOT_US_PCE_DIR= -DALJIBAXC_AOT_US_PEKE_DIR= -DALJIBAXC_AOT_US_PS_DIR=)
    [ "$JOBS" -gt 0 ] || JOBS=$(( $(free -g | awk '/Mem:/{print $2}') / 3 )); [ "$JOBS" -ge 1 ] || JOBS=1
    AOT_ARGS+=("-DALJIBAXC_AOT_JOBS=$JOBS")
fi

step "AljibaXC"
reset_stale_cache "$BUILD"
# SDL3 as SDL itself builds it on Linux. vcpkg's port switches off what the
# desktop provides (PipeWire, PulseAudio, udev for gamepads, XRandR, XInput2,
# XFixes...) so that a build machine cannot change SDL's features; the result
# has no sound and no display modes. SDL loads all of those at run time (dlopen)
# when the player's system has them, so the program still starts without them.
# The port is vcpkg's own, copied with those lines taken out.
OVERLAY=$BUILD/vcpkg-overlay
rm -rf "$OVERLAY"; mkdir -p "$OVERLAY"
cp -r "$VCPKG/ports/sdl3" "$OVERLAY/"
sed -i -E '/-DSDL_(PIPEWIRE|PULSEAUDIO|LIBUDEV|X11_(XCURSOR|XDBE|XFIXES|XINPUT|XRANDR|XSHAPE|XSCRNSAVER|XSYNC|XTEST))=OFF/d' "$OVERLAY/sdl3/portfile.cmake"
! grep -qE -- '-DSDL_(PIPEWIRE|PULSEAUDIO)=OFF' "$OVERLAY/sdl3/portfile.cmake" || { echo "could not change vcpkg's SDL3 port"; exit 1; }
cmake -S "$ROOT/recomp/host" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=$CONFIG \
      -DCMAKE_TOOLCHAIN_FILE="$VCPKG/scripts/buildsystems/vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-linux-dynamic \
      -DVCPKG_OVERLAY_PORTS="$OVERLAY" \
      -DPSPRECOMP_DIR="$PSPRECOMP" -DALJIBAXC_CLEAN_RPATH="${ALJIBAXC_CLEAN_RPATH:-OFF}" "${AOT_ARGS[@]}"
cmake --build "$BUILD"

step "portable folder"
DIST=$BUILD/dist/$DIST_NAME
rm -rf "$DIST"; mkdir -p "$DIST/lib"
cp "$BUILD/AljibaXC" "$DIST/"
cp "$ROOT/recomp/icon/aljibaxc_icon.png" "$DIST/"      # the icon (the window has it built in; for a launcher or shortcut)
# The libraries the program needs (SDL3, FFmpeg), found next to it via $ORIGIN/lib.
# Not the Vulkan loader: the program uses the system's libvulkan.so.1, as Yakumo's
# Linux releases do. vcpkg's loader could not open a Vulkan window on Wayland (the
# Steam Deck's desktop), so the game fell back to the software renderer; the
# system's loader matches the system's drivers, and every system with a Vulkan
# driver has one. release_linux.sh refuses a package that holds a loader.
VLIB=$BUILD/vcpkg_installed/x64-linux-dynamic/lib
for lib in $(LD_LIBRARY_PATH="$VLIB" ldd "$BUILD/AljibaXC" | awk '/vcpkg_installed/ && !/libvulkan/ {print $3}'); do cp -L "$lib" "$DIST/lib/"; done
# README.txt: the region's releases filled in.
# (Without --aot the code sets kept in the CMake cache are the ones in the program.)
[ $AOT = 1 ] || ! grep -q '^ALJIBAXC_AOT_US_DIR:[A-Z]*=.' "$BUILD/CMakeCache.txt" 2>/dev/null || US_INCLUDED=1
EU_TEXT="the European release, ULES00841, version 1.03 (the disc or the PSN image)"
US_TEXT="the US release, ULUS10277, version 1.02 (the disc or the PSN image), or the Korean release, ULKS46155, version 2.00"
if [ "$REGION" = us ]; then RELEASES=$US_TEXT; SAVE_FOLDER="ULUS10277 or ULKS46155"
elif [ $US_INCLUDED = 1 ]; then RELEASES="$EU_TEXT, $US_TEXT"; SAVE_FOLDER="ULES00841, ULUS10277 or ULKS46155"
else RELEASES=$EU_TEXT; SAVE_FOLDER=ULES00841; fi
sed -e "s|{{RELEASES}}|$RELEASES|g" -e "s|{{SAVE_FOLDER}}|$SAVE_FOLDER|g" "$ROOT/recomp/README_PORTABLE.txt" > "$DIST/README.txt"
# game/: the player's disc image goes here (any name); saves/: the memory stick.
mkdir -p "$DIST/game" "$DIST/saves" "$DIST/textures"
echo "Put an HD texture pack (PPSSPP format) here, in a folder named after your disc ID: ULES00841 (Europe), ULUS10277 (USA) or ULKS46155 (Korea), with the pack's textures.ini directly inside it. OPTIONS > EXTRA > TEXTURE PACK turns it on or off." > "$DIST/textures/PUT TEXTURE PACKS HERE.txt"
echo "Put your disc image (.iso) of Castlevania: The Dracula X Chronicles ($RELEASES) in this folder. Any file name works." > "$DIST/game/PUT YOUR ISO HERE.txt"
echo
echo "== done: $DIST"
echo "Copy the folder anywhere, put your disc image into its game folder and start ./AljibaXC."
