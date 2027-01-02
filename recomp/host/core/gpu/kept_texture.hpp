// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC: a game texture the menus write words into, drawn as the game has it
// (never from a texture pack) while TEXTURE PACK > COMPATIBILITY is on: a pack's
// image of it was made without those words (END GAME on the title menu).
#pragma once

#include <cstdint>
#include <vector>

namespace aljibaxc::core::gpu {

struct KeptTexture {
    std::vector<std::uint32_t> addresses; // its copies in guest memory
    std::uint32_t width{};
    std::uint32_t height{};
    // Bytes only this texture has, at probe_offset from its start, in a part the
    // menus never write: a texture later loaded at the same address is not kept.
    std::uint32_t probe_offset{};
    std::vector<std::uint8_t> probe;
};

} // namespace aljibaxc::core::gpu
