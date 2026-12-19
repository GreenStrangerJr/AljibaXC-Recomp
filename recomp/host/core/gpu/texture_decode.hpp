// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/texture_decode.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include "ge_state.hpp"

#include <cstdint>
#include <vector>

namespace aljibaxc::core::gpu {

// Decodes a PSP texture into RGBA8888 (one std::uint32_t per texel, red in the
// low byte). Handles the direct colour formats, 4/8/16/32-bit palettes, DXT1/3/5
// and the swizzled layout. Returns false when the texture cannot be read.
bool decode_texture(const GuestMemory &memory, const TextureState &texture, std::vector<std::uint32_t> &out);

// What decoding a texture reads from guest memory, copied, so that it can be
// decoded on another thread while the game goes on changing memory.
struct TextureSnapshot {
    TextureState texture;
    std::uint32_t row_bytes{};
    std::vector<std::uint8_t> texels;
    std::vector<std::uint8_t> clut; // the palette's first 512 entries, for the indexed formats
};
// Copies what decode_texture() would read; false for a texture it cannot copy
// that way (a block format, a run not contiguous in host memory), which is
// then decoded at once.
bool snapshot_texture(const GuestMemory &memory, const TextureState &texture, TextureSnapshot &snapshot);
// Decodes a snapshot to the texels decode_texture() gives. Safe on any thread;
// unswizzles the snapshot's texels in place.
bool decode_snapshot(TextureSnapshot &snapshot, std::vector<std::uint32_t> &out);

// Key that identifies the decoded contents of a texture for caching.
[[nodiscard]] std::uint64_t texture_key(const GuestMemory &memory, const TextureState &texture);

} // namespace aljibaxc::core::gpu
