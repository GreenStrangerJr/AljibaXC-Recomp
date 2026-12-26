// SPDX-License-Identifier: GPL-2.0-or-later
// Graphics test (build_android.ps1 -GraphicsTest, or ALJIBAXC_GRAPHICS_TEST=1): for a player's
// device that draws the scenery but not the characters (GitHub issue 9). Every few seconds the
// characters' draws, and only those, are drawn another way; the screen shows "TEST n OF 8", the
// log what each one is and what the draws hold. Never in a release.
#pragma once

#include "ge_state.hpp"

#include <array>
#include <cstdint>

namespace aljibaxc::core::gpu::graphics_test {

struct Changes {
    bool unlit{};       // no lighting in the vertex shader
    bool no_depth{};    // no depth test
    bool flat_z{};      // every vertex at the middle of the depth range: nothing clipped near or far
    bool no_alpha{};    // no alpha test (the shader variant without discard)
    bool expanded{};    // plain triangles in the vertex buffer, no index list
    bool no_cull{};     // both sides of every triangle
    bool flat_color{};  // one bright colour: no texture, no blending
};

// Fixed at the first call.
[[nodiscard]] bool enabled();
// The test shown now, from 1; 0 when off.
[[nodiscard]] std::uint32_t current();
// What to change for this draw: nothing unless it is one of the characters' (3D, lit or skinned).
[[nodiscard]] Changes changes_for(const DrawCall &call);

struct DrawNote {
    const std::array<float, 16> *transform{}; // as pushed, column major
    bool lit{}, depth_test{}, cull{}, alpha_test{}, blend{};
    bool pipeline{}; // false: the driver refused it, so the draw is skipped
};
// Counts a draw for the log (one frame of each test).
void note_draw(const DrawCall &call, const DrawNote &note);
// At each present: moves to the next test when it is due.
void frame();

} // namespace aljibaxc::core::gpu::graphics_test
