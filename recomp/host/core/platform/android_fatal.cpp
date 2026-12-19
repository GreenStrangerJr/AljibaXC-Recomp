// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/platform/android_fatal.cpp
// at commit 0a506b8; full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "platform/android_fatal.hpp"

#include <SDL3/SDL.h>

#include <sys/system_properties.h>

#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <system_error>

#include "paths.hpp"

namespace aljibaxc::core::android {
namespace {

namespace fs = std::filesystem;

std::string property(const char *name) {
    char value[PROP_VALUE_MAX] = {};
    return __system_property_get(name, value) > 0 ? std::string(value) : std::string();
}

} // namespace

std::string system_summary() {
    std::string text =
        "Android " + property("ro.build.version.release") + " (API " + std::to_string(SDL_GetAndroidSDKVersion()) + ")";
    const std::string maker = property("ro.product.manufacturer");
    const std::string model = property("ro.product.model");
    if (!maker.empty() || !model.empty()) text += ", " + maker + (maker.empty() ? "" : " ") + model;
    std::string chip = property("ro.soc.model");
    if (chip.empty()) chip = property("ro.board.platform");
    if (!chip.empty()) text += " (" + chip + ")";
    return text;
}

// AljibaXC: the log is aljibaxc.log in the app's folder on the shared storage
// (Android/data/<package>/files), which a PC sees over USB; no copying through
// the document picker.
std::optional<SavedLogs> save_logs(const fs::path &, const std::string &) { return std::nullopt; }

void fatal_error(const std::string &title, const std::string &text, int exit_code) {
    std::cout << "[fatal] " << text << "\n" << std::flush;
    std::cerr << "[fatal] " << text << "\n" << std::flush;
    std::fflush(stdout);
    std::fflush(stderr);
    std::error_code ec;
    const fs::path dir = aljibaxc::app_dir();
    fs::copy_file(dir / "aljibaxc.log", dir / "aljibaxc-fatal.log", fs::copy_options::overwrite_existing, ec);
    const std::string message = text + "\n\nThe log is in Android/data/<this app>/files/aljibaxc-fatal.log.";
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), message.c_str(), nullptr);
    std::fflush(stdout);
    std::_Exit(exit_code);
}

} // namespace aljibaxc::core::android
