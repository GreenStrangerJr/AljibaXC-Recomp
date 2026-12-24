// SPDX-License-Identifier: GPL-2.0-or-later
// Who gets which device with two players on one machine (recomp/host/coop_seats.hpp).
// Stand-alone: cl /std:c++20 /EHsc recomp\tools\coop_seats_test.cpp   (or g++ -std=c++20)
#include "../host/coop_seats.hpp"
#include <cstdio>
#include <vector>

using aljibaxc::CoopSeats;
namespace {
constexpr CoopSeats::Id A = 1, B = 2, C = 3, Keys = ~0u;
constexpr std::uint32_t Cross = 0x4000, Circle = 0x2000, Left = 0x80;
int failures = 0;
struct Room {
    CoopSeats seats;
    std::vector<CoopSeats::Device> devices{{Keys, 0}, {A, 0}, {B, 0}, {C, 0}};
    std::uint32_t now = 0;
    void step(int n = 1) { while (n--) seats.update(devices, now++); }
    void hold(CoopSeats::Id id, std::uint32_t b) { for (auto &d : devices) if (d.id == id) d.held = b; }
    void tap(CoopSeats::Id id, std::uint32_t b, int length = 4) { hold(id, b); step(length); hold(id, 0); step(6); }
    void unplug(CoopSeats::Id id) { std::erase_if(devices, [&](auto &d) { return d.id == id; }); step(); }
    Room() { step(); }
};
void check(const char *what, const Room &r, CoopSeats::Id one, CoopSeats::Id two) {
    const bool ok = r.seats.seat(0) == one && r.seats.seat(1) == two;
    if (!ok) failures++;
    std::printf("%s  %s (%u, %u)\n", ok ? "ok  " : "FAIL", what, r.seats.seat(0), r.seats.seat(1));
}
}  // namespace

int main() {
    { Room r; r.tap(A, Cross); r.tap(C, Cross); r.seats.begin(); r.step(3); check("player 1: the device used last", r, C, 0);
      r.tap(C, Cross); check("player 1 cannot take both seats", r, C, 0);
      r.tap(B, Left); check("a direction does not join", r, C, 0);
      r.tap(B, Cross); check("the next one to press joins", r, C, B);
      r.tap(A, Cross); r.tap(Keys, Cross); check("the others change nothing", r, C, B);
      r.seats.leave(1); r.tap(A, Circle); check("a seat given back goes to another", r, C, A); }
    { Room r; r.tap(Keys, Cross); r.seats.begin(); r.tap(A, Cross, 1); check("keyboard first; a press of one frame joins", r, Keys, A); }
    { Room r; r.tap(A, Cross); r.seats.begin(); r.tap(Keys, Cross); check("keyboard second", r, A, Keys); }
    { Room r; r.tap(A, Cross); r.seats.begin(); r.hold(A, Cross); r.hold(B, Cross); r.step(4); r.hold(A, 0); r.hold(B, 0); r.step(6);
      check("a controller shown twice does not join itself", r, A, 0);
      r.hold(B, Cross); r.step(1); r.hold(A, Cross); r.step(4); r.hold(A, 0); r.hold(B, 0); r.step(6);
      check("... nor when its double is a frame early", r, A, 0);
      r.tap(C, Cross); check("... and another one still can", r, A, C); }
    { Room r; r.tap(A, Cross); r.seats.begin(); r.tap(B, Cross); r.unplug(B); check("unplugged: the seat is free", r, A, 0);
      r.devices.push_back({9, 0}); r.step(); r.tap(9, Cross); check("plugged in again, a press takes it back", r, A, 9);
      r.unplug(A); r.tap(C, Cross); check("the same for player 1", r, C, 9); }
    { Room r; r.seats.begin(); r.tap(A, Cross); r.tap(B, Cross); check("nothing used before: in the order they press", r, A, B);
      r.seats.end(); check("over", r, 0, 0); }
    std::printf("%d failed\n", failures);
    return failures != 0;
}
