// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, part 1: the game's objects (its tasks) with their names and where
// they are on screen, for labels over the picture and for per-object 60 fps work.
// See debug_objects.cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <cstdint>
#include <string>
#include <vector>

namespace aljibaxc {

struct DebugObject {
    std::uint32_t task = 0;      // the task (guest address)
    std::uint32_t vtable = 0;    // its virtual table, BOOT.BIN offset (its type)
    std::uint32_t update = 0;    // its update function, BOOT.BIN offset
    std::uint32_t actor = 0;     // its actor (task + 0x30), 0 if it has none
    std::uint32_t model = 0;     // the actor's model, 0 if none
    std::string name;            // the name the game gave the task (up to 16 characters)
    float world[3] = {};         // the model's root node in world space (actors only)
    float screen[2] = {};        // where that is on the PSP screen (480x272)
    bool on_screen = false;      // in front of the camera and inside the screen
};

// True when the objects are being followed: ALJIBAXC_DEBUG_OBJECTS=<file> (one
// line per object per real frame) or the debug overlay.
// One thing the real frame's display list drew: consecutive draws with the same
// texture (and, in 3D, the same world matrix) taken together. 2D draws are the
// game's sprites (through mode: screen coordinates); 3D draws are models, actor or
// not (lamps, background pieces). Its ID is "S<n>" (2D) or "M<n>" (3D), n counting
// from the top of the list; in 3D `world` is which world matrix upload it used, the
// place the 60 fps matrix pass matches matrices by.
struct DebugDraw {
    int id = 0;
    bool two_d = false;
    std::uint32_t texture = 0;   // texture address (0: untextured)
    int world = -1;              // 3D: its world matrix's place in the list (0, 1, ...)
    unsigned prims = 0, vertices = 0;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;   // on the PSP screen (480x272), clipped
};

// One of the game's hit boxes (the registry of decomp/combat.c) of the last real frame, as the
// four corners of its world rectangle on the PSP screen (480x272). Attack boxes (the
// game's "sources") hurt what they touch; hurt boxes (collectors) are what can be hit.
struct DebugBox {
    float corner[4][2] = {};     // (x0,y0) (x1,y0) (x1,y1) (x0,y1) on screen
    bool attack = false;
    unsigned team = 0, damage = 0;
    std::uint32_t owner = 0;     // the owner's position vector (actor + 0x10)
};
std::vector<DebugBox> debug_boxes_snapshot();

bool debug_objects_enabled();
// Turns following on or off for the overlay (the file switch keeps it on).
void debug_objects_set_overlay(bool on);
// At each real frame, after tick 1: the task list, the `actors` the game updated
// (fps60.cpp gathers them), and the camera of `real_list` (the display list the
// real frame draws) to place each actor on screen.
void debug_objects_capture(psprecomp::Runtime &rt, std::uint32_t real_list, const std::vector<std::uint32_t> &actors);
// The objects of the last real frame (a copy; any thread).
std::vector<DebugObject> debug_objects_snapshot();
std::vector<DebugDraw> debug_draws_snapshot();

// Draw capture for the 60 fps comparison (per-draw checks of the extra frames):
// ALJIBAXC_DRAWCAP=<file> writes every picture the GE draws, real or extra, draw
// group by draw group as it is drawn (after the bone and matrix passes), and the
// actors of each real frame. Fed by the GE list walker (hle_av.cpp) for every
// state command and primitive.
bool drawcap_on();
void drawcap_command(psprecomp::GuestMemory &m, std::uint32_t pc, std::uint32_t cmd, std::uint32_t data, bool extra);

// GE vertex helpers (also used by the 60 fps matrix pass, hle_av.cpp):
// how far a PRIM of `count` vertices moves the vertex (or, `*indexed`, index) address;
// and the mean model-space position of up to 16 of those vertices (false for
// through-mode, skinned or position-less vertices).
std::uint32_t ge_prim_advance(std::uint32_t vtype, unsigned count, bool *indexed);
bool ge_mesh_centre(psprecomp::GuestMemory &m, std::uint32_t vaddr, std::uint32_t vtype, std::uint32_t iaddr, unsigned count, float c[3]);
// For a skinned PRIM: the mean model-space position of the vertices each bone matrix
// (0-7) moves, weighted, added into what `out` already has (PRIMs drawn with the same
// matrices). `mask` has a bit for each bone with vertices. False for meshes without
// weights.
struct BoneCentres { float c[8][3]{}, weight[8]{}; unsigned mask{}; };
bool ge_mesh_bone_centres(psprecomp::GuestMemory &m, std::uint32_t vaddr, std::uint32_t vtype, std::uint32_t iaddr, unsigned count, BoneCentres &out);

}  // namespace aljibaxc
