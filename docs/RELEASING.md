# Releasing

A release gives players the program ready to run: the Windows portable folder
as a zip and the Android APK, each with the recompiled game code built in.
Like the repository, a release contains **no game data**: no disc image, no
copy of the game's executable (BOOT.BIN) or data, no saves, settings or
captures. The game code is recompiled from a private copy of the game on the
maintainer's machine; the generated source is never committed or published.

Versions follow [Semantic Versioning](https://semver.org/) (`MAJOR.MINOR.PATCH`;
while MAJOR is 0, anything may change). The version is in `VERSION`; tags are
`v<version>`.

## Once: the Android release key

Android updates an app only with an APK signed by the same key, so every
release is signed with one key that never changes:

    powershell -ExecutionPolicy Bypass -File recomp\release\new_release_key.ps1

It asks for a password and writes `%USERPROFILE%\.aljibaxc-release\aljibaxc-release.keystore`
(outside the project). **Back up that file and its password** (a password
manager and an offline copy); never commit or share them. Without the key, a
later release cannot install over this one.

## Each release

1. Set the version in `VERSION`, write `docs/releases/v<version>.md` (the text
   of the GitHub release) and move the `CHANGELOG.md` entry from "unreleased"
   to the date. Commit and push. A release is built from committed source
   only: both scripts refuse a checkout with uncommitted changes.

2. Build Windows with the game code, then pack it:

       powershell -ExecutionPolicy Bypass -File recomp\windows\build_windows.ps1 -Aot -Boot D:\path\BOOT.BIN
       powershell -ExecutionPolicy Bypass -File recomp\windows\release_windows.ps1

3. Build the Linux tarball (in WSL 2 or on any x86-64 Linux, the Steam Deck
   included, with podman or docker; a clone of the same commit):

       recomp/linux/release_linux.sh --iso /path/to/game.iso

   It builds in the Steam Runtime "sniper" SDK container (glibc 2.31) and
   writes `AljibaXC-<version>-linux-x86_64.tar.gz` and its line of `SHA256SUMS.txt`
   into `dist/release`; copy both next to the Windows and Android files.

4. Build the Android release APK (it asks for the key's password, or reads
   `ALJIBAXC_RELEASE_KEY_PASSWORD`):

       powershell -ExecutionPolicy Bypass -File recomp\android\build_android.ps1 -Release

5. Test what you will publish, from `dist\release`: unpack the zip into a new
   folder, add a disc image, play (a save, a load, 60 fps, a movie); install
   the APK on a phone that has no earlier build, choose the disc image, play.

6. Tag and publish:

       git tag v<version>
       git push origin v<version>

   Then on GitHub: Releases → Draft a new release → the tag → title
   `<version>`, the text of `docs/releases/v<version>.md` → attach the zip,
   the APK, the Linux tarball and `SHA256SUMS.txt` from `dist\release`. Mark versions below 1.0.0
   as pre-releases if you prefer.

## Testing before pushing

Commits stay in the local repository until they have been tested and work as
intended on the platforms they touch; only then are they pushed to GitHub.
The WSL clone pulls from the local repository, so a local commit is enough to
build a Linux package for testing.

Test builds go to a builds folder with `android`, `linux` and `windows` inside
(`<BUILDS_DIR>`, any folder outside the repository). With
`ALJIBAXC_BUILDS_DIR` set to it (a Windows user variable, and in WSL
its `/mnt/...` path), each package is also copied there, named
with the commit (`-dirty` after it when built with uncommitted changes), with
its `.sha256`: `release_windows.ps1` → `windows\`, `build_android.ps1` (every
APK, `-Release` or not) → `android\`, `release_linux.sh` → `linux/`. Send both to a folder on the
device and run `recomp/linux/unpack_build.sh` from that folder
(sent once): it checks the newest build, unpacks it into a folder of its own,
links in the folder's `game.iso`, copies the saves of the previous build (or
its `saves/PSP`) and starts it with its output in `run.txt`.

## What the scripts check

`release_windows.ps1` packs only `AljibaXC.exe`, its DLLs and README.txt from
the build's own portable folder (`build\dist\AljibaXC`, not the project's
`dist\AljibaXC`, which holds your settings and saves). It adds `LICENSE.txt`, the
`licenses` folder (with the license of every library vcpkg built), `SOURCE.txt`
(the source of this version) and the empty `game` and `saves` folders.

`recomplauncher.json` (project root) goes at the top of the Windows and Linux
packages: RecompLauncher reads it to ask for the disc image, start the game with
`--iso` and back up `saves/PSP/SAVEDATA`. Update it when the program's name, that
option, the save folder, the supported releases, or the names, sections, values
or defaults of the settings it lists change. Its `ensure` starts launcher installs
at 1920x1088 (`gpu_res=4`; the game alone starts at 960x544). Leave `settings.ini`
out of its `saves`: it holds the full path of the player's disc image.

Both scripts then refuse the package if any file

- is named like game data or player files (`*.iso`, `*.cso`, `EBOOT*`,
  `BOOT.BIN`, `DATA.BIN`, `PARAM.SFO`, `*.prx`, `*.bin`, `SAVEDATA`, `settings.ini`, `captures`...);
- looks like it by content: a MIPS ELF (a PSP executable), a PBP, an
  encrypted PSP module, a PARAM.SFO, a disc image (ISO 9660 or CSO);
- contains this machine's user folder (`\Users\<you>\`), account name or git
  e-mail address, as text or UTF-16;
- is a program or library that names a local folder (this project's, or any other
  `X:\folder\...` path). `release_windows.ps1` and `build_android.ps1` first replace
  the build folders that FFmpeg, SDL3 and the Vulkan loader keep with neutral text.

The Windows zip is unpacked again and checked a second time; the APK is
unpacked and checked, and its signature verified. `SHA256SUMS.txt` lists the
checksums of both packages.

The program itself checks the disc image at every start (the SHA-1 of its
BOOT.BIN) and refuses any other version, since the code built into it belongs
to that executable.

## Licenses in a release

The project is GPL-2.0-or-later; `SOURCE.txt` and the release page point to
the tagged source. SDL3 (zlib), the Vulkan loader (Apache-2.0) and the MIT
components need their notices, which the packages carry. FFmpeg is LGPL: it is
shipped as shared libraries (DLLs on Windows; `libavcodec.so`/`libavutil.so`
in the APK) that a player can replace, with its license and source location.
