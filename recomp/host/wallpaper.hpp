// SPDX-License-Identifier: GPL-2.0-or-later
// WALLPAPER TYPE 7 (black) for the extras started from the game (wallpaper.cpp).
#pragma once
#include <psprecomp/runtime.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace aljibaxc {
// The program running was started with TYPE 7 chosen (--wallpaper-black).
bool &wallpaper_black();
// BOOT.BIN's sceKernelLoadExec: true when TYPE 7 is chosen; the index in `args` becomes 0.
bool wallpaper_exec_args(psprecomp::Runtime &rt, std::vector<std::uint8_t> &args);
// The started program: its index kept at 0 should it read 6 (called on its file opens).
void wallpaper_fix_index(psprecomp::Runtime &rt);
// A wallpaper picture (…/WALLPAPER/<16|32>/wpNN.tm2), and the same made black.
bool is_wallpaper_file(const std::string &path);
void blacken_tim2(std::vector<std::uint8_t> &data);
}  // namespace aljibaxc
