// SPDX-License-Identifier: GPL-2.0-or-later
// Post-processing on the finished 480x272 picture (anti-aliasing setting).
#pragma once
#include <cstdint>
#include <vector>
namespace aljibaxc {
// Edge smoothing in the spirit of FXAA: where a pixel's local luma contrast is
// high, blend it with its neighbours along the edge (across a horizontal edge
// vertically, across a vertical edge horizontally). Writes into `out`.
void smooth_edges(const std::uint32_t *rgba, int w, int h, std::vector<std::uint32_t> &out);
}
