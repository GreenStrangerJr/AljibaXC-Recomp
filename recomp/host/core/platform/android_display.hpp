// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/platform/android_display.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

struct ANativeWindow;

namespace aljibaxc::core::android {

// A preference for this surface, not a system display setting. Android may
// choose a different rate for power, thermal or display-policy reasons.
// Returns false when unavailable (including Android 10) or rejected.
[[nodiscard]] bool request_display_frame_rate(ANativeWindow *window, float rate);

} // namespace aljibaxc::core::android
