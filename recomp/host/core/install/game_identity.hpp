// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/install/game_identity.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once
#include "release.hpp"   // AljibaXC: the running release

// Identity of the game. AljibaXC: of the running release (several are supported).
namespace aljibaxc::core::install {

// AljibaXC: Castlevania: The Dracula X Chronicles. Only the disc ID is used, for
// the texture-pack folder name: the running release's (ULES00841, ULUS10277;
// recomp/host/release.hpp).
inline const char *disc_id() { return aljibaxc::current_release().disc_id; }
inline constexpr const char *kGameTitle = "Castlevania: The Dracula X Chronicles";

} // namespace aljibaxc::core::install
