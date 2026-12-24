// SPDX-License-Identifier: GPL-2.0-or-later
// SDL3 platform layer: window, frame presentation, keyboard and gamepad input.
#pragma once
#include <vector>
#include <functional>
#include "coop_seats.hpp"
#include "backends.hpp"
#include <cstdint>
#include <string>

namespace aljibaxc {
std::string pick_disc_image();                 // file picker for the ISO (empty if cancelled)
void show_error_box(const std::string &text);
// SDL3 playback: one audio stream per PSP channel, bound to the default device.
class SdlAudio : public AudioBackend {
public:
    bool init();
    void shutdown();
    void output(int ch, const std::int16_t *samples, std::uint32_t count, bool stereo, int vol_l, int vol_r) override;
    std::uint64_t queued_bytes() const;
    long queued_frames(int ch) override;
    // Recording (--record): game time feeds each buffer exactly when the one before it ends, so
    // nothing is queued ahead and any host delay is a gap (crackling). Each channel then starts,
    // and restarts after running dry, behind `frames` of silence. The game never sees it: its
    // questions about the queue are answered by game time (queued_frames -1), as in a headless replay.
    void set_lead(long frames) { lead_ = frames; }
private:
    std::uint32_t dev_{};
    void *streams_[8]{};
    long lead_{};          // set_lead; 0: the kernel keeps the queue filled itself (real-time clock)
    long held_{};          // frames a channel's converter keeps back (a device not at 44.1 kHz): never played until more come
    // Diagnostics (1.02): when each channel's queued sound is due to run out (SDL_GetTicksNS),
    // to log a channel the game fed too late (the queue empty, shortly after it was not).
    std::uint64_t due_ns_[8]{};
    unsigned dry_events_{};
};

class SdlPlatform : public InputBackend {
public:
    bool init(int scale, const char *title);
    // Use a window made elsewhere (the Vulkan renderer's): title, events, hotkeys;
    // no SDL renderer, frame() then only handles events.
    bool attach(void *window);
    void shutdown();
    void frame(const std::uint32_t *rgba, int w, int h);   // present + pump events
    bool quit_requested() const { return quit_; }
    void set_title(const char *t);
    // Window size/mode, V-Sync and output filter from settings() (start-up and on change).
    void apply_display_settings();
    bool take_dump_request() { bool r = dump_req_; dump_req_ = false; return r; }   // F11 pressed
    bool take_report_request() { bool r = report_req_; report_req_ = false; return r; }   // F12 pressed
    // Esc, F1, or Back+Start / the Guide button on a gamepad: open the settings menu.
    bool take_menu_request() { bool r = menu_req_; menu_req_ = false; return r; }
    // Without a menu (the software renderer), Esc quits as before.
    void set_menu_available(bool available) { menu_available_ = available; }
    // After the menu closes: buttons still held (the one that closed it) do not
    // reach the game until they are released.
    void hold_until_released() { suppressed_ = ~0u; }
    // Symphony of the Night is running: R3 (right stick pressed in) reaches it while debug
    // mode is on, and opens the debug menu its developers left in.
    void set_sotn_debug_menu(bool on) { sotn_debug_menu_ = on; }
    // Mouse clicks in the window since the last call, in PSP screen coordinates (480x272).
    std::vector<std::pair<int, int>> take_clicks() { auto c = std::move(clicks_); clicks_.clear(); return c; }
    // F4 (debug mode): show or hide the debug overlay.
    bool take_debug_toggle() { bool r = debug_toggle_; debug_toggle_ = false; return r; }
    bool take_debug_pause() { bool r = debug_pause_; debug_pause_ = false; return r; }
    // Every window event (an SDL_Event), before the platform's own handling:
    // the Vulkan renderer follows the window's size and display through it.
    std::function<void(const void *event)> event_observer;
    // Gamepads plugged in or out while another loop (the settings menu) reads the events.
    void device_event(const void *event);
    std::uint32_t buttons(std::uint32_t frame) override;
    void sticks(std::uint8_t &lx, std::uint8_t &ly) override;
    // Two players (local_coop.cpp): each has one device, the keyboard included (coop_seats.hpp).
    std::uint32_t buttons2() override;
    void sticks2(std::uint8_t &lx, std::uint8_t &ly) override;
    void coop(bool on) override;
    bool coop_joined() override;
    void coop_leave() override;
private:
    bool owns_window_ = true;
    void pump();
    void gamepad_plugged(std::uint32_t id);
    void gamepad_unplugged(std::uint32_t id);
    void *open_pad(std::uint32_t id) const;
    std::uint32_t device_buttons(std::uint32_t id) const;
    void device_stick(std::uint32_t id, std::uint8_t &lx, std::uint8_t &ly) const;
    void virtual_pads(std::uint32_t frame);
    void *window_{}, *renderer_{}, *texture_{};
    std::vector<void *> pads_;          // the gamepads in use: the first one, or with two players every one
    CoopSeats seats_;
    std::uint32_t told_[2]{};           // the seats as last written to the log
    bool quit_{}, dump_req_{}, report_req_{}, menu_req_{}, menu_available_{}, debug_toggle_{}, debug_pause_{};
    bool sotn_debug_menu_{};            // set_sotn_debug_menu
    std::uint32_t suppressed_{};
    std::vector<std::pair<int, int>> clicks_;
    int burst_left_ = 0;                // F9: images still to capture in the current burst
    std::string burst_dir_;
    std::vector<std::vector<std::uint32_t>> burst_imgs_;   // kept in memory, written after the burst
    int burst_w_ = 0, burst_h_ = 0;
    std::vector<std::uint32_t> post_;   // post-processed picture (anti-aliasing)
    unsigned shots_{};
    const std::uint32_t *last_{};
    int last_w_{}, last_h_{};
};
}  // namespace aljibaxc
