// SPDX-License-Identifier: GPL-2.0-or-later
// Symphony of the Night's options kept in settings.ini instead of the save:
//   wallpaper  WALLPAPER TYPE 1-6 (the game's files) or 7 (none: black)
//   sotn_size  SOTN SIZE: the width of the picture in FULL display size. The
//              game draws its menus 4:3 (362x272) but play itself wider
//              (418x272); 4:3 (362) and "3:2" (418, as play and the movies)
//              give both the same width.
// Both are chosen in the main game's OPTIONS > WALLPAPER (native_menu.cpp).
#pragma once
#include "psprecomp/runtime.hpp"

namespace aljibaxc {
// Registers the hooks in PS.ELF's code (after its compiled code, if any).
void install_sotn_options(psprecomp::Runtime &rt);
}  // namespace aljibaxc
