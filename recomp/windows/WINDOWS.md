# Windows build

## You need

- **Visual Studio 2022 or 2026** with the *Desktop development with C++*
  workload (it includes MSVC, CMake and Ninja). With both installed the newest
  is used; `-VsPath "<Visual Studio folder>"` picks one.
- **Git for Windows**: `winget install --id Git.Git -e`
- **Python 3**: `winget install --id Python.Python.3.12 -e`
- Your disc image as a plain `.iso` (not `.cso`).
- 16 GB of RAM or more is best, and a few GB of free disk space.

Open a new PowerShell window after installing Git or Python. A short project path
without spaces works best, such as `C:\src\aljibaxc`: long paths break some vcpkg
builds.

## Building

From a PowerShell window in the project folder:

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1 -Aot -Iso "C:\path\to\game.iso"

The script

1. downloads PSPRecomp and vcpkg into `deps\` and applies the patches in
   `recomp\patches\`;
2. copies the game's programs out of the disc image and generates their C++ code
   in `deps\`;
3. installs SDL3 and FFmpeg through vcpkg and compiles everything.

The first build takes long. Later ones need no options: they reuse the generated
code and compile only what changed.

    powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1

| Option | Effect |
|---|---|
| `-Iso FILE` | the European disc image, needed the first time |
| `-IsoUs FILE`, `-IsoKr FILE` | the US and Korean disc images, to add those releases (the first time only) |
| `-Region EU` or `-Region US` | build one region only |
| `-Jobs N` | how many generated files compile at once (default: from your RAM; lower it if memory runs out) |
| `-WorkDir DIR` | where `deps\` and `build\` go |
| `-PspRecomp DIR`, `-Vcpkg DIR` | use checkouts you already have |

If the project path has spaces, `deps\` and `build\` go to `<drive>:\aljibaxc-work`,
because FFmpeg cannot be built in such a path.

Without `-Aot`, and with no code generated before, the build interprets the game:
quick to compile, but far too slow to play.

## Playing

The finished program is in `dist\AljibaXC` (`dist\AljibaXC-US` with `-Region US`).
Put your disc image in its `game` folder and start `AljibaXC.exe`. The folder can be
copied anywhere, and later builds keep the settings, saves and captures in it.
`build\dist\AljibaXC` is a clean copy that every build makes again, so keep nothing
there.

The controls, debug keys and folders are in the main
[README](../../README.md#controls).

## Test run

This plays one minute of game time without a window and writes a report to
`test_run\report.txt`:

    python recomp\testkit\run_test.py --host build\AljibaXC.exe --iso "C:\path\to\game.iso" --extra --press 1200-1208:CROSS

`--press` gets past the first screen. More: [recomp/testkit](../testkit/README.md).

## Release package

After an `-Aot` build with all three disc images, and with no uncommitted changes:

    powershell -ExecutionPolicy Bypass -File recomp\windows\release_windows.ps1

It packs `dist\release\AljibaXC-<version>-windows-x64.zip`, checks it for game data
and writes its checksums.
