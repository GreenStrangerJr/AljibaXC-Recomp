// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 PortableKit contributors
// Ported from PortableKit (https://github.com/TeamGDB/PortableKit), host/save_data/aes128.cpp
// at commit 33800c4 (2026-10-07); full license text: licenses/PortableKit-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "save_data/aes128.hpp"

namespace portablekit::savedata {

Aes128::Aes128(const Block &key) { AES_init_ctx(&context_, key.data()); }

Block Aes128::encrypt(const Block &input) const {
    Block block = input;
    AES_ECB_encrypt(&context_, block.data());
    return block;
}

Block Aes128::decrypt(const Block &input) const {
    Block block = input;
    AES_ECB_decrypt(&context_, block.data());
    return block;
}

} // namespace portablekit::savedata
