# Architecture

Verified against the repository (2026-11). The long research log with the
history of each subsystem is `recomp/README.md` (search its `###` headings).

## From disc to program

    disc image (user's own)
      -> BOOT.BIN, res/pce/PCE.ELF, res/ps/PS.ELF + res/ps/PSPBIN overlays, res/peke/PEKE.ELF
      -> psp_recomp (PSPRecomp/Yakumo, cloned into deps/, patched by recomp/patches/01-04)
      -> generated C++ in deps/aot/, deps/aot_pce/, deps/aot_ps/, deps/aot_peke/
      -> compiled with recomp/host into AljibaXC (Windows/Linux) or libmain.so (Android)

Generated code is never committed or published. Each unit holds ~4096 guest
instructions as one C++ function in which every instruction is a label
(`L_XXXXXXXX:`); guest registers live in a context struct (`ctx.gpr[]`);
calls go through `rt.invoke_chained_call`; the dispatcher resolves indirect
jumps and calls into other units. Import stubs resolve by NID to HLE functions.

## Runtime (recomp/host)

One thread runs, in order each frame: guest code, kernel/HLE, translation of
the GE display lists into Vulkan commands, and presenting. Only the software
renderer (`ge_soft.cpp`) uses worker threads.

| Layer | Main files |
|---|---|
| Entry, options, main loop, diagnostics | `main.cpp` |
| Kernel (threads, waits, time), HLE modules | `kernel.*`, `hle_kernel.cpp`, `hle_system.cpp`, `hle_io.cpp`, `hle_av.cpp`, `aljibaxc_nids.inc` |
| Guest memory | PSPRecomp `GuestMemory`: address & 0x1FFFFFFF; RAM from 0x08000000, VRAM 0x04000000 (2 MiB), scratchpad 0x00010000 (16 KiB, patch 01) |
| Graphics (default) | `core/gpu/` Vulkan renderer ported from Yakumo b61852a (MIT), bridged by `yakumo_video.cpp`; shaders embedded as SPIR-V (`ge_shaders.inc`) |
| Graphics (fallback) | `ge_soft.cpp` software renderer (CMake `-DALJIBAXC_GPU=0`) |
| Audio | `sas.cpp` (SAS voices), `atrac.cpp` (music, FFmpeg), `mpeg.cpp` (movies, FFmpeg), `audio_out.cpp` (SDL3 streams) |
| 60 fps | `fps60.cpp`, `cow_snapshot.cpp` (generator patch 04 hooks) |
| Menus | `native_menu.cpp` (RECOMP SETTINGS in the game's OPTIONS), `sotn_options.cpp`, `menu.cpp` |
| Settings | `settings.cpp` (settings.ini), `core/settings/` |
| Saves | `saves.cpp`, `pk/` (PSP save-data crypto, from PortableKit, MIT) |
| Platform | `platform_sdl.cpp` (SDL3 window/input/audio), `paths.cpp`, `core/platform/android_*.cpp` (JNI, SAF, display, performance hints) |
| Statistics | `core/perf/` frame statistics, overlay, per-frame CSV |

## Platforms and builds

| Platform | Build | Toolchain | Package |
|---|---|---|---|
| Windows | `recomp/windows/build_windows.ps1` | MSVC, CMake, Ninja, vcpkg | portable zip (`release_windows.ps1`) |
| Linux | `recomp/linux/build_linux.sh`; releases in the Steam Runtime 3 sniper container (`release_linux.sh`, at /src/aljibaxc) | GCC (sniper's newest g++), glibc 2.30+ | tar.gz |
| Android | `recomp/android/build_android.ps1` (reuses the Windows build's deps) | NDK clang, arm64-v8a, API 29+, Vulkan 1.1 | APK, release-signed |

Release rules and checks: `docs/RELEASING.md`. Third-party components and
licences: `CREDITS.md`.

## Tooling for Claude Code

Kept out of the repository, which holds the recompilation only (DECISIONS.md,
2026-12): `CLAUDE.md`, `.claude/` (settings, the project skill), `docs/HANDOFF.md`
and `tools/claude/` (the lookup index and the Claude-side test harness) stay on the
developer's machine. The shader script is `tools/regen_shaders.py`.
