# Credits and third-party components

| Component | Use | License |
|---|---|---|
| [PSPRecomp / Yakumo](https://github.com/TeamGDB/Yakumo) | static recompiler and runtime core (fetched at build time, patched by `recomp/patches/`) | MIT |
| [SDL3](https://github.com/libsdl-org/SDL) | window, input, audio output | zlib |
| [FFmpeg](https://ffmpeg.org/) (libavcodec, libavutil) | Atrac3/Atrac3plus audio and H.264 movie decoding (linked dynamically) | LGPL-2.1-or-later |
| [vcpkg](https://github.com/microsoft/vcpkg) | builds SDL3 and FFmpeg | MIT |
| [splat](https://github.com/ethteck/splat) | disassembly for the matching decompilation | MIT |
| [PPSSPP](https://github.com/hrydgard/ppsspp) PrxDecrypter and libkirk | decrypting EBOOT.BIN on PSN images (`recomp/third_party/ppsspp`) | GPL-2.0 (PrxDecrypter), GPL-3.0-or-later (libkirk) |
| [RadialGamePad](https://github.com/Swordfish90/RadialGamePad) | Android on-screen touch controls, the library behind those of [Lemuroid](https://github.com/Swordfish90/Lemuroid), by Filippo Scognamiglio (`recomp/android/third_party/radialgamepad`, tag 2.0.0, adapted: its README) | GPL-3.0-or-later |
| [Kotlin](https://kotlinlang.org/) standard library | runtime of the touch controls' Kotlin code (in the Android app) | Apache-2.0 |
| [Dear ImGui](https://github.com/ocornut/imgui) | debug and settings overlay (`recomp/third_party/imgui`) | MIT (`licenses/DearImGui-MIT.txt`) |
| [stb](https://github.com/nothings/stb) by Sean Barrett | images and fonts (`recomp/third_party/stb_*.h`) | public domain |
| [xxHash](https://github.com/Cyan4973/xxHash) by Yann Collet | hashing (`recomp/third_party/xxhash`) | BSD-2-Clause (`licenses/xxHash-BSD-2-Clause.txt`) |

Reference material: the [PPSSPP](https://github.com/hrydgard/ppsspp) project's
documentation of PSP hardware and system behaviour, and other PSP
static-recompilation projects for design comparisons.

Castlevania: The Dracula X Chronicles © Konami Digital Entertainment. Not
included; you need your own copy of the game.

## Yakumo (GPU renderer)

The Vulkan GPU renderer in `recomp/host/core/` is ported from **Yakumo**
(<https://github.com/TeamGDB/Yakumo>, commit `b61852a`, 2026-10-28) and
adapted for The Dracula X Chronicles: its GE state and draw-call layer,
Vulkan renderer core, frame interpolation, frame pacing, texture-pack
loading (PPSSPP's replacement format), MMPX upscaling and the performance
overlay. Everything specific to the game Yakumo was written for is left
out: its HUD system, free camera, lock-on, controls and touch layouts,
glyph atlas, settings, installer and menus.

- License: MIT, Copyright (c) 2026 PSPRecomp contributors, Copyright (c) 2026
  Yakumo contributors. The full text is in `licenses/Yakumo-MIT.txt` and at
  the top of every ported file (SPDX-License-Identifier: MIT).
- The ported files keep the MIT license; the rest of this project is
  GPL-2.0-or-later (MIT code may be combined with GPL code).
- Changes for AljibaXC are marked in each file's header.

## PortableKit (save-data protection)

The PSP save-data protection in `recomp/host/pk/` (AES-128, AES-CMAC, the
save-data encryption and hashes in modes 1/3/5, PARAM.SFO handling, the
published console keys in `crypto_keys_builtin.cpp`) and its tests
(`recomp/host/tests/savedata_crypto_test.cpp`) are ported from **PortableKit**
(<https://github.com/TeamGDB/PortableKit>, commit `33800c4`, 2026-10-07).

- License: MIT, Copyright (c) 2026 PSPRecomp contributors, Copyright (c) 2026
  PortableKit contributors; full text in `licenses/PortableKit-MIT.txt` and
  at the top of every ported file.
- tiny-AES-c (`recomp/third_party/tiny_aes/`, by kokke) is bundled as
  PortableKit bundles it, under the Unlicense (its own `UNLICENSE` file).

## PPSSPP (PRX decryption)

`recomp/third_party/ppsspp/` holds PPSSPP's `Core/ELF/PrxDecrypter.cpp/.h` and
`ext/libkirk/` (<https://github.com/hrydgard/ppsspp>, commit `b00192d`,
2026-11-28), copied unchanged. The host uses them to decrypt the game's
EBOOT.BIN when a disc image has no plain BOOT.BIN (PSN images).

- PrxDecrypter: Copyright (c) 2012- PPSSPP Project, GPL 2.0 (PPSSPP is released
  under GPL 2.0 and later).
- libkirk: the KIRK engine by Draan and the PSP community (GPL 3.0 or later),
  `bn.c`/`ec.c` by Segher Boessenkool (GPL 2 or 3), `amctrl.c` by tpu, public-domain
  Rijndael (`AES.c`) and SHA-1 by David Ireland (`SHA1.c`).
- Because libkirk is GPL 3.0 or later, AljibaXC's programs are distributed under
  the GPL 3.0 (full text: `licenses/GPL-3.0.txt`); the project's own code stays
  GPL-2.0-or-later.
- `recomp/third_party/ppsspp/Common/` is AljibaXC's own (stand-ins for the PPSSPP
  headers these files include).
