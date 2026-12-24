// SPDX-License-Identifier: GPL-2.0-or-later
// Interfaces the platform layer implements (null versions for headless runs).
#pragma once
#include <cstdint>

namespace aljibaxc {
struct VideoBackend {
    virtual ~VideoBackend() = default;
    virtual void ge_command(std::uint32_t pc, std::uint32_t cmd, std::uint32_t data) { (void)pc; (void)cmd; (void)data; }
    virtual void list_done() {}
    // A display list (re)starts running: the CPU may have written guest memory since.
    virtual void list_resumed() {}
    // One run of a display list (from its start or a stall, to its end or the next stall)
    // is about to begin / has ended: where the renderer times the list work, once per run
    // instead of once per GE command (a clock read each; Android 1.02, see DECISIONS.md).
    virtual void ge_run_begin() {}
    virtual void ge_run_end() {}
    // sceDisplaySetFrameBuf changed the shown buffer (the game flipped), at the moment it did.
    virtual void flip(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) { (void)fb; (void)width; (void)fmt; }
    virtual void present(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) { (void)fb; (void)width; (void)fmt; }
};
struct AudioBackend {
    virtual ~AudioBackend() = default;
    // Frames still queued for playback on a channel, or -1 if the backend does
    // not play in real time (then blocking output is paced by the clock).
    virtual long queued_frames(int ch) { (void)ch; return -1; }
    virtual void output(int ch, const std::int16_t *samples, std::uint32_t count, bool stereo, int vol_l, int vol_r) {
        (void)ch; (void)samples; (void)count; (void)stereo; (void)vol_l; (void)vol_r;
    }
};
struct InputBackend {
    virtual ~InputBackend() = default;
    virtual std::uint32_t buttons(std::uint32_t frame) = 0;
    virtual void sticks(std::uint8_t &lx, std::uint8_t &ly) { lx = 128; ly = 128; }
    // Player 2 (local_coop.cpp).
    virtual std::uint32_t buttons2() { return 0; }
    virtual void sticks2(std::uint8_t &lx, std::uint8_t &ly) { lx = 128; ly = 128; }
    virtual void coop(bool on) { (void)on; }        // a session begins: the device used last is player 1's; or ends
    virtual bool coop_joined() { return false; }    // player 2 has a device
    virtual void coop_leave() {}                    // player 2 gives it back
};
VideoBackend &video();
AudioBackend &audio();
InputBackend &input();
void set_backends(VideoBackend *v, AudioBackend *a, InputBackend *i);
}  // namespace aljibaxc
