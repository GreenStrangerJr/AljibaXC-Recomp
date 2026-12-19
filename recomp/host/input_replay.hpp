// SPDX-License-Identifier: GPL-2.0-or-later
// Input recordings for repeatable tests: --record FILE writes the controller
// state the game reads (at each sceCtrlReadBuffer* call), --replay FILE plays it
// back instead of the keyboard / gamepad, then stops the host once the
// recording ends. The game is keyed by its own pad reads, not by time, so a
// replay reaches the same scene on the same game frame.
//
// File (text): "DXC input recording 1", then "read buttons lx ly vcount check"
// lines, one per change, "mark read label" lines (input_mark: F12's bug reports),
// "warp read area keep" lines (debug mode's warp, asked for before that pad read)
// and "end read". `check` is a fingerprint of the game state (Richter's position)
// at that read: a replay that reaches it with a different value has drifted, and
// says so.
//
// --replay-until hands the controls to the player at a point of the replay (a pad
// read, "mN" for the recording's Nth mark, "mN-Ss" S seconds before it, or "end"): a one-time event can be
// reached again from the same saves and played as often as needed. With --record
// too, the new recording holds the replayed part and what is played after it.
#pragma once
#include <cstdint>
#include <string>

namespace aljibaxc {
bool input_record_start(const std::string &path);
bool input_replay_start(const std::string &path);
// After input_replay_start: where the player takes over ("12345", "m2", "m2-5s": five seconds before mark 2, "end"). False if the recording has no such point.
bool input_replay_until(const std::string &point);
// Called when the player takes over (the host goes back to real time after --fast).
void input_replay_on_take_over(void (*hook)());
// A mark at the current pad read: in the recording (when recording) and in the log.
void input_mark(const std::string &label);
// Debug mode's warp (debug_warp.cpp), asked for now, before the next pad read: in
// the recording, so a replay asks for the same warp before the same read (a warp
// is a click in the F5 pause, not controller input: without this a replay of a
// recording made with one drifted at once).
void input_note_warp(int area, bool keep_save);
// How a replay asks for a recorded warp (set by debug_warp_install); returns "" or
// why the warp was refused.
void input_replay_on_warp(std::string (*request)(int area, bool keep_save));
// Debug mode's sub-weapon (debug_warp.cpp): recorded and replayed as a warp is
// ("subweapon read code" lines).
void input_note_subweapon(int code);
void input_replay_on_subweapon(std::string (*give)(int code));
bool input_replay_active();
// True once the replay has run past its last read: the host then stops
// (not with --replay-until: the player takes over instead).
bool input_replay_finished();
// At each pad read: the state the keyboard / gamepad gave, replaced by the
// replay's (or written to the recording). `check` fingerprints the game state.
void input_replay_filter(std::uint32_t &buttons, std::uint8_t &lx, std::uint8_t &ly, std::uint32_t vcount, std::uint32_t check);
// Closes the recording (writes its end) and prints a replay summary.
void input_replay_close();
// Pad reads so far (a game-frame clock that does not depend on the frame rate).
std::uint64_t input_replay_reads();
// Diagnostics (ALJIBAXC_TRACE_TIMELINE=lo:hi, pad reads): one "[timeline]" line per
// event between those pad reads, with the host time (ms), the vblank count and
// the pad read, to see where a frame's time goes and which vblanks are missed.
bool timeline_on();
void timeline(const char *what, std::uint32_t vcount);
}  // namespace aljibaxc
