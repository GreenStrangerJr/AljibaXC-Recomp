// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/platform/android_performance.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include <cstdint>

// Android's performance hints (ADPF, APerformanceHint, Android 13 and later).
// The game's thread works in a burst each frame and then sleeps until real
// time catches up, so on its own the kernel sees a thread that is mostly idle
// and keeps its core's clock low; each frame's burst then runs slowly. Telling
// the system how long a frame's work took, against the time it has, lets it
// raise the clock before frames run late. Only in the Android app.
namespace aljibaxc::core::android {

// Called once per game frame on the game's thread: `work_ns` is the time the
// frame kept the thread busy (not the time it slept to hold real time).
// Opens the session on the first call; does nothing where the system offers
// no hints or ALJIBAXC_NO_PERFORMANCE_HINT is set.
void report_frame_work(std::int64_t work_ns);

} // namespace aljibaxc::core::android
