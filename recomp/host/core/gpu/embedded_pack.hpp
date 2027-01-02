// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC: texture pack files built into the program.
#pragma once

namespace aljibaxc::core::gpu {

struct EmbeddedFile {
    const char *name;           // relative to the pack, '/' separated
    const unsigned char *data;
    unsigned long size;
};

// The compatibility pack: images for what only this recompilation draws (the
// OPTIONS labels, for one), which win over the player's pack while
// EXTRA > TEXTURE PACK > COMPATIBILITY is on. CMake builds it into the program
// from recomp/texture_compat (compat_pack_data.cpp, generated), so it is the
// same on every platform. An entry with no file keeps the original texture.
extern const EmbeddedFile kCompatPackFiles[];
extern const unsigned long kCompatPackFileCount;

} // namespace aljibaxc::core::gpu
