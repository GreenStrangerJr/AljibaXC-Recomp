// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/alpha_test.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include <cstdint>

namespace aljibaxc::core::gpu {

// The fragment shader receives normalized alpha in [0, 1]: vertex colors
// and textures are UNORM, lighting clamps its color, and texturing preserves
// or multiplies alpha. Only these comparisons pass for every such value.
// Keep masked and unknown comparisons on the existing shader path.
[[nodiscard]] inline bool requires_alpha_test(
    bool enabled, std::uint32_t function, std::uint32_t reference, std::uint32_t mask) {
    if (!enabled || function == 0u) return false;
    if (mask == 0xFFu && ((function == 5u && reference == 255u) || (function == 7u && reference == 0u))) return false;
    return true;
}

} // namespace aljibaxc::core::gpu
