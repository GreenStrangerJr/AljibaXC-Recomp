// SPDX-License-Identifier: GPL-2.0-or-later
// RECOMP SETTINGS in the game's own OPTIONS screen and END GAME on its title menu
// (native_menu.cpp).
#pragma once
#include <psprecomp/runtime.hpp>
#include "core/gpu/kept_texture.hpp"
#include <functional>
#include <string>

namespace aljibaxc {
// What the menus need from the host's window, renderer and saves (main.cpp).
struct NativeMenuServices {
    std::function<void()> apply_display;                    // window mode or size changed
    std::function<void()> apply_video;                      // renderer settings changed
    std::function<void(int action)> pick_folder;            // 1 import, 2 export: opens the system's folder
                                                            // dialog; the answer goes to native_menu_folder_chosen
    std::function<bool(const std::string &)> import_saves;  // from that folder
    std::function<bool(const std::string &)> export_saves;  // into that folder
    std::function<bool()> erase_saves;                      // the game's saves (kept in save-backups)
    std::function<void(bool preview)> apply_touch;          // Android: touch controls' settings changed; preview:
                                                            // shown whatever the controller (TOUCHSCREEN open)
    std::function<void(core::gpu::KeptTexture)> kept_texture;     // the title menu's texture (END GAME in it):
                                                            // never from a texture pack with COMPATIBILITY on
};
void set_native_menu_services(NativeMenuServices s);
// Needs the AOT code generated with the menus' hooks (the build scripts' hook list).
bool install_native_menu(psprecomp::Runtime &rt);
// The folder dialog's answer (any thread; empty: cancelled).
void native_menu_folder_chosen(int action, const std::string &path);
// Each frame, on the main thread: imports or exports after the dialog.
void native_menu_poll();
// Two players on this machine (local_coop.cpp): the BOSS RUSH menus say COOP where they said
// HOST, and the question on START says END COOP?. Each tick while they are open. coop false: HOST again (the plate over STAND ALONE's
// course and character screens is the same picture).
void native_menu_coop_labels(psprecomp::Runtime &rt, bool coop);
// A name in the game's own numbers for its letters (as in the save files), at most 8.
std::string native_menu_name(const std::string &text);
// END GAME was chosen on the title menu.
bool native_menu_quit_requested();
}  // namespace aljibaxc
