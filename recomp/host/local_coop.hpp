// SPDX-License-Identifier: GPL-2.0-or-later
// BOSS RUSH for two players on one machine (prototype). See local_coop.cpp.
#pragma once
#include <cstdint>
#include <psprecomp/runtime.hpp>

namespace aljibaxc {

void local_coop_install(psprecomp::Runtime &rt);   // BOOT.BIN only; does nothing without ALJIBAXC_LOCAL2P=1
bool local_coop_enabled();                         // ALJIBAXC_LOCAL2P=1
bool local_coop_active();                          // a two-player rush is on: sceNetAdhocPtp* answer as the partner would
bool local_coop_in_stage();                        // ... and both players are in the stage: the controls are shared out
std::uint32_t local_coop_partner_character();      // 0 Richter, 1 Maria: the one player 1 did not take

} // namespace aljibaxc
