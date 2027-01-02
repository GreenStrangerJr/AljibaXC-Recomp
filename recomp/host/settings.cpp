// SPDX-License-Identifier: GPL-2.0-or-later
#include "settings.hpp"
#include "paths.hpp"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace aljibaxc {
namespace {
Settings g_settings;
const Settings g_defaults;
std::string g_path;                    // empty: settings.ini next to the executable

// The disc image's path in a settings.ini up to 1.03 is in the system's code page. The
// program's own is UTF-8 now (aljibaxc.manifest), where such a path with accents is not
// valid and std::filesystem throws: it is converted, or left out if it cannot be.
std::string iso_path_to_utf8(const std::string &text) {
#ifdef _WIN32
    if (text.empty() || GetACP() != CP_UTF8) return text;          // before Windows 10 1903: still the system's
    const int size = int(text.size());
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0) > 0) return text;
    DWORD page = 0;
    if (!GetLocaleInfoEx(LOCALE_NAME_SYSTEM_DEFAULT, LOCALE_IDEFAULTANSICODEPAGE | LOCALE_RETURN_NUMBER,
                         reinterpret_cast<wchar_t *>(&page), sizeof page / sizeof(wchar_t))) return {};
    const int wide_size = MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, text.data(), size, nullptr, 0);
    if (wide_size <= 0) return {};
    std::wstring wide(std::size_t(wide_size), L'\0');
    MultiByteToWideChar(page, MB_ERR_INVALID_CHARS, text.data(), size, wide.data(), wide_size);
    const int utf8_size = WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_size, nullptr, 0, nullptr, nullptr);
    std::string utf8(std::size_t(utf8_size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), wide_size, utf8.data(), utf8_size, nullptr, nullptr);
    return utf8;
#else
    return text;
#endif
}

void clamp_all(Settings &s) {
    s.internal_res = std::clamp(s.internal_res, 1, 8);
    s.anti_aliasing = std::clamp(s.anti_aliasing, 0, 1);
    s.texture_filter = 0;             // as the game sets it (TEXTURES retired: 2D / 3D TEXTURES replace it)
    s.anisotropic = std::clamp(s.anisotropic, 0, 16);
    s.window_scale = std::clamp(s.window_scale, 0, 8);
    s.window_mode = std::clamp(s.window_mode, 0, 2);
    s.framerate = s.framerate >= 60 ? 60 : 30;
    s.output_filter = std::clamp(s.output_filter, 0, 1);
    s.fps60_mode = 1;                 // 60 fps is the extra game frame only (the hybrid mode is retired)
    s.screen_filter = std::clamp(s.screen_filter, 0, 1);
    s.aspect = std::clamp(s.aspect, 0, 1);
    s.upscale_2d = std::clamp(s.upscale_2d, 0, 1);
    s.sharp_3d = std::clamp(s.sharp_3d, 0, 1);
    s.texture_pack = std::clamp(s.texture_pack, 0, 1);
    s.texture_compat = std::clamp(s.texture_compat, 0, 1);
    s.control_both = std::clamp(s.control_both, 0, 1);
    s.touch_controls = std::clamp(s.touch_controls, 0, 2);
    s.touch_vibration = std::clamp(s.touch_vibration, 0, 1);
    s.touch_size = std::clamp(s.touch_size, -9, 9);
    s.sotn_music_volume = std::clamp(s.sotn_music_volume, 0, 200);
    s.android_low_latency = std::clamp(s.android_low_latency, 0, 1);
    s.android_audio_frames = std::clamp(s.android_audio_frames, 0, 8192);
    s.android_audio_min_frames = std::clamp(s.android_audio_min_frames, 0, 8192);
    s.wallpaper = std::clamp(s.wallpaper, 0, 7);
    s.sotn_size = std::clamp(s.sotn_size, 0, 2);
    s.infinite_health = s.infinite_health ? 1 : 0;
    s.infinite_hearts = s.infinite_hearts ? 1 : 0;
    s.unlock_games = s.unlock_games ? 1 : 0;
    s.language = std::clamp(s.language, 1, 5);
    s.voice_rob = s.voice_rob ? 1 : 0;
    s.voice_sotn = s.voice_sotn ? 1 : 0;
    s.gpu_res = std::clamp(s.gpu_res, 0, 8);
    s.perf_overlay = std::clamp(s.perf_overlay, 0, 2);
    s.perf_csv = s.perf_csv ? 1 : 0;
    s.report_seconds = std::clamp(s.report_seconds, 0, 10);
    s.debug_mode = std::clamp(s.debug_mode, 0, 1);
}
}  // namespace

