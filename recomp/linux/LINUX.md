# Linux build (portable)

    recomp/linux/build_linux.sh --aot --iso /path/to/game.iso    # first time / after patch updates
    recomp/linux/build_linux.sh                                   # host only (AOT code reused)

Result: `build/dist/AljibaXC/` with `AljibaXC`, `lib/` (SDL3, FFmpeg; found via
`$ORIGIN/lib`) and README.txt. Copy the folder anywhere and run `./AljibaXC`.
The Vulkan loader is not packed: the program uses the system's
`libvulkan.so.1`, as Yakumo's Linux releases do (vcpkg's loader could not open
a window on Wayland; docs/DECISIONS.md).

Needs git, cmake, ninja, python3 and a C++20 compiler, plus what vcpkg needs to
build SDL3 and FFmpeg (pkg-config, nasm, autoconf, libtool, make) and the
X11/Wayland and ALSA/PulseAudio development packages for SDL3's back ends.
The disc programs are read with `tools/iso_extract.py` (no mounting needed).
The binary needs a glibc at least as new as the build machine's: build on an
older distribution for the widest compatibility.

## Release (portable tarball, Steam Deck)

    recomp/linux/release_linux.sh --iso /path/to/game.iso

builds `dist/release/AljibaXC-<version>-linux-x86_64.tar.gz` (every release: give
`--iso-us` and `--iso-kr` too) in the Steam Runtime 3
"sniper" SDK container (Debian 11, glibc 2.31; podman or docker), as Yakumo's
Linux releases are built, so it starts on the Steam Deck and on distributions
from about 2021 on. It packs `AljibaXC`, `lib/` (SDL3, FFmpeg), the licenses,
`SOURCE.txt` and the empty `game` and `saves` folders, refuses game data and
this machine's traces (`tools/release_check.py`), a bundled Vulkan loader, a
library found neither in `lib/` nor on the system, and a need for
`libstdc++.so`, unpacks the tarball again to
check it and writes `SHA256SUMS.txt`. `--no-container` builds with this
machine's own tools (a quick test; it then needs a glibc as new as this
machine's), `--skip-build` packs the last build again. On Windows it runs in
WSL 2 (Ubuntu) with podman. See [docs/RELEASING.md](../../docs/RELEASING.md).

With `ALJIBAXC_BUILDS_DIR` set, a copy named with the commit and its `.sha256` go
to `$ALJIBAXC_BUILDS_DIR/linux` for testing; on the device, `unpack_build.sh`
unpacks the newest one into a folder of its own and starts it (RELEASING.md,
"Testing before pushing").

