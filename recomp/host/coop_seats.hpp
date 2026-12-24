// SPDX-License-Identifier: GPL-2.0-or-later
// Two players on one machine (local_coop.cpp): which device is whose. No SDL here, so that
// recomp/tools/coop_seats_test.cpp can check it.
//
// Player 1 is the device that was used last when the session begins (the one that chose
// COOP). Player 2 is the next other device that presses a button. A device that goes away
// leaves its seat, and the next free one that presses a button takes it.
#pragma once
#include <cstdint>
#include <map>
#include <span>
#include <utility>

namespace aljibaxc {

class CoopSeats {
public:
    using Id = std::uint32_t;                               // 0: nobody
    struct Device { Id id; std::uint32_t held; };           // PSP_CTRL_* bits
    static constexpr std::uint32_t kDirections = 0xF0;      // the d-pad does not join
    static constexpr std::uint32_t kTwinWait = 3;           // vblanks, see below

    void begin() { on_ = true; seat_[0] = last_used_; seat_[1] = 0; waiting_ = 0; }
    void end() { on_ = false; seat_[0] = seat_[1] = 0; waiting_ = 0; }
    void leave(int player) { seat_[player] = 0; }
    bool on() const { return on_; }
    Id seat(int player) const { return seat_[player]; }

    // Every device plugged in, each time the buttons are read; `now` counts vblanks.
    void update(std::span<const Device> devices, std::uint32_t now) {
        std::uint32_t seated_hold = 0;
        bool here[2] = {}, waiting_here = false;
        for (const Device &d : devices) {
            for (int p = 0; p < 2; p++) if (seat_[p] == d.id) { here[p] = true; seated_hold |= d.held; }
            waiting_here = waiting_here || d.id == waiting_;
        }
        for (int p = 0; p < 2; p++) if (!here[p]) seat_[p] = 0;
        // Steam Input and the like show one controller twice. So a press only counts once
        // nobody seated has made the same one for a moment.
        if (waiting_ && (!waiting_here || (seated_hold & waiting_press_))) waiting_ = 0;
        if (waiting_ && now - waiting_since_ >= kTwinWait) {
            (seat_[0] ? seat_[1] : seat_[0]) = waiting_;
            waiting_ = 0;
        }
        std::map<Id, std::uint32_t> held;
        for (const Device &d : devices) {
            const auto before = held_.find(d.id);
            const std::uint32_t pressed = before == held_.end() ? 0u : d.held & ~before->second;
            held[d.id] = d.held;
            if (!pressed) continue;
            if (!on_) { last_used_ = d.id; continue; }
            if (d.id == seat_[0] || d.id == seat_[1] || waiting_ || (seat_[0] && seat_[1])) continue;
            const std::uint32_t joins = pressed & ~kDirections;
            if (!joins || (joins & seated_hold)) continue;
            waiting_ = d.id; waiting_press_ = joins; waiting_since_ = now;
        }
        held_ = std::move(held);
    }

private:
    bool on_ = false;
    Id seat_[2]{}, last_used_ = 0, waiting_ = 0;
    std::uint32_t waiting_press_ = 0, waiting_since_ = 0;
    std::map<Id, std::uint32_t> held_;
};

}  // namespace aljibaxc
