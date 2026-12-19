// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/platform/android_display.cpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "android_display.hpp"

#include <dlfcn.h>

#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace aljibaxc::core::android {
namespace {

// ANativeWindow_setFrameRate is available from API 30. Resolve it at run
// time so the same APK still loads on Android 10 (API 29). Signature and
// compatibility value follow the Android NDK native_window.h contract.
using SetRate = std::int32_t (*)(ANativeWindow *, float, std::int8_t);

SetRate load_set_rate() {
    void *library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) return nullptr;
    // Keep the library loaded while its function pointer is in use.
    return reinterpret_cast<SetRate>(dlsym(library, "ANativeWindow_setFrameRate"));
}

} // namespace

bool request_display_frame_rate(ANativeWindow *window, float rate) {
    if (window == nullptr || !std::isfinite(rate) || rate <= 0.0f) return false;
    if (std::getenv("ALJIBAXC_NO_DISPLAY_RATE_REQUEST") != nullptr) return false;
    static const SetRate set_rate = load_set_rate();
    // DEFAULT compatibility is for games, unlike FIXED_SOURCE for video.
    return set_rate != nullptr && set_rate(window, rate, 0) == 0;
}

} // namespace aljibaxc::core::android
