// SPDX-License-Identifier: GPL-2.0-or-later
// Recompilation settings (RECOMP SETTINGS): kept in settings.ini, applied live.
#pragma once
#include <string>

namespace aljibaxc {
struct Settings {
    // Graphics
    int internal_res = 1;      // render resolution multiplier; above 1 needs the GPU renderer
    int gpu_res = 2;           // Vulkan renderer: render resolution, 480x272 x gpu_res; 0: the window's own size (native)
    int anti_aliasing = 0;     // 0 off, 1 post-process (edge smoothing on the output picture)
    int texture_filter = 0;    // always 0, as the game sets it (TEXTURES retired; load() keeps it 0)
    int anisotropic = 0;       // 0 off; above 0 needs the GPU renderer
    // Display
    int window_scale = 0;      // windowed size = 480x272 x scale (1..8); 0: the screen's size (a maximized window)
    int window_mode = 0;       // 0 windowed, 1 borderless (desktop fullscreen), 2 exclusive fullscreen
    bool vsync = false;
    int framerate = 60;        // 30 (the original) or 60 (draws after both logic ticks; AOT builds)
    int fps60_mode = 1;        // always 1: the extra game frame (0, hybrid interpolation, is retired; load() keeps it 1)
    int output_filter = 0;     // scaling the picture to the window: 0 sharp (nearest), 1 smooth (bilinear)
    // Vulkan renderer
    int screen_filter = 0;     // scaling the picture to the window: 0 sharp (nearest), 1 smooth (bilinear)
    int aspect = 0;            // 0 the PSP's shape (black bars), 1 stretched to the window
    int upscale_2d = 0;        // 2D textures at high render resolutions: 0 as they are, 1 MMPX (smoothed pixel art)
    int sharp_3d = 0;          // 3D textures: 0 as the game filters them, 1 sharp (each texel kept square, edges smoothed)
    int texture_pack = 1;      // EXTRA > TEXTURE PACK > HD PACK: draw an installed HD texture pack (gpu/textures/<disc ID>)
    int texture_compat = 1;    // ... COMPATIBILITY: our own pack (what only the recomp draws, as END GAME) wins over it
    // Game options kept here instead of in the save file (the save keeps the
    // game's own value, so saves stay valid on a PSP and other emulators).
    int wallpaper = 0;           // WALLPAPER TYPE 1-6 (the game's) or 7 (black); 0: not chosen yet (the save's is adopted)
    int language = 1;            // TEXT: the PSP system language the games see: 1 English, 2 French, 3 Spanish, 4 German, 5 Italian
    int voice_rob = 0;           // VOICE LANGUAGE: Rondo of Blood's voices, 0 English, 1 Japanese
    int voice_sotn = 0;          // VOICE LANGUAGE: Symphony of the Night's voices, 0 English, 1 Japanese
    int infinite_health = 0;     // CHEATS: Richter's health refilled every frame in the main game
    int infinite_hearts = 0;     // CHEATS: hearts kept at 99 in the main game
    int unlock_games = 0;        // CHEATS: Rondo of Blood, Symphony of the Night and Peke open in ORIGINAL GAME (never saved)
    int sotn_size = 0;           // SOTN SIZE in FULL display size: 0 ORIGINAL (in game wider than the menus), 1 4:3, 2 3:2
    // Audio
    int android_low_latency = 1;   // Android: 1 the system's low-latency sound output, 0 its power-saving one (more delay)
    int android_audio_frames = 0;  // Android: the sound device's buffer, frames; 0 = the system's own size
    int android_audio_min_frames = 512;  // Android: with android_audio_frames 0, the system's size but not below this (0: no floor)
    int sotn_music_volume = 120;   // Symphony of the Night's music (PS_*.at3), percent of the original; voices and effects unchanged
    // Input
    int control_both = 1;      // CONTROL METHOD "ANALOG + BUTTONS": the stick also works as the directional buttons
    int touch_controls = 2;    // Android: on-screen controls: 0 off, 1 always, 2 automatic (hidden while a controller is used)
    int touch_vibration = 1;   // GAME SETTINGS > TOUCHSCREEN > VIBRATION: a click on each press and release
    int touch_size = 0;        // ... SIZE: -9..+9, the controls x 2^(n/9) (half to double)
    // Measuring ([debug] in settings.ini; not in the menu)
    int perf_overlay = 0;      // 0 off, 1 compact performance overlay, 2 full overlay
    int perf_csv = 0;          // 1: one line per frame to captures/perf_<date>_<time>.csv
    int report_seconds = 5;    // F12 reports also hold the last N seconds before F12 (0 off: no copy of each frame kept)
    int debug_mode = 0;        // 1: debug mode (F4: the game's objects labelled over the picture, and their list)
    // Paths
    std::string iso_path;      // the disc image last used (remembered for double-click starts)
};

Settings &settings();
const Settings &default_settings();
// The file settings are read from and saved to (settings.ini next to the
// executable unless --settings gives another path).
void set_settings_path(const std::string &path);
const std::string &settings_path();
bool load_settings();                    // missing file: defaults, returns false
bool save_settings();
void restore_default_settings();         // defaults, saved
// Settings needing a renderer feature this build does not have.
inline bool needs_gpu_renderer(const Settings &s) { return s.internal_res > 1 || s.anisotropic > 0; }
}  // namespace aljibaxc
