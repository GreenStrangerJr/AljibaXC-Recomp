// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode: the game's saved event and progress flags, live, with toggles.
// See debug_flags.cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <string>
#include <vector>

namespace aljibaxc {

struct FlagGroupView {
    const char *name = "";
    const char *help = "";
    int max_value = 1;                  // values go 0..max_value
    std::vector<int> values;
    std::vector<unsigned> changed_ago;  // vblanks since the game changed it; ~0u never seen changing
};

// Watches the flags every vblank (once, at start, for the main game).
void debug_flags_install(psprecomp::Runtime &rt);
// The flags of the file in use; empty when no file is (title, other programs).
std::vector<FlagGroupView> debug_flags_view();
// Sets one flag the way the game's own setter does (both copies where it keeps two).
void debug_flags_set(int group, int index, int value);

}  // namespace aljibaxc
