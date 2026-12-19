// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/settings/settings.cpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "settings/settings.hpp"

#include <cstdlib>
#include <cstring>
#include <string>

namespace aljibaxc::core::settings {

Settings &current() {
    static Settings settings = [] {
        Settings value;
        // ALJIBAXC_GPU_COMPAT=on/off/auto, as Yakumo's variable for the setting.
        if (const char *compat = std::getenv("ALJIBAXC_GPU_COMPAT")) {
            if (std::strcmp(compat, "on") == 0) value.gpu_compat = GpuCompat::On;
            else if (std::strcmp(compat, "off") == 0) value.gpu_compat = GpuCompat::Off;
        }
        // ALJIBAXC_PERF=overlay/log/overlay+log/compact/compact+log; ALJIBAXC_UI_TEXTURES=sharp/mmpx.
        if (const char *perf = std::getenv("ALJIBAXC_PERF")) {
            const std::string text = perf;
            if (text == "overlay") value.perf = PerfDisplay::Overlay;
            else if (text == "log") value.perf = PerfDisplay::Log;
            else if (text == "overlay+log" || text == "1") value.perf = PerfDisplay::OverlayAndLog;
            else if (text == "compact") value.perf = PerfDisplay::Compact;
            else if (text == "compact+log") value.perf = PerfDisplay::CompactAndLog;
        }
        if (const char *ui = std::getenv("ALJIBAXC_UI_TEXTURES")) {
            if (std::strcmp(ui, "sharp") == 0) value.ui_textures = UiTextures::Sharp;
            else if (std::strcmp(ui, "mmpx") == 0) value.ui_textures = UiTextures::Mmpx;
        }
        return value;
    }();
    return settings;
}

const char *overridden_by(const char *key) {
    if (key != nullptr && std::strcmp(key, "video.gpu_compat") == 0 && std::getenv("ALJIBAXC_GPU_COMPAT") != nullptr)
        return "ALJIBAXC_GPU_COMPAT";
    return nullptr;
}

} // namespace aljibaxc::core::settings
