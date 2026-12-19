// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, part 3: going straight to a stage and area (no save states).
// See debug_warp.cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <string>
#include <vector>

namespace aljibaxc {

// The game's stages (0..12, in Stage Select's order) and their areas, read from
// the game's tables. Empty until the game has loaded.
struct WarpStage {
    int stage = 0;
    int first_area = 0;   // where the stage starts
    int areas = 0;        // areas first_area .. first_area + areas - 1
};
std::vector<WarpStage> debug_warp_stages();

// Hooks the warp into the vblank (once, at start, for the main game).
void debug_warp_install(psprecomp::Runtime &rt);
// Why a warp cannot start now ("" when it can: the main game, playing).
std::string debug_warp_unavailable();
// Asks for a warp to `area` (entrance 0). `keep_save`: the save's progress (stages
// reached, extras) is put back as it was once there; the checkpoint stays the new
// place. Returns "" or why it was refused.
std::string debug_warp_request(int area, bool keep_save);
// The last warp's state, for the debug window ("" before the first).
std::string debug_warp_status();

// Debug mode: Richter's sub-weapon (main game). Why one cannot be given now (""
// when it can: Richter is in the stage).
std::string debug_subweapon_unavailable();
// Gives Richter the sub-weapon `code` (the pickups' codes, 1..7; 0 takes it away),
// as picking it up does, without dropping the old one. In the recording, so a
// replay does it at the same pad read. Returns "" or why it was refused.
std::string debug_subweapon_give(int code);
// The code Richter holds, -1 when he is not in a stage.
int debug_subweapon_held();

}  // namespace aljibaxc
