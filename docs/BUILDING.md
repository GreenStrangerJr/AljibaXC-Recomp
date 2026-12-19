# Building AljibaXC

You need your own disc image of a supported release (see the
[README](../README.md#supported-game)). The game's code is generated on your
machine from it and is never committed. The first build is slow; later ones reuse
the generated code.

## Windows

Needs Visual Studio 2022 or 2026 (C++ workload), Git and Python 3.

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1 -Aot -Iso "C:\path\to\game.iso"

Later builds can use `-Boot` with the `BOOT.BIN` the first build copied out. To
build all regions, pass each disc image once (`-Iso`, `-IsoUs`, `-IsoKr`); see
[REGION_SUPPORT.md](REGION_SUPPORT.md). The result is in `build\dist\AljibaXC`.
More: [recomp/windows/WINDOWS.md](../recomp/windows/WINDOWS.md).

## Linux

Needs git, cmake, ninja, python3, a C++20 compiler and what vcpkg needs for SDL3
and FFmpeg ([recomp/linux/LINUX.md](../recomp/linux/LINUX.md)).

    recomp/linux/build_linux.sh --aot --iso /path/to/game.iso

The result is in `build/dist/AljibaXC`.

## Android

Needs a finished Windows build with `-Aot` (its generated code is reused) and
Android Studio with SDK platform API 35, build-tools, the NDK (Side by side) and
platform-tools.

    powershell -ExecutionPolicy Bypass -File recomp\android\build_android.ps1 -Install

The result is `dist\AljibaXC-android-arm64.apk`. `-Install` installs it on a
device connected over USB. More: [recomp/android/ANDROID.md](../recomp/android/ANDROID.md).

## Running a build

Copy `build/dist/AljibaXC` anywhere, put your disc image in its `game` folder and
start `AljibaXC` (`AljibaXC.exe` on Windows).

## Releases

See [RELEASING.md](RELEASING.md).
