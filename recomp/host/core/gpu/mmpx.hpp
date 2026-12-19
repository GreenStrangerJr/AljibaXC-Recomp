// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/mmpx.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include <cstdint>
#include <vector>

namespace aljibaxc::core::gpu::ui {

// MMPX (Morgan McGuire and Mara Gagiu, "MMPX Style-Preserving Pixel Art
// Magnification", Journal of Computer Graphics Techniques 10(2), 2021):
// doubles an RGBA8 image (red in the low byte, alpha in the high one),
// keeping its exact palette, transparency and single-pixel features, and
// shaping diagonals, curves and corners from each pixel's 5x5 neighbourhood.
// Written for this project from the rules the paper lists; see
// docs/SOURCE_PROVENANCE.md. Pixels beyond the edges repeat the edge.
void mmpx_2x(const std::uint32_t *in, std::uint32_t width, std::uint32_t height, std::vector<std::uint32_t> &out);

} // namespace aljibaxc::core::gpu::ui