Settings &settings() { return g_settings; }
const Settings &default_settings() { return g_defaults; }
void set_settings_path(const std::string &path) { g_path = path; }
const std::string &settings_path() {
    if (g_path.empty()) g_path = (app_dir() / "settings.ini").string();
    return g_path;
}

bool load_settings() {
    std::ifstream in(settings_path());
    if (!in) { g_settings = g_defaults; return false; }
    Settings s = g_defaults;
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        auto trim = [](std::string &x) { x.erase(0, x.find_first_not_of(" \t\r")); x.erase(x.find_last_not_of(" \t\r") + 1); };
        trim(k); trim(v);
        if (k == "iso") { s.iso_path = iso_path_to_utf8(v); continue; }
        int n = 0;
        try { n = std::stoi(v); } catch (...) { continue; }
        if (k == "internal_res") s.internal_res = n;
        else if (k == "anti_aliasing") s.anti_aliasing = n;
        else if (k == "texture_filter") s.texture_filter = n;
        else if (k == "anisotropic") s.anisotropic = n;
        else if (k == "window_scale") s.window_scale = n;
        else if (k == "window_mode") s.window_mode = n;
        else if (k == "gpu_res") s.gpu_res = n;
        else if (k == "vsync") s.vsync = n != 0;
        else if (k == "framerate") s.framerate = n;
        else if (k == "output_filter") s.output_filter = n;
        else if (k == "fps60_mode") s.fps60_mode = n;
        else if (k == "screen_filter") s.screen_filter = n;
        else if (k == "aspect") s.aspect = n;
        else if (k == "upscale_2d") s.upscale_2d = n;
        else if (k == "sharp_3d") s.sharp_3d = n;
        else if (k == "texture_pack") s.texture_pack = n;
        else if (k == "texture_compat") s.texture_compat = n;
        else if (k == "control_both") s.control_both = n;
        else if (k == "touch_controls") s.touch_controls = n;
        else if (k == "touch_vibration") s.touch_vibration = n;
        else if (k == "touch_size") s.touch_size = n;
        else if (k == "sotn_music_volume") s.sotn_music_volume = n;
        else if (k == "android_low_latency") s.android_low_latency = n;
        else if (k == "android_audio_frames") s.android_audio_frames = n;
        else if (k == "android_audio_min_frames") s.android_audio_min_frames = n;
        else if (k == "wallpaper") s.wallpaper = n;
        else if (k == "sotn_size") s.sotn_size = n;
        else if (k == "infinite_health") s.infinite_health = n;
        else if (k == "infinite_hearts") s.infinite_hearts = n;
        else if (k == "unlock_games") s.unlock_games = n;
        else if (k == "language") s.language = n;
        else if (k == "voice_rob") s.voice_rob = n;
        else if (k == "voice_sotn") s.voice_sotn = n;
        else if (k == "perf_overlay") s.perf_overlay = n;
        else if (k == "perf_csv") s.perf_csv = n;
        else if (k == "report_seconds") s.report_seconds = n;
        else if (k == "debug_mode") s.debug_mode = n;
    }
    clamp_all(s);
    g_settings = s;
    return true;
}

