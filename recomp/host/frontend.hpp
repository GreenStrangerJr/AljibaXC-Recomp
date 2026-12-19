// SPDX-License-Identifier: GPL-2.0-or-later
// The game's front end (TaskOpening): where it is, for host features such as
// the main-menu exit button.
#pragma once
#include <psprecomp/runtime.hpp>
namespace aljibaxc {
// TaskOpening's state (+0x30), or -1 when the front end is not running.
int opening_state(psprecomp::Runtime &rt);
// TaskTitle's state (+0x30): the main menu and file screens; -1 when not running.
int title_state(psprecomp::Runtime &rt);
// Richter's object (TaskPlayer00, 0x690 bytes), or 0 when not in a stage.
std::uint32_t player00_object(psprecomp::Runtime &rt);
// Maria's object (TaskPlayer01), or 0.
std::uint32_t player01_object(psprecomp::Runtime &rt);
}
