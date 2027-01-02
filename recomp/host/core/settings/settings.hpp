// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/settings/settings.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include <cstdint>
#include <string>

// AljibaXC: the renderer's settings only. Yakumo's module also held its game's
// controls, touch layouts, HUD, camera, network and save options and kept
// them in a settings.ini of its own; here the host's settings (settings.hpp
// next to main.cpp, the settings.ini beside the executable) are the only
// ones the player has, and the host copies what the renderer needs into
// current() before starting it and whenever they change. Nothing here reads
// or writes a file.
namespace aljibaxc::core::settings {

enum class PresentMode { Fifo, Mailbox, Immediate };
// How the game's picture meets the window. Original keeps the PSP's shape with
// black bars, Stretch fills the window by stretching it, and Fill gives the
// game the window's shape.
enum class Aspect { Original, Stretch, Fill };
enum class PerfDisplay { Off, Overlay, OverlayAndLog, Log, Compact, CompactAndLog };
// How the game's 2D textures are drawn at a high internal resolution
// (gpu/ui_textures.hpp): as they are, sharp bilinear, or doubled with MMPX.
enum class UiTextures { Off, Sharp, Mmpx };
// Presents per second. The game makes 30 frames a second; the faster rates
// add frames in between with blended movement (frame interpolation), and
// Display follows the display's refresh rate.
enum class FrameRate { Fps30, Fps45, Fps60, Fps90, Fps120, Display };
// GPU compatibility mode: the renderer leaves out what old mobile drivers
// have been seen to get wrong (gpu/device_report.hpp). Auto turns it on for
// those drivers only.
enum class GpuCompat { Auto, On, Off };

struct Settings {
    std::uint32_t internal_scale{2u}; // render resolution, multiples of 480x272; 0: the window's
    std::uint32_t window_scale{2u};   // windowed size, multiples of 480x272
    bool fullscreen{};
    PresentMode present_mode{PresentMode::Fifo};
    Aspect aspect{Aspect::Original};
    bool sharp_screen{};             // nearest instead of linear scaling to the window
    bool sharp_textures{};           // nearest instead of linear texture sampling
    bool texture_pack{true};         // draw an installed HD texture pack's images instead of the game's
    bool texture_compat{true};       // AljibaXC: the built-in compatibility pack wins over the pack (embedded_pack.hpp)
    std::string texture_pack_folder; // a pack used where it is instead of textures/<disc id>; empty: none
    bool unthrottled{};              // emulated time runs ahead of real time
    FrameRate frame_rate{FrameRate::Fps30};
    bool frame_rate_auto{true}; // lower the frame rate rather than slow the game
    PerfDisplay perf{PerfDisplay::Off};
    GpuCompat gpu_compat{GpuCompat::Auto};
    UiTextures ui_textures{UiTextures::Off};
    bool sharp_3d{};                 // AljibaXC: 3D (not through-mode) textures sampled sharp bilinear
    bool sharp_all{};                // AljibaXC: every textured draw sampled sharp bilinear (Rondo of Blood's pixel art)
};

inline constexpr std::uint32_t kMaxInternalScale = 8u;
inline constexpr std::uint32_t kMaxWindowScale = 4u;

// The renderer's settings for this run.
[[nodiscard]] Settings &current();
// Kept for the renderer's callers; the host keeps the player's settings.
inline void save() {}
// The environment variable that decides the setting stored under `key` for
// this run, or null (ALJIBAXC_GPU_COMPAT for "video.gpu_compat").
[[nodiscard]] const char *overridden_by(const char *key);

} // namespace aljibaxc::core::settings
