// SPDX-License-Identifier: GPL-2.0-or-later
// The settings menu (Esc, F1, or Back+Start / Guide on a gamepad), drawn with
// Dear ImGui over the paused game by the Vulkan renderer: display, graphics
// and saves (list, import, export).
#pragma once
#include <filesystem>
#include <memory>

namespace aljibaxc {
class YakumoVideo;
class SdlPlatform;

class SettingsMenu {
public:
    SettingsMenu();
    ~SettingsMenu();
    // False when the interface cannot be set up (the game runs without it).
    bool init(YakumoVideo &video, SdlPlatform &sdl, std::filesystem::path ms_dir);
    void shutdown();
    // Pauses the game and shows the menu until it is closed. Returns false
    // when the player chose Quit or closed the window.
    bool run();
    // Debug mode (settings [debug] debug_mode=1, F4): the game's objects labelled over
    // the picture and listed in a window (debug_objects.cpp). Builds the interface for
    // the next presented image; `show` false takes it off.
    void overlay_frame(bool show);
    // While the overlay shows: the window's events for its list (mouse, keys).
    void process_event(const void *event);
    // Debug mode, paused (F5): shows the last picture (with the object overlay when
    // `labels`) and `info` until a key: 0 resume (F5), 1 one more picture (F6), 2 on to
    // the next real frame (Shift+F6), -1 quit (window closed).
    int debug_pause(const std::string &info, bool labels);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}  // namespace aljibaxc
