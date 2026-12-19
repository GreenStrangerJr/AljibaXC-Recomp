# Testing on Windows

## You need
- **Visual Studio 2022 or 2026** with the *Desktop development with C++*
  workload (includes MSVC, CMake and Ninja). With both installed, the script
  uses the newest; pick one with `-VsPath "C:\Program Files\Microsoft Visual Studio\18\Community"`
  (2026) or `...\2022\Community`.
- **Git for Windows** (`winget install --id Git.Git -e`, then open a new PowerShell window)
- **Python 3** for the test kit (`winget install --id Python.Python.3.12 -e`)
- Your game disc as a plain `.iso` (not `.cso`). BOOT.BIN is read from it.
- Disk: a few GB for vcpkg; for the AOT build, plenty of RAM (16 GB+) and time

## Quick start (script)
Put the project somewhere short and without spaces (e.g. `D:\Dev\AljibaXC\aljibaxc`; long paths break some vcpkg
builds), then from a PowerShell window in that folder:

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1

This loads the Visual Studio x64 environment, clones PSPRecomp and vcpkg into
`deps\` (pass `-PspRecomp` / `-Vcpkg` to reuse existing checkouts), applies
the framework patches in `recomp\patches\` (in order), installs SDL3 and FFmpeg through
vcpkg (from `recomp\host\vcpkg.json`; the first time takes a while), and builds
`build\AljibaXC.exe`. vcpkg copies the needed DLLs next to the executable.

That build interprets the game: it starts quickly but runs slowly (a few
frames per second in real gameplay). For full speed:

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1 -Aot -Boot C:\path\BOOT.BIN

`-Aot` builds `psp_recomp`, generates about 140 C++ files from your BOOT.BIN
into `deps\aot\gen`, and compiles them into the host. Each file needs well over
1 GB of RAM; the script picks how many compile at once from your RAM
(override with `-Jobs N`). Expect a long first compile.

## Run
Test report (headless, one minute of game time):

    python recomp\testkit\run_test.py --host build\AljibaXC.exe --iso "C:\path\game.iso"

The first screen only reacts to input after about 20 seconds; to get past it
in a headless test add `--extra --press 1200-1208:CROSS`.

Play in a window:

    cd D:\Dev\AljibaXC\aljibaxc
    .\build\AljibaXC.exe --iso C:\games\game.iso --ms memstick

(Run these from the project folder, e.g. `D:\Dev\AljibaXC\aljibaxc`; a new PowerShell window starts in `C:\WINDOWS\system32`.)

Keyboard: arrows = d-pad, Z/X/A/S = Cross/Circle/Square/Triangle, Q/W = L/R,
Enter = Start, Backspace = Select, F12 = screenshot, F11 = frame dump (see
below), Esc = quit. Gamepads work through SDL.

## Speed: build with AOT
The plain build interprets the game's code and is slow in real gameplay. The
AOT build compiles it to native code:

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1 -Aot -Iso C:\games\game.iso

`-Iso` mounts the image just long enough to copy BOOT.BIN (`-Boot
path\BOOT.BIN` also works). The code is
regenerated only when BOOT.BIN changes, and once built with AOT, a plain rerun
of the script (no `-Aot`) keeps using it and only recompiles changed host files.

## Reporting graphics problems
In the window, when something renders wrongly: press **F12** (screenshot,
`screenshot_NNN.png`) and **F11** (frame dump, `gedump_NNN.bin`, about 35 MB;
zip it before sending). The dump starts at the next graphics command (the game
draws at 30 fps, i.e. every other vblank), saves VRAM at that point and main RAM
when the frame is shown; the log prints `[ge] frame dump complete: N commands`.
It holds everything needed to redraw the frame on another machine.

The window title shows `fps | game | render | present | idle` in ms per
presented frame (also printed in the console as `[perf]` lines every ~2 s).
At full speed fps is 60 and the four times add up to 16.7 ms; whichever of
game / render dominates is the bottleneck.

## Manual build (if the script fails)
In an *x64 Native Tools Command Prompt* for VS 2022 or VS 2026:

    git init deps\PSPRecomp
    git -C deps\PSPRecomp config core.autocrlf false
    git -C deps\PSPRecomp fetch --depth 1 https://github.com/TeamGDB/Yakumo.git 8792d1ee7a6f1f4f658a0f5a9e0b5c05d8ef1dc9
    git -C deps\PSPRecomp checkout --detach FETCH_HEAD
    for %p in (recomp\patches\*.patch) do git -C deps\PSPRecomp apply --ignore-whitespace %p
    git clone --depth 1 https://github.com/microsoft/vcpkg.git deps\vcpkg
    deps\vcpkg\bootstrap-vcpkg.bat -disableMetrics
    cmake -S recomp\host -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
          -DCMAKE_TOOLCHAIN_FILE=deps\vcpkg\scripts\buildsystems\vcpkg.cmake ^
          -DVCPKG_TARGET_TRIPLET=x64-windows -DPSPRECOMP_DIR=deps\PSPRecomp
    cmake --build build

(Only the PSPRecomp framework at the root of that repository is used.)

## What to send back
- `test_run\report.txt` from the test kit
- If it fails to build: the first error lines from the compiler output
- If something looks or sounds wrong in the window: an F12 screenshot and a
  description (and `--verbose` log lines around it)

## Status of this guide
The CMake project, the vcpkg/FFmpeg detection logic and the patch were checked
on Linux (clean CMake build, `git apply --check`, same run results as the
hand-built host). The PowerShell script and an MSVC compile could not be run
here, so the first Windows build may surface compiler-specific errors; send the
first error and I will fix it.


## Settings and 60 fps

`settings.ini` next to `AljibaXC.exe` (created on first start; edit it, or press **F10**
in the game to switch between 30 and 60 fps). 60 fps needs an `-Aot` build
generated with this version (the build script adds the needed hooks).


## Portable folder

Every build also produces `build\dist\AljibaXC`: AljibaXC.exe with its DLLs (SDL3,
FFmpeg, Visual C++ runtime). Copy the folder anywhere; put your disc image in it
(or choose it on the first start - it is remembered in settings.ini). Settings,
saves (`memstick\`) and captures (`captures\`) are kept inside the folder.
To keep your existing saves, copy your old `memstick` folder into it.
The build also copies the portable folder to `dist\AljibaXC` in the project. If the
project path contains spaces, `deps` and `build` go to `<drive>:\aljibaxc-work`
instead (FFmpeg cannot be built in paths with spaces); `-WorkDir` overrides it.
