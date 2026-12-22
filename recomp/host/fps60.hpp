// SPDX-License-Identifier: GPL-2.0-or-later
// 60 fps for BOOT.BIN (AOT): draw and present after both logic ticks. See fps60.cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <string>
namespace aljibaxc {
bool install_fps60(psprecomp::Runtime &rt);
double fps60_overhead_ms();   // total time spent saving/restoring RAM (for the [perf] line)
// This frame runs an extra game frame (60 fps from the game itself): 2D screens in
// the hybrid mode, every frame in fps60_mode 1. False: the game runs at 30.
bool fps60_extra_frames_active();
// True while the auto mode (settings fps60_auto) has dropped the extra frame because 60 fps did not
// fit in the 33 ms of a game frame; the game then runs at 30 and at full speed.
bool fps60_auto_shedding();
// The judder meter's results (ALJIBAXC_JUDDER=1, or always with --replay): printed at exit.
void fps60_report();
// True while the host builds the extra frame (its calls and draw block run on a
// RAM snapshot that is restored afterwards).
bool fps60_in_extra_frame();
// True (once) when `start` is the extra list the game is enqueueing: its GE
// signal / finish callbacks are not the game's (a callback counting finished
// lists ran twice per game frame and moved the cutscene's timing: run "stage0",
// Richter's landing sound played early). ALJIBAXC_FPS60_EXTRA_CALLBACKS=1: keep them.
bool fps60_take_extra_list(std::uint32_t start);
void fps60_withheld_callback();
// True (once) when a GE CALL goes to the extra frame's list (run at the next frame start).
bool fps60_is_extra_list_call(std::uint32_t target);
// The `index`-th bone matrix word (GE command 0x2B) of a frame's list: as drawn,
// or in the extra frame's list, extrapolated half a frame when it is what the
// last real frame drew (see fps60.cpp).
// The GE list walker marks the commands of the extra frame (hle_av); the draw sink reads it.
void fps60_set_drawing_extra(bool extra);
bool fps60_drawing_extra();
// The screen-fixed rule's state, written into each line of an F12 report's before.txt.
std::string fps60_stopwatch_state();
// The presenter asks at every vblank whether to keep the picture on screen (a held
// extra frame); flipped: the game switched the displayed buffer at this vblank.
bool fps60_skip_present(bool flipped);
// The extra frame's list has run (hle_av: its CALL returned): bytes changed for it
// in memory the game also reads are put back.
void fps60_extra_list_done();
// A system call made while the extra frame is built (frame trace: they outlive the
// RAM snapshot). Called by the HLE binder when the frame trace is on.
void fps60_note_extra_hle(const std::string &name);
// Where the history of a bone matrix is kept (the bone pass's `index`): by the mesh it
// is uploaded for, its number in the bone array and how many times that pair came
// before in the list, so that draws appearing or going before it do not move it to
// another bone's history. False (ALJIBAXC_FPS60_BONE_KEY=0): by its place in the list.
bool fps60_bone_keyed();
// A texture offset (TEXOFFSET U or V) of the list being run. The real list's values are
// kept under `key`; in the extra list a scroll that steps at 30 fps is put half a step
// on (ALJIBAXC_FPS60_UV_SCROLL=0: not). Returns the command's data to draw with.
std::uint32_t fps60_uv_offset(std::uint64_t key, std::uint32_t data, bool extra_list);
std::uint32_t fps60_bone_slot(std::uint64_t key);
// Whether no real frame lately drew the bone matrix kept at `index`: a skinned draw of
// the extra list made of such bones is a model the last real frame did not have, and is
// left out (ALJIBAXC_FPS60_NEW_MODELS=0: drawn).
bool fps60_bone_new(std::uint32_t index);
// SHAFT_ORBS: a draw of `texture` with its world matrix placed at `at`. True: draw it at
// `out` instead (the extra list only); the real list's places are only noted.
bool fps60_shaft_orb(std::uint32_t texture, const float at[3], bool extra, float out[3]);
// The same for the Stage 7 bridge's moon (BACKDROP), from the list's view matrix.
bool fps60_backdrop(std::uint32_t texture, const float at[3], const float view[12], bool extra, float out[3]);
// `pivot`: the model-space centre of the vertices this bone moves (nullptr: unknown),
// which a turning bone is put on around (ALJIBAXC_FPS60_BONE_PIVOT=0: the origin).
// `body`: the character it belongs to (a hash of the world matrix in the list;
// 0: a player, never held as a tumbling body).
void fps60_bone_block(std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n, bool extra_list,
                      const float *pivot = nullptr, std::uint32_t body = 0);
bool fps60_scythe_bones(psprecomp::Runtime &rt, std::uint32_t pc, std::uint32_t stall,
                        bool extra, std::uint32_t *out);
// The same for world (kind 0, 0x3B words) and view (kind 1, 0x3D words) matrices.
// `centre`: for a world matrix of the extra list, the model-space centre of the mesh
// it is used for (nullptr: unknown; the matrix's origin stands in for it).
// The texture set when a world matrix is uploaded (GLYPHS tells its quads by it).
void fps60_set_world_texture(std::uint32_t texture);
void fps60_matrix_block(int kind, std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n, bool extra_list,
                        const float *centre = nullptr);
// Whether the matrix pass uses mesh centres (the GE walker then looks them up).
bool fps60_matrix_wants_centre();
// A whole skeleton of the extra list (all bone words before a draw, n a multiple of
// 12): one choice for the body; false: not judged (go matrix by matrix).
bool fps60_bone_skeleton(std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n);
}
