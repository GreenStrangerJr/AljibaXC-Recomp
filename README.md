<p align="center">
  <img src="recomp/icon/aljibaxc_icon.png" alt="AljibaXC" width="128">
</p>

<h1 align="center">AljibaXC</h1>

<p align="center">
  <b>Castlevania: The Dracula X Chronicles</b> on Windows, Linux and Android.<br>
  Recompiled from the PSP original. True 60 fps, up to 8x resolution.
</p>

<p align="center">
  <a href="../../releases">Download</a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="docs/BUILDING.md">Building</a> ·
  <a href="CHANGELOG.md">Changelog</a>
</p>

---

AljibaXC translates the game's PSP code to C++ and builds it for your device.
It is not an emulator. It draws with its own Vulkan renderer.

> **You need your own copy of the game.** This project has no game data, and
> neither do its releases. You supply your own disc image.

## Features

- **Three games:** the Dracula X Chronicles remake, Rondo of Blood and
  Symphony of the Night.
- **True 60 fps:** the extra frames are real game states, not blended images.
- **High resolution:** up to 8x, with anti-aliasing and anisotropic filtering.
  Rondo of Blood uses sharp square pixels.
- **Settings in the game's own OPTIONS screen**, including a voice language
  (English or Japanese) for each game and, with the European release, the text
  language (English, French, German, Italian or Spanish).
- **HD texture packs** made for PPSSPP work as they are.
- **Real PSP saves** load directly.
- Keyboard and gamepad. Settings, saves and captures stay in the program's folder.

## Supported game

| Region | Title ID | Version | Media |
|---|---|---|---|
| Europe | **ULES00841** | 1.03 | UMD disc or PSN image |
| USA | **ULUS10277** | 1.02 | UMD disc or PSN image |
| Korea | **ULKS46155** | 2.00 | UMD disc image |

Other versions are refused. Europe is the best tested; see
[docs/REGION_SUPPORT.md](docs/REGION_SUPPORT.md).

## Getting started

1. Download your system's file from [Releases](../../releases).
2. Windows and Linux: unpack it and put your disc image in the `game` folder.
   Android: install the APK and pick the image when asked.
3. Start `AljibaXC` (`AljibaXC.exe` on Windows).

| Platform | File | Needs |
|---|---|---|
| Windows | `AljibaXC-<version>-windows-x64.zip` | Windows 10 or 11, 64-bit, Vulkan |
| Linux | `AljibaXC-<version>-linux-x86_64.tar.gz` | x86-64, glibc 2.31+, Vulkan (tested on the Steam Deck OLED) |
| Android | `AljibaXC-<version>-android-arm64.apk` | Android 10+, 64-bit ARM, Vulkan |

Checksums are in each release's `SHA256SUMS.txt`. To build it yourself, see
[docs/BUILDING.md](docs/BUILDING.md).

## Controls

| Keyboard | PSP |
|---|---|
| W / A / S / D | D-pad |
| Arrow keys | Analog stick |
| K / L / J / I | Cross / Circle / Square / Triangle |
| U / O | L / R |
| Enter / Space | Start / Select |
| Alt+Enter | windowed / borderless |

Gamepads work too.

**Debug mode** (`[debug] debug_mode=1` in `settings.ini`) adds these keys:

| Key | Action |
|---|---|
| F1 | settings overlay |
| F4 | object labels and boxes |
| F5 | pause, then step |
| F9 | screenshots of the next 60 frames |
| F11 | frame dump |
| F12 | bug report |

Settings, including 30 / 60 fps, are in the game's **OPTIONS** and in
`settings.ini`. Folders next to the program:

| Folder | Contents |
|---|---|
| `saves/PSP/SAVEDATA/<disc ID>` | saves (copy a real PSP's saves here) |
| `gpu/textures/<disc ID>` | HD texture pack (PPSSPP format) |
| `captures/` | debug captures: screenshots, frame dumps, bug reports |

## Known issues

- Some enemies still move at 30 fps in 60 fps mode.
- Android works but its performance is still being tuned.
- The USA and Korean releases are less tested than the European one.

**Bug reports:** set `[debug] debug_mode=1` in `settings.ini`, press F12 right
after the problem and attach the `captures/report_NNN` folder. See
[docs/BUG_REPORTS.md](docs/BUG_REPORTS.md).

## For developers

| | |
|---|---|
| [docs/BUILDING.md](docs/BUILDING.md) | build for Windows, Linux and Android |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | how the pieces fit together |
| [docs/DECOMP.md](docs/DECOMP.md) | reverse engineering of `BOOT.BIN` |
| [recomp/README.md](recomp/README.md) | runtime notes |

## Credits

AljibaXC builds on the work of others. Thank you to:

- **[Yakumo and PSPRecomp](https://github.com/TeamGDB/Yakumo)**: the Vulkan renderer
  and the static recompiler.
- **[PortableKit](https://github.com/TeamGDB/PortableKit)**: reading and writing real
  PSP saves.
- **[PPSSPP](https://github.com/hrydgard/ppsspp)**: support for PSN images, the HD
  texture pack format, and its knowledge of the PSP.
- **[Lemuroid](https://github.com/Swordfish90/Lemuroid)**: the on-screen controls on
  Android, through its [RadialGamePad](https://github.com/Swordfish90/RadialGamePad)
  library.
- **[SDL](https://github.com/libsdl-org/SDL)**: window, input and sound.
- **[FFmpeg](https://ffmpeg.org/)**: music and movie decoding.
- **[Dear ImGui](https://github.com/ocornut/imgui)**: the debug and settings overlay.
- **MMPX** by Morgan McGuire and Mara Gagiu: the pixel art upscaling method.
- **[splat](https://github.com/ethteck/splat)**: disassembly for the decompilation.

The full list, with versions and licenses, is in [CREDITS.md](CREDITS.md).

**Use of AI:** the recompilation's backend has been developed primarily using AI agents.

## License

Licensed under the **GNU GPL, version 2 or later** ([LICENSE](LICENSE)). Builds
include PPSSPP's KIRK code (GPL 3.0 or later), so they are distributed under
**GPL 3.0** (`licenses/GPL-3.0.txt`). The patches in `recomp/patches/` modify
PSPRecomp and are MIT licensed.

Castlevania and The Dracula X Chronicles are trademarks of Konami Digital
Entertainment. This project is not affiliated with or endorsed by Konami.
