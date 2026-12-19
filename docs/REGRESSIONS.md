# Regressions and fixed defects

Each: what broke, cause, fix, and the check that now covers it.

| Date | Symptom | Cause | Fix | Covered by |
|---|---|---|---|---|
| 2026-11 | Dots/lines on sprites and Dracula's cape (Android, worse at low scale) | Adreno texel-edge nudge in ge.frag also applied with sharp bilinear | Nudge skipped for sharp bilinear; whole-number magnification snaps to the texel centre | Android screenshots of the Dracula fight at several scales |
| 2026-11 | Flash on skipping a cutscene (60 fps) | Camera cut in tick 2 shown by the extra frame | Next frame repeats tick 1's real list (`g_repeat_real`) | Replay of a cutscene skip |
| 2026-11 | Money-bag score rises at 30 fps (60 fps) | `TaskScorePop` height raised by draw code | Extra frame sets it to half a step | `ALJIBAXC_TRACE_SCORE_POP` replay |
| 2026-11 | Linux package refused (home path in binaries) | Build paths embedded by FFmpeg, Vulkan loader, RPATH | Container build at /src/aljibaxc, clean RPATH | `release_linux.sh` checks |
| 2026-11 | OPTIONS > DISPLAY SIZE froze the game (endless loop, game thread at 0x08000538) with any wallpaper but TYPE 7; found on the Steam Deck, the code is the same on every platform. Probably the "crash on DISPLAY" of the first Linux test package (unconfirmed) | Two menu hooks at 0x0884B07C (kWpBackdrop, kDsPreview): the second took the first as its original code, so each continued into the other | One hook there (kWpBackdrop's covers DISPLAY SIZE); install_native_menu leaves out a second hook at one address (`[recomp-menu] two hooks at`). Verified on the Steam Deck 2026-11-27 (cd59004, normal wallpaper): DISPLAY SIZE, WALLPAPER TYPE, Rondo of Blood started, TYPE 7 then DISPLAY SIZE; no `[slow]`, no `two hooks`. Windows 2026-11-27: DISPLAY SIZE with a normal wallpaper works. Android 2026-11-28 (AljibaXC test build): checked with the rename round, works | DISPLAY SIZE and Rondo of Blood with wallpaper=1 |
| 2026-11 | Linux: Vulkan renderer unavailable on Wayland (Steam Deck desktop): software renderer, slow, GRAPHICS settings without effect | The vcpkg Vulkan loader packed in lib/ (`VK_KHR_wayland_surface` missing) | The system's loader is used, as Yakumo does; confirmed on the Steam Deck 2026-11-27 (Vulkan active, settings work) | `release_linux.sh` refuses a packed loader |
| 2026-11 | Linux: no sound | vcpkg SDL3 without audio drivers | Overlay port; release refuses an SDL3 without them (sound confirmed on the Steam Deck, 2026-11-26) | `release_linux.sh` SDL3 check |