bool save_settings() {
    clamp_all(g_settings);
    const Settings &s = g_settings;
    std::ofstream out(settings_path(), std::ios::trunc);
    if (!out) { std::fprintf(stderr, "[settings] cannot write %s\n", settings_path().c_str()); return false; }
    out << "# AljibaXC - RECOMP SETTINGS\n"
        << "[graphics]\n"
        << "internal_res=" << s.internal_res << "      # 1 = native 480x272 (higher needs the GPU renderer)\n"
        << "gpu_res=" << s.gpu_res << "           # Vulkan renderer (ALJIBAXC_GPU=1): 480x272 x gpu_res; 0 = the window's size (native)\n"
        << "anti_aliasing=" << s.anti_aliasing << "     # 0 off, 1 post-process edge smoothing\n"
        << "texture_filter=" << s.texture_filter << "    # 0 as the game sets it, 1 nearest, 2 bilinear\n"
        << "anisotropic=" << s.anisotropic << "       # 0 off (needs the GPU renderer)\n"
        << "[display]\n"
        << "window_scale=" << s.window_scale << "      # windowed size = 480x272 x this (1-8); 0 = the screen's size\n"
        << "window_mode=" << s.window_mode << "       # 0 windowed, 1 borderless, 2 fullscreen\n"
        << "vsync=" << (s.vsync ? 1 : 0) << "\n"
        << "framerate=" << s.framerate << "        # 30 (original) or 60\n"
        << "fps60_mode=" << s.fps60_mode << "       # at 60: 0 hybrid (3D interpolated, 2D screens extra frame), 1 extra game frame only\n"
        << "output_filter=" << s.output_filter << "     # scaling to the window: 0 sharp, 1 smooth\n"
        << "[vulkan]\n"
        << "screen_filter=" << s.screen_filter << "     # scaling to the window: 0 sharp, 1 smooth\n"
        << "aspect=" << s.aspect << "            # 0 the PSP's shape, 1 stretched to the window\n"
        << "upscale_2d=" << s.upscale_2d << "        # 2D textures: 0 as they are, 1 MMPX\n"
        << "sharp_3d=" << s.sharp_3d << "          # 3D textures: 0 as the game filters them, 1 sharp\n"
        << "texture_pack=" << s.texture_pack << "      # HD texture pack (gpu/textures/<disc ID>): 0 off, 1 on\n"
        << "texture_compat=" << s.texture_compat << "    # with the pack: 1 the recomp's own textures (END GAME) win over it, 0 the pack's\n"
        << "[game]\n"
        << "wallpaper=" << s.wallpaper << " # WALLPAPER TYPE: 1-6 the game's, 7 black (0 = take the save's)\n"
        << "sotn_size=" << s.sotn_size << " # SOTN SIZE in FULL display size: 0 original, 1 4:3, 2 3:2\n"
        << "language=" << s.language << " # LANGUAGE > TEXT (European disc): 1 English, 2 French, 3 Spanish, 4 German, 5 Italian\n"
        << "voice_rob=" << s.voice_rob << " # VOICE LANGUAGE: Rondo of Blood's voices, 0 English, 1 Japanese\n"
        << "voice_sotn=" << s.voice_sotn << " # VOICE LANGUAGE: Symphony of the Night's voices, 0 English, 1 Japanese\n"
        << "infinite_health=" << s.infinite_health << " # CHEATS: 1 = Richter's health is refilled every frame (main game)\n"
        << "infinite_hearts=" << s.infinite_hearts << " # CHEATS: 1 = hearts kept at 99 (main game)\n"
        << "unlock_games=" << s.unlock_games << " # CHEATS: 1 = Rondo of Blood, Symphony of the Night and Peke can be played without finding them (not written to the save)\n"
        << "[audio]\n"
        << "sotn_music_volume=" << s.sotn_music_volume << " # Symphony of the Night's music, percent (100 = original; voices and effects unchanged)\n"
        << "android_low_latency=" << s.android_low_latency << " # Android: 1 the system's low-latency sound output, 0 its power-saving one (more delay)\n"
        << "android_audio_frames=" << s.android_audio_frames << " # Android: the sound device's buffer in frames (0 = the system's own size)\n"
        << "android_audio_min_frames=" << s.android_audio_min_frames << " # Android: with the line above 0, the system's size but not below this (crackling: raise it; sound delay: lower it; 0 = no floor)\n"
        << "[input]\n"
        << "control_both=" << s.control_both << "      # 1: the analog stick also works as the directional buttons\n"
        << "touch_controls=" << s.touch_controls << "    # Android: on-screen controls: 0 off, 1 always, 2 automatic (hidden while a controller is used)\n"
        << "touch_vibration=" << s.touch_vibration << "   # GAME SETTINGS > TOUCHSCREEN: 1 a click on each press\n"
        << "touch_size=" << s.touch_size << "        # GAME SETTINGS > TOUCHSCREEN: -9..+9 (half to double size)\n"
        << "[debug]\n"
        << "perf_overlay=" << s.perf_overlay << "      # performance overlay: 0 off, 1 compact, 2 full\n"
        << "perf_csv=" << s.perf_csv << "          # 1: one line per frame to captures/perf_<date>_<time>.csv\n"
        << "report_seconds=" << s.report_seconds << "    # F12 bug reports also keep the last N seconds before F12 (0-10; 0 off)\n"
        << "debug_mode=" << s.debug_mode << "        # 1: debug mode (F4: object labels and list over the game)\n"
        << "[paths]\n"
        << "iso=" << s.iso_path << "\n";
    return bool(out);
}

void restore_default_settings() {
    const Settings kept = g_settings;                           // keep the disc image and the game's own options
    g_settings = g_defaults;
    g_settings.iso_path = kept.iso_path;
    g_settings.wallpaper = kept.wallpaper;
    g_settings.sotn_size = kept.sotn_size;
    g_settings.language = kept.language;                        // the running game's: changing it needs a restart
    save_settings();
}
}  // namespace aljibaxc
