// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, Rondo of Blood: playing a cutscene on demand. See rondo_scenes.cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <string>
#include <vector>

namespace aljibaxc {

void rondo_scenes_install(psprecomp::Runtime &rt);   // PCE.ELF only
// The scenes, in the order rondo_scene_request counts them. Empty outside Rondo of Blood.
std::vector<std::string> rondo_scene_names();
// Plays a scene as soon as the game is in a stage; a prologue or scene on screen is left first.
void rondo_scene_request(int scene);
std::string rondo_scene_status();                    // "" before the first request

} // namespace aljibaxc
