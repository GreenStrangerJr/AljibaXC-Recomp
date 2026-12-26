// SPDX-License-Identifier: GPL-2.0-or-later
// The Android app's on-screen touch controls (recomp/android/java/.../TouchControls.kt,
// RadialGamePad views over the game): what they hold, and whether they are shown.
#pragma once

#include <cstdint>
#include <string>

namespace aljibaxc::core::android {

// PSP buttons held on the touch controls (sceCtrl bits: d-pad, face buttons,
// L, R, START, SELECT); 0 when none or when they are hidden. Any thread.
[[nodiscard]] std::uint32_t touch_buttons();

// settings.ini [input] touch_controls: 0 off, 1 always shown, 2 automatic
// (hidden while a controller or a handheld's own buttons are used, back when
// the screen is touched); touch_vibration 0/1; touch_size -9..+9 (x 2^(n/9)).
// preview: shown whatever the mode (GAME SETTINGS > TOUCHSCREEN is open).
// Returns at once; the UI thread applies it.
void set_touch_controls(int mode, int vibration, int size, bool preview);

// The graphics test's label (graphics_test.hpp), at the top centre over the game.
// Returns at once; the UI thread shows it.
void set_test_label(const std::string &text);

} // namespace aljibaxc::core::android
