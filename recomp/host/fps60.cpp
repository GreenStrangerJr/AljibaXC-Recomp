// SPDX-License-Identifier: GPL-2.0-or-later
// 60 fps for The Dracula X Chronicles (BOOT.BIN, AOT builds).
//
// game_frame (0x29AF0) runs the game logic twice per displayed frame (60 Hz)
// but draws only after the first tick, so the game shows 30 fps:
//
//     submit the list built last frame; tick 1; build a list (draw block
//     0x29BE0-0x29C90); wait vblank; tick 2; ...; wait vblank; swap
//
// Two host hooks (generator patch 04, PSPRECOMP_HOOKS) make it draw after both
// ticks, each frame showing a real game state (no interpolation):
//
//   H1 (0x29C94, after tick 1's list is built): wait for vblank, swap (showing
//      the previous extra frame) and run the list (lists run after a swap, as in
//      the original pipeline: the game picks its composite/HUD target for that).
//   H2 (0x29D94, after tick 2): build the game's draw block once more; the list
//      is run by the next frame's start ("the list built last frame") right after
//      the end-of-frame swap, and shown at the next H1 swap.
//      This extra draw is made side-effect free: the game's drawing code also
//      advances state (menu flame animations, a spinning stage model, buffer
//      toggles), so user RAM is saved before it and restored once its list has
//      been rendered (VRAM, holding the picture, is kept). The camera is updated
//      only in tick 1; for this draw its eye and target vectors (+0x00, +0x20,
//      and the +0x480/+0x490 copies used when flag 0x10000 at +0x260 is set) are
//      placed half way to where the game puts them next (predict_camera: the
//      game's camera update run on the state after tick 2). func_0004C968 builds
//      the view matrix from them (look-at into +0x1A0; +0x1D0/+0x1D4 are its
//      translation row).
#include "fps60.hpp"
#include "fps60_scenes.hpp"
#include "release.hpp"
#include "kernel.hpp"
#include "settings.hpp"
#include "ge_soft.hpp"
#include "cow_snapshot.hpp"
#include "frontend.hpp"
#include <algorithm>
#include "input_replay.hpp"
#include "write_watch.hpp"
#include "hle.hpp"
#include "debug_objects.hpp"
#include "fast_mem.hpp"
#include <map>
#include <set>
#include <array>
#include <bit>
#include <cfloat>
#include <cmath>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <cstring>
#include <iterator>
#include <functional>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace aljibaxc {
void arm_hold_present();                          // see fps60_skip_present
namespace {
// One switch for all the corrections of the extra frame (2026-12-08):
// ALJIBAXC_FPS60_CORRECTIONS=0 turns off every correction that is on by default, so
// the extra frame is the game's own draw of the state after tick 2, as it is.
//
// The corrections, in three layers. Layers 1 and 2 run everywhere; which of the
// two a correction is in says how far to trust it. Layer 3 runs only in the
// scenes listed in fps60_scenes.hpp, and a new correction starts there.
//
// 1. From the game's own data, or the real frame kept (nothing guessed):
//      actors' poses from their motion curves (REANIM, REANIM_TIMEONLY,
//      REANIM_SCRIPTED, REANIM_AHEAD, CHECK_ROUNDING, KEEP_XFADE, TICK2_MOVERS),
//      the camera's next place and the view made from it (CAMERA_PREDICT,
//      CAMERA_VIEW), and frames or models kept as the real frame has them (HOLD,
//      CUT_NEXT_HOLD, CAMERA_CUT_HOLD, NEW_MODELS, HOLD_OFF_PATH, STOP_HOLD,
//      HOLD_HISTORY).
// 2. Estimated from the last real frames (wrong where a motion stops or turns):
//      camera (CAMERA, CAMERA_UP, FOV), effect clocks (ANIM), actors' positions and
//      nodes posed by other code (ACTOR_POS, CODE_BONES, EXTRAPOLATE, NODE_SHAPE,
//      WHIP_BLEND), 2D (2D, 2D_STEADY, 2D_SCROLL_END), meshes and trails (MESH,
//      MESH_ARC, MESH_HISTORY, MESH_STACK, TRAIL), sub-weapons, projectiles and score pop-ups
//      (STOPWATCH, ITEM_CROSS, PROJECTILES, SCORE_POP), particles (PARTICLES,
//      PARTICLE_CAMERA, PARTICLE_UNOWNED, PARTICLE_VELOCITY, PARTICLE_OWNER),
//      reused effect objects (BLINK), effect textures (UV_SCROLL), bones and
//      matrices (BONE_EXTRAPOLATE, BONE_TUMBLE, BONE_LEARNED, BONE_KEY,
//      BONE_HALVE_AHEAD, BONE_SHAPE, BONE_TURN, BONE_TURN_ACCEL, BONE_JUMP,
//      BONE_PIVOT, BONE_BODY, BONE_AFTER_CUT, MATRICES, DECEL_HOLD, TICK2_STOP),
//      the crows' feathers (FEATHERS) and particles owned by effect objects
//      (PARTICLE_OBJECT).
// 3. Listed scenes only: MATRIX_TURN, TRAIL_PARKED, BALL_CORE, SHAFT_ORBS,
//    KEEP_NEW_MODEL, BACKDROP, GLYPHS, LAST_AGE, SHOT_HOLD, RIDE_CAM, NODE_FLAGS,
//    OWNER_FAR, BONE_ACCEL, NOTES_CRASH, PHOENIX_EXIT, TURTLE_SHELL,
//    PHOENIX_LIFT, DRAGON_PATH, JUMP_SPLASH, FREEZE_HOLD, PLAYER_MIRROR, SNAKE_STOP,
//    WHIRL_BONES, HIT_BURST.
//
// A correction's own switch, when set, wins (=1 turns one back on with the rest off).
// Not corrections, so kept: the RAM snapshot and its restore (FULLCOPY, UNDO_JOURNAL,
// KEEP_REFS), the random generator put back (KEEP_RNG), withheld GE callbacks
// (EXTRA_CALLBACKS) and the substep read as 0 during the draw, as the original draws.
// Off-by-default alternatives (REANIM_CODE_POSED, REANIM_ROUND, TINT_ALWAYS_SKIP,
// PLAYER_ANIM, POSE, POSE_EVEN, EXTRAPOLATE_STEPPED / =whole, EXTRAPOLATE_STEADY,
// BONE_LAGGING, BONE_SKELETON, RNG_REPLAY) stay as they are.
bool corrections_on() {
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_CORRECTIONS"); return !e || std::string(e) != "0"; }();
    return on;
}
bool fix_on(const char *name) {
    const char *e = std::getenv(name);
    return e ? std::string(e) != "0" : corrections_on();
}
constexpr std::uint32_t kBase = 0x08804000;
constexpr BootAddr kH1 = kBase + 0x29C94, kH2 = kBase + 0x29D94, kDrawBlock = kBase + 0x29BE0;
constexpr BootAddr kGuStart = kBase + 0x2860, kGuCallList = kBase + 0x2D20, kGuFlush = kBase + 0x3550;
constexpr BootAddr kGuSync = kBase + 0x3778, kGuSwap = kBase + 0x2F54;
constexpr BootAddr kWaitVblank = kBase + 0x22E930;            // sceDisplayWaitVblankStart stub
constexpr BootAddr kFrameCallback = kBase + 0x30DBC;          // called with gu_swap_buffers' result
constexpr BootAddr kCameraUpdate = kBase + 0x4CB18;
constexpr BootAddr kFrameSubstep = kBase + 0x2EE488;      // 0 in tick 1, 1 in tick 2
constexpr BootAddr kListIndex = kBase + 0x2364A8, kListMain = kBase + 0x2EF840, kListKick = kBase + 0x2EF640;
constexpr BootAddr kCamera = kBase + 0x2EF180;
constexpr BootAddr kStage = kBase + 0x2EE484, kStageArea = kBase + 0x2EE47C;   // as debug_warp.cpp
constexpr BootAddr kRunTimer = kBase + 0x2EE494, kGamePhase = kBase + 0x2EE46C;   // see world_stopped
std::uint32_t g_timer_h1 = 0, g_timer_h1_prev = 0;   // g_run_timer at this real frame and the one before
std::uint32_t g_player_unmirrored = 0;               // see keep_player_mirror
namespace scenes = fps60_scenes;                            // layer 3: see fps60_scenes.hpp
// The camera that predict_camera saves and puts back. func_0004CB18 in mode 9 (the Item
// Crash camera) also writes +0x480..+0x49F, the copies the draw puts over eye and target
// when +0x260 has bit 0x10000: with 0x470 bytes the next view stayed there and 29 extra
// frames of five recorded crashes showed the next real frame's view, not the halfway one
// (DXC decomp FPS07, FPS12 change 2). ALJIBAXC_FPS60_CAMERA_FULL=0: the old 0x470.
const std::uint32_t kCameraSize = fix_on("ALJIBAXC_FPS60_CAMERA_FULL") ? 0x4A0u : 0x470u;
// The field of view the projection is built from (radians), written once per real
// frame in tick 1 (not by func_0004CB18: predict_camera does not give it).
constexpr BootAddr kCameraFov = kCamera + 0xF4;
constexpr BootAddr kCameraUp = kCamera + 0x40;           // the view's up vector
// Camera vectors the view matrix is built from (3 floats each): eye, target, and
// their copies at +0x480/+0x490.
constexpr BootAddr kCamVecs[4] = {kCamera + 0x00, kCamera + 0x20, kCamera + 0x480, kCamera + 0x490};
constexpr float kCutDistance = 64.0f;          // a jump this large in one frame is a cut, not scrolling
constexpr std::uint32_t kUserRam = 0x08800000u, kUserRamSize = 0x01800000u;   // saved around the extra draw
constexpr std::uint32_t kScratch = 0x00010000u, kScratchSize = 0x4000u;      // scratchpad, too
// The effect manager (object at 0x3B2AA4): its particles (8-particle emitters of
// 0x90-byte records, groups 0x4D0 apart) move by exactly 1.0 per frame (found with
// ALJIBAXC_FPS60_TRACE_DIRTY in a stage). For the extra frame, every float there that
// advanced by exactly 1.0 since the previous real frame reads half way to its next
// value (+0.5); restored with RAM.
constexpr BootAddr kAnimLo = kBase + 0x3B2AA4, kAnimHi = kBase + 0x3ED5AC;
constexpr std::uint32_t kAnimStride = 0x90, kAnimPhase = 0x08BCFAC0u % 0x90u;
constexpr std::uint32_t kTrampH1 = 0x08000400, kTrampH2 = 0x08000408;   // unused addresses: continue the original

psprecomp::Runtime::RecompiledFunction g_orig_h1, g_orig_h2;
bool g_phase_b = false;
// The extra list's start address, until the game enqueues it (fps60_take_extra_list).
std::uint32_t g_extra_list_pending = 0;
std::uint32_t g_real_list_idx = 0;        // the list index tick 1's real draw used
bool g_repeat_real = false;               // a cut in tick 2: the extra frame repeats the real frame
bool g_hold_cut = false;                  // a cut in tick 1 or 2: the extra frame holds the real one (see hold_present)
// The camera vectors this extra frame placed half way to where the game puts them next
// (predict_camera): their last real step (sum of the components' sizes), -1 when not placed.
// The view matrix that follows the camera is then the game's own, exact one (report_023: the
// camera arrived and stopped, the matrix pass took the history's 7.5-unit steps for going on).
float g_cam_pred_step[2] = {-1.0f, -1.0f};
float g_cam_drawn_step[3] = {};  // the extra frame's camera target, from this real frame's
struct CamFollower { std::uint32_t at; std::size_t axis; float value; };
std::vector<CamFollower> g_cam_followers;   // particle and owner positions that move with the camera
std::vector<std::array<float, 3>> g_ring_places;   // this extra frame: where the Stop Watch's circles are drawn (place_stopwatch)
unsigned g_ring_left = 0;                          // and how many of their matrices the matrix pass left alone
unsigned g_cut_v = 0;                     // the vblank of the last camera cut seen (or its first frame after)
bool g_after_cut_frame = false;           // this extra frame is the first after a camera cut (the camera holds)
bool g_cut_next = false;                  // a camera cut comes at the next real frame: the extra frame holds the real one
unsigned g_real_prims = 0;                // how many PRIMs tick 1's real list draws
bool g_skip_real = false;                 // the hold keeps the real frame off the screen too (SHOT_HOLD)
bool g_new_shot = false;                  // a cut in tick 1: the real frame already shows the new shot
int g_hold_state = 0;                     // hold_present: 0 off, 1 armed, 2 after the real frame's flip, 3 holding
std::uint32_t g_extra_call_pending = 0;   // the same, for the GE CALL into it (hle_av.cpp)
unsigned g_extra_callbacks_withheld = 0;
bool g_frame_at_60 = false;
std::map<std::string, unsigned> g_extra_hle;     // system calls while the extra frame was built ("lib::name [thread]")
std::string g_lock_broken_by;                    // the thread that blocked, breaking the extra frame's exclusive run
unsigned g_lock_broken_frames = 0;      // this frame's mode, decided at H1 (setting may change any time)
float g_cam_prev[4][3] = {};     // camera vectors at the previous real frame
float g_fov_now = 0.0f, g_fov_prev = 0.0f, g_fov_prev2 = 0.0f;   // the camera's field of view, the same
float g_fov_next = 0.0f;         // the scene's next field of view (FOV_EXACT), when g_fov_next_ok
bool g_fov_next_ok = false, g_fov_trusted = false;   // ... and whether the last one came true
float g_cam_prev2[4][3] = {};    // ... and the one before (cut detection)
float g_cam_now[4][3] = {};      // ... and at this one
// The camera's up vector (+0x40), the view's roll: cutscenes roll the camera.
float g_up_prev[3] = {}, g_up_now[3] = {}, g_up_next[3] = {};
// The last prediction missed by kCutDistance or more: a task places the camera after
// func_0004CB18 in every frame (game over, state 22 step 5 of 057E6C; the stage select
// screen; the raft of area 66). The prediction then gives the view before that placement,
// 665 units away, which is no coming cut: holding for it ran these screens at 30 fps
// (DXC decomp FPS14 and FPS38, change 7). ALJIBAXC_FPS60_MISSED_NO_CUT=0: a cut as before.
bool g_cam_missed = false;
const bool g_missed_no_cut_on = fix_on("ALJIBAXC_FPS60_MISSED_NO_CUT");
// Camera modes 7, 8 and 9, and mode 1 with more than one step (byte +0x470), move the
// view along a quarter of a sine: the first step is the longest (an Item Crash starts
// with 210 units after none, and flies back with 900 to 1049). The cut tests took these
// steps for cuts and held 173 pictures in the 31 crash glides of the recordings (DXC
// decomp FPS38, change 20). While the camera glides, and two frames after, no cut.
// g_glide: bit 0 this frame, bits 1 and 2 the two before. ALJIBAXC_FPS60_GLIDE_NO_CUT=0: off.
unsigned g_glide = 0;
bool camera_glides(psprecomp::Runtime &rt) {
    static const bool on = fix_on("ALJIBAXC_FPS60_GLIDE_NO_CUT");
    if (!on) return false;
    const std::uint32_t mode = rt.memory().load8(kCamera + 0x46Cu), steps = rt.memory().load8(kCamera + 0x470u);
    return (mode >= 7u && mode <= 9u) || (mode == 1u && steps > 1u);
}
// Where the game puts the camera next (see predict_camera): the camera vectors
// func_0004CB18 gives from the state after tick 2, as the next real frame's tick 1
// will. g_cam_next_ok: computed for this extra frame.
float g_cam_next[4][3] = {};
bool g_cam_next_ok = false;
bool g_cam_valid = false;
std::vector<std::uint8_t> g_ram_saved, g_scratch_saved;
std::uint32_t g_rng_saved = 0;              // the VFPU random generator before the extra draw
std::uint64_t g_rng_calls_before = 0;
// The random numbers the real frame's draw rolled are rolled again in the extra
// draw (the same sizes and flickers for the fireballs' flames, report_003: they
// took new random sizes every extra frame and jumped about). The real draw starts
// from the state left after the last extra draw was undone (tick 1 rolls none:
// ALJIBAXC_TRACE_RNG=1 shows the counts). Off unless ALJIBAXC_FPS60_RNG_REPLAY=1: in
// Dracula's fight the extra draw rolls none (the fireballs' rolls are all in the
// game logic, ticks 1 and 2), so it changed nothing there.
std::uint32_t g_rng_real_start = 0;
std::uint64_t g_rng_calls_restored = 0, g_rng_calls_h1 = 0;
bool g_rng_real_start_valid = false;
std::vector<float> g_anim_prev, g_anim_now;     // pool clocks at the previous / this real frame
std::vector<float> g_anim_prev2;                // and at the one before that
// Playable characters' animation frame counter (float at +0x14C of TaskPlayer00/01:
// +1.0 per real frame, wraps at the end of an animation; ALJIBAXC_TRACE_PLAYER).
constexpr std::uint32_t kPlayerAnim = 0x14C;
std::uint32_t g_pl_obj[2] = {0, 0};
float g_pl_prev[2] = {0, 0}, g_pl_now[2] = {0, 0};
CowSnapshot g_cow;                 // copy-on-write save of user RAM (falls back to a full copy)
bool g_full_copy = false;
double g_overhead_ms = 0;
struct OverheadTimer {
    std::chrono::steady_clock::time_point t = std::chrono::steady_clock::now();
    ~OverheadTimer() { g_overhead_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); }
};

float load_f(psprecomp::Runtime &rt, std::uint32_t a) { return std::bit_cast<float>(rt.memory().load32(a)); }
void store_f(psprecomp::Runtime &rt, std::uint32_t a, float v) { rt.memory().store32(a, std::bit_cast<std::uint32_t>(v)); }
// The journal of the changes made to game state for the extra frame before its
// draw (camera, clocks, positions, animation times...). Normally the whole RAM
// snapshot is put back after the draw and the journal is dropped. When another
// thread had to run during the draw (the draw waited for something), RAM cannot
// be put back without undoing that thread's work, and the extra frame's changes
// used to stay in the game: half-advanced clocks and animation times, a camera
// half a step on. Now at least these are undone (undo_journal); what the draw
// itself wrote still stays. ALJIBAXC_FPS60_UNDO_JOURNAL=0: not (as before).
struct JournalWord { std::uint32_t addr, old; };
std::vector<JournalWord> g_journal;
std::unordered_set<std::uint32_t> g_journal_seen;
void journal(psprecomp::GuestMemory &m, std::uint32_t a) {
    if (!g_journal_seen.insert(a).second || !m.contains(a, 4u)) return;
    g_journal.push_back({a, m.load32(a)});
}
void jstore32(psprecomp::GuestMemory &m, std::uint32_t a, std::uint32_t v) { journal(m, a); m.store32(a, v); }
void jstore_f(psprecomp::Runtime &rt, std::uint32_t a, float v) { jstore32(rt.memory(), a, std::bit_cast<std::uint32_t>(v)); }
void journal_clear() { g_journal.clear(); g_journal_seen.clear(); }
std::size_t undo_journal(psprecomp::GuestMemory &m) {
    const std::size_t n = g_journal.size();
    for (auto it = g_journal.rbegin(); it != g_journal.rend(); ++it) m.store32(it->addr, it->old);
    journal_clear();
    return n;
}

struct Call { std::uint32_t func; std::array<std::uint32_t, 4> args; float f12 = 0; bool has_f12 = false; };
using Done = std::function<void(AllegrexContext &, std::uint32_t)>;

// Run guest calls one after another (each may block, e.g. a vblank wait), then `done`.
// Arguments of the form kFromLast use the previous call's return value.
constexpr std::uint32_t kFromLast = 0xFFFFFFF0u;
void chain(AllegrexContext &c, std::shared_ptr<std::vector<Call>> calls, std::size_t i, std::uint32_t last, Done done) {
    if (i == calls->size()) { done(c, last); return; }
    Call k = (*calls)[i];
    for (auto &a : k.args) if (a == kFromLast) a = last;
    kernel().call_guest(c, k.func, k.args, [calls, i, done](AllegrexContext &ctx, std::uint32_t v) {
        chain(ctx, calls, i + 1, v, done);
    });
    if (k.has_f12) c.fpr[12] = k.f12;                          // float argument (the callee's live context)
}


// ---- Actors' in-between poses for the extra frame ----------------------------
// The game moves actors in both logic ticks but animates them only in tick 1:
// func_00039360(actor) skips its animation call and the bone update when
// g_frame_substep (0x2EE488) != 0 (0x393D8: bnez -> 0x39478). So at 60 fps the
// extra frame showed tick 1's pose at tick 2's position: limbs moved at 30 Hz
// while bodies moved at 60 Hz (Richter, enemies and bosses shook).
//
//   func_00021464(model, a1, f12 = step) -> per motion func_00022058: a1 bit 0
//   advances the motion's time (+0x3C) by speed (+0x34) * step, bit 1 evaluates
//   the curves at that time (rounded to a whole key unless model+0x54 bit 2) and
//   writes the pose. step = actor+0x114 * (+0x110 * +0x118), the time of one
//   displayed (30 Hz) frame.
//
// The label 0x39478 is a host hook (PSPRECOMP_HOOKS): in tick 2 every animated
// actor passes it (s2 = actor), and is recorded. For the extra frame the host
// then runs the animation part of func_00039360 once more with half the step, so
// the game's own animation code computes the pose half way to the next one; with
// model+0x54 bit 2 set for it, at the exact time rather than a whole key (the
// real frames keep the game's rounding). It is done on the saved RAM, which is
// restored after the extra draw: game state is untouched, and nothing depends on
// the display rate. ALJIBAXC_FPS60_REANIM=0: off; ALJIBAXC_FPS60_REANIM_ROUND=1: keep the
// rounding in the extra frame too.
constexpr BootAddr kActorTick2 = kBase + 0x39478;          // func_00039360 after its (skipped) animation
constexpr BootAddr kAnimEval = kBase + 0x21464, kLibBones = kBase + 0x214FC, kLibWorld = kBase + 0x2161C;
constexpr BootAddr kActFn39240 = kBase + 0x39240, kActFn38BD0 = kBase + 0x38BD0, kActFn3918C = kBase + 0x3918C;
std::vector<std::uint32_t> g_actors;             // animated actors seen in this frame's tick 2
// Diagnostics: actors func_00039360 does not animate at all (flag 4: 0x393C8 -> 0x3947C).
constexpr BootAddr kActorNoAnim = kBase + 0x3947C;
psprecomp::Runtime::RecompiledFunction g_orig_actor_noanim = nullptr;
std::vector<std::uint32_t> g_noanim;
psprecomp::Runtime::RecompiledFunction g_orig_actor_tick2 = nullptr;
unsigned g_tick2_hits = 0;                       // diagnostics

std::string motion_state(psprecomp::Runtime &rt, std::uint32_t actor);
std::FILE *frame_trace();
extern std::vector<std::string> g_probe_tick2;
// PROTOTYPE "animate every tick" (ALJIBAXC_FPS60_TICK_ANIM). The game animates actors in
// tick 1 only, by a whole step S (func_00039360 skips the animation and the bone update in
// tick 2), so a pose is drawn twice. Here the real frame (after tick 1) shows each actor's
// pose half a step earlier (t+S/2) and the extra frame the game's own pose (t+S): every frame
// a pose the game's animation code makes, nothing guessed, 1 tick (16 ms) behind the
// original. The game's state is never changed: tick 1 only records what to evaluate
// (tick_anim), and the real list is built again on a saved RAM with those poses
// (tick_anim_redraw). Changing the game's motion state or its nodes in tick 1 changed the
// game logic (Stage 0: Death kept flying, his scythe was thrown from another place).
// ALJIBAXC_FPS60_TICK_ANIM: 1 = every actor func_00039360 animates except the playable
// characters; spear = the spear soldier only (the first prototype); unset or 0 = off.
int tick_anim_mode() {
    static const int mode = [] {
        const char *e = std::getenv("ALJIBAXC_FPS60_TICK_ANIM");
        if (!e) return 0;
        const std::string s(e);
        return s == "1" ? 1 : s == "spear" ? 2 : 0;
    }();
    return mode;
}
struct TickAnimMotion { std::uint32_t mo; std::uint32_t speed, time, weight; };
struct TickAnimSave { std::uint32_t model = 0, list = 0, blend_to = 0, blend_left = 0; std::vector<TickAnimMotion> mo; };
std::unordered_map<std::uint32_t, TickAnimSave> g_tick_anim;     // actor -> its motions as tick 2 left them
std::unordered_set<std::uint32_t> g_tick_anim_posed;              // animated by tick_anim in this frame's tick 2
// This frame's tick 1: for each actor, the motion state to evaluate and the step that gives
// its half-step pose. Nothing is changed in tick 1 (the game logic sees only its own state):
// the poses are made for the real frame's redraw (tick_anim_redraw, fps60 H1).
struct TickAnimJob { std::uint32_t actor, model; TickAnimSave input; float f12, full; };  // full: the step giving the game's pose
std::vector<TickAnimJob> g_tick_anim_jobs;
bool tick_anim_on() { return tick_anim_mode() != 0; }
bool code_posed(std::uint32_t model);
std::uint32_t g_tick_anim_pl = 0, g_tick_anim_pl_v = ~0u;          // Richter's object, looked up once a vblank
bool tick_anim_actor(psprecomp::Runtime &rt, std::uint32_t actor, std::uint32_t &model) {
    auto &m = rt.memory();
    model = m.contains(actor, 0x240u) ? m.load32(actor + 0x40) : 0u;
    if (!model || !m.contains(model, 0x60u) || m.load32(model + 0x28) == 0u) return false;
    const std::uint32_t n = m.load32(model + 0x3C);
    if (n == 0u || n > 64u || !m.contains(m.load32(model + 0x28), n * 4u) || (m.load32(actor + 0x130) & 4u)) return false;
    if (tick_anim_mode() == 2) return m.load32(model + 0x2C) == 19u && n == 13u && (m.load32(actor + 0x130) & 0x4Cu) == 0u;
    if (kernel().vcount() != g_tick_anim_pl_v) { g_tick_anim_pl_v = kernel().vcount(); g_tick_anim_pl = player00_object(rt); }
    // The playable characters' actors sit inside their task objects (Richter: player00 + 0x30).
    for (const std::uint32_t pl : {g_tick_anim_pl, g_pl_obj[0], g_pl_obj[1]})
        if (pl && actor >= pl && actor - pl < 0x100u) return false;
    return !code_posed(model);
}
TickAnimSave tick_anim_save(psprecomp::GuestMemory &m, std::uint32_t model) {
    TickAnimSave s; s.model = model; s.list = m.load32(model + 0x28);
    s.blend_to = m.load32(model + 0x40); s.blend_left = m.load32(model + 0x44);
    const std::uint32_t n = std::min(m.load32(model + 0x3C), 64u);
    for (std::uint32_t i = 0; i < n && m.contains(s.list + i * 4, 4); i++) {
        const std::uint32_t mo = m.load32(s.list + i * 4);
        if (mo && m.contains(mo, 0x44u)) s.mo.push_back({mo, m.load32(mo + 0x34), m.load32(mo + 0x3C), m.load32(mo + 0x40)});
    }
    return s;
}
void tick_anim_restore(psprecomp::GuestMemory &m, const TickAnimSave &s) {
    m.store32(s.model + 0x40, s.blend_to); m.store32(s.model + 0x44, s.blend_left);
    for (const TickAnimMotion &t : s.mo) { m.store32(t.mo + 0x34, t.speed); m.store32(t.mo + 0x3C, t.time); m.store32(t.mo + 0x40, t.weight); }
}
// Tick 1 or 2 for an actor (always false: no guest calls here). Tick 1: the half-step
// pose's input: the state the game had before its animation (saved at tick 2) with half its
// step; or, when the game started / restarted / wrapped a motion, its result with half the
// step taken off what changed, with 0. Tick 2: only remembered (the extra frame shows the
// game's own pose; its re-animation leaves the actor alone) and its state saved.
bool tick_anim(psprecomp::Runtime &rt, AllegrexContext &c) {
    auto &m = rt.memory();
    const std::uint32_t actor = c.gpr[18];
    std::uint32_t model = 0;
    if (!g_frame_at_60 || g_phase_b || !tick_anim_actor(rt, actor, model)) return false;
    const bool tick2 = m.load32(kFrameSubstep) != 0;
    const float step = load_f(rt, actor + 0x114) * (load_f(rt, actor + 0x110) * load_f(rt, actor + 0x118));
    if (!std::isfinite(step) || step == 0.0f) return false;
    const TickAnimSave game = tick_anim_save(m, model);
    if (tick2) {
        g_tick_anim_posed.insert(actor);
        g_tick_anim[actor] = game;
        if (g_tick_anim.size() > 256) g_tick_anim.clear();
        return false;
    }
    std::FILE *const ftf = frame_trace();
    auto it = g_tick_anim.find(actor);
    const bool have = it != g_tick_anim.end() && it->second.model == model;
    const char *why = !have ? "no earlier state" : nullptr;
    if (have) {
        const TickAnimSave &s = it->second;
        if (game.list != s.list || game.mo.size() != s.mo.size()) why = "motion list";
        else if (game.blend_to != s.blend_to) why = "new blend";
        else if (std::bit_cast<float>(game.blend_left) > std::bit_cast<float>(s.blend_left) + 1e-4f) why = "blend restarted";
        else
            for (std::size_t i = 0; i < s.mo.size() && !why; i++) {
                if (game.mo[i].speed != s.mo[i].speed) why = "speed";
                else {
                    const float want = std::bit_cast<float>(s.mo[i].time) + std::bit_cast<float>(s.mo[i].speed) * step;
                    const float got = std::bit_cast<float>(game.mo[i].time);
                    if (std::fabs(got - want) > 0.01f && got != std::bit_cast<float>(s.mo[i].time)) why = "time jump";
                }
            }
    }
    TickAnimJob job{actor, model, game, 0.0f, step * 0.5f};
    if (!why) { job.input = it->second; job.f12 = step * 0.5f; job.full = step; }
    else if (have && game.list == it->second.list && game.mo.size() == it->second.mo.size()) {
        for (std::size_t i = 0; i < game.mo.size(); i++)           // half the step off what changed
            if (game.mo[i].time != it->second.mo[i].time) {
                const float t = std::bit_cast<float>(game.mo[i].time) - std::bit_cast<float>(game.mo[i].speed) * step * 0.5f;
                job.input.mo[i].time = std::bit_cast<std::uint32_t>(std::max(t, 0.0f));
            }
        if (std::bit_cast<float>(game.blend_left) > 0.0f)
            job.input.blend_left = std::bit_cast<std::uint32_t>(std::bit_cast<float>(game.blend_left) + std::fabs(step) * 0.5f);
    } else {
        if (ftf) std::fprintf(ftf, "v%u tickanim %08X tick 1: whole step (%s)\n", kernel().vcount(), actor, why);
        return false;
    }
    if (ftf) std::fprintf(ftf, "v%u tickanim %08X tick 1: %s\n", kernel().vcount(), actor, why ? why : "half step");
    if (g_tick_anim_jobs.size() < 256) g_tick_anim_jobs.push_back(job);
    return false;
}

void hook_actor_tick2(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (++g_tick2_hits == 1) std::fprintf(stderr, "[fps60] actor hook 0x0883D478 reached: the AOT code has it\n");
    if (tick_anim_on()) tick_anim(rt, c);                          // records only (see tick_anim)
    if (g_frame_at_60 && !g_phase_b && rt.memory().load32(kFrameSubstep) != 0) {
        const std::uint32_t actor = c.gpr[18];                     // $s2
        if (std::find(g_actors.begin(), g_actors.end(), actor) == g_actors.end() && g_actors.size() < 512) {
            g_actors.push_back(actor);
            static const bool trace = std::getenv("ALJIBAXC_TRACE_REANIM") != nullptr;
            if (trace && g_probe_tick2.size() < 8) g_probe_tick2.push_back(motion_state(rt, actor));
        }
    }
    c.pc = kActorTick2;                                            // continue func_00039360 there
    g_orig_actor_tick2(rt, c);
}

// The draw method of one kind of effect object (the light beams and the swirling halo
// where Death appears, report_021). One object is reused for several of them: tick 1 sets
// its own place, size, matrix and opacity (+0x1B3), the real draw draws it with them,
// then the draw's loop over the others overwrites them. Tick 2 sets nothing, so the
// extra frame's first draw had the last one's values: the first beam was missing (the
// loop ends invisible) and the large halo was a second small one, on every other
// picture. Where tick 2 left the object as the real draw did, the extra frame's first
// draw of it gets the real draw's values (undone with its RAM).
// ALJIBAXC_FPS60_BLINK=0: off.
constexpr BootAddr kDrawEffect = kBase + 0x39714;
// What the loop overwrites: position, matrix, size, two more draw values, opacity.
constexpr std::uint32_t kBlinkFields[] = {0x10, 0x14, 0x18,
    0xA0, 0xA4, 0xA8, 0xAC, 0xB0, 0xB4, 0xB8, 0xBC, 0xC0, 0xC4, 0xC8, 0xCC, 0xD0, 0xD4, 0xD8, 0xDC,
    0xF0, 0xF4, 0xF8, 0x120, 0x124, 0x1B0};
using BlinkValues = std::array<std::uint32_t, std::size(kBlinkFields)>;
constexpr std::uint32_t kBlinkEnd = 0x1B4u;
// drawn: the real frame's first draw; left: as its whole draw left the object.
struct Blinker { BlinkValues drawn{}, left{}; unsigned frame{}, left_frame{}, done_frame{}; };
std::unordered_map<std::uint32_t, Blinker> g_blinkers;
unsigned g_real_frame = 1;                          // counts real frames (H1)
psprecomp::Runtime::RecompiledFunction g_orig_draw_effect = nullptr;
BlinkValues blink_values(psprecomp::Runtime &rt, std::uint32_t object) {
    BlinkValues v{};
    for (std::size_t k = 0; k < v.size(); ++k) v[k] = rt.memory().load32(object + kBlinkFields[k]);
    return v;
}
// H1, after the real frame's draw.
void blink_after_real_draw(psprecomp::Runtime &rt) {
    for (auto it = g_blinkers.begin(); it != g_blinkers.end();) {
        if (it->second.frame != g_real_frame) { it = g_blinkers.erase(it); continue; }
        it->second.left = blink_values(rt, it->first);
        it->second.left_frame = g_real_frame + 1u;
        ++it;
    }
}
void hook_draw_effect(psprecomp::Runtime &rt, AllegrexContext &c) {
    auto &m = rt.memory();
    const std::uint32_t object = c.gpr[4];
    if (m.contains(object, kBlinkEnd)) {
        if (!g_phase_b) {
            Blinker &b = g_blinkers[object];
            if (b.frame != g_real_frame) {          // the frame's first draw of it
                b.drawn = blink_values(rt, object);
                b.frame = g_real_frame;
            }
        } else if (const auto it = g_blinkers.find(object); it != g_blinkers.end()) {
            Blinker &b = it->second;
            if (b.left_frame == g_real_frame && b.done_frame != g_real_frame) {
                b.done_frame = g_real_frame;
                if (blink_values(rt, object) == b.left)
                    for (std::size_t k = 0; k < b.drawn.size(); ++k)
                        if (b.drawn[k] != b.left[k]) jstore32(m, object + kBlinkFields[k], b.drawn[k]);
            }
        }
    }
    c.pc = kDrawEffect;
    g_orig_draw_effect(rt, c);
}

void hook_actor_noanim(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (g_frame_at_60 && !g_phase_b && rt.memory().load32(kFrameSubstep) != 0 && g_noanim.size() < 64) {
        const std::uint32_t actor = c.gpr[18];
        // Also reached from 0x39478 (the code falls through): only flag-4 actors.
        if (rt.memory().contains(actor + 0x130, 4) && (rt.memory().load32(actor + 0x130) & 4u) &&
            std::find(g_noanim.begin(), g_noanim.end(), actor) == g_noanim.end())
            g_noanim.push_back(actor);
    }
    c.pc = kActorNoAnim;
    g_orig_actor_noanim(rt, c);
}

// The animation part of func_00039360 (0x393E0-0x3953C, tick-1 path) for one
// actor, with half the step.
// The model's motion with the largest weight (+0x40): its time (+0x3C) and speed
// (+0x34). False when no motion has a weight: nothing is animated (a dying
// enemy whose bones other code moves; re-posing it made its fade flicker).
// ---- Frame trace (diagnostics) ---------------------------------------------
// ALJIBAXC_TRACE_FRAMES=<file>: one block per extra frame, keyed by the vblank
// count (F12 reports' before.txt / frames.txt give it per image): the camera's
// choices, each actor's (re-posed, or why not), and how much the real and the
// extra list draw (a black real frame draws next to nothing).
std::FILE *frame_trace() {
    static std::FILE *f = [] { const char *e = std::getenv("ALJIBAXC_TRACE_FRAMES"); return e && *e ? std::fopen(e, "w") : nullptr; }();
    return f;
}
const char *g_reanim_why = "";                    // why add_reanimation left an actor out (frame trace)
std::string g_ft;                                 // the frame trace's block for this extra frame, written when it is built
void ft(const char *fmt, ...) {
    char b[512];
    va_list ap; va_start(ap, fmt); std::vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    g_ft += b;
}

bool main_motion(psprecomp::Runtime &rt, std::uint32_t model, float &time, float &speed) {
    auto &m = rt.memory();
    const std::uint32_t list = m.load32(model + 0x28), n = m.load32(model + 0x3C);
    if (!list || n == 0u || n > 256u || !m.contains(list, n * 4u)) return false;
    float best = 0.0f;
    for (std::uint32_t i = 0; i < n; i++) {
        const std::uint32_t mo = m.load32(list + i * 4u);
        if (!mo || !m.contains(mo, 0x44u)) continue;
        const float w = load_f(rt, mo + 0x40);
        if (w > best) { best = w; time = load_f(rt, mo + 0x3C); speed = load_f(rt, mo + 0x34); }
    }
    return best > 0.0f && std::isfinite(time) && std::isfinite(speed);
}

// One actor in the frame trace: kind (a animated, s scripted, p placed, t attached),
// address, flags (+0x130), model, position (+0x90), the heaviest motion (address,
// time, speed, weight) and how many motions blend, then "ok" or why it was left out.
void ft_actor(psprecomp::Runtime &rt, char kind, std::uint32_t a, bool ok) {
    auto &m = rt.memory();
    if (!m.contains(a, 0x240u)) { ft("  %c %08X ?\n", kind, a); return; }
    const std::uint32_t model = m.load32(a + 0x40);
    std::uint32_t best_mo = 0, blending = 0; float best = 0, time = 0, speed = 0;
    if (model && m.contains(model, 0x60u)) {
        const std::uint32_t list = m.load32(model + 0x28), n = m.load32(model + 0x3C);
        if (list && n && n <= 256u && m.contains(list, n * 4u))
            for (std::uint32_t i = 0; i < n; i++) {
                const std::uint32_t mo = m.load32(list + i * 4u);
                if (!mo || !m.contains(mo, 0x44u)) continue;
                const float w = load_f(rt, mo + 0x40);
                if (w > 0.0f) ++blending;
                if (w > best) { best = w; best_mo = mo; time = load_f(rt, mo + 0x3C); speed = load_f(rt, mo + 0x34); }
            }
    }
    ft("  %c %08X fl %08X mdl %08X pos %.2f %.2f %.2f mo %08X t %.3f v %.3f w %.2f n %u %s\n", kind, a, m.load32(a + 0x130), model,
       double(load_f(rt, a + 0x90)), double(load_f(rt, a + 0x94)), double(load_f(rt, a + 0x98)), best_mo, double(time), double(speed),
       double(best), blending, ok ? "ok" : (*g_reanim_why ? g_reanim_why : "left out"));
}

// Actors func_00039360 does not animate (flag 4: posed from a time other code
// sets, as in cutscenes): their main motion's time at the previous real frame.
struct ScriptedTime { std::uint32_t model; float time; };
std::unordered_map<std::uint32_t, ScriptedTime> g_scripted_prev;
std::vector<std::pair<std::uint32_t, float>> g_reposed_models;   // models re-posed for this extra frame, and their step

// ---- Actors moved only in tick 1 ---------------------------------------------
// In cutscenes the script moves its actors (the cart, the horses) once per real
// frame, in tick 1: in the extra frame they stood where tick 1 left them while
// the camera went on half way, and they juddered against it. An actor whose
// position (+0x90; +0x60..+0x8F rotation and scale rows, func_00038BD0) tick 2
// left alone but which moved since the previous real frame is put half way for
// the extra frame, and its world matrix rebuilt. Actors attached to another
// (+0x48 parent, +0x4C node) get their world rebuilt after their parent's pose
// changed. ALJIBAXC_FPS60_ACTOR_POS=0: off.
// Actors the game moves in both ticks (Richter: his update runs every tick, only his
// animation waits for tick 1) are not of that kind, even in an extra frame where tick 2
// left them where they were: there the game stopped them (report_013 b040/b088, the
// werewolf recording v2493: Richter landed in tick 2 of the frame before, at 360; tick 2
// kept him there, and his fall, 389.6 -> 360, was carried on to 345.2: his feet 5 px
// under the floor). Once tick 2 has moved an actor (this model in this actor), its
// tick-2 place is the in-between place: never put on, and its world matrix is left to
// it (g_tick2_places, see fps60_matrix_block). ALJIBAXC_FPS60_TICK2_MOVERS=0: not.
struct PosHistory { float prev2[3], prev[3], now[3]; int frames = 0; std::uint32_t model = 0; bool tick2_moves = false; };
std::unordered_map<std::uint32_t, PosHistory> g_pos;
std::vector<std::array<std::uint32_t, 3>> g_tick2_places;   // those actors' places in this extra frame (24-bit words, as the GE gets them)
std::vector<std::uint32_t> g_known_actors;         // the actors of the last extra frame
unsigned g_back_models = 0;                        // diagnostics: models posed one step back (see the checks)
unsigned g_ahead_models = 0;                       // diagnostics: models drawn one step ahead (REANIM_AHEAD)
std::vector<std::uint32_t> g_ahead_list;          // those models in this extra frame
std::vector<std::uint32_t> g_ahead_now;           // the same, kept for hold_off_path_models
// Diagnostics (ALJIBAXC_TRACE_AHEAD=v0:v1): each mismatched model's classification
// and the step-ahead jump guard, for extra frames in that vblank range.
bool trace_ahead_now() {
    static const std::pair<unsigned, unsigned> w = [] {
        unsigned a = 0, b = 0;
        if (const char *e = std::getenv("ALJIBAXC_TRACE_AHEAD")) std::sscanf(e, "%u:%u", &a, &b);
        return std::pair<unsigned, unsigned>(a, b);
    }();
    const unsigned v = kernel().vcount();
    return w.second > w.first && v >= w.first && v <= w.second;
}
unsigned g_ahead_jumps = 0;                        // diagnostics: of them, left to the extrapolation (a jump in their motion)
// Nodes that no re-evaluation reproduces (posed by other code, or by motions at a
// time the actor's clock does not hold: run "stage0", the cart cutscene: all of
// them) are extrapolated half a frame from their last two real frames: B = A(n) +
// (A(n) - A(n-1)) / 2 over their transform parts and matrices (+0x80..+0x13F, all
// floats). A node that jumped (a component moved by more than 100) keeps A(n).
// ALJIBAXC_FPS60_EXTRAPOLATE=0: they keep A(n), as before.
// ALJIBAXC_FPS60_EXTRAPOLATE_STEADY=1 (off by default since 2026-12-08): a component
// also keeps A(n) when it did not move the same way between the two real frames
// before (A(n-2) to A(n-1)) (added for a whip snapping straight, or one held out
// and quivering, that overshot and wobbled). Number by number, it held some of a
// node's matrix and moved the rest: in the cart cutscene (report_000) Richter's
// head and arms, posed by the game's code, went 1 to 7 px off his body in the
// extra frames, every other frame the other way (he shook on the cart). Measured
// with the 60 fps comparison over the stage 0 intro, the cart fight and stage 1
// (part by part against each model's own body): without it Richter 1.53 -> 0.98
// px, Death's scythe 2.24 -> 1.93 (worst frame 89.6 -> 38.1), his body, the cape
// and the horses better too; one small model 0.11 -> 0.16 (one frame); stage 1
// gameplay the same. The shape rule below still uses the two frames before.
struct NodePrev { std::uint32_t model; std::array<std::uint8_t, 0xC0> bytes; std::array<std::uint8_t, 0xC0> older; bool has_older = false; };
std::unordered_map<std::uint32_t, NodePrev> g_node_prev;
// The actors' nodes as the real frame drew them (after tick 1; snapshot_real_nodes),
// to tell for a node posed by code which tick moves it (see the extrapolation).
struct NodeReal { std::uint32_t model = 0; unsigned v = 0, prev_v = 0; std::array<std::uint8_t, 0xC0> bytes{}, prev{}; };   // prev: the real frame before
std::unordered_map<std::uint32_t, NodeReal> g_node_real;
unsigned g_extrapolated = 0;

// A model none of whose nodes its motions reproduce, at its time or one step
// back, in several extra frames running, is posed entirely by other code (the
// bridge serpent: its body follows its path, while its motion only holds a pose).
// Re-posed half a step, its bones jumped about in the extra frames (it shook in
// its spiral around the bridge, rising to charge a fireball, and dying): it is
// left as the draw makes it, while it is drawn (an entry unused for 2 s is
// dropped: another model may be at that address by then).
// ALJIBAXC_FPS60_REANIM_CODE_POSED=1: re-posed all the same.
struct CodePosed { unsigned runs = 0; unsigned since = 0; };
std::unordered_map<std::uint32_t, CodePosed> g_code_posed;
void note_code_posed(std::uint32_t model, bool all_code) {
    CodePosed &c = g_code_posed[model];
    c.runs = all_code ? c.runs + 1 : 0;
    c.since = kernel().vcount();
}
bool code_posed(std::uint32_t model) {
    static const bool off = [] { const char *e = std::getenv("ALJIBAXC_FPS60_REANIM_CODE_POSED"); return e && std::string(e) == "1"; }();
    if (off) return false;
    auto it = g_code_posed.find(model);
    if (it == g_code_posed.end() || it->second.runs < 3) return false;
    const unsigned v = kernel().vcount();
    if (v - it->second.since > 120u) { g_code_posed.erase(it); return false; }   // gone a while: another model may be there now
    it->second.since = v;
    return true;
}

// Some code-posed model was left out of the re-animation in the last 2 s.
unsigned g_code_posed_seen = 0;

#define REANIM_SKIP(why) do { g_reanim_why = why; return false; } while (0)

bool add_reanimation(psprecomp::Runtime &rt, std::vector<Call> &calls, std::uint32_t actor, bool exact_time, bool scripted = false) {
    auto &m = rt.memory();
    g_reanim_why = "";
    if (!m.contains(actor, 0x240u)) REANIM_SKIP("not an actor");
    std::uint32_t flags = m.load32(actor + 0x130);
    float half_step = 0.0f;
    if (scripted) {
        // The step is how far its time moved since the previous real frame (when
        // it moved forward by a plausible amount), half of it for the extra frame.
        if ((flags & 5u) != 5u || (flags & 0x28u) != 0u) REANIM_SKIP("scripted: flags");
        const std::uint32_t model = m.load32(actor + 0x40);
        if (model == 0u || !m.contains(model, 0x60u)) REANIM_SKIP("scripted: no model");
        float t = 0, v = 0;
        if (!main_motion(rt, model, t, v) || v <= 0.0f) { g_scripted_prev.erase(actor); REANIM_SKIP("scripted: no motion"); }
        auto it = g_scripted_prev.find(actor);
        const bool known = it != g_scripted_prev.end() && it->second.model == model;
        const float dt = known ? t - it->second.time : 0.0f;
        g_scripted_prev[actor] = {model, t};
        if (!known || dt <= 0.0f || dt > 4.0f) REANIM_SKIP(!known ? "scripted: first frame" : "scripted: time jumped or stood");
        half_step = 0.5f * dt / v;
        flags &= ~4u;                                              // then as an animated actor
    }
    // As func_00039360 checks: alive (bit 0), animated (not 0x20 / 0x4). With
    // flag 8 it only advances the time (a1 = 1) and other code poses the model at
    // that time (func_00021464 with step 0, then the bones: e.g. 0x1B6F20), as for
    // the characters of in-game cutscenes; here the pose is evaluated at the
    // half step directly. ALJIBAXC_FPS60_REANIM_TIMEONLY=0 leaves those out.
    static const bool time_only = fix_on("ALJIBAXC_FPS60_REANIM_TIMEONLY");
    if ((flags & 1u) == 0u || (flags & 0x24u) != 0u) REANIM_SKIP("not alive or not animated (flags)");
    if ((flags & 8u) && !time_only) REANIM_SKIP("time only (off)");
    const std::uint32_t model = m.load32(actor + 0x40);
    if (model == 0u || !m.contains(model, 0x60u)) REANIM_SKIP("no model");
    // Dying (flags 0x400000 / 0x800000, run16-17: the skeleton apes): re-posed,
    // the body vanished from every extra frame while it faded. The same flags
    // are set for good on some actors from the start (Dracula's teal second
    // form, report_013: it stayed at 30 fps): only an actor that gained them
    // after it was seen without them is left out. ALJIBAXC_FPS60_TINT_ALWAYS_SKIP=1:
    // every actor with them is left out, as before.
    {
        static const bool always_skip = [] { const char *e = std::getenv("ALJIBAXC_FPS60_TINT_ALWAYS_SKIP"); return e && std::string(e) == "1"; }();
        struct TintSeen { std::uint32_t model; bool plain; };
        static std::unordered_map<std::uint32_t, TintSeen> seen;
        if (seen.size() > 4096) seen.clear();
        auto it = seen.find(actor);
        if (it == seen.end() || it->second.model != model) it = seen.insert_or_assign(actor, TintSeen{model, false}).first;
        if ((flags & 0x00C00000u) == 0u) it->second.plain = true;
        else if (always_skip || it->second.plain) REANIM_SKIP("dying (tint flags)");
    }
    if ((flags & 0x40u) == 0u && m.load32(model + 0x28) == 0u) REANIM_SKIP("no motion list");   // func_00039240 reads it
    if (code_posed(model)) { g_code_posed_seen = kernel().vcount(); REANIM_SKIP("posed by other code"); }
    float main_time = 0, main_speed = 0;
    if (!main_motion(rt, model, main_time, main_speed)) REANIM_SKIP("no weighted motion");   // nothing animated
    const float step = scripted ? 2.0f * half_step
                                : load_f(rt, actor + 0x114) * (load_f(rt, actor + 0x110) * load_f(rt, actor + 0x118));
    if (!std::isfinite(step) || step == 0.0f) REANIM_SKIP("no step");
    static std::FILE *stepf = [] { const char *e = std::getenv("ALJIBAXC_TRACE_STEPS_FILE"); return e ? std::fopen(e, "w") : nullptr; }();
    if (stepf) std::fprintf(stepf, "%u %08X %08X %08X %g %g %g\n", kernel().vcount(), actor, model, flags, double(step), double(main_time), double(main_speed));
    if (exact_time) jstore32(m, model + 0x54, m.load32(model + 0x54) | 4u);
    // After its animation call: mark the actor's matrices for an update.
    std::uint32_t dirty = m.load32(actor + 0x238) | 0x20002u;
    if (flags & 0x200000u) dirty |= 0x10001u;
    jstore32(m, actor + 0x238, dirty);
    {                                                              // its motions' times and weights, its crossfade (journal)
        journal(m, model + 0x40); journal(m, model + 0x44);
        const std::uint32_t list = m.load32(model + 0x28), n = m.load32(model + 0x3C);
        for (std::uint32_t i = 0; i < n && i < 64 && list && m.contains(list + i * 4, 4); i++) {
            const std::uint32_t mo = m.load32(list + i * 4);
            if (mo && m.contains(mo, 0x44u)) { journal(m, mo + 0x34); journal(m, mo + 0x3C); journal(m, mo + 0x40); }
        }
    }
    Call eval{kAnimEval, {model, 0xFFFFu, 0, 0}};
    eval.f12 = step * 0.5f; eval.has_f12 = true;
    calls.push_back(eval);
    g_reposed_models.push_back({model, step});
    if (flags & 8u) {                                              // pose at the time, then as tick 1 (0x394D0 / 0x3952C)
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        if (flags & 0x40u) calls.push_back({kLibWorld, {model, actor + 0x60, 0, 0}});
        else { calls.push_back({kActFn38BD0, {actor, 0, 0, 0}}); calls.push_back({kActFn3918C, {actor, 0, 0, 0}}); }
    } else if (flags & 0x40u) {                                    // bones, then world (0x394B0)
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        calls.push_back({kLibWorld, {model, actor + 0x60, 0, 0}});
    } else {                                                       // 0x39500
        calls.push_back({kActFn39240, {actor, 0, 0, 0}});
        calls.push_back({kActFn38BD0, {actor, 0, 0, 0}});
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        calls.push_back({kActFn3918C, {actor, 0, 0, 0}});
    }
    return true;
}

// Diagnostics (ALJIBAXC_TRACE_REANIM=1): an actor's motions (time +0x3C, speed +0x34,
// weight +0x40 of each of the model's motions, model+0x28 / count +0x3C).
std::string motion_state(psprecomp::Runtime &rt, std::uint32_t actor) {
    auto &m = rt.memory();
    char buf[96];
    std::string out;
    if (!m.contains(actor, 0x240u)) return "(no actor)";
    const std::uint32_t model = m.load32(actor + 0x40);
    if (!model || !m.contains(model, 0x60u)) return "(no model)";
    const std::uint32_t list = m.load32(model + 0x28), n = m.load32(model + 0x3C);
    std::snprintf(buf, sizeof buf, "model %08X +54=%X motions %u:", model, m.load32(model + 0x54), n);
    out = buf;
    for (std::uint32_t i = 0; i < n && i < 3 && list && m.contains(list + i * 4, 4); i++) {
        const std::uint32_t mo = m.load32(list + i * 4);
        if (!mo || !m.contains(mo, 0x44u)) continue;
        std::snprintf(buf, sizeof buf, " [t %.3f v %.3f w %.3f]", double(load_f(rt, mo + 0x3C)), double(load_f(rt, mo + 0x34)),
                      double(load_f(rt, mo + 0x40)));
        out += buf;
    }
    return out;
}
std::vector<std::string> g_probe_tick2;          // state when an actor passed the hook in tick 2

// Diagnostics (ALJIBAXC_FPS60_TRACE_DIRTY): values that change by small steps from one
// real frame to the next (animation timers and the like), every ~2 s.
void trace_frame_steps(psprecomp::Runtime &rt) {
    static std::vector<std::uint8_t> prev;
    static unsigned frame = 0;
    ++frame;
    const unsigned phase = frame % 120;
    if (phase != 0 && phase != 1) return;
    std::vector<std::uint8_t> now(kUserRamSize);
    rt.memory().copy_out(kUserRam, std::span<std::uint8_t>(now.data(), now.size()));
    if (phase == 0) { prev.swap(now); return; }
    if (prev.size() != now.size()) return;                     // no earlier snapshot yet
    unsigned lines = 0, total = 0;
    for (std::uint32_t o = 0; o + 4 <= kUserRamSize; o += 4) {
        std::uint32_t a, b; std::memcpy(&a, prev.data() + o, 4); std::memcpy(&b, now.data() + o, 4);
        if (a == b) continue;
        const std::uint32_t guest = kUserRam + o;
        if ((guest >= 0x08AF3640u && guest < 0x08B73840u) || guest >= 0x09F00000u) continue;
        const std::int32_t di = std::int32_t(b - a);
        float fa, fb; std::memcpy(&fa, &a, 4); std::memcpy(&fb, &b, 4);
        const bool small_int = di >= -8 && di <= 8;
        const bool small_float = std::isfinite(fa) && std::isfinite(fb) && std::fabs(fa) > 1e-4f && std::fabs(fa) < 1e5f &&
                                 std::fabs(fb - fa) > 0 && std::fabs(fb - fa) < 32.0f;
        if (!small_int && !small_float) continue;
        ++total;
        if (lines++ < 800)
            std::fprintf(stderr, "[step] %08X: %08X -> %08X  int %+d  float %g -> %g\n", guest, a, b, di, double(fa), double(fb));
    }
    std::fprintf(stderr, "[step] real frame to real frame: %u small changes\n", total);
}

// Diagnostics (ALJIBAXC_TRACE_PLAYER=1): changes in Richter's object (TaskPlayer00,
// 0x690 bytes) over 8 consecutive real frames, every ~2 s.
void trace_player(psprecomp::Runtime &rt) {
    static std::vector<std::uint8_t> prev;
    static unsigned frame = 0;
    const std::uint32_t obj = player00_object(rt);
    ++frame;
    const unsigned phase = frame % 120;
    if (!obj || phase > 8) { if (phase > 8) prev.clear(); return; }
    std::vector<std::uint8_t> now(0x690);
    rt.memory().copy_out(obj, std::span<std::uint8_t>(now.data(), now.size()));
    if (phase == 0 || prev.size() != now.size()) {
        std::fprintf(stderr, "[player] object %08X; pointer-like fields:", obj);
        for (std::uint32_t o = 0; o < 0x690; o += 4) {
            std::uint32_t v; std::memcpy(&v, now.data() + o, 4);
            if (v >= 0x08800000u && v < 0x0A000000u) std::fprintf(stderr, " +%03X=%08X", o, v);
        }
        std::fprintf(stderr, "\n");
    } else {
        std::fprintf(stderr, "[player] frame +%u:", phase);
        for (std::uint32_t o = 0; o < 0x690; o += 4) {
            std::uint32_t a, b; std::memcpy(&a, prev.data() + o, 4); std::memcpy(&b, now.data() + o, 4);
            if (a == b) continue;
            float fa, fb; std::memcpy(&fa, &a, 4); std::memcpy(&fb, &b, 4);
            std::fprintf(stderr, " +%03X:%08X->%08X(s16 %d,%d->%d,%d f %g->%g)", o, a, b, std::int16_t(a), std::int16_t(a >> 16),
                         std::int16_t(b), std::int16_t(b >> 16), double(fa), double(fb));
        }
        std::fprintf(stderr, "\n");
    }
    prev.swap(now);
}

// ---- Bones other code moves -------------------------------------------------
// Some actors' bones are not (only) the animation's: code writes them after the
// animation (the Peeping Eye's swinging tail, a dying enemy falling apart).
// Re-posed from the animation alone, those bones snapped back to the animation's
// pose in every extra frame (run18: the tail hung straight down every other
// frame). Before the half step, each re-posed model is evaluated once at its
// current time (step 0, then the bones) and its nodes compared with what tick 2
// left: a node that comes out different is moved by other code, and after the
// half step it gets tick 2's matrices back. Nodes: model+0x18 (count +0x2C);
// func_0001C258 writes +0x80..+0x13F (transform parts, local +0xB0, model
// space +0xF0, +0x130). ALJIBAXC_FPS60_CODE_BONES=0: off.
constexpr std::uint32_t kNodeLo = 0x80, kNodeHi = 0x140;
std::vector<std::uint32_t> g_parent_models;     // models another actor hangs from (Death, with his scythe in hand)
unsigned g_nodes_held = 0;                      // nodes held as the real frame had them (frame trace)
unsigned g_nodes_tick2 = 0, g_nodes_both_ticks = 0;   // code-posed nodes moved only by tick 2 (drawn half way) / by both (kept)
// The angle (degrees) of the turn from the 3x3 part of `a` to that of `b` (rows 4
// floats apart, axes normalized); -1 when either is degenerate.
double turn_angle(const float *a, const float *b) {
    double tr = 0;
    for (int r = 0; r < 3; r++) {
        double la = 0, lb = 0, d = 0;
        for (int c = 0; c < 3; c++) { la += double(a[r * 4 + c]) * a[r * 4 + c]; lb += double(b[r * 4 + c]) * b[r * 4 + c]; }
        if (la < 1e-18 || lb < 1e-18) return -1;
        for (int c = 0; c < 3; c++) d += double(a[r * 4 + c]) * b[r * 4 + c];
        tr += d / std::sqrt(la * lb);                                      // trace of B A^T
    }
    return std::acos(std::clamp((tr - 1.0) / 2.0, -1.0, 1.0)) * 180.0 / 3.14159265358979;
}
// The 3x3 part of a matrix (rows 4 floats apart) turned on from `b` by half the turn
// from `a` to `b`, keeping b's axis lengths: out = (B A^T)^(1/2) B. Left as it is
// when either is degenerate or the turn is over 170 degrees (its way is unclear).
void half_turn_on(const float *a, const float *b, float *out) {
    double A[3][3], B[3][3], lb[3];
    for (int r = 0; r < 3; r++) {
        double la = 0; lb[r] = 0;
        for (int c = 0; c < 3; c++) { A[r][c] = a[r * 4 + c]; B[r][c] = b[r * 4 + c]; la += A[r][c] * A[r][c]; lb[r] += B[r][c] * B[r][c]; }
        la = std::sqrt(la); lb[r] = std::sqrt(lb[r]);
        if (la < 1e-9 || lb[r] < 1e-9) return;
        for (int c = 0; c < 3; c++) { A[r][c] /= la; B[r][c] /= lb[r]; }
    }
    double Q[3][3];                                                     // B A^T
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { Q[i][j] = 0; for (int k = 0; k < 3; k++) Q[i][j] += B[i][k] * A[j][k]; }
    // Its quaternion (w, x, y, z), then the half turn: normalize(q + 1).
    double w, x, y, z; const double t = Q[0][0] + Q[1][1] + Q[2][2];
    if (t > 0) { const double S = std::sqrt(t + 1.0) * 2; w = 0.25 * S; x = (Q[2][1] - Q[1][2]) / S; y = (Q[0][2] - Q[2][0]) / S; z = (Q[1][0] - Q[0][1]) / S; }
    else if (Q[0][0] > Q[1][1] && Q[0][0] > Q[2][2]) { const double S = std::sqrt(1.0 + Q[0][0] - Q[1][1] - Q[2][2]) * 2; w = (Q[2][1] - Q[1][2]) / S; x = 0.25 * S; y = (Q[0][1] + Q[1][0]) / S; z = (Q[0][2] + Q[2][0]) / S; }
    else if (Q[1][1] > Q[2][2]) { const double S = std::sqrt(1.0 + Q[1][1] - Q[0][0] - Q[2][2]) * 2; w = (Q[0][2] - Q[2][0]) / S; x = (Q[0][1] + Q[1][0]) / S; y = 0.25 * S; z = (Q[1][2] + Q[2][1]) / S; }
    else { const double S = std::sqrt(1.0 + Q[2][2] - Q[0][0] - Q[1][1]) * 2; w = (Q[1][0] - Q[0][1]) / S; x = (Q[0][2] + Q[2][0]) / S; y = (Q[1][2] + Q[2][1]) / S; z = 0.25 * S; }
    if (w < 0) { w = -w; x = -x; y = -y; z = -z; }
    if (w < std::cos(85.0 * 3.14159265358979 / 180.0)) return;        // a turn over 170 degrees
    w += 1.0; const double nq = std::sqrt(w * w + x * x + y * y + z * z); w /= nq; x /= nq; y /= nq; z /= nq;
    const double H[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                            {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                            {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) {
        double v = 0; for (int k = 0; k < 3; k++) v += H[i][k] * B[k][j];
        out[i * 4 + j] = float(v * lb[i]);
    }
}
struct NodeSnap { std::uint32_t node; std::array<std::uint8_t, kNodeHi - kNodeLo> bytes; std::uint32_t flags18, flags140; bool code = false; std::uint32_t model = 0, parent = 0; bool diff0 = false, diff_back = false, diff_fwd = true; float fwd_err = 0; };

// These two Stage 1 NPCs carry travel in their model-space bones. Shift the
// entire already-posed model uniformly, leaving limb motion and rotation alone.
void smooth_cinematic_npc_travel(psprecomp::Runtime &rt, const std::vector<NodeSnap> &nodes) {
    using Position = std::array<float, 3>;
    struct Travel { std::uint32_t model{}; unsigned v{}, samples{}; Position last{}, older{}; };
    static std::map<std::uint32_t, Travel> history;
    auto &m = rt.memory();
    const unsigned v = kernel().vcount();
    std::erase_if(history, [v](const auto &entry) { return v - entry.second.v > 2u; });
    if (g_hold_cut || g_after_cut_frame || m.load32(kBase + 0x2EE484u) != 1u) {
        history.clear();
        return;
    }
    constexpr std::uint32_t translation = 0x120;
    for (const auto actor : g_known_actors) {
        if (!m.contains(actor - 0x30u, 0x74u)) continue;
        const auto vt = m.load32(actor - 0x30u);
        if (!vt || !m.contains(vt, 0x18u) || m.load32(vt + 0x14u) != 0x089C4218u) continue;
        const auto model = m.load32(actor + 0x40u);
        if (!model || !m.contains(model, 0x30u)) continue;
        const unsigned rig = m.load32(model + 0x2Cu);
        if (rig != 31u && rig != 20u) continue; // Annette and skeleton
        Position real{}, extra{};
        unsigned count = 0;
        for (const auto &n : nodes) {
            if (n.model != model) continue;
            Position p{};
            std::memcpy(p.data(), n.bytes.data() + translation - kNodeLo, sizeof(p));
            for (unsigned i = 0; i < 3; ++i) {
                real[i] += p[i];
                extra[i] += load_f(rt, n.node + translation + 4u * i);
            }
            ++count;
        }
        if (count != rig) continue;
        for (unsigned i = 0; i < 3; ++i) {
            real[i] /= float(count);
            extra[i] /= float(count);
        }
        const auto finite = [](float x) { return std::isfinite(x); };
        if (!std::all_of(real.begin(), real.end(), finite) || !std::all_of(extra.begin(), extra.end(), finite)) continue;
        auto &h = history[actor];
        if (h.model != model || v - h.v != 2u) h = {model};
        if (h.samples >= 2) {
            Position d{};
            for (unsigned i = 0; i < 3; ++i)
                d[i] = real[i] + 0.875f * (real[i] - h.last[i]) - 0.375f * (h.last[i] - h.older[i]) - extra[i];
            for (const auto &n : nodes) {
                if (n.model != model) continue;
                for (unsigned i = 0; i < 3; ++i) {
                    const auto at = n.node + translation + 4u * i;
                    m.store32(at, std::bit_cast<std::uint32_t>(load_f(rt, at) + d[i]));
                }
            }
        }
        h.older = h.last;
        h.last = real;
        h.v = v;
        h.samples = std::min(h.samples + 1u, 2u);
    }
}

void snapshot_nodes(psprecomp::Runtime &rt, std::uint32_t model, std::vector<NodeSnap> &out) {
    auto &m = rt.memory();
    if (!m.contains(model, 0x60u)) return;
    const std::uint32_t list = m.load32(model + 0x18), n = m.load32(model + 0x2C);
    if (!list || n == 0u || n > 512u || !m.contains(list, n * 4u)) return;
    for (std::uint32_t i = 0; i < n; i++) {
        const std::uint32_t node = m.load32(list + i * 4u);
        if (!node || !m.contains(node, 0x148u)) continue;
        NodeSnap s{node, {}, m.load32(node + 0x18), m.load32(node + 0x140)};
        s.model = model;
        const std::uint32_t pi = m.load32(node + 0x3C) & 0xFFFu;     // parent's index (func_0001C258)
        s.parent = pi < n ? m.load32(list + pi * 4u) : 0u;
        m.copy_out(node + kNodeLo, std::span<std::uint8_t>(s.bytes.data(), s.bytes.size()));
        out.push_back(s);
    }
}
// ---- In-between poses that are not between ----------------------------------------
// Found 2026-12-11 (report_015 b141/b209/b211, Richter's whip, model 09532BD0): the
// whip's joints swing 35-84 degrees from one real frame to the next as it cracks or
// reverses its curl; each joint half way (the game's own blend, the short way) is a
// straight or sharply folded whip that is on neither real frame's way to the other
// (a link turned 110 + 111 degrees through the extra frame for a 141-degree turn).
// The game has no in-between for such a swing (its poses are 30 fps keys), so the
// model is held as the real frame drew it for that picture (user's choice: hold on
// fast swings; the cracks stay at 30 fps, as the original shows them).
// A model is held when some node's model-space turn, real -> extra -> next real, is
// longer than the direct one by more than kOffPath degrees. The next real pose follows
// from the two others: each node's parts are blended half way (place, quaternion at
// +0x90, scale), so B = 2E - A, and for unit quaternions B = 2(A.E)E - A; model space
// is local x parent (row vectors), the local 3x3 the quaternion's matrix transposed,
// rows scaled. Normal frames stay under ~25 degrees (Richter's whip outside its swings).
// The bone pass leaves the held model's bone matrices alone (g_held_places, matched by
// the world matrix uploaded before them). ALJIBAXC_FPS60_HOLD_OFF_PATH=0: not held.
constexpr double kOffPath = 30.0;
// A model whose extra-frame pose is no skeleton (a node not where its parent and its
// own local matrix put it: report_018, the whip at the end of an attack, part of it
// re-posed and part left, a V-shaped kink of 43 degrees / 57 units) is held as well.
// Real frames: always within rounding (259 of 259). Whip V: 26.9-43.4 degrees;
// smaller breaks (whip 6-14, Stage 1 cinematic characters 2.8-12.2, where a hold
// is a visible 30 fps step) are left.
constexpr double kBrokenTurn = 20.0, kRealSkeletonTurn = 3.0, kRealSkeletonPlace = 2.0;
std::vector<std::array<std::uint32_t, 3>> g_held_places;   // held actors' world places this extra frame (24-bit words)
std::vector<std::uint32_t> g_held_actors;
std::vector<std::uint8_t> g_held_blended;   // per held actor: 1 = blended (world matrix as the extra frame has it), 0 = held
std::vector<std::array<std::uint32_t, 3>> g_held_real_places;   // their places at the last real frame (24-bit words)
// The last real list's world matrices by place (fps60_matrix_block): a held model is
// drawn turned as there. By place, not by the matrix's position in the list (the
// extra list can draw one more or one less: report_018, a crouching attack, took
// another draw's matrix and the whip came out flat).
std::vector<std::pair<std::array<std::uint32_t, 3>, std::array<std::uint32_t, 9>>> g_real_world;
unsigned g_real_world_v = 0;
unsigned g_held_models = 0, g_held_bone_blocks = 0;
bool g_hold_all_bones = false;                             // this extra frame's bone pass is stopped (snake_stopped)
bool g_hold_bones = false;                                 // the bone matrices after the last world matrix are a held model's
// Local matrix (rows of 4, place in row 3) from a node's parts (+0x80 place, +0x90
// quaternion x y z w, +0xA0 scale).
void node_local(const float *parts, float out[16]) {
    float x = parts[4], y = parts[5], z = parts[6], w = parts[7];
    const float n = std::sqrt(x * x + y * y + z * z + w * w);
    if (n > 1e-12f) { x /= n; y /= n; z /= n; w /= n; }
    const float R[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                           {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                           {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int r = 0; r < 3; r++) {
        for (int c = 0; c < 3; c++) out[r * 4 + c] = R[c][r] * parts[8 + r];
        out[r * 4 + 3] = 0.0f;
    }
    out[12] = parts[0]; out[13] = parts[1]; out[14] = parts[2]; out[15] = 1.0f;
}
void mat_mul(const float *a, const float *b, float *out) {
    for (int r = 0; r < 4; r++)
        for (int c = 0; c < 4; c++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a[r * 4 + k] * b[k * 4 + c];
            out[r * 4 + c] = s;
        }
}
// ---- WHIP_BLEND: a real in-between for a swing, not a hold --------------------------
// The joint-by-joint half way pose of a fast swing is off the path (see above); the
// model's own orientations (model space) blended half way between the real pose and
// the next real one (2E - A, exact for the re-posed nodes: 555 of 603 whip frames
// within 1 degree) are not: each node's orientation is the short-way half of the two
// real ones, its place follows down the chain (local place half way, rotated by the
// parent's blended orientation), so the pose is a skeleton by construction.
// Written as the node's model matrix (+0xF0), local matrix (+0xB0) and parts (+0x80
// place, +0x90 quaternion, +0xA0 scale). ALJIBAXC_FPS60_WHIP_BLEND=0: hold instead.
void rows_to_quat(const double R[3][3], double q[4]) {
    double S[3][3];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) S[i][j] = R[j][i];
    const double t = S[0][0] + S[1][1] + S[2][2];
    if (t > 0) {
        const double k = std::sqrt(t + 1) * 2;
        q[0] = (S[2][1] - S[1][2]) / k; q[1] = (S[0][2] - S[2][0]) / k; q[2] = (S[1][0] - S[0][1]) / k; q[3] = k / 4;
    } else {
        int i = 0;
        if (S[1][1] > S[0][0]) i = 1;
        if (S[2][2] > S[i][i]) i = 2;
        const int j = (i + 1) % 3, k2 = (i + 2) % 3;
        const double k = std::sqrt(1 + S[i][i] - S[j][j] - S[k2][k2]) * 2;
        q[i] = k / 4; q[j] = (S[j][i] + S[i][j]) / k; q[k2] = (S[k2][i] + S[i][k2]) / k; q[3] = (S[k2][j] - S[j][k2]) / k;
    }
    const double n = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    for (int i = 0; i < 4; i++) q[i] /= n;
}
void quat_to_rows(const double q[4], double R[3][3]) {
    const double x = q[0], y = q[1], z = q[2], w = q[3];
    const double S[3][3] = {{1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
                            {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
                            {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)}};
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) R[i][j] = S[j][i];
}
void slerp_quat(const double a[4], const double *b0, double t, double out[4]) {
    double b[4]; double d = 0;
    for (int i = 0; i < 4; i++) d += a[i] * b0[i];
    const double sg = d < 0 ? -1.0 : 1.0; d *= sg;
    for (int i = 0; i < 4; i++) b[i] = sg * b0[i];
    double ka, kb;
    if (d > 0.9995) { ka = 1 - t; kb = t; }
    else { const double th = std::acos(std::min(1.0, d)), sn = std::sin(th); ka = std::sin((1 - t) * th) / sn; kb = std::sin(t * th) / sn; }
    double n = 0;
    for (int i = 0; i < 4; i++) { out[i] = ka * a[i] + kb * b[i]; n += out[i] * out[i]; }
    n = std::sqrt(n); for (int i = 0; i < 4; i++) out[i] /= n;
}
bool inverse3(const double m[3][3], double o[3][3]) {
    const double c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1], c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2], c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
    const double det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
    if (!(std::fabs(det) > 1e-12)) return false;
    o[0][0] = c00 / det; o[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) / det; o[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) / det;
    o[1][0] = c01 / det; o[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) / det; o[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) / det;
    o[2][0] = c02 / det; o[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) / det; o[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) / det;
    return true;
}
struct BlendIn { std::uint32_t node, parent; std::array<float, 16> a, b; float pa[3], pb[3]; };   // model matrices real/next, local places real/next
// wa, wb, we: the world matrix's 3x3 (rows) at the real frame, the next one and the extra frame;
// the blend is of the nodes' world orientations (node x world), not their model-space ones:
// the hand the whip hangs from turns 69 degrees in the same swing.
void mul3(const double a[3][3], const double b[3][3], double o[3][3]) {
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) o[i][j] = a[i][0] * b[0][j] + a[i][1] * b[1][j] + a[i][2] * b[2][j];
}
bool blend_model(psprecomp::Runtime &rt, const std::vector<BlendIn> &in, const double wa[3][3], const double wb[3][3], const double we[3][3]) {
    struct Out { double M[3][3], pos[3]; };
    std::unordered_map<std::uint32_t, Out> mid;
    struct W { std::uint32_t node; double M[3][3], pos[3], L[3][3], lpos[3]; };
    std::vector<W> w;
    for (const BlendIn &n : in) {
        double ra[3][3], rb[3][3], sa[3], sb[3], qa[4], qb[4], qm[4], rm[3][3];
        for (int r = 0; r < 3; r++) {
            sa[r] = std::sqrt(double(n.a[r * 4]) * n.a[r * 4] + double(n.a[r * 4 + 1]) * n.a[r * 4 + 1] + double(n.a[r * 4 + 2]) * n.a[r * 4 + 2]);
            sb[r] = std::sqrt(double(n.b[r * 4]) * n.b[r * 4] + double(n.b[r * 4 + 1]) * n.b[r * 4 + 1] + double(n.b[r * 4 + 2]) * n.b[r * 4 + 2]);
            if (!(sa[r] > 1e-6) || !(sb[r] > 1e-6)) return false;
            for (int c = 0; c < 3; c++) { ra[r][c] = n.a[r * 4 + c] / sa[r]; rb[r][c] = n.b[r * 4 + c] / sb[r]; }
        }
        {
            double ta[3][3], tb[3][3], tm[3][3], wet[3][3];
            mul3(ra, wa, ta); mul3(rb, wb, tb);
            rows_to_quat(ta, qa); rows_to_quat(tb, qb);
            slerp_quat(qa, qb, 0.5, qm);
            quat_to_rows(qm, tm);
            for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) wet[i][j] = we[j][i];
            mul3(tm, wet, rm);
        }
        Out o;
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) o.M[r][c] = rm[r][c] * (sa[r] + sb[r]) / 2;
        W x{}; x.node = n.node;
        const auto pit = mid.find(n.parent);
        double lp[3];
        for (int k = 0; k < 3; k++) lp[k] = (double(n.pa[k]) + n.pb[k]) / 2;
        if (pit != mid.end()) {
            const Out &p = pit->second;
            for (int c = 0; c < 3; c++) o.pos[c] = p.pos[c] + lp[0] * p.M[0][c] + lp[1] * p.M[1][c] + lp[2] * p.M[2][c];
            double pi[3][3];
            if (!inverse3(p.M, pi)) return false;
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) x.L[r][c] = o.M[r][0] * pi[0][c] + o.M[r][1] * pi[1][c] + o.M[r][2] * pi[2][c];
            for (int k = 0; k < 3; k++) x.lpos[k] = lp[k];
        } else {
            for (int k = 0; k < 3; k++) o.pos[k] = (double(n.a[12 + k]) + n.b[12 + k]) / 2;
            for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) x.L[r][c] = o.M[r][c];
            for (int k = 0; k < 3; k++) x.lpos[k] = o.pos[k];
        }
        mid[n.node] = o;
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) x.M[r][c] = o.M[r][c];
        for (int k = 0; k < 3; k++) x.pos[k] = o.pos[k];
        w.push_back(x);
    }
    for (const W &x : w) {
        const std::uint32_t at = x.node;
        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) {
            jstore_f(rt, at + 0xF0 + std::uint32_t(r * 16 + c * 4), float(x.M[r][c]));
            jstore_f(rt, at + 0xB0 + std::uint32_t(r * 16 + c * 4), float(x.L[r][c]));
        }
        for (int k = 0; k < 3; k++) {
            jstore_f(rt, at + 0xF0 + 48 + std::uint32_t(k * 4), float(x.pos[k]));
            jstore_f(rt, at + 0xB0 + 48 + std::uint32_t(k * 4), float(x.lpos[k]));
            jstore_f(rt, at + 0x80 + std::uint32_t(k * 4), float(x.lpos[k]));
        }
        double sc[3], rr[3][3], q[4];
        for (int r = 0; r < 3; r++) {
            sc[r] = std::sqrt(x.L[r][0] * x.L[r][0] + x.L[r][1] * x.L[r][1] + x.L[r][2] * x.L[r][2]);
            for (int c = 0; c < 3; c++) rr[r][c] = sc[r] > 1e-9 ? x.L[r][c] / sc[r] : (r == c ? 1.0 : 0.0);
        }
        rows_to_quat(rr, q);
        for (int k = 0; k < 4; k++) jstore_f(rt, at + 0x90 + std::uint32_t(k * 4), float(q[k]));
        for (int k = 0; k < 3; k++) jstore_f(rt, at + 0xA0 + std::uint32_t(k * 4), float(sc[k]));
    }
    return true;
}
// Blends are made once the attached actors' world matrices are final (the chain's end).
struct BlendJob { std::uint32_t model; std::size_t first_actor, actors; std::vector<BlendIn> in; std::vector<std::pair<std::uint32_t, std::array<std::uint8_t, kNodeHi - kNodeLo>>> keep; bool late = false; };
std::vector<BlendJob> g_blend_jobs;
void run_blend_jobs(psprecomp::Runtime &rt) {
    auto &m = rt.memory();
    const auto f24 = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return double(r); };
    const unsigned v = kernel().vcount();
    for (const BlendJob &job : g_blend_jobs) {
        if (job.late) {   // the late model: its two real poses, in the world orientation it has now
            bool lok = job.actors == 1u && job.first_actor < g_held_actors.size();
            double re[3][3];
            if (lok) {
                const std::uint32_t a = g_held_actors[job.first_actor];
                for (int r = 0; r < 3 && lok; r++) {
                    double ne = 0;
                    for (int c = 0; c < 3; c++) { re[r][c] = double(load_f(rt, a + 0x60 + std::uint32_t(r * 16 + c * 4))); ne += re[r][c] * re[r][c]; }
                    ne = std::sqrt(ne);
                    if (!(ne > 1e-6)) lok = false; else for (int c = 0; c < 3; c++) re[r][c] /= ne;
                }
            }
            if (lok) lok = blend_model(rt, job.in, re, re, re);
            if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u model %08X late: %s\n", v, job.model, lok ? "nodes blended between the two real poses, joint by joint" : "blend failed: the latest real pose");
            if (!lok)
                for (const auto &k : job.keep)
                    for (std::uint32_t o = 0; o < std::uint32_t(k.second.size()); o += 4) { std::uint32_t w; std::memcpy(&w, k.second.data() + o, 4); jstore32(m, k.first + kNodeLo + o, w); }
            continue;
        }
        bool ok = job.actors == 1u && job.first_actor < g_held_real_places.size() && v - g_real_world_v <= 4u;
        double wa[3][3], wb[3][3], we[3][3];
        const char *why = "";
        if (ok) {
            const auto &rp = g_held_real_places[job.first_actor];
            const std::array<std::uint32_t, 9> *rot = nullptr; unsigned found = 0;
            for (const auto &w : g_real_world) if (w.first == rp) { if (!found) rot = &w.second; ++found; }
            if (found != 1) { ok = false; why = found ? "several real world matrices at the real place" : "no real world matrix at the real place"; }
            else {
                const std::uint32_t a = g_held_actors[job.first_actor];
                double qa[4], qe[4], qb[4], ra[3][3], re[3][3], rb[3][3];
                for (int r = 0; r < 3; r++) {
                    double na = 0, ne = 0;
                    for (int c = 0; c < 3; c++) { ra[r][c] = f24((*rot)[std::size_t(r * 3 + c)]); re[r][c] = double(load_f(rt, a + 0x60 + std::uint32_t(r * 16 + c * 4))); na += ra[r][c] * ra[r][c]; ne += re[r][c] * re[r][c]; }
                    na = std::sqrt(na); ne = std::sqrt(ne);
                    if (!(na > 1e-6) || !(ne > 1e-6)) { ok = false; why = "world matrix has no scale"; break; }
                    for (int c = 0; c < 3; c++) { ra[r][c] /= na; re[r][c] /= ne; }
                }
                if (ok) {
                    rows_to_quat(ra, qa); rows_to_quat(re, qe);
                    slerp_quat(qa, qe, 2.0, qb);   // the hand's next pose: its half way pose is the extra frame's
                    quat_to_rows(qb, rb);
                    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) { wa[i][j] = ra[i][j]; wb[i][j] = rb[i][j]; we[i][j] = re[i][j]; }
                    ok = blend_model(rt, job.in, wa, wb, we);
                    if (!ok) why = "singular matrix";
                }
            }
        }
        if (ok) { if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u model %08X blended in world orientation\n", v, job.model); continue; }
        // Fall back to the hold: nodes as the real frame had them, world matrix turned back.
        for (const auto &k : job.keep)
            for (std::uint32_t o = 0; o < std::uint32_t(k.second.size()); o += 4) { std::uint32_t w; std::memcpy(&w, k.second.data() + o, 4); jstore32(m, k.first + kNodeLo + o, w); }
        for (std::size_t j = 0; j < job.actors; j++) if (job.first_actor + j < g_held_blended.size()) g_held_blended[job.first_actor + j] = 0;
        if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u model %08X blend not possible (%s): held\n", v, job.model, why);
    }
    g_blend_jobs.clear();
}
// The next real frame's nodes (the motion evaluated at time + step), for the models whose
// half-step pose looked doubtful (probe_next_poses); node -> bytes as NodeSnap's.
std::unordered_map<std::uint32_t, std::array<std::uint8_t, kNodeHi - kNodeLo>> g_probe_next;
// How far a node's pose at the half step (e, in memory) is from the extrapolation of the two
// real frames before it (local rotation, degrees); 0 when there is no steady history or it is
// within 25 degrees and one step. `step` gets the last real step's angle.
double history_dev(const NodeSnap &n, const float *e, double &step) {
    const auto real = g_node_real.find(n.node);
    const unsigned vnow = kernel().vcount();
    if (real == g_node_real.end() || real->second.model != n.model || real->second.prev_v == 0u || real->second.v - real->second.prev_v > 4u || vnow - real->second.v > 4u) return 0.0;
    float a[48], o[48];
    std::memcpy(a, n.bytes.data(), sizeof a);
    std::memcpy(o, real->second.prev.data(), sizeof o);
    double so = 0;
    for (int k = 4; k < 8; k++) so += double(o[k]) * a[k];
    const double sg = so < 0 ? -1.0 : 1.0;
    double ex[4], ne = 0, de = 0, dstep = 0;
    for (int k = 0; k < 4; k++) { ex[k] = a[4 + k] + 0.5 * (a[4 + k] - sg * o[4 + k]); ne += ex[k] * ex[k]; }
    ne = std::sqrt(ne);
    if (!(ne > 0.0)) return 0.0;
    for (int k = 0; k < 4; k++) { de += (ex[k] / ne) * e[4 + k]; dstep += double(a[4 + k]) * sg * o[4 + k]; }
    const double dev = 2.0 * std::acos(std::min(1.0, std::fabs(de))) * 57.29578;
    step = 2.0 * std::acos(std::min(1.0, std::fabs(dstep))) * 57.29578;
    return dev > std::max(25.0, step) ? dev : 0.0;
}
// The model's motion ended at the last real frame: the half step leaves every node where
// that frame had it, while the frame before it did not. Its bones must then stay as the
// extra list has them: the bone pass would carry the last real step on, past where the
// motion stops (the Stage 3 spear soldier's head left its neck for a frame at the end of
// a lunge, report_007 b272).
bool motion_stopped(psprecomp::Runtime &rt, std::uint32_t model, const std::vector<NodeSnap> &snaps) {
    const unsigned vnow = kernel().vcount();
    bool moved_before = false;
    unsigned nodes = 0;
    for (const NodeSnap &n : snaps) {
        if (n.model != model) continue;
        const auto real = g_node_real.find(n.node);
        if (n.code || real == g_node_real.end() || real->second.model != model || real->second.prev_v == 0u || real->second.v - real->second.prev_v > 4u || vnow - real->second.v > 4u) return false;
        float a[12], o[12];                                    // local place, quaternion, scale
        std::memcpy(a, real->second.bytes.data(), sizeof a);
        std::memcpy(o, real->second.prev.data(), sizeof o);
        for (unsigned k = 0; k < 11; k++) {
            if (k == 3u) continue;                             // the place's and scale's fourth words are unused (NaN)
            const float e = load_f(rt, n.node + kNodeLo + k * 4u), tol = 1e-4f * std::max(1.0f, std::fabs(a[k]));
            if (!(std::fabs(e - a[k]) <= tol)) return false;
            if (std::fabs(a[k] - o[k]) > tol) moved_before = true;
        }
        ++nodes;
    }
    return nodes != 0u && moved_before;
}
// The spear soldier (any model with its skeleton: 19 nodes, 13 motions) is drawn one
// real frame late: the real list shows the pose of the real frame before, the extra
// list the middle of that and the latest. The game's own tick-2 pose of it is uneven
// where a motion starts or changes speed (the step and a crossfade change in the first
// tick of the real frame after the extra frame; report_012), and nothing in tick 2 tells
// it. The cost is a frame (33 ms) of lag in its animation, not its place. Done by the
// bone pass (fps60_bone_block) for the bones after a world matrix at one of its places.
// Off by default (2026-12-17, report_028/029): the bone pass blends each bone on its
// own, so in a fast spear twirl (the deflect) the spear left the hand and the body broke.
// Without it the thrusts' uneven tick-2 pose shows again. ALJIBAXC_FPS60_SPEAR_LATE=1: on.
bool late_model(psprecomp::Runtime &rt, std::uint32_t model) {
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_SPEAR_LATE"); return e && std::string(e) == "1"; }() && !tick_anim_on();
    auto &m = rt.memory();
    return on && model && m.contains(model, 0x60u) && m.load32(model + 0x2C) == 19u && m.load32(model + 0x3C) == 13u;
}
bool late_model_or_piece(std::uint32_t model);
// An actor of that kind, or attached to one (its hand piece, the spear: they are drawn
// with a world matrix of their own that follows the soldier's hand, so they are late too).
struct LateActor {
    std::array<std::uint32_t, 3> place;   // world place words
    std::uint32_t actor = 0;
    float root[3]{};                      // the soldier's place (0 for the soldier: its place is not delayed)
    bool child = false;
    std::uint32_t root_actor = 0;
};
std::vector<LateActor> g_late_real, g_late_extra;
std::vector<std::uint32_t> g_late_models;                                // their models
bool g_late_hold = false;                                               // the extra frame shows the real frame's pose (the animation cut: no pose between)
std::unordered_map<std::uint32_t, bool> g_late_pop;                     // soldier -> its pose cut this real frame
bool g_late_bones = false;                                              // the bones after the last world matrix are a late model's
const LateActor *g_late_world = nullptr;                                // the late actor whose world matrix came last
struct LateHist { float prev[12]{}, cur[12]{}, rp_prev[3]{}, rp_cur[3]{}; unsigned prev_v = 0, cur_v = 0; };
std::unordered_map<std::uint32_t, LateHist> g_late_hist;
void note_late_places(psprecomp::Runtime &rt, std::vector<LateActor> &out, bool real) {
    out.clear();
    if (real) g_late_models.clear();
    auto &m = rt.memory();
    std::unordered_map<std::uint32_t, std::uint32_t> root_of;
    for (const std::uint32_t a : g_known_actors)
        if (m.contains(a, 0x240u) && late_model(rt, m.load32(a + 0x40))) root_of[a] = a;
    for (int pass = 0; pass < 3; pass++)
        for (const std::uint32_t a : g_known_actors) {
            if (!m.contains(a, 0x240u) || root_of.count(a)) continue;
            const std::uint32_t flags = m.load32(a + 0x130), parent = m.load32(a + 0x48);
            if ((flags & 1u) == 0u || (flags & 0x40u) || parent == 0u) continue;
            const auto it = root_of.find(parent);
            if (it != root_of.end()) root_of[a] = it->second;
        }
    if (real) {
        g_late_pop.clear();
        const unsigned vnow = kernel().vcount();
        for (const auto &r : root_of) {
            if (r.first != r.second) continue;
            std::vector<NodeSnap> ns;
            snapshot_nodes(rt, m.load32(r.first + 0x40), ns);
            unsigned all = 0, turned = 0;
            for (const NodeSnap &n : ns) {
                const auto nr = g_node_real.find(n.node);
                if (nr == g_node_real.end() || nr->second.model != n.model || nr->second.prev_v == 0u || nr->second.v != vnow || nr->second.v - nr->second.prev_v > 4u) continue;
                float cur[16], prev[16];
                std::memcpy(cur, nr->second.bytes.data() + 0x70, sizeof cur); std::memcpy(prev, nr->second.prev.data() + 0x70, sizeof prev);
                const double t = turn_angle(prev, cur);
                ++all; if (t > 50.0) ++turned;
            }
            const bool pop = all >= 8u && turned * 2u >= all;
            g_late_pop[r.first] = pop;
            if (pop) if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u late actor %08X: the pose was cut (%u of %u nodes turned over 50 deg): no pose between in the extra frame\n", vnow, r.first, turned, all);
        }
    }
    for (const std::uint32_t a : g_known_actors) {
        const auto it = root_of.find(a);
        if (it == root_of.end()) continue;
        LateActor l;
        l.actor = a; l.child = it->second != a; l.root_actor = it->second;
        for (int k = 0; k < 3; k++) {
            l.place[std::size_t(k)] = (std::bit_cast<std::uint32_t>(load_f(rt, a + 0x90 + std::uint32_t(k) * 4)) >> 8) & 0xFFFFFFu;
            l.root[k] = load_f(rt, it->second + 0x90 + std::uint32_t(k) * 4);
        }
        out.push_back(l);
        if (real) { const std::uint32_t md = m.load32(a + 0x40); if (std::find(g_late_models.begin(), g_late_models.end(), md) == g_late_models.end()) g_late_models.push_back(md); }
    }
}
bool late_model_or_piece(std::uint32_t model) { return std::find(g_late_models.begin(), g_late_models.end(), model) != g_late_models.end(); }
// The late model's extra pose: its nodes blended in local space (joints stay joined) between
// the real frame before and the latest (g_node_real), see run_blend_jobs. False: the bone
// pass's own middle is used (no steady history, a pose cut, not one actor).
bool late_blend_job(psprecomp::Runtime &rt, std::uint32_t model, const std::vector<NodeSnap> &snaps) {
    // Off by default: report_019 (PC) showed the soldier collapsed in every extra frame with this on. =1: on (trial).
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_SPEAR_LOCAL"); return e && std::string(e) == "1"; }();
    if (!on) return false;
    auto &m = rt.memory();
    const unsigned vnow = kernel().vcount();
    std::vector<std::uint32_t> actors;
    for (const std::uint32_t a : g_known_actors) if (m.contains(a, 0x240u) && m.load32(a + 0x40) == model) actors.push_back(a);
    if (actors.size() != 1u) return false;
    const auto pp = g_late_pop.find(actors[0]);
    if (pp != g_late_pop.end() && pp->second) return false;
    BlendJob job{model, g_held_actors.size(), 1u, {}, {}};
    for (const NodeSnap &n : snaps) {
        if (n.model != model) continue;
        const auto nr = g_node_real.find(n.node);
        if (nr == g_node_real.end() || nr->second.model != model || nr->second.prev_v == 0u || nr->second.v - nr->second.prev_v > 4u || vnow - nr->second.v > 4u) return false;
        BlendIn in{n.node, n.parent, {}, {}, {}, {}};
        std::memcpy(in.a.data(), nr->second.prev.data() + 0x70, sizeof(float) * 16);
        std::memcpy(in.b.data(), nr->second.bytes.data() + 0x70, sizeof(float) * 16);
        float pa[3], pb[3];
        std::memcpy(pa, nr->second.prev.data(), sizeof pa); std::memcpy(pb, nr->second.bytes.data(), sizeof pb);
        for (int k = 0; k < 3; k++) { in.pa[k] = pa[k]; in.pb[k] = pb[k]; }
        job.in.push_back(in);
        job.keep.emplace_back(n.node, n.bytes);
    }
    if (job.in.empty()) return false;
    job.late = true;
    g_held_actors.push_back(actors[0]);
    g_held_real_places.push_back({0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu});
    g_held_blended.push_back(1);
    g_blend_jobs.push_back(std::move(job));
    return true;
}
// The middle of two bone matrices (12 words: a 3x3 by rows, then the place). The turn is
// halved (a quaternion mid-point), what is not a turn (scale) and the place averaged.
void mid_bone(const float *A, const float *B, float *M) {
    const auto rot = [](const float *x, float r[9]) {   // Gram-Schmidt on the rows
        float a[3] = {x[0], x[1], x[2]}, b[3] = {x[3], x[4], x[5]};
        const auto norm = [](float v[3]) { const float l = std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); if (l > 1e-12f) for (int i = 0; i < 3; i++) v[i] /= l; };
        norm(a);
        const float d = b[0] * a[0] + b[1] * a[1] + b[2] * a[2];
        for (int i = 0; i < 3; i++) b[i] -= d * a[i];
        norm(b);
        const float c[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        for (int i = 0; i < 3; i++) { r[i] = a[i]; r[3 + i] = b[i]; r[6 + i] = c[i]; }
    };
    const auto quat = [](const float r[9], float q[4]) {   // rows as the matrix's rows
        const float t = r[0] + r[4] + r[8];
        if (t > 0) { const float s = std::sqrt(t + 1.0f) * 2; q[3] = 0.25f * s; q[0] = (r[7] - r[5]) / s; q[1] = (r[2] - r[6]) / s; q[2] = (r[3] - r[1]) / s; }
        else if (r[0] > r[4] && r[0] > r[8]) { const float s = std::sqrt(1.0f + r[0] - r[4] - r[8]) * 2; q[3] = (r[7] - r[5]) / s; q[0] = 0.25f * s; q[1] = (r[1] + r[3]) / s; q[2] = (r[2] + r[6]) / s; }
        else if (r[4] > r[8]) { const float s = std::sqrt(1.0f + r[4] - r[0] - r[8]) * 2; q[3] = (r[2] - r[6]) / s; q[0] = (r[1] + r[3]) / s; q[1] = 0.25f * s; q[2] = (r[5] + r[7]) / s; }
        else { const float s = std::sqrt(1.0f + r[8] - r[0] - r[4]) * 2; q[3] = (r[3] - r[1]) / s; q[0] = (r[2] + r[6]) / s; q[1] = (r[5] + r[7]) / s; q[2] = 0.25f * s; }
    };
    float ra[9], rb[9];
    rot(A, ra); rot(B, rb);
    float qa[4], qb[4];
    quat(ra, qa); quat(rb, qb);
    float dq = qa[0] * qb[0] + qa[1] * qb[1] + qa[2] * qb[2] + qa[3] * qb[3];
    float q[4];
    for (int i = 0; i < 4; i++) q[i] = qa[i] + (dq < 0 ? -qb[i] : qb[i]);
    const float ql = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    if (ql < 1e-6f) { for (int i = 0; i < 12; i++) M[i] = 0.5f * (A[i] + B[i]); return; }
    for (float &x : q) x /= ql;
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float rm[9] = {1 - 2 * (y * y + z * z), 2 * (x * y + z * w), 2 * (x * z - y * w),
                         2 * (x * y - z * w), 1 - 2 * (x * x + z * z), 2 * (y * z + x * w),
                         2 * (x * z + y * w), 2 * (y * z - x * w), 1 - 2 * (x * x + y * y)};
    // rm is the column form; the rows of a row-wise matrix are its transpose.
    float rr[9];
    for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) rr[i * 3 + j] = rm[j * 3 + i];
    // T = M R^T for each end (the part that is not a turn), averaged, put back on the middle turn.
    float T[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            float ta = 0, tb = 0;
            for (int k = 0; k < 3; k++) { ta += A[i * 3 + k] * ra[j * 3 + k]; tb += B[i * 3 + k] * rb[j * 3 + k]; }
            T[i * 3 + j] = 0.5f * (ta + tb);
        }
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) {
            float s = 0;
            for (int k = 0; k < 3; k++) s += T[i * 3 + k] * rr[k * 3 + j];
            M[i * 3 + j] = s;
        }
    for (int i = 9; i < 12; i++) M[i] = 0.5f * (A[i] + B[i]);
}

// Richter's Item Crash (kOwnerFar): the flame is drawn from the matrix of his hand's node (node 11 of
// the 20 of his model) as it is when the extra frame is drawn. The half step turns that hand by up to
// 70 degrees, and the flame, whose particles stay where the real frame had them, was swung round with
// it (the one half step that turns it by 69 degrees): a straight line between two curved real frames (report_000 b251, report_001 b259 of 2026-12-19).
// That one node goes back to the real frame's values (after the bone pass: the body is still posed at
// the half step, only the flame stays with the real frame's hand). ALJIBAXC_FPS60_CRASH_HAND=0: not.
std::vector<std::array<float, 3>> g_burst_held;      // where this extra frame's held burst particles are (HIT_BURST)
bool g_item_crash_frame = false;
unsigned g_item_crash_records = 0;   // flame records of this pass that follow the whip (a crash has 100 and more)
constexpr unsigned kCrashHandNode = 11, kRichterNodes = 20;
constexpr double kCrashHandTurn = 60.0;   // degrees the half step must turn the hand by (the crash's 69-degree step; 52 and less look right)
void item_crash_hand(psprecomp::Runtime &rt, const std::vector<NodeSnap> &snaps) {
    static const bool on = fix_on("ALJIBAXC_FPS60_CRASH_HAND");
    if (!on || !g_item_crash_frame) return;
    auto &m = rt.memory();
    const std::uint32_t pl = player00_object(rt);
    if (!pl || !m.contains(pl, 0x240u)) return;
    const std::uint32_t model = m.load32(pl + 0x30u + 0x40u);   // his animated actor is at +0x30
    unsigned k = 0, total = 0;
    for (const NodeSnap &n : snaps) if (n.model == model && !n.code) ++total;
    if (total != kRichterNodes) return;
    for (const NodeSnap &n : snaps) {
        if (n.model != model || n.code || k++ != kCrashHandNode) continue;
        float a[48], e[48];
        std::memcpy(a, n.bytes.data(), sizeof a);
        for (unsigned q = 0; q < 48; q++) e[q] = load_f(rt, n.node + kNodeLo + q * 4u);
        if (turn_angle(a + 0x70 / 4, e + 0x70 / 4) <= kCrashHandTurn) return;
        for (std::uint32_t o = 0; o < std::uint32_t(n.bytes.size()); o += 4) { std::uint32_t w; std::memcpy(&w, n.bytes.data() + o, 4); jstore32(m, n.node + kNodeLo + o, w); }
        scenes::acted(scenes::kOwnerFar, kernel().vcount());
        return;
    }
}

// Holds (as the real frame drew them) the re-posed models whose in-between pose is off
// the path; returns how many. `snaps` hold the real frame's nodes (tick 2 left them so).
unsigned hold_off_path_models(psprecomp::Runtime &rt, const std::vector<NodeSnap> &snaps) {
    static const bool on = fix_on("ALJIBAXC_FPS60_HOLD_OFF_PATH");
    g_held_actors.clear(); g_held_real_places.clear(); g_held_blended.clear(); g_blend_jobs.clear();
    if (!on) return 0;
    static const bool blend_on = fix_on("ALJIBAXC_FPS60_WHIP_BLEND");
    static const bool hist_on = fix_on("ALJIBAXC_FPS60_HOLD_HISTORY");
    auto &m = rt.memory();
    std::vector<std::uint32_t> models;
    for (const NodeSnap &n : snaps) if (!n.code && std::find(models.begin(), models.end(), n.model) == models.end()) models.push_back(n.model);
    unsigned held = 0;
    for (const std::uint32_t model : models) {
        if (late_model(rt, model)) { if (late_blend_job(rt, model, snaps)) ++held; continue; }   // drawn late: nodes blended, or the bone pass's middle
        if (late_model_or_piece(model)) continue;
        std::unordered_map<std::uint32_t, std::array<float, 16>> next;   // node -> next real frame's model matrix
        std::unordered_map<std::uint32_t, std::array<float, 16>> extra, real;   // node -> the extra / real frame's model matrix
        double worst = 0, broken = 0, broken_place = 0, real_broken = 0, hist_worst = 0, hist_step = 0; unsigned worst_i = 0, broken_i = 0, hist_i = 0, i = 0;
        bool usable = true;
        std::vector<BlendIn> bin;
        for (const NodeSnap &n : snaps) {
            if (n.model != model) continue;
            float a[48], e[48];
            std::memcpy(a, n.bytes.data(), sizeof a);
            for (unsigned k = 0; k < 48; k++) e[k] = load_f(rt, n.node + kNodeLo + k * 4u);
            float b[12];
            for (int k = 0; k < 3; k++) { b[k] = 2 * e[k] - a[k]; b[8 + k] = 2 * e[8 + k] - a[8 + k]; }
            float d = 0;
            for (int k = 4; k < 8; k++) d += a[k] * e[k];
            for (int k = 4; k < 8; k++) b[k] = 2 * d * e[k] - a[k];
            float lb[16], mb[16];
            node_local(b, lb);
            auto parent = next.find(n.parent);
            if (parent != next.end()) mat_mul(lb, parent->second.data(), mb);
            else {
                // A root: its model matrix is its local one (checked on the real frame).
                float la[16]; node_local(a, la);
                float err = 0;
                for (int k = 0; k < 16; k++) err = std::max(err, std::fabs(la[k] - a[0x70 / 4 + k]));
                if (!(err < 1e-2f)) { usable = false; break; }
                std::memcpy(mb, lb, sizeof mb);
            }
            std::array<float, 16> keep; std::memcpy(keep.data(), mb, sizeof mb); next[n.node] = keep;
            {
                BlendIn bi{}; bi.node = n.node; bi.parent = n.parent;
                std::memcpy(bi.a.data(), a + 0x70 / 4, sizeof mb); bi.b = keep;
                for (int k = 0; k < 3; k++) { bi.pa[k] = a[k]; bi.pb[k] = b[k]; }
                bin.push_back(bi);
            }
            {
                // Both poses skeletons? model = local x parent's model, as the game's
                // bone update leaves them (all nodes: report_018's kink was between a
                // re-posed node and one taken for code-posed).
                auto off = [](const float *local, const float *parent, const float *model, double &place) {
                    float want[16];
                    mat_mul(local, parent, want);
                    place = std::sqrt(double(want[12] - model[12]) * (want[12] - model[12]) + double(want[13] - model[13]) * (want[13] - model[13]) +
                                      double(want[14] - model[14]) * (want[14] - model[14]));
                    return turn_angle(want, model);
                };
                std::array<float, 16> got, was;
                std::memcpy(got.data(), e + 0x70 / 4, sizeof(float) * 16); extra[n.node] = got;
                std::memcpy(was.data(), a + 0x70 / 4, sizeof(float) * 16); real[n.node] = was;
                const auto pe = extra.find(n.parent), pa = real.find(n.parent);
                if (pe != extra.end() && pa != real.end()) {
                    double d = 0, dr = 0;
                    const double t = off(e + 0x30 / 4, pe->second.data(), got.data(), d), tr = off(a + 0x30 / 4, pa->second.data(), was.data(), dr);
                    real_broken = std::max({real_broken, tr / kRealSkeletonTurn, dr / kRealSkeletonPlace});
                    if (t > broken || d > broken_place) { broken = std::max(broken, t); broken_place = std::max(broken_place, d); broken_i = i; }
                }
            }
            if (!n.code && hist_on) {
                double hstep = 0;
                const double dev = history_dev(n, e, hstep);
                if (dev > 0.0) {
                    // Candidate: the pose the motion gave at the half step is far from the last real
                    // steps' extrapolation (a limb turning back does that too). It is off the
                    // path when it is not between the real pose and the next one either, which
                    // the motion gives at time + step (probe_next_poses).
                    const auto nx = g_probe_next.find(n.node);
                    if (nx != g_probe_next.end()) {
                        float bq[48]; std::memcpy(bq, nx->second.data(), sizeof bq);
                        double dab = 0, dae = 0, deb = 0;
                        for (int k = 4; k < 8; k++) { dab += double(a[k]) * bq[k]; dae += double(a[k]) * e[k]; deb += double(e[k]) * bq[k]; }
                        const auto ang = [](double d) { return 2.0 * std::acos(std::min(1.0, std::fabs(d))) * 57.29578; };
                        const double excess = ang(dae) + ang(deb) - ang(dab);
                        if (excess > std::max(15.0, 0.5 * ang(dab)) && excess > hist_worst) { hist_worst = excess; hist_i = i; hist_step = ang(dab); }
                    }
                }
            }
            if (!n.code) {
                const float *ma = a + 0x70 / 4, *me = e + 0x70 / 4;
                const double ab = turn_angle(ma, mb), ae = turn_angle(ma, me), eb = turn_angle(me, mb);
                if (ab >= 0 && ae >= 0 && eb >= 0 && ae + eb - ab > worst) { worst = ae + eb - ab; worst_i = i; }
            }
            ++i;
        }
        if (std::FILE *const ftf = frame_trace(); ftf && usable && worst > 5.0 && worst <= kOffPath)
            std::fprintf(ftf, "v%u model %08X kept: node %u off the path by %.1f deg\n", kernel().vcount(), model, worst_i, worst);
        // Only a model the real frame draws as a skeleton (not one whose bones other code
        // moves apart: Stage 1 skeletons falling to pieces, model 09B70150).
        // (Limiting this to models drawn one step ahead missed most of the whip's V,
        // classed otherwise in those frames; the 20-degree limit keeps the Stage 1
        // cinematic characters, 2.8-15 degrees, from being held.)
        const bool ahead = std::find(g_ahead_now.begin(), g_ahead_now.end(), model) != g_ahead_now.end();
        const bool is_broken = usable && real_broken <= 1.0 && broken > kBrokenTurn;
        if (std::FILE *const ftf = frame_trace(); ftf && usable && !is_broken && real_broken <= 1.0 && broken > 3.0)
            std::fprintf(ftf, "v%u model %08X kept: node %u off its parent by %.1f deg, %.1f units%s\n", kernel().vcount(), model, broken_i, broken, broken_place, ahead ? " (ahead)" : "");
        const bool hist_bad = usable && hist_worst > 0.0 && real_broken <= 1.0;
        if (hist_bad && !(worst > kOffPath) && !is_broken)
            if (std::FILE *const ftf = frame_trace())
                std::fprintf(ftf, "v%u model %08X held: node %u half step %.1f deg off the path between the real poses (their step %.1f deg)\n", kernel().vcount(), model, hist_i, hist_worst, hist_step);
        if (!usable || (worst <= kOffPath && !is_broken && !hist_bad)) {
            // ALJIBAXC_FPS60_STOP_HOLD=0: not checked.
            static const bool stop_hold = fix_on("ALJIBAXC_FPS60_STOP_HOLD");
            if (stop_hold && motion_stopped(rt, model, snaps)) {
                // Listed as "blended": only the bone pass is stopped, the pose and the
                // world matrix stay as the extra frame has them.
                for (const std::uint32_t a : g_known_actors)
                    if (m.contains(a, 0x240u) && m.load32(a + 0x40) == model) {
                        g_held_actors.push_back(a);
                        g_held_real_places.push_back({0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu});
                        g_held_blended.push_back(1);
                    }
                if (std::FILE *const ftf = frame_trace())
                    std::fprintf(ftf, "v%u model %08X motion ended: bones not carried on\n", kernel().vcount(), model);
            }
            continue;
        }
        // A swing: its own half way pose is off the path; blend the whole model between
        // the real pose and the next one instead (not at the end of a motion: the V,
        // where the next pose cannot be derived from the half step: held).
        const bool blended = blend_on && !is_broken && !(hist_bad && !(worst > kOffPath));
        if (!blended)
        for (const NodeSnap &n : snaps)
            if (n.model == model)
                for (std::uint32_t o = 0; o < std::uint32_t(n.bytes.size()); o += 4) {
                    std::uint32_t w; std::memcpy(&w, n.bytes.data() + o, 4);
                    jstore32(m, n.node + kNodeLo + o, w);
                }
        const std::size_t first_actor = g_held_actors.size();
        for (const std::uint32_t a : g_known_actors)
            if (m.contains(a, 0x240u) && m.load32(a + 0x40) == model) {
                g_held_actors.push_back(a);
                std::array<std::uint32_t, 3> rp{0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu};
                const auto h = g_pos.find(a);
                if (h != g_pos.end())
                    for (int k = 0; k < 3; k++) rp[std::size_t(k)] = (std::bit_cast<std::uint32_t>(h->second.now[k]) >> 8) & 0xFFFFFFu;
                g_held_real_places.push_back(rp);
                g_held_blended.push_back(blended ? 1 : 0);
            }
        if (blended) {
            BlendJob job{model, first_actor, g_held_actors.size() - first_actor, bin, {}};
            for (const NodeSnap &n : snaps) if (n.model == model) job.keep.emplace_back(n.node, n.bytes);
            g_blend_jobs.push_back(std::move(job));
        }
        ++held;
        if (std::FILE *const ftf = frame_trace())
        {
            unsigned all = 0, coded = 0, d0 = 0, db = 0;
            for (const NodeSnap &n : snaps) if (n.model == model) { ++all; coded += n.code; d0 += n.diff0; db += n.diff_back; }
            std::fprintf(ftf, "v%u model %08X %s: node %u off the path by %.1f deg; node %u off its parent by %.1f deg, %.1f units [nodes %u, code %u, step0 misses %u, back misses %u%s]\n",
                         kernel().vcount(), model, blended ? "blended half way between the real frames" : "held as the real frame", worst_i, worst, broken_i, broken, broken_place, all, coded, d0, db, ahead ? ", ahead" : "");
        }
    }
    return held;
}
// The giant skeleton in its cinematic (report_040): its whirlwind's motion has a key for every
// real frame, between which its bones' turns do not follow their paths: the core, still in every
// real frame, came out 20-70 units aside in the extra one, other bones 60-70% of the way. Each
// bone's place is put half way to the next real pose, which the motion gives (g_probe_next); its
// turn is kept. ALJIBAXC_FPS60_WHIRL_BONES=0: off.
constexpr std::size_t kWhirlNodes = 48;
bool whirl_model(std::uint32_t model, const std::vector<NodeSnap> &snaps) {
    if (!scenes::on(scenes::kWhirlBones, corrections_on()) ||
        std::find(g_ahead_now.begin(), g_ahead_now.end(), model) == g_ahead_now.end()) return false;
    return std::size_t(std::count_if(snaps.begin(), snaps.end(), [&](const NodeSnap &n) { return n.model == model; })) == kWhirlNodes;
}
void whirl_bones(psprecomp::Runtime &rt, const std::vector<NodeSnap> &snaps) {
    for (const std::uint32_t model : g_ahead_now) {
        if (!whirl_model(model, snaps)) continue;
        if (std::any_of(g_blend_jobs.begin(), g_blend_jobs.end(), [&](const BlendJob &j) { return j.model == model; })) continue;
        for (const NodeSnap &n : snaps) {
            const auto nx = g_probe_next.find(n.node);
            if (n.model != model || n.code || nx == g_probe_next.end()) continue;
            float a[3], b[3];
            std::memcpy(a, n.bytes.data() + 0x120 - kNodeLo, sizeof a);
            std::memcpy(b, nx->second.data() + 0x120 - kNodeLo, sizeof b);
            for (std::uint32_t k = 0; k < 3u; k++) jstore_f(rt, n.node + 0x120u + 4u * k, 0.5f * (a[k] + b[k]));
        }
        scenes::acted(scenes::kWhirlBones, kernel().vcount());
    }
}
// The held actors' world places once their world matrices are final (after the
// attached actors are rebuilt), as the GE will get them.
void note_held_places(psprecomp::Runtime &rt) {
    g_held_places.clear();
    static const bool trace_world = std::getenv("ALJIBAXC_TRACE_WORLD") != nullptr;
    if (trace_world)
        for (const std::uint32_t a : g_held_actors) {
            std::fprintf(stderr, "[world] v%u actor %08X floats +0x50..:", kernel().vcount(), a);
            for (int k = 0; k < 24; k++) std::fprintf(stderr, " %.4g", double(load_f(rt, a + 0x50 + std::uint32_t(k) * 4)));
            std::fprintf(stderr, "\n");
        }
    for (const std::uint32_t a : g_held_actors) {
        std::array<std::uint32_t, 3> p;
        for (int k = 0; k < 3; k++) p[std::size_t(k)] = (std::bit_cast<std::uint32_t>(load_f(rt, a + 0x90 + std::uint32_t(k) * 4)) >> 8) & 0xFFFFFFu;
        g_held_places.push_back(p);
    }
}
// Diagnostics (ALJIBAXC_TRACE_NODES=file:model, model in hex): that model's nodes
// (+0x80..+0x13F as floats, one line per node) at each real frame and as each extra
// frame draws them: "v kind index node parent floats...".
void trace_model_nodes(psprecomp::Runtime &rt, char kind) {
    static std::uint32_t model = 0;
    static std::FILE *f = [] {
        const char *e = std::getenv("ALJIBAXC_TRACE_NODES");
        if (!e) return static_cast<std::FILE *>(nullptr);
        const std::string s = e;
        const auto colon = s.rfind(':');
        if (colon == std::string::npos) return static_cast<std::FILE *>(nullptr);
        model = std::uint32_t(std::strtoul(s.c_str() + colon + 1, nullptr, 16));
        return std::fopen(s.substr(0, colon).c_str(), "w");
    }();
    if (!f || !model) return;
    std::vector<NodeSnap> snaps;
    snapshot_nodes(rt, model, snaps);
    for (std::size_t i = 0; i < snaps.size(); i++) {
        std::fprintf(f, "%u %c %zu %08X %08X", kernel().vcount(), kind, i, snaps[i].node, snaps[i].parent);
        for (std::size_t o = 0; o + 4 <= snaps[i].bytes.size(); o += 4) {
            float x; std::memcpy(&x, snaps[i].bytes.data() + o, 4);
            std::fprintf(f, " %.6g", double(x));
        }
        std::fprintf(f, "\n");
    }
    std::fflush(f);
}
// At the real frame (after tick 1): every known actor's nodes, as drawn.
void snapshot_real_nodes(psprecomp::Runtime &rt) {
    trace_model_nodes(rt, 'R');
    auto &m = rt.memory();
    if (g_node_real.size() > 8192) g_node_real.clear();
    const unsigned v = kernel().vcount();
    std::vector<NodeSnap> snaps;
    for (const std::uint32_t a : g_known_actors) {
        if (!m.contains(a, 0x240u)) continue;
        const std::uint32_t model = m.load32(a + 0x40);
        if (model) snapshot_nodes(rt, model, snaps);
    }
    for (const NodeSnap &s : snaps) {
        NodeReal &r = g_node_real[s.node];
        if (r.model == s.model && r.v != v) { r.prev = r.bytes; r.prev_v = r.v; } else if (r.model != s.model) r.prev_v = 0;
        r.model = s.model; r.v = v;
        std::memcpy(r.bytes.data(), s.bytes.data(), r.bytes.size());
    }
}

// ---- What the extra list reads ---------------------------------------------
// The extra list runs at the next frame's start, after the RAM restore. The main
// list is kept, but it CALLs sub-lists built elsewhere in RAM during the draw
// (the characters' skinned meshes: their bone matrices are commands there) and
// draws vertices the draw may have written; restored, those showed tick 2's RAM
// (tick 1's pose) instead of what the extra draw built. The list is walked like
// the GE does (BASE / OFFSET / ORIGIN, JUMP / CALL / RET, PRIM with VADDR /
// IADDR / VTYPE) to collect every range it reads outside itself; they are kept
// across the restore too. ALJIBAXC_FPS60_KEEP_REFS=0: off (diagnostics).
struct Range { std::uint32_t lo, hi; };
int vertex_size(std::uint32_t vt) {
    auto es = [](int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; };
    int o = 0, align = 1;
    auto place = [&](int sz, int count) {
        if (!sz) return;
        o = (o + sz - 1) & ~(sz - 1); o += sz * count; align = std::max(align, sz);
    };
    const int col = int(vt >> 2) & 7;
    place(es(int(vt >> 9) & 3), int((vt >> 14) & 7) + 1);
    place(es(int(vt & 3)), 2);
    place(col == 7 ? 4 : col >= 4 ? 2 : 0, 1);
    place(es(int(vt >> 5) & 3), 3);
    place(es(int(vt >> 7) & 3), 3);
    return ((o + align - 1) & ~(align - 1)) * (int((vt >> 18) & 7) + 1);
}
std::vector<Range> list_reads(psprecomp::Runtime &rt, std::uint32_t start, std::uint32_t own_lo, std::uint32_t own_hi) {
    auto &m = rt.memory();
    std::vector<Range> out;
    auto keep = [&](std::uint32_t lo, std::uint32_t len) {
        if (len == 0 || len > 0x100000u) return;
        lo = (lo & 0x0FFFFFFFu) | 0x08000000u;
        const std::uint32_t hi = lo + len;
        if (lo < kUserRam || hi > kUserRam + kUserRamSize) return;
        if (lo >= own_lo && hi <= own_hi) return;
        out.push_back({lo, hi});
    };
    std::uint32_t pc = start, base = 0, offset = 0, vaddr = 0, iaddr = 0, vtype = 0, seg = start;
    std::uint32_t stack[16]; int depth = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 4000000u; steps++) {
        if (!m.contains(pc, 4)) break;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x01: vaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x02: iaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x12: vtype = d; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else { keep(seg, next - seg); return out; } break;
        case 0x0C: keep(seg, next - seg); return out;
        case 0x04: {
            const std::uint32_t count = d & 0xFFFFu, vs = std::uint32_t(vertex_size(vtype));
            const std::uint32_t ifmt = (vtype >> 11) & 3;
            if (ifmt == 0) {
                keep(vaddr, count * vs);
                vaddr += count * vs;
            } else {
                const std::uint32_t isz = ifmt == 1 ? 1u : ifmt == 2 ? 2u : 4u;
                std::uint32_t top = 0;
                const std::uint32_t ia = iaddr | 0x08000000u;
                if (m.contains(ia, count * isz))
                    for (std::uint32_t i = 0; i < count; i++) {
                        const std::uint32_t a = ia + i * isz;
                        const std::uint32_t v = isz == 1 ? m.load8(a) : isz == 2 ? m.load16(a) : m.load32(a);
                        top = std::max(top, v);
                    }
                keep(iaddr, count * isz);
                if (count) keep(vaddr, (top + 1) * vs);
                iaddr += count * isz;
            }
            break;
        }
        default: break;
        }
        if (next != pc + 4) { keep(seg, pc + 4 - seg); seg = next; }
        pc = next;
    }
    return out;
}

// Colour state words of a display list, in list order: material colours (0x55
// ambient, 0x56 diffuse, 0x57 specular, 0x58 ambient alpha), the blend's fixed
// colours (0xDF, 0xE0) and the fog colour (0xCF). Fades the game does with them
// (the white fade of the stage 0 cinematic, report_001: no 2D vertex changes)
// changed in tick 1 only; an extra list that sets them exactly as the real list
// did is given the colours half a step on, channel by channel. Steps over 128 in
// a channel are left (a switch, not a fade). ALJIBAXC_FPS60_2D=0: off too.
struct StateWord { std::uint32_t addr, word; };
std::vector<StateWord> g_state_prev, g_state_real;
unsigned g_state_real_v = 0, g_state_prev_v = 0;
std::vector<StateWord> list_state(psprecomp::Runtime &rt, std::uint32_t start) {
    const FastMem m(rt);   // RAM read through a pointer (fast_mem.hpp)
    std::vector<StateWord> out;
    std::uint32_t pc = start, base = 0, offset = 0, stack[16]; int depth = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 4000000u; steps++) {
        if (!m.contains(pc, 4)) return out;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return out; break;
        case 0x0C: return out;
        // Colours only: ambient, material ambient/diffuse/specular, fog colour, blend
        // fixed colours A and B. Not 0xDF (the blend mode: its bytes are factors and
        // the equation, not a colour): "half a step on" made blend modes that do not
        // exist, and the Stage 1 plant's fire explosion came out blue-green, with
        // black smoke, in the extra frames (user report; found with the test harness
        // replaying the user's recording).
        case 0x55: case 0x56: case 0x57: case 0x58: case 0xCF: case 0xE0: case 0xE1:
            if (out.size() < 65536) out.push_back({pc, w});
            break;
        default: break;
        }
        pc = next;
    }
    return out;
}
unsigned smooth_state(psprecomp::Runtime &rt, std::uint32_t extra_list) {
    if (g_state_real_v - g_state_prev_v != 2u) return 0;
    const std::vector<StateWord> x = list_state(rt, extra_list);
    const auto &r = g_state_real, &p = g_state_prev;
    if (x.size() != r.size() || p.size() != r.size()) return 0;
    for (std::size_t i = 0; i < r.size(); i++)
        if ((x[i].word >> 24) != (r[i].word >> 24) || (p[i].word >> 24) != (r[i].word >> 24)) return 0;   // not the same lists
    auto &m = rt.memory();
    unsigned changed = 0;
    for (std::size_t i = 0; i < r.size(); i++) {
        if (p[i].word == r[i].word || x[i].word != r[i].word) continue;   // still, or the extra frame set its own
        std::uint32_t out = r[i].word & 0xFF000000u;
        bool ok = true;
        for (int s = 0; s < 24; s += 8) {
            const int a = int((p[i].word >> s) & 0xFFu), b = int((r[i].word >> s) & 0xFFu);
            if (std::abs(b - a) > 128) ok = false;
            const int c = std::clamp(b + (b - a) / 2, 0, 255);
            out |= std::uint32_t(c) << s;
        }
        if (!ok) continue;
        m.store32(x[i].addr, out);
        ++changed;
    }
    return changed;
}

// The first view matrix a display list uploads (VIEW, 0x3F: 12 words), as the
// camera the frame was drawn with, whatever set it (frame trace).
bool list_view(psprecomp::Runtime &rt, std::uint32_t start, float out[12]) {
    auto &m = rt.memory();
    std::uint32_t pc = start, base = 0, offset = 0, stack[16]; int depth = 0, got = -1;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 4000000u; steps++) {
        if (!m.contains(pc, 4)) return false;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return false; break;
        case 0x0C: return false;
        case 0x3E: got = 0; break;
        case 0x3F: if (got >= 0 && got < 12) { const std::uint32_t b = d << 8; std::memcpy(&out[got], &b, 4); if (++got == 12) return true; } break;
        default: break;
        }
        pc = next;
    }
    return false;
}
// ---- In-between check (frame trace) -------------------------------------------
// Each 3D draw of a list (a PRIM outside through mode): its texture, vertex count,
// the translation of the world matrix it was drawn with and of its first bone
// matrix. The extra frame should draw everything between the real frame before
// it and the one after it; one frame later, when that next real frame is there,
// the draws the extra frame put elsewhere (behind, ahead, off to a side) are
// listed with the three places. Draws are matched by texture and vertex count,
// in list order. Shows what zigzags or slides, whatever moved it.
struct Vtx3 { std::uint32_t addr; float p[3]; };
struct Draw3D { std::uint32_t tex, count; float w[3], b[3], c[3]; std::uint8_t pf = 0; std::vector<Vtx3> v; };   // c: the centre of its first vertices (model space); v: an unskinned draw's vertices (with_vertices)
using DrawKey = std::pair<std::uint32_t, std::uint32_t>;
std::vector<Draw3D> list_draws(psprecomp::Runtime &rt, std::uint32_t start, bool with_vertices = false) {
    const FastMem m(rt);   // RAM read through a pointer (fast_mem.hpp)
    // A frame has hundreds of draws and the vector grew by doubling (a realloc and a move of every draw's vector each time):
    // start at the size of the last list walked (two kinds: plain and with vertices).
    static std::size_t capacity_hint[2] = {64u, 64u};
    std::size_t &hint = capacity_hint[with_vertices ? 1 : 0];
    struct HintUpdate { std::size_t &h; const std::vector<Draw3D> &o; ~HintUpdate() { h = std::max<std::size_t>(64u, o.size() + o.size() / 8u + 16u); } };
    std::vector<Draw3D> out;
    out.reserve(hint);
    const HintUpdate update{hint, out};
    std::uint32_t pc = start, base = 0, offset = 0, vtype = 0, tex_lo = 0, tex_hi = 0, stack[16], vaddr = 0, iaddr = 0;
    int depth = 0, world_i = 0, bone_i = 0;
    auto es = [](int fm) { return fm == 1 ? 1 : fm == 2 ? 2 : fm == 3 ? 4 : 0; };
    bool texturing = false;
    float world[12]{}, bone0[12]{};
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    auto f24 = [](std::uint32_t d) { const std::uint32_t b = d << 8; float r; std::memcpy(&r, &b, 4); return r; };
    // With vertices (the mesh pass, every real and extra frame): its readers (mesh_index, the
    // TRACE_TEX dump) skip draws without vertices and never read the centre `c`, so those draws
    // are not kept and the centre is not worked out (it read up to 32 vertices of every draw,
    // the biggest cost of this walk on the slow phone, 2026-12-21). `seen` counts every draw for the
    // 20000 limit as before, so the same draws are kept.
    std::size_t seen = 0;
    for (unsigned steps = 0; steps < 4000000u && seen < 20000; steps++) {
        if (!m.contains(pc, 4)) return out;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x12: vtype = d; break;
        case 0x1E: texturing = d & 1u; break;
        case 0xA0: tex_lo = d; break;
        case 0xA8: tex_hi = (d >> 16) & 0xFu; break;
        case 0x01: vaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x02: iaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x3A: world_i = int(d & 0xF); break;
        case 0x3B: if (world_i < 12) world[world_i++] = f24(d); break;
        case 0x2A: bone_i = int(d & 0x7F); break;
        case 0x2B: if (bone_i < 12) bone0[bone_i] = f24(d); ++bone_i; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return out; break;
        case 0x0C: return out;
        case 0x04: {
            const std::uint32_t count = d & 0xFFFFu, vs = std::uint32_t(vertex_size(vtype)), ifmt = (vtype >> 11) & 3u;
            const std::uint32_t isz = ifmt == 1 ? 1u : ifmt == 2 ? 2u : 4u;
            if (!(vtype & 0x800000u)) {
                Draw3D dr{texturing ? (((tex_hi << 24) | tex_lo) | 0x08000000u) : 0u, count, {world[9], world[10], world[11]}, {0, 0, 0}, {0, 0, 0}};
                if ((vtype >> 9) & 3u) { dr.b[0] = bone0[9]; dr.b[1] = bone0[10]; dr.b[2] = bone0[11]; }
                // The centre of its first vertices: shows a mesh whose vertices the game
                // moves itself (no bones, no world matrix change).
                int o = 0;
                auto place = [&](int sz, int nn) { if (!sz) return -1; o = (o + sz - 1) & ~(sz - 1); const int at = o; o += sz * nn; return at; };
                const int pf = int(vtype >> 7) & 3, col = int(vtype >> 2) & 7;
                place(es(int(vtype >> 9) & 3), int((vtype >> 14) & 7) + 1);
                place(es(int(vtype & 3)), 2);
                place(col == 7 ? 4 : col >= 4 ? 2 : 0, 1);
                place(es(int(vtype >> 5) & 3), 3);
                const int pos = place(es(pf), 3);
                ++seen;
                unsigned got = 0;
                for (std::uint32_t i = 0; !with_vertices && pf && pos >= 0 && i < count && i < 32u; i++) {
                    std::uint32_t idx = i;
                    if (ifmt) { const std::uint32_t a = (iaddr | 0x08000000u) + i * isz; if (!m.contains(a, isz)) break; idx = isz == 1 ? m.load8(a) : isz == 2 ? m.load16(a) : m.load32(a); }
                    const std::uint32_t a = (vaddr | 0x08000000u) + idx * vs + std::uint32_t(pos);
                    if (!m.contains(a, 12u)) break;
                    for (int k = 0; k < 3; k++) {
                        const std::uint32_t q = a + std::uint32_t(k * es(pf));
                        dr.c[k] += pf == 1 ? float(std::int8_t(m.load8(q))) : pf == 2 ? float(std::int16_t(m.load16(q))) : m.loadf(q);
                    }
                    ++got;
                }
                if (got) for (int k = 0; k < 3; k++) dr.c[k] /= float(got);
                if (with_vertices && !((vtype >> 9) & 3u) && (pf == 2 || pf == 3) && pos >= 0 && count <= 4096u) {
                    dr.pf = std::uint8_t(pf);
                    dr.v.reserve(count);
                    for (std::uint32_t i = 0; i < count; i++) {
                        std::uint32_t idx = i;
                        if (ifmt) { const std::uint32_t a = (iaddr | 0x08000000u) + i * isz; if (!m.contains(a, isz)) break; idx = isz == 1 ? m.load8(a) : isz == 2 ? m.load16(a) : m.load32(a); }
                        const std::uint32_t a = (vaddr | 0x08000000u) + idx * vs + std::uint32_t(pos);
                        if (!m.contains(a, 12u)) break;
                        Vtx3 x{a, {}};
                        for (int k = 0; k < 3; k++) {
                            const std::uint32_t q = a + std::uint32_t(k * es(pf));
                            x.p[k] = pf == 2 ? float(std::int16_t(m.load16(q))) : m.loadf(q);
                        }
                        dr.v.push_back(x);
                    }
                }
                if (!with_vertices || !dr.v.empty()) out.push_back(std::move(dr));
            }
            if (ifmt) iaddr += count * isz; else vaddr += count * vs;
            break;
        }
        default: break;
        }
        pc = next;
    }
    return out;
}
std::vector<Draw3D> g_draws_real, g_draws_extra;      // the last real frame, the last extra frame
// ---- Meshes the game moves vertex by vertex ------------------------------------
// Effects whose vertices the game writes itself (no bones, the same world matrix):
// in the stage 0 intro the spinning scythe moved only a sixth of its step in the
// second tick (the extra frame drew it nearly where the real one had: it zigzagged
// against the camera), and other meshes were drawn a full step ahead (the next real
// frame's vertices, early: 30 fps). Matched by texture and vertex count, then
// by position: each extra-frame mesh is paired with the real frame's mesh nearest to it
// and that one with the nearest of the frame before, only where the pairing is plain
// both ways (the next nearest at least twice as far). List order was used before: when
// the game reorders draws of the same texture (wheels, the horses' parts), a mesh was
// paired with another one and moved half way to it (doubled wheels, distorted horses).
// With the real frame before: an extra-frame mesh a full step ahead is drawn
// half way; one moved by less than a third of its last step (same way, steadily) is
// drawn half a step on from the real frame. Vertices the real list drew from the
// same memory are put back after the extra list (as the 2D ones).
// ALJIBAXC_FPS60_MESH=0: off.
std::vector<Draw3D> g_mesh_prev2, g_mesh_prev, g_mesh_real;
unsigned g_mesh_real_v = 0, g_mesh_prev_v = 0, g_mesh_prev2_v = 0;
bool mesh_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_MESH");
    return on;
}
void save_shared_word(psprecomp::GuestMemory &m, std::uint32_t w);
// Along the arc (2026-12-08, report_001: the green trail of the scythe Death
// throws, its vertices written by the game in tick 1 only): a vertex put half a
// step on in a straight line left the circle it moves on (the trail sweeps round
// the spinning scythe), outwards in every extra frame, so the sweep juddered. A
// vertex whose last three real places (a, b, c) are not in a line goes on round
// the circle through them by half its last turn, as nodes and bones turn on; in
// a line, or turning over 90 degrees a frame, or a circle too wide, it goes on
// straight as before. Measured on the trail in flight (world units from half way
// between the real frames): median 20.7 -> 8.9. ALJIBAXC_FPS60_MESH_ARC=0: straight.
bool mesh_arc_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_MESH_ARC");
    return on;
}
bool arc_on(const float *a, const float *b, const float *c, double ratio, double out[3]) {
    double ab[3], bc[3], ac[3], n[3];
    for (int k = 0; k < 3; k++) { ab[k] = double(b[k]) - a[k]; bc[k] = double(c[k]) - b[k]; ac[k] = double(c[k]) - a[k]; }
    auto cross = [](const double *u, const double *v, double *w) { w[0] = u[1] * v[2] - u[2] * v[1]; w[1] = u[2] * v[0] - u[0] * v[2]; w[2] = u[0] * v[1] - u[1] * v[0]; };
    auto dot = [](const double *u, const double *v) { return u[0] * v[0] + u[1] * v[1] + u[2] * v[2]; };
    cross(ab, bc, n);
    const double nn2 = dot(n, n), lab = std::sqrt(dot(ab, ab)), lbc = std::sqrt(dot(bc, bc));
    if (lab < 1e-6 || lbc < 1e-6 || nn2 < 1e-12 || std::sqrt(nn2) < 0.02 * lab * lbc) return false;   // in a line (about 1 degree)
    double t1[3], t2[3], ctr[3];                                     // the centre of the circle through a, b, c
    cross(n, ab, t1); cross(ac, n, t2);
    for (int k = 0; k < 3; k++) ctr[k] = a[k] + (dot(ac, ac) * t1[k] + dot(ab, ab) * t2[k]) / (2.0 * nn2);
    double u1[3], u0[3], kk[3], w[3];
    for (int k = 0; k < 3; k++) { u1[k] = b[k] - ctr[k]; u0[k] = c[k] - ctr[k]; }
    const double nl = std::sqrt(nn2);
    for (int k = 0; k < 3; k++) kk[k] = n[k] / nl;
    cross(u1, u0, w);
    const double ang = std::atan2(dot(w, kk), dot(u1, u0));
    if (!(std::fabs(ang) < 3.14159265358979 / 2.0) || std::sqrt(dot(u0, u0)) > 50.0 * lbc) return false;
    if (std::fabs(ratio * ang) > 3.14159265358979 / 2.0) return false;
    const double th = ratio * ang, cs = std::cos(th), sn = std::sin(th), kd = dot(kk, u0);
    double kx[3]; cross(kk, u0, kx);
    for (int k = 0; k < 3; k++) out[k] = ctr[k] + u0[k] * cs + kx[k] * sn + kk[k] * kd * (1.0 - cs);
    return std::isfinite(out[0]) && std::isfinite(out[1]) && std::isfinite(out[2]);
}
bool half_arc_on(const float *a, const float *b, const float *c, double out[3]) { return arc_on(a, b, c, 0.5, out); }
// History strips (2026-12-08, report_001 / user report_000 of the new session: the
// scythe's green trail flapped as it started to spin). The trail is a strip of the
// blade's past places, newest first: each real frame the game moves every point s
// places back (16: 8 pairs of edge points) and writes s new ones at the head, so a
// point at an index is not one thing moving but an older place on the same curve.
// Found exactly so in the real frames (each point the one s places earlier in the
// frame before, to the bit). The extra frame's strip is then the real frame's
// shifted back half a frame (s/2 places, exact) and, for the newest s/2 places,
// the head's own curve carried on (round the circle through its last three
// places, the sub-steps the game wrote). A strip found shifting this way is not
// put on point by point (MESH, MESH_ARC). ALJIBAXC_FPS60_MESH_HISTORY=0: off.
bool mesh_history_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_MESH_HISTORY");
    return on;
}
// The places s the strip shifted by between `p` and `r` (vertex positions, as
// written), or 0. Points still at the strip's parked place (its last one, where
// unused points wait) do not count.
template <class V> unsigned history_shift(const V &p, const V &r) {
    const std::size_t n = r.size();
    if (n < 16u || p.size() != n) return 0;
    auto same = [](const float *x, const float *y) { return x[0] == y[0] && x[1] == y[1] && x[2] == y[2]; };
    const float *park = r[n - 1].p;
    unsigned best = 0; std::size_t best_hits = 0, best_live = 0;
    for (unsigned sh = 4; sh <= 64u && sh * 2u <= n; sh += 4) {
        std::size_t hits = 0, live = 0;
        for (std::size_t i = sh; i < n; i++) {
            if (same(r[i].p, park) || same(r[i].p, r[n - 2].p)) continue;
            ++live;
            if (same(r[i].p, p[i - sh].p)) ++hits;
        }
        if (hits > best_hits) { best = sh; best_hits = hits; best_live = live; }
    }
    // A full trail of 2ECB18 (Death's scythe, stage 0) repeats 210 of its 240 places
    // exactly, the ends of its curve are new: nine of ten never took it, and the trail
    // stood still in 11 of 119 extra frames (DXC decomp FPS23, change 14). Eight of ten
    // takes it. ALJIBAXC_FPS60_TRAIL_EIGHT=0: nine of ten.
    static const bool eight = fix_on("ALJIBAXC_FPS60_TRAIL_EIGHT");
    return best_hits >= 8u && best_hits * 10u >= best_live * (eight ? 8u : 9u) ? best : 0u;
}
unsigned g_mesh_ahead = 0, g_mesh_lag = 0, g_mesh_unsure = 0, g_trail_held = 0, g_mesh_history = 0;
struct TrailStep { unsigned v = 0; bool moved = false; };
std::map<DrawKey, TrailStep> g_trail_steps;   // per trail texture: whether its last real step moved
std::string g_mesh_log;   // the first meshes moved in this extra frame (frame trace)
struct MeshAt { const Draw3D *d; double c[3]; };
std::map<DrawKey, std::vector<MeshAt>> mesh_index(const std::vector<Draw3D> &v) {
    std::map<DrawKey, std::vector<MeshAt>> by;
    for (const Draw3D &d : v) {
        if (d.v.empty()) continue;
        MeshAt at{&d, {0.0, 0.0, 0.0}};
        for (const Vtx3 &x : d.v) for (int k = 0; k < 3; k++) at.c[k] += x.p[k];
        for (int k = 0; k < 3; k++) at.c[k] /= double(d.v.size());
        by[{d.tex, d.count}].push_back(at);
    }
    return by;
}
// The mesh in `among` nearest to `c`, only when it is plainly the nearest: the next
// nearest at least twice as far (and a unit more, for meshes in place). None otherwise.
const MeshAt *nearest_mesh(const std::vector<MeshAt> &among, const double c[3]) {
    const MeshAt *best = nullptr;
    double d1 = 1e300, d2 = 1e300;
    for (const MeshAt &at : among) {
        const double dx = at.c[0] - c[0], dy = at.c[1] - c[1], dz = at.c[2] - c[2];
        const double dd = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (dd < d1) { d2 = d1; d1 = dd; best = &at; } else if (dd < d2) d2 = dd;
    }
    if (!best || d2 < 2.0 * d1 + 1.0) return nullptr;
    return best;
}
void smooth_meshes(psprecomp::Runtime &rt, std::uint32_t list) {
    g_mesh_ahead = g_mesh_lag = g_mesh_unsure = g_trail_held = g_mesh_history = 0;
    g_mesh_log.clear();
    if (g_mesh_real_v - g_mesh_prev_v != 2u) return;
    auto &m = rt.memory();
    std::vector<Draw3D> ext = list_draws(rt, list, true);
    // ALJIBAXC_TRACE_TEX=<hex texture address> (with the frame trace): every draw of that
    // texture in the real frame before, the real frame and the extra frame, in list
    // order: its vertices' centre and the address of its first vertex.
    static const std::uint32_t trace_tex = [] { const char *e = std::getenv("ALJIBAXC_TRACE_TEX"); return e && *e ? std::uint32_t(std::strtoul(e, nullptr, 16)) : 0u; }();
    if (trace_tex && frame_trace()) {
        auto dump = [&](const char *what, unsigned v, const std::vector<Draw3D> &draws) {
            ft("  tex %08X %s v%u:", trace_tex, what, v);
            unsigned shown = 0;
            for (const Draw3D &d : draws) {
                if (d.tex != trace_tex || d.v.empty()) continue;
                if (++shown > 24u) { ft(" ..."); break; }
                double c[3]{};
                for (const Vtx3 &x : d.v) for (int k = 0; k < 3; k++) c[k] += x.p[k];
                const double n = double(d.v.size());
                ft(" [%08X n%u %.1f %.1f %.1f]", d.v[0].addr, d.count, c[0] / n, c[1] / n, c[2] / n);
            }
            ft("%s\n", shown ? "" : " none");
        };
        dump("prev", g_mesh_prev_v, g_mesh_prev);
        dump("real", g_mesh_real_v, g_mesh_real);
        dump("extra", g_mesh_real_v + 1u, ext);
    }
    const auto P = mesh_index(g_mesh_prev), R = mesh_index(g_mesh_real), E = mesh_index(ext);
    const auto PP = mesh_index(g_mesh_prev2);
    const bool have_pp = g_mesh_prev_v - g_mesh_prev2_v == 2u;
    // Trails of afterimages (the thrown scythe's green disc in the stage 0 intro,
    // 09261A40, found in a trace of it): the extra frame shifts every piece of the
    // trail by one offset, half the scythe's step, but the real frames move the trail
    // a full step at uneven times (still, still, moved, moved, still, moved...), so
    // the shifted pieces went back where they were in the next real frame: the disc
    // shook back and forth. The shift is kept only while the trail moved by twice it
    // in the last two real steps (moving steadily); otherwise the pieces are drawn
    // where the real frame drew them (with the extra frame's facing), as the game at
    // 30 fps shows them. The extra list draws these pieces in the real list's order.
    // ALJIBAXC_FPS60_TRAIL=0: off.
    static const bool trail_on = fix_on("ALJIBAXC_FPS60_TRAIL");
    // Puts an extra-frame piece back by `off` (vertices the real piece `r` drew from
    // the same memory are restored after the extra list).
    const auto put_back = [&rt, &m](const Draw3D &e, const Draw3D &r, const double off[3]) {
        if (e.v.size() != r.v.size() || e.pf != r.pf) return false;
        for (std::size_t j = 0; j < e.v.size(); j++) {
            const Vtx3 &x = e.v[j];
            if (x.addr == r.v[j].addr) { save_shared_word(m, x.addr & ~3u); save_shared_word(m, (x.addr + 4u) & ~3u); save_shared_word(m, (x.addr + 8u) & ~3u); }
            for (int k = 0; k < 3; k++) {
                const float val = float(double(x.p[k]) - off[k]);
                const std::uint32_t q = x.addr + std::uint32_t(k * (e.pf == 2 ? 2 : 4));
                if (e.pf == 2) m.store16(q, std::uint16_t(std::int16_t(std::lround(std::clamp(val, -32768.0f, 32767.0f)))));
                else store_f(rt, q, val);
            }
        }
        return true;
    };
    static const bool stack_on = fix_on("ALJIBAXC_FPS60_MESH_STACK");
    const auto stacked = [](const std::vector<MeshAt> &v) {
        for (const MeshAt &at : v) for (int k = 0; k < 3; k++) if (std::fabs(at.c[k] - v[0].c[k]) > 1.0) return false;
        return true;
    };
    // What a thing drawn in layers leaves behind (report_036: the puffs behind the
    // fireball): the game draws them from the ball's place, so in the extra frame
    // they went along where the ball was put, and back in the next real frame.
    // The real frames move them a whole step at some times and not at others, so
    // where they went is not known: they are drawn where the real frame drew them.
    // Such a trail shows itself by two pieces that stayed still over the last
    // real step and now lie, from their places, as far as a flying layered thing
    // went (or half as far); from then on two pieces that far from their places
    // are enough, still or not. Only a thing that flew 20 units or more over the
    // last real step counts, the same way: small drifts matched by chance. ALJIBAXC_FPS60_TRAIL_PARKED=0: not.
    const bool parked_on = scenes::on(scenes::kTrailParked, corrections_on());
    // BALL_CORE: Shaft's fireball, up to five quads of one texture, mostly on one spot,
    // and its quads do not all go the same way in the extra frame: some a whole real
    // step on (the next real frame's place, early), one half way already, one trailing
    // a frame behind. Taken as one thing they were held as a trail (30 fps) or left
    // ahead. Here the ball's step is that of the spot where three or more lie in the
    // two real frames, and each quad that went about that whole step on from itself in
    // the real frame is drawn half way. ALJIBAXC_FPS60_BALL_CORE=0: as before.
    const bool core_on = scenes::on(scenes::kBallCore, corrections_on());
    const auto core = [](const std::vector<MeshAt> &v) -> const MeshAt * {
        for (const MeshAt &a : v)
            if (std::count_if(v.begin(), v.end(), [&](const MeshAt &b) {
                    return std::fabs(a.c[0] - b.c[0]) <= 1.0 && std::fabs(a.c[1] - b.c[1]) <= 1.0 && std::fabs(a.c[2] - b.c[2]) <= 1.0; }) >= 3)
                return &a;
        return nullptr;
    };
    std::set<DrawKey> balls;                              // keys settled here
    std::vector<std::array<double, 3>> ball_steps;        // how far the extra list sent each
    if (core_on) for (const auto &[key, ev] : E) {
        const auto ir = R.find(key), ip = P.find(key);
        if (ir == R.end() || ip == P.end() || ev.size() > 32u || ir->second.size() > 32u || ip->second.size() > 32u) continue;
        const MeshAt *cr = core(ir->second), *cp = core(ip->second);
        if (!cr || !cp) continue;
        double step[3], lr = 0;
        for (int k = 0; k < 3; k++) { step[k] = cr->c[k] - cp->c[k]; lr += step[k] * step[k]; }
        lr = std::sqrt(lr);
        if (lr < 2.0 || lr > 200.0) continue;             // still (flames), or a jump
        balls.insert(key);
        std::array<double, 3> far{};
        double fl = 0;
        for (std::size_t i = 0; i < ev.size(); i++) {
            const MeshAt &e = ev[i];
            const MeshAt *r = ev.size() == ir->second.size() ? &ir->second[i] : nearest_mesh(ir->second, e.c);
            if (!r) continue;
            double de[3], le = 0, dot = 0;
            for (int k = 0; k < 3; k++) { de[k] = e.c[k] - r->c[k]; le += de[k] * de[k]; dot += step[k] * de[k]; }
            le = std::sqrt(le);
            if (le > 1.7 * lr || dot < 0.7 * le * lr) continue;   // a jump, or turned away
            if (le > fl) { fl = le; far = {de[0], de[1], de[2]}; }
            if (le <= 0.75 * lr) continue;                // half way already, or still
            const double off[3] = {0.5 * de[0], 0.5 * de[1], 0.5 * de[2]};
            if (put_back(*e.d, *r->d, off)) { ++g_mesh_ahead; scenes::acted(scenes::kBallCore, g_mesh_real_v); }
        }
        if (fl >= 20.0) ball_steps.push_back(far);
    }
    static std::map<DrawKey, unsigned> trails;            // textures seen to be left behind -> real frame
    std::erase_if(trails, [](const auto &t) { return g_mesh_real_v - t.second > 4u; });
    std::set<DrawKey> parked;
    if (parked_on) {
        std::vector<std::array<double, 3>> carried;       // how far each flying layered thing went
        for (const auto &s : ball_steps) {
            carried.push_back(s);
            if (s[0] * s[0] + s[1] * s[1] + s[2] * s[2] >= 1600.0) carried.push_back({0.5 * s[0], 0.5 * s[1], 0.5 * s[2]});
        }
        for (const auto &[key, ev] : E) {
            const auto ir = R.find(key), ip = P.find(key);
            if (ir == R.end() || ip == P.end() || ev.size() < 2u || ev.size() > 32u || balls.count(key) || ir->second.size() != ev.size() || !stacked(ev) || !stacked(ir->second) || !stacked(ip->second)) continue;
            std::array<double, 3> d{};                    // the extra frame's step, after the last real one
            double dl = 0, rl = 0, along = 0;
            for (int k = 0; k < 3; k++) {
                const double dr = ir->second[0].c[k] - ip->second[0].c[k];
                d[std::size_t(k)] = ev[0].c[k] - ir->second[0].c[k];
                dl += d[std::size_t(k)] * d[std::size_t(k)]; rl += dr * dr; along += d[std::size_t(k)] * dr;
            }
            dl = std::sqrt(dl); rl = std::sqrt(rl);
            if (rl < 20.0 || dl < 0.35 * rl || dl > 1.5 * rl || along < 0.95 * dl * rl) continue;
            if (dl >= 20.0) carried.push_back(d);
            if (dl >= 40.0) carried.push_back({0.5 * d[0], 0.5 * d[1], 0.5 * d[2]});
        }
        const auto at = [](const std::vector<MeshAt> &v, const double c[3], double tol) -> const MeshAt * {
            for (const MeshAt &a : v)
                if (std::fabs(a.c[0] - c[0]) < tol && std::fabs(a.c[1] - c[1]) < tol && std::fabs(a.c[2] - c[2]) < tol) return &a;
            return nullptr;
        };
        if (!carried.empty()) for (const auto &[key, ev] : E) {
            const auto ir = R.find(key), ip = P.find(key);
            if (ir == R.end() || ip == P.end() || ev.size() > 256u || ir->second.size() > 256u || ip->second.size() > 256u || stacked(ev) || balls.count(key)) continue;
            // The offset that most pieces left their places by.
            std::array<double, 3> d{};
            double tol = 0;
            std::size_t most = 0, still = 0;
            for (const auto &o : carried) {
                const double t = std::max(3.0, 0.1 * std::sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2]));
                std::vector<MeshAt> places;               // one for each place (layers share theirs)
                std::size_t stayed = 0;
                for (const MeshAt &r : ir->second) {
                    const double on[3] = {r.c[0] + o[0], r.c[1] + o[1], r.c[2] + o[2]};
                    if (at(ev, r.c, 1.0) || !at(ev, on, t) || at(places, r.c, 2.0)) continue;
                    places.push_back(r);
                    stayed += at(ip->second, r.c, 1.0) != nullptr;
                }
                if (places.size() > most || (places.size() == most && stayed > still)) { most = places.size(); still = stayed; d = o; tol = t; }
            }
            if (!(still >= 2u || (most >= 2u && trails.count(key)))) continue;
            trails[key] = g_mesh_real_v;
            scenes::acted(scenes::kTrailParked, g_mesh_real_v);
            parked.insert(key);
            const double off[3] = {d[0], d[1], d[2]};
            for (const MeshAt &e : ev) {
                const double from[3] = {e.c[0] - d[0], e.c[1] - d[1], e.c[2] - d[2]};
                if (at(ir->second, e.c, 1.0)) continue;      // where a real one is: it did not go
                if (const MeshAt *r = at(ir->second, from, tol); r && put_back(*e.d, *r->d, off)) ++g_trail_held;
            }
        }
    }
    if (trail_on) for (const auto &[key, ev] : E) {
        auto ir = R.find(key), ip = P.find(key);
        if (ir == R.end() || ip == P.end() || ir->second.size() != ev.size() || ev.size() < 2u || ev.size() > 32u || parked.count(key) || balls.count(key)) continue;
        const std::vector<MeshAt> &rv = ir->second;
        double mean[3]{};
        for (std::size_t i = 0; i < ev.size(); i++) for (int k = 0; k < 3; k++) mean[k] += (ev[i].c[k] - rv[i].c[k]) / double(ev.size());
        const double ml = std::sqrt(mean[0] * mean[0] + mean[1] * mean[1] + mean[2] * mean[2]);
        if (ml < 1.0 || ml > 1000.0) continue;
        bool together = true;
        for (std::size_t i = 0; i < ev.size() && together; i++) {
            double dd = 0;
            for (int k = 0; k < 3; k++) { const double d = ev[i].c[k] - rv[i].c[k] - mean[k]; dd += d * d; }
            if (std::sqrt(dd) > 0.02 * ml + 1.0) together = false;
        }
        if (!together) continue;
        // One thing drawn in layers about one point is not a trail (report_036: the
        // fireball, five quads). Where the extra frame put it a whole real step on
        // (the next real frame's place, early: 30 fps, and it was held for a trail),
        // it is drawn half way. ALJIBAXC_FPS60_MESH_STACK=0: as a trail.
        bool stack_ahead = false;
        if (stack_on && stacked(ev) && stacked(rv) && stacked(ip->second)) {
            double lr = 0, ahead = 0, half = 0;                  // the real step; how far the extra one is from all and half of it
            for (int k = 0; k < 3; k++) {
                const double dr = rv[0].c[k] - ip->second[0].c[k];
                lr += dr * dr; ahead += (mean[k] - dr) * (mean[k] - dr); half += (mean[k] - 0.5 * dr) * (mean[k] - 0.5 * dr);
            }
            if (lr >= 1.0 && half < lr / 16.0) continue;         // half way already
            stack_ahead = lr >= 1.0 && ahead < lr / 16.0;        // within a quarter of the step
            if (stack_ahead) for (int k = 0; k < 3; k++) mean[k] *= 0.5;
        }
        // This real step: still (a piece where one was) or moved (a piece a doubled
        // shift on from one, none still).
        auto found_in_prev = [&](const double c[3], const double off, const double tol) {
            for (const MeshAt &pa : ip->second) {
                double dd = 0;
                for (int k = 0; k < 3; k++) { const double d = pa.c[k] - (c[k] - off * mean[k]); dd += d * d; }
                if (dd < tol * tol) return true;
            }
            return false;
        };
        unsigned still = 0, moved = 0;
        for (const MeshAt &ra : rv) { if (found_in_prev(ra.c, 0.0, 0.5)) ++still; else if (found_in_prev(ra.c, 2.0, 0.1 * ml + 1.0)) ++moved; }
        const bool moved_now = still == 0u && moved > 0u;
        TrailStep &ts = g_trail_steps[key];
        const bool moved_before = ts.moved && ts.v == g_mesh_prev_v;
        ts.moved = moved_now; ts.v = g_mesh_real_v;
        if (!stack_ahead && moved_now && moved_before) continue;
        for (std::size_t i = 0; i < ev.size(); i++) {
            if (!put_back(*ev[i].d, *rv[i].d, mean)) continue;
            if (stack_ahead) ++g_mesh_ahead; else ++g_trail_held;
        }
    }
    for (const auto &[key, ev] : E) {
        auto ip = P.find(key), ir = R.find(key);
        // The same number of these meshes in all three frames (none appearing or going),
        // and few of them: sparks and dust come and go by the hundred, and pairing
        // those moved them about (more jitter) and cost a lot of time.
        if (ip == P.end() || ir == R.end() || ip->second.size() != ev.size() || ir->second.size() != ev.size() || ev.size() > 32u || balls.count(key)) continue;
        for (const MeshAt &ea : ev) {
            // Extra -> real -> the real frame before, each pairing plain both ways.
            const MeshAt *ra = nearest_mesh(ir->second, ea.c);
            if (!ra || nearest_mesh(ev, ra->c) != &ea) { ++g_mesh_unsure; continue; }
            const MeshAt *pa = nearest_mesh(ip->second, ra->c);
            if (!pa || nearest_mesh(ir->second, pa->c) != ra) { ++g_mesh_unsure; continue; }
            const Draw3D &p = *pa->d, &r = *ra->d, &e = *ea.d;
            if (p.v.size() != e.v.size() || r.v.size() != e.v.size() || p.pf != e.pf || r.pf != e.pf) continue;
            bool static_matrix = true;
            for (int k = 0; k < 3; k++) if (p.w[k] != r.w[k] || r.w[k] != e.w[k]) static_matrix = false;
            if (!static_matrix) continue;
            if (mesh_history_on()) {
                const unsigned sh = history_shift(p.v, r.v);
                if (sh) {
                    const std::size_t n = e.v.size(), half = sh / 2u;
                    for (std::size_t j = 0; j < n; j++) {
                        const Vtx3 &x = e.v[j];
                        double out[3];
                        if (j >= half) for (int k = 0; k < 3; k++) out[k] = r.v[j - half].p[k];
                        else {
                            // ahead of the newest place: the head's sub-steps (same edge: 2 apart)
                            const std::size_t par = j & 1u;
                            const double ratio = double(half - j + par) / 2.0;   // sub-steps ahead
                            if (par + 4u >= n || !arc_on(r.v[par + 4].p, r.v[par + 2].p, r.v[par].p, ratio, out))
                                for (int k = 0; k < 3; k++) out[k] = r.v[par].p[k] + ratio * (double(r.v[par].p[k]) - r.v[par + 2].p[k]);
                        }
                        if (x.addr == r.v[j].addr) { save_shared_word(m, x.addr & ~3u); save_shared_word(m, (x.addr + 4u) & ~3u); save_shared_word(m, (x.addr + 8u) & ~3u); }
                        for (int k = 0; k < 3; k++) {
                            const float val = float(out[k]);
                            const std::uint32_t q = x.addr + std::uint32_t(k * (e.pf == 2 ? 2 : 4));
                            if (e.pf == 2) m.store16(q, std::uint16_t(std::int16_t(std::lround(std::clamp(val, -32768.0f, 32767.0f)))));
                            else store_f(rt, q, val);
                        }
                    }
                    ++g_mesh_history;
                    continue;
                }
            }
            double dr[3]{}, de[3]{};
            const double n = double(e.v.size());
            for (std::size_t j = 0; j < e.v.size(); j++)
                for (int k = 0; k < 3; k++) { dr[k] += (r.v[j].p[k] - p.v[j].p[k]) / n; de[k] += (e.v[j].p[k] - r.v[j].p[k]) / n; }
            const double lr = std::sqrt(dr[0] * dr[0] + dr[1] * dr[1] + dr[2] * dr[2]), le = std::sqrt(de[0] * de[0] + de[1] * de[1] + de[2] * de[2]);
            const double dot = dr[0] * de[0] + dr[1] * de[1] + dr[2] * de[2];
            if (lr < 0.5 || lr > 2000.0) continue;
            const double diff = std::sqrt((de[0] - dr[0]) * (de[0] - dr[0]) + (de[1] - dr[1]) * (de[1] - dr[1]) + (de[2] - dr[2]) * (de[2] - dr[2]));
            const bool ahead = diff < 0.2 * lr;
            bool lag = !ahead && le < 0.35 * lr && dot >= 0.0;
            // Put half a step on only when the step before went the same way by about as
            // much (a steady move). Found with the test harness in Stage Select: just after the
            // model changed, the last "step" was from a piece of the old stage's model to
            // one of the new one (500-700 units), and three pieces of the new tower were
            // thrown that far for a frame (user report: models broken for a frame).
            const Draw3D *before = nullptr;                 // the real frame before P (for the arc)
            if (lag) {
                lag = false;
                auto ipp = PP.find(key);
                if (have_pp && ipp != PP.end() && ipp->second.size() == ev.size()) {
                    const MeshAt *ppa = nearest_mesh(ipp->second, pa->c);
                    if (ppa && nearest_mesh(ip->second, ppa->c) == pa && ppa->d->v.size() == e.v.size() && ppa->d->pf == e.pf) {
                        const Draw3D &q = *ppa->d;
                        double dp[3]{};
                        for (std::size_t j = 0; j < e.v.size(); j++)
                            for (int k = 0; k < 3; k++) dp[k] += (p.v[j].p[k] - q.v[j].p[k]) / n;
                        const double lp = std::sqrt(dp[0] * dp[0] + dp[1] * dp[1] + dp[2] * dp[2]);
                        const double dd = dp[0] * dr[0] + dp[1] * dr[1] + dp[2] * dr[2];
                        lag = lp > 0.5 * lr && lp < 2.0 * lr && dd > 0.8 * lp * lr;
                        if (lag) before = &q;
                    }
                }
            }
            // HIT_BURST: the whip burst's sparks stand still on their last age, they do not lag.
            // Their mesh is a quad for each, about the particle's place.
            if (lag && !g_burst_held.empty() && r.v.size() >= 4u) {
                float c[3]{};
                for (std::size_t j = 0; j < 4u; j++) for (int k = 0; k < 3; k++) c[k] += r.v[j].p[k] / 4.0f;
                for (const auto &at : g_burst_held)
                    if (std::fabs(at[0] - c[0]) < 2.0f && std::fabs(at[1] - c[1]) < 2.0f && std::fabs(at[2] - c[2]) < 2.0f) { lag = false; break; }
            }
            if (!ahead && !lag) continue;
            for (std::size_t j = 0; j < e.v.size(); j++) {
                const Vtx3 &x = e.v[j];
                if (x.addr == r.v[j].addr) { save_shared_word(m, x.addr & ~3u); save_shared_word(m, (x.addr + 4u) & ~3u); save_shared_word(m, (x.addr + 8u) & ~3u); }
                double arc[3];
                const bool on_arc = !ahead && before && mesh_arc_on() && half_arc_on(before->v[j].p, p.v[j].p, r.v[j].p, arc);
                for (int k = 0; k < 3; k++) {
                    const float val = on_arc ? float(arc[k]) : ahead ? r.v[j].p[k] + 0.5f * (x.p[k] - r.v[j].p[k]) : r.v[j].p[k] + 0.5f * (r.v[j].p[k] - p.v[j].p[k]);
                    const std::uint32_t q = x.addr + std::uint32_t(k * (e.pf == 2 ? 2 : 4));
                    if (e.pf == 2) m.store16(q, std::uint16_t(std::int16_t(std::lround(std::clamp(val, -32768.0f, 32767.0f)))));
                    else store_f(rt, q, val);
                }
            }
            if (ahead) ++g_mesh_ahead; else ++g_mesh_lag;
            if (frame_trace() && g_mesh_ahead + g_mesh_lag <= 8u) {
                char buf[96];
                std::snprintf(buf, sizeof buf, " %08X n%u %s %.1f", e.tex, e.count, ahead ? "ahead" : "behind", lr);
                g_mesh_log += buf;
            }
        }
    }
}
bool smooth_2d_on();
unsigned g_draws_extra_v = 0;
// Called with the new real frame's draws: checks the extra frame drawn before it.
void check_inbetween(const std::vector<Draw3D> &next_real) {
    if (g_draws_extra.empty() || g_draws_real.empty()) return;
    auto index = [](const std::vector<Draw3D> &v) {
        std::map<DrawKey, std::vector<const Draw3D *>> by;
        for (const Draw3D &d : v) by[{d.tex, d.count}].push_back(&d);
        return by;
    };
    const auto A = index(g_draws_real), B = index(next_real), E = index(g_draws_extra);
    struct Off { double off; const Draw3D *a, *b, *e; };
    std::vector<Off> offs;
    unsigned checked = 0, repeats = 0;
    for (const auto &[key, ev] : E) {
        auto ia = A.find(key), ib = B.find(key);
        if (ia == A.end() || ib == B.end()) continue;
        const std::size_t n = std::min({ev.size(), ia->second.size(), ib->second.size()});
        if (ev.size() != ia->second.size() || ev.size() != ib->second.size()) continue;   // appeared or vanished: not matched
        for (std::size_t i = 0; i < n; i++) {
            const Draw3D &a = *ia->second[i], &b = *ib->second[i], &e = *ev[i];
            double step2 = 0, off2 = 0;
            for (int k = 0; k < 3; k++) {
                const double sa = b.w[k] - a.w[k], sb = b.b[k] - a.b[k], sc = b.c[k] - a.c[k];
                const double oa = e.w[k] - 0.5 * (a.w[k] + b.w[k]), ob = e.b[k] - 0.5 * (a.b[k] + b.b[k]), oc = e.c[k] - 0.5 * (a.c[k] + b.c[k]);
                step2 += sa * sa + sb * sb + sc * sc; off2 += oa * oa + ob * ob + oc * oc;
            }
            ++checked;
            const double step = std::sqrt(step2), off = std::sqrt(off2);
            if (!std::isfinite(off) || step > 400.0) continue;    // a cut or a jump
            bool same = true;
            for (int k = 0; k < 3; k++) if (e.w[k] != a.w[k] || e.b[k] != a.b[k] || e.c[k] != a.c[k]) same = false;
            // Drawn as the real frame drew it: the bone pass (fps60_bone_block) moves
            // those while the list runs, after this check; only counted.
            if (same) { if (step > 0.5) ++repeats; continue; }
            if (off > 0.3 * step + 0.5) offs.push_back({off, &a, &b, &e});
        }
    }
    // Textures whose draws changed shape between the frames (ribbons, trails, things
    // appearing): not matched above; listed with the vertex counts of their draws in
    // the real frame, the extra frame and the next real frame.
    {
        std::map<std::uint32_t, std::array<std::string, 3>> shapes;
        auto add = [&](const std::vector<Draw3D> &v, int which) {
            for (const Draw3D &d : v) {
                std::string &s = shapes[d.tex][which];
                if (s.size() < 60) s += std::to_string(d.count) + ",";
            }
        };
        add(g_draws_real, 0); add(g_draws_extra, 1); add(next_real, 2);
        unsigned listed = 0;
        for (const auto &[tex, s] : shapes) {
            if (tex == 0u || (s[0] == s[1] && s[1] == s[2])) continue;
            if (listed++ >= 6) break;
            ft("  changed shape: tex %08X vertex counts real %s extra %s next %s\n", tex, s[0].c_str(), s[1].c_str(), s[2].c_str());
        }
    }
    if (offs.empty()) return;
    std::sort(offs.begin(), offs.end(), [](const Off &x, const Off &y) { return x.off > y.off; });
    ft("  in-between check of the extra frame of v%u: %zu of %u draws moved by the extra frame but not between the real frames around it (%u more drawn as the real frame, left to the bone pass); worst:\n",
       g_draws_extra_v, offs.size(), checked, repeats);
    std::set<std::uint32_t> shown;
    for (std::size_t i = 0, listed = 0; i < offs.size() && listed < 10; i++) {
        const Off &o = offs[i];
        if (!shown.insert(o.e->tex ^ (o.e->count << 4)).second) continue;   // one line per texture and size
        ++listed;
        ft("    tex %08X n%u off %.2f: world real %.2f %.2f %.2f | extra %.2f %.2f %.2f | next %.2f %.2f %.2f; bone0 real %.2f %.2f %.2f | extra %.2f %.2f %.2f | next %.2f %.2f %.2f\n",
           o.e->tex, o.e->count, o.off, double(o.a->w[0]), double(o.a->w[1]), double(o.a->w[2]), double(o.e->w[0]), double(o.e->w[1]), double(o.e->w[2]),
           double(o.b->w[0]), double(o.b->w[1]), double(o.b->w[2]), double(o.a->b[0]), double(o.a->b[1]), double(o.a->b[2]),
           double(o.e->b[0]), double(o.e->b[1]), double(o.e->b[2]), double(o.b->b[0]), double(o.b->b[1]), double(o.b->b[2]));
        ft("      vertices' centre real %.2f %.2f %.2f | extra %.2f %.2f %.2f | next %.2f %.2f %.2f\n", double(o.a->c[0]), double(o.a->c[1]), double(o.a->c[2]),
           double(o.e->c[0]), double(o.e->c[1]), double(o.e->c[2]), double(o.b->c[0]), double(o.b->c[1]), double(o.b->c[2]));
    }
}

void ft_view(psprecomp::Runtime &rt, const char *what, std::uint32_t list) {
    float v[12];
    if (!list_view(rt, list, v)) { ft("  view %s: none\n", what); return; }
    // The camera's position from the view matrix (rows x, y, z axes; row 3 the translation).
    float pos[3];
    for (int k = 0; k < 3; k++) pos[k] = -(v[k * 3 + 0] * v[9] + v[k * 3 + 1] * v[10] + v[k * 3 + 2] * v[11]);
    ft("  view %s: eye %.2f %.2f %.2f forward %.3f %.3f %.3f\n", what, double(pos[0]), double(pos[1]), double(pos[2]), double(v[2]), double(v[5]), double(v[8]));
}

// Every view matrix a list draws with, in order of first use: the camera position, its
// forward axis and the number of draws (frame trace: a scene can draw its layers from
// several cameras, as Stage 4's raft ride does).
void ft_views(psprecomp::Runtime &rt, const char *what, std::uint32_t start) {
    const FastMem m(rt);
    std::vector<std::pair<std::array<float, 28>, unsigned>> views;   // view (12), projection (16)
    std::array<float, 28> v{};
    std::uint32_t pc = start, base = 0, offset = 0, stack[16]; int depth = 0, at = 0, pat = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 4000000u && m.contains(pc, 4); steps++) {
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        if (cmd == 0x0C) break;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else next = 0; break;
        case 0x3C: at = int(d & 15u); break;
        case 0x3D: if (at < 12) v[std::size_t(at)] = std::bit_cast<float>(d << 8); ++at; break;
        case 0x3E: pat = int(d & 15u); break;
        case 0x3F: if (pat < 16) v[12 + std::size_t(pat)] = std::bit_cast<float>(d << 8); ++pat; break;
        case 0x04: case 0x05: {
            auto it = std::find_if(views.begin(), views.end(), [&](const auto &x) { return x.first == v; });
            if (it == views.end()) views.push_back({v, 1u}); else ++it->second;
            break;
        }
        default: break;
        }
        pc = next;
    }
    for (std::size_t i = 0; i < views.size() && i < 8; i++) {
        const std::array<float, 28> &q = views[i].first;
        float pos[3];
        for (int k = 0; k < 3; k++) pos[k] = -(q[k * 3 + 0] * q[9] + q[k * 3 + 1] * q[10] + q[k * 3 + 2] * q[11]);
        ft("  views %s #%zu: %u draws, eye %.2f %.2f %.2f forward %.3f %.3f %.3f\n", what, i, views[i].second,
           double(pos[0]), double(pos[1]), double(pos[2]), double(q[2]), double(q[5]), double(q[8]));
        ft("    view matrix %.5f %.5f %.5f | %.5f %.5f %.5f | %.5f %.5f %.5f | t %.3f %.3f %.3f\n", double(q[0]), double(q[1]), double(q[2]), double(q[3]), double(q[4]), double(q[5]),
           double(q[6]), double(q[7]), double(q[8]), double(q[9]), double(q[10]), double(q[11]));
        ft("    projection %.5f %.5f %.5f %.5f | %.5f %.5f %.5f %.5f | %.5f %.5f %.5f %.5f | %.5f %.5f %.5f %.5f\n", double(q[12]), double(q[13]), double(q[14]), double(q[15]), double(q[16]), double(q[17]),
           double(q[18]), double(q[19]), double(q[20]), double(q[21]), double(q[22]), double(q[23]), double(q[24]), double(q[25]), double(q[26]), double(q[27]));
    }
}

// How much a display list draws: its PRIM commands and their vertices (frame trace).
void list_prims(psprecomp::Runtime &rt, std::uint32_t start, unsigned &prims, unsigned &verts) {
    const FastMem m(rt);   // RAM read through a pointer (fast_mem.hpp)
    prims = verts = 0;
    std::uint32_t pc = start, base = 0, offset = 0, stack[16]; int depth = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 4000000u; steps++) {
        if (!m.contains(pc, 4)) return;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return; break;
        case 0x0C: return;
        case 0x04: case 0x05: ++prims; verts += d & 0xFFFFu; break;
        default: break;
        }
        pc = next;
    }
}

// The 2D draws of a display list (through mode: screen coordinates, as text,
// portraits, fades and the HUD), grouped by texture (0: untextured, as a black
// fade): count, bounding box, mean position and mean alpha (vertex colour, or
// the material's when there is none). Compared between the real frames and the
// extra frame, it shows what in 2D moves or fades at 30 fps (frame trace).
struct Vertex2D { std::uint32_t pos, col; std::uint8_t pf, cf; float x, y; unsigned a; };   // where its position and colour are, and their values
struct Draw2D { unsigned n = 0; float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; double sx = 0, sy = 0, sa = 0; unsigned verts = 0; std::vector<Vertex2D> v; };
using Summary2D = std::map<std::uint32_t, Draw2D>;
Summary2D list_2d(psprecomp::Runtime &rt, std::uint32_t start) {
    const FastMem m(rt);   // RAM read through a pointer (fast_mem.hpp)
    Summary2D out;
    std::uint32_t pc = start, base = 0, offset = 0, vaddr = 0, iaddr = 0, vtype = 0, tex_lo = 0, tex_hi = 0, mat_alpha = 0xFF, stack[16];
    bool texturing = false; int depth = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    auto es = [](int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; };
    for (unsigned steps = 0; steps < 4000000u; steps++) {
        if (!m.contains(pc, 4)) return out;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x01: vaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x02: iaddr = ((base | d) + offset) & 0x0FFFFFFFu; break;
        case 0x12: vtype = d; break;
        case 0x1E: texturing = d & 1u; break;
        case 0xA0: tex_lo = d; break;
        case 0xA8: tex_hi = (d >> 16) & 0xFu; break;
        case 0x58: mat_alpha = d & 0xFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return out; break;
        case 0x0C: return out;
        case 0x04: {
            const std::uint32_t count = d & 0xFFFFu, vs = std::uint32_t(vertex_size(vtype)), ifmt = (vtype >> 11) & 3;
            // Field offsets in the vertex: weights, texture, colour, normal, position.
            int o = 0, col_off = -1, pos_off = 0;
            auto place = [&](int sz, int n) { if (!sz) return -1; o = (o + sz - 1) & ~(sz - 1); const int at = o; o += sz * n; return at; };
            const int col = int(vtype >> 2) & 7, pf = int(vtype >> 7) & 3;
            place(es(int(vtype >> 9) & 3), int((vtype >> 14) & 7) + 1);
            place(es(int(vtype & 3)), 2);
            col_off = place(col == 7 ? 4 : col >= 4 ? 2 : 0, 1);
            place(es(int(vtype >> 5) & 3), 3);
            pos_off = place(es(pf), 3);
            if ((vtype & 0x800000u) && pf && count && count < 0x4000u) {
                const std::uint32_t key = texturing ? ((tex_hi << 24) | tex_lo) | 0x08000000u : 0u;
                Draw2D &g = out[key];
                ++g.n;
                const std::uint32_t isz = ifmt == 1 ? 1u : ifmt == 2 ? 2u : 4u, ia = iaddr | 0x08000000u, va = vaddr | 0x08000000u;
                for (std::uint32_t i = 0; i < count; i++) {
                    std::uint32_t idx = i;
                    if (ifmt) { const std::uint32_t a = ia + i * isz; if (!m.contains(a, isz)) break; idx = isz == 1 ? m.load8(a) : isz == 2 ? m.load16(a) : m.load32(a); }
                    const std::uint32_t v = va + idx * vs;
                    if (!m.contains(v, vs)) break;
                    float xy[2];
                    for (int k = 0; k < 2; k++) {
                        const std::uint32_t a = v + std::uint32_t(pos_off + k * es(pf));
                        xy[k] = pf == 1 ? float(std::int8_t(m.load8(a))) : pf == 2 ? float(std::int16_t(m.load16(a))) : m.loadf(a);
                    }
                    unsigned alpha = mat_alpha;
                    if (col_off >= 0) {
                        const std::uint32_t a = v + std::uint32_t(col_off);
                        if (col == 7) alpha = m.load32(a) >> 24;
                        else if (col == 6) alpha = (m.load16(a) >> 12) * 17u;
                        else if (col == 5) alpha = (m.load16(a) >> 15) * 255u;
                        else alpha = 255u;
                    }
                    g.x0 = std::min(g.x0, xy[0]); g.y0 = std::min(g.y0, xy[1]); g.x1 = std::max(g.x1, xy[0]); g.y1 = std::max(g.y1, xy[1]);
                    g.sx += xy[0]; g.sy += xy[1]; g.sa += alpha; ++g.verts;
                    g.v.push_back({v + std::uint32_t(pos_off), col_off >= 0 ? v + std::uint32_t(col_off) : 0u, std::uint8_t(pf), std::uint8_t(col_off >= 0 ? col : 0), xy[0], xy[1], alpha});
                }
                if (ifmt) iaddr += count * isz; else vaddr += count * vs;
            } else if (ifmt) iaddr += count * (ifmt == 1 ? 1u : ifmt == 2 ? 2u : 4u);
            else vaddr += count * vs;
            break;
        }
        default: break;
        }
        pc = next;
    }
    return out;
}
Summary2D g_2d_prev, g_2d_real, g_2d_extra;   // previous real frame, this real frame, this extra frame
Summary2D g_2d_prev2;                          // the real frame before the previous one
// Where a 2D group has rested (the same place for 30 real frames running): a slide that ends there
// is not carried on past it by the half step. The Stage 7 boss room's life bars slid in 4 px a real
// frame and stopped at their place; half the last step on put them 2 px past it for one picture
// (report_007 b104). ALJIBAXC_FPS60_2D_REST=0: off.
struct Rest2D { float x = 0, y = 0; unsigned still = 0; unsigned verts = 0; bool known = false; };
std::map<std::uint32_t, Rest2D> g_2d_rest;
constexpr unsigned kRestFrames = 30;
void learn_rest_2d(const Summary2D &now, const Summary2D &before, unsigned now_v, unsigned before_v) {
    for (const auto &[key, g] : now) {
        if (g.v.empty()) continue;
        Rest2D &r = g_2d_rest[key];
        const auto ib = before.find(key);
        const bool same = now_v - before_v == 2u && ib != before.end() && ib->second.v.size() == g.v.size() &&
                          ib->second.sx == g.sx && ib->second.sy == g.sy && ib->second.x0 == g.x0 && ib->second.y0 == g.y0;
        if (same) {
            if (++r.still >= kRestFrames) { r.known = true; r.x = g.v[0].x; r.y = g.v[0].y; r.verts = unsigned(g.v.size()); }
        } else r.still = 0;
    }
}
unsigned g_2d_real_v = 0, g_2d_prev_v = 0, g_2d_prev2_v = 0;   // their vblanks (a step is only measured between consecutive real frames)

// 2D draws moved or faded in tick 1 only (dialogue text scrolling, portraits fading,
// fade layers: report_005/006/009 of the stage 1 session) were drawn by the extra
// frame exactly as the real frame drew them, a 30 fps step. A texture's group of 2D
// vertices that the extra list draws exactly as the real one did, with as many
// vertices as in the real frame before, is put half a step on (position and alpha,
// A(n) + (A(n) - A(n-1)) / 2) in the extra list's vertex data. Not: steps over 48
// pixels or 96 alpha (a jump, a new line of text), vertices the real list drew from
// the same memory (static data, which would keep the change), held frames, and a
// group that did not move the same way in the step before (a one-off move: the
// pause menu's flame cursor jumps a line in one frame; put half a step on it went
// past the line and snapped back, found with the test harness).
// Nor the last step of a scroll (below). ALJIBAXC_FPS60_2D=0: off.
bool smooth_2d_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_2D");
    return on;
}
// Vertices the real list drew from the same memory (static buffers: the dialogue
// text) are changed too; their bytes are put back once the extra list has run
// (fps60_extra_list_done), so the game never sees the change.
struct SavedWord { std::uint32_t addr, value; };
std::vector<SavedWord> g_shared_saved;
void restore_shared(psprecomp::GuestMemory &m) {
    for (auto it = g_shared_saved.rbegin(); it != g_shared_saved.rend(); ++it) m.store32(it->addr, it->value);
    g_shared_saved.clear();
}
psprecomp::GuestMemory *g_mem = nullptr;
void save_shared_word(psprecomp::GuestMemory &m, std::uint32_t w) {
    if (std::none_of(g_shared_saved.begin(), g_shared_saved.end(), [&](const SavedWord &s) { return s.addr == w; })) g_shared_saved.push_back({w, m.load32(w)});
    g_mem = &m;
}
std::map<std::uint32_t, const char *> g_2d_why_by_key;   // why a group was left as it was (frame trace)
unsigned smooth_2d(psprecomp::Runtime &rt) {
    g_2d_why_by_key.clear();
    if (g_2d_real_v - g_2d_prev_v != 2u) return 0;
    auto &m = rt.memory();
    g_mem = &m;
    unsigned groups = 0;
    for (auto &[key, e] : g_2d_extra) {
        auto ir = g_2d_real.find(key), ip = g_2d_prev.find(key);
        if (ir == g_2d_real.end() || ip == g_2d_prev.end()) continue;
        const auto &r = ir->second.v, &p = ip->second.v, &x = e.v;
        if (x.size() != r.size() || p.size() != r.size() || r.empty()) { g_2d_why_by_key[key] = "vertex count changed"; continue; }
        bool same = true, moved = false, ok = true, shared = false;
        for (std::size_t i = 0; i < r.size() && same && ok; i++) {
            if (x[i].x != r[i].x || x[i].y != r[i].y || x[i].a != r[i].a || x[i].pf != r[i].pf || x[i].cf != r[i].cf) same = false;
            if (x[i].pos == r[i].pos) shared = true;
            const float dx = r[i].x - p[i].x, dy = r[i].y - p[i].y, da = float(r[i].a) - float(p[i].a);
            if (std::fabs(dx) > 48.0f || std::fabs(dy) > 48.0f || std::fabs(da) > 96.0f) ok = false;
            if (dx != 0.0f || dy != 0.0f || da != 0.0f) moved = true;
        }
        if (!same) {                                               // the extra frame moved it itself
            // Stepped in the draw (DXC decomp FPS39 step 8, state records 126-136: the loading
            // picture's fade, the stage title's columns and shifts, the results' lines, counts
            // of area 42): the extra draw took the step of the next real picture, so the
            // extra picture showed that picture early, a 30 fps step. Such a group moved in
            // the extra list by exactly the step between the last two real frames; it is put
            // back half way. A group that moves in both ticks is half a step on and does not
            // match. Not shared vertices, not eased steps (the menus' choice boxes), not
            // jumps. ALJIBAXC_FPS60_2D_DRAW_STEP=0: off.
            static const bool draw_step = fix_on("ALJIBAXC_FPS60_2D_DRAW_STEP");
            if (!draw_step || (x[0].pf != 2 && x[0].pf != 3)) continue;   // (ok and shared stop at the first change above)
            bool full = true, stepped = false;
            for (std::size_t i = 0; i < r.size() && full; i++) {
                const float dx = r[i].x - p[i].x, dy = r[i].y - p[i].y, da = float(r[i].a) - float(p[i].a);
                const float ex = x[i].x - r[i].x, ey = x[i].y - r[i].y, ea = float(x[i].a) - float(r[i].a);
                if (x[i].pf != r[i].pf || x[i].cf != r[i].cf || x[i].pos == r[i].pos) full = false;
                if (std::fabs(dx) > 48.0f || std::fabs(dy) > 48.0f || std::fabs(da) > 96.0f) full = false;
                if (std::fabs(ex - dx) > 0.5f || std::fabs(ey - dy) > 0.5f || std::fabs(ea - da) > 1.0f) full = false;
                stepped |= dx != 0.0f || dy != 0.0f || da != 0.0f;
            }
            if (!full || !stepped) continue;
            for (std::size_t i = 0; i < r.size(); i++) {
                const Vertex2D &v = x[i];
                const float nx = 0.5f * (r[i].x + x[i].x), ny = 0.5f * (r[i].y + x[i].y);
                if (v.pf == 2) { m.store16(v.pos, std::uint16_t(std::int16_t(std::lround(nx)))); m.store16(v.pos + 2, std::uint16_t(std::int16_t(std::lround(ny)))); }
                else { store_f(rt, v.pos, nx); store_f(rt, v.pos + 4, ny); }
                const long na = std::clamp(std::lround(0.5 * (double(r[i].a) + double(x[i].a))), 0L, 255L);
                if (v.cf == 7) m.store8(v.col + 3, std::uint8_t(na));
                else if (v.cf == 6) m.store16(v.col, std::uint16_t((m.load16(v.col) & 0x0FFFu) | (std::uint32_t((na + 8) / 17) << 12)));
            }
            ++groups;
            g_2d_why_by_key[key] = "stepped in the draw: put back half way";
            continue;
        }
        if (!moved) continue;
        if (!ok) { g_2d_why_by_key[key] = "a jump"; continue; }
        // A health bar's fill (8 wide down to y 139; the second player's 6 wide down to 138) moves in
        // tick 2 only: one that moved up to this real frame and not in the extra one has stopped, and
        // half a step on took it 1-2 px past its end for one picture (health_bars_half).
        if (scenes::on(scenes::kHealthBars, corrections_on())) {
            bool stopped = false;
            for (std::size_t i = 0; i + 1 < r.size() && !stopped; i++) {
                const float wide = r[i + 1].x - r[i].x, foot = r[i + 1].y;
                stopped = ((wide == 8.0f && foot == 139.0f) || (wide == 6.0f && foot == 138.0f)) && p[i + 1].y == foot &&
                          r[i].x == p[i].x && r[i].y != p[i].y && r[i + 1].pos == r[i].pos + 16u;
            }
            if (stopped) { g_2d_why_by_key[key] = "a health bar that has stopped"; continue; }
        }
        {   // moving steadily: the step before went the same way
            auto ip2 = g_2d_prev2.find(key);
            if (g_2d_prev_v - g_2d_prev2_v != 2u || ip2 == g_2d_prev2.end() || ip2->second.v.size() != r.size()) { g_2d_why_by_key[key] = "no step before"; continue; }
            const auto &q = ip2->second.v;
            double s1[3] = {}, s0[3] = {};
            for (std::size_t i = 0; i < r.size(); i++) {
                s1[0] += r[i].x - p[i].x; s1[1] += r[i].y - p[i].y; s1[2] += double(r[i].a) - double(p[i].a);
                s0[0] += p[i].x - q[i].x; s0[1] += p[i].y - q[i].y; s0[2] += double(p[i].a) - double(q[i].a);
            }
            const double dot = s1[0] * s0[0] + s1[1] * s0[1] + s1[2] * s0[2];
            const double l1 = std::sqrt(s1[0] * s1[0] + s1[1] * s1[1] + s1[2] * s1[2]), l0 = std::sqrt(s0[0] * s0[0] + s0[1] * s0[1] + s0[2] * s0[2]);
            if (l0 < 0.25 * l1 || dot < 0.5 * l0 * l1) { g_2d_why_by_key[key] = "a one-off move"; continue; }
            // Each vertex on its own: a title card's text settling (report_024 b184: the
            // stage name's last step moved some glyph vertices 4 px and others none, the
            // sums above looked steady) put half a step on shears the letters for one
            // frame. Every vertex must step as it did the step before, to within 1 px
            // (or half its step). ALJIBAXC_FPS60_2D_STEADY=0: sums only.
            static const bool steady = fix_on("ALJIBAXC_FPS60_2D_STEADY");
            if (steady) {
                bool uneven = false;
                for (std::size_t i = 0; i < r.size() && !uneven; i++) {
                    const double d1x = r[i].x - p[i].x, d1y = r[i].y - p[i].y, d0x = p[i].x - q[i].x, d0y = p[i].y - q[i].y;
                    if (std::fabs(d1x - d0x) > std::max(1.0, 0.5 * std::fabs(d0x)) || std::fabs(d1y - d0y) > std::max(1.0, 0.5 * std::fabs(d0y))) uneven = true;
                }
                if (uneven) { g_2d_why_by_key[key] = "vertices not stepping as before"; continue; }
            }
        }
        {   // A scroll that has arrived (report_037: a dialogue line leaving upwards had
            // faded out just as the text reached its place, and half a step on took it
            // 2 px past for a frame). Nothing else tells that the motion ends here: some
            // vertices have just reached alpha 0, and all of them moved as one.
            // ALJIBAXC_FPS60_2D_SCROLL_END=0: not looked for.
            static const bool scroll_end = fix_on("ALJIBAXC_FPS60_2D_SCROLL_END");
            bool gone = false, as_one = true;
            for (std::size_t i = 0; i < r.size(); i++) {
                gone |= r[i].a == 0 && p[i].a != 0;
                as_one &= r[i].x - p[i].x == r[0].x - p[0].x && r[i].y - p[i].y == r[0].y - p[0].y;
            }
            if (scroll_end && gone && as_one && (r[0].x != p[0].x || r[0].y != p[0].y)) { g_2d_why_by_key[key] = "a scroll that has arrived"; continue; }
        }
        if (x[0].pf != 2 && x[0].pf != 3) { g_2d_why_by_key[key] = "8-bit positions"; continue; }
        // How much of the half step it may take: no further than the place it has rested at.
        double part = 0.5;
        {
            static const bool rest_on = fix_on("ALJIBAXC_FPS60_2D_REST");
            const auto ir2 = g_2d_rest.find(key);
            if (rest_on && ir2 != g_2d_rest.end() && ir2->second.known && ir2->second.verts == r.size()) {
                const double d[2] = {double(r[0].x) - p[0].x, double(r[0].y) - p[0].y};
                const double at[2] = {double(r[0].x), double(r[0].y)}, home[2] = {ir2->second.x, ir2->second.y};
                for (int k = 0; k < 2; k++) {
                    if (d[k] == 0.0) continue;
                    const double t = (home[k] - at[k]) / d[k];
                    if (t >= 0.0 && t < part) part = t;
                }
                if (part < 0.5) g_2d_why_by_key[key] = "smoothed up to its resting place";
            }
        }
        for (std::size_t i = 0; i < r.size(); i++) {
            const Vertex2D &v = x[i];
            if (shared) {                                          // saved once per word, put back after the extra list
                const std::uint32_t words[3] = {v.pos & ~3u, (v.pos + 2u) & ~3u, v.col ? v.col & ~3u : 0u};
                for (const std::uint32_t w : words)
                    if (w && std::none_of(g_shared_saved.begin(), g_shared_saved.end(), [&](const SavedWord &s) { return s.addr == w; }))
                        g_shared_saved.push_back({w, m.load32(w)});
                if (v.pf == 3) g_shared_saved.push_back({v.pos + 4, m.load32(v.pos + 4)});
            }
            const float nx = r[i].x + float(part) * (r[i].x - p[i].x), ny = r[i].y + float(part) * (r[i].y - p[i].y);
            if (v.pf == 2) { m.store16(v.pos, std::uint16_t(std::int16_t(std::lround(nx)))); m.store16(v.pos + 2, std::uint16_t(std::int16_t(std::lround(ny)))); }
            else if (v.pf == 3) { store_f(rt, v.pos, nx); store_f(rt, v.pos + 4, ny); }
            const long na = std::clamp(std::lround(double(r[i].a) + part * (double(r[i].a) - double(p[i].a))), 0L, 255L);
            if (v.cf == 7) m.store8(v.col + 3, std::uint8_t(na));
            else if (v.cf == 6) m.store16(v.col, std::uint16_t((m.load16(v.col) & 0x0FFFu) | (std::uint32_t((na + 8) / 17) << 12)));
        }
        ++groups;
        if (shared) g_2d_why_by_key[key] = "smoothed (shared vertices: put back after the extra list)";
    }
    return groups;
}
// The 2D groups that changed between the real frames, or whose extra frame differs
// from the real one: where the extra frame sits between them. "share" is how far
// along the step from the previous real frame to this one the extra frame went on
// (0.5 is even; 0: it repeated the real frame, 30 fps).
void ft_2d() {
    auto vec = [](const Draw2D &g, float out[5]) {
        const double n = g.verts ? double(g.verts) : 1.0;
        out[0] = float(g.sx / n); out[1] = float(g.sy / n); out[2] = float(g.sa / n); out[3] = g.y0; out[4] = g.x0;
    };
    std::set<std::uint32_t> keys;
    for (auto &[k, g] : g_2d_real) keys.insert(k);
    for (auto &[k, g] : g_2d_extra) keys.insert(k);
    for (auto &[k, g] : g_2d_prev) keys.insert(k);
    for (const std::uint32_t k : keys) {
        auto ip = g_2d_prev.find(k), ir = g_2d_real.find(k), ie = g_2d_extra.find(k);
        const auto line = [&](const char *what, auto it, const Summary2D &s) {
            if (it == s.end()) { ft(" %s -", what); return; }
            const Draw2D &g = it->second; float v[5]; vec(g, v);
            ft(" %s n%u box %.0f,%.0f-%.0f,%.0f mid %.1f,%.1f a%.0f", what, g.n, double(g.x0), double(g.y0), double(g.x1), double(g.y1), double(v[0]), double(v[1]), double(v[2]));
        };
        bool changed = (ip == g_2d_prev.end()) != (ir == g_2d_real.end()) || (ie == g_2d_extra.end()) != (ir == g_2d_real.end());
        double share = -1;                         // -1: not measured (appeared, vanished or did not move between the real frames)
        if (!changed && ir != g_2d_real.end() && ip != g_2d_prev.end() && ie != g_2d_extra.end()) {
            float p[5], r[5], e[5]; vec(ip->second, p); vec(ir->second, r); vec(ie->second, e);
            double step2 = 0, dot = 0, off = 0;
            for (int i = 0; i < 5; i++) { step2 += double(r[i] - p[i]) * (r[i] - p[i]); dot += double(e[i] - r[i]) * (r[i] - p[i]); off += double(e[i] - r[i]) * (e[i] - r[i]); }
            if (step2 > 1e-6) { changed = true; share = dot / step2; if (share == -1) share = -1.0001; }
            else if (off > 1e-6) changed = true;
            if (ip->second.n != ir->second.n || ir->second.n != ie->second.n) changed = true;
        }
        if (!changed) continue;
        ft("  2d tex %08X", k);
        if (share != -1) ft(" share %.2f%s;", share, std::fabs(share) < 0.05 ? " (repeats the real frame: 30 fps)" : "");
        line("prev", ip, g_2d_prev); ft(" |"); line("real", ir, g_2d_real); ft(" |"); line("extra", ie, g_2d_extra);
        if (auto w = g_2d_why_by_key.find(k); w != g_2d_why_by_key.end()) ft(" [%s]", w->second);
        ft("\n");
    }
}

// ---- Judder meter -------------------------------------------------------------
// Measures, from the game's own state, how evenly each extra frame sits between
// the real frames around it: for the camera (eye, target), each actor's position
// (+0x90) and each actor's pose (model-space positions of its model's nodes,
// +0x120 of each), the share of the motion from real frame A(n) to A(n+1) that
// the extra frame B(n) covers. 50% is even. Below 25%: the extra frame lagged
// (the thing moved at 30 Hz); above 75%: it ran ahead; "off the path": B is
// not between A(n) and A(n+1) (a wrong pose or position). A = state at H1 (what
// the real frame drew); B = state just before the extra draw block.
// ALJIBAXC_JUDDER=1 (or --replay): on; "[judder]" lines every 600 frames and at exit.
struct JudderItem {
    std::vector<float> a, b;
    bool have_a = false, have_b = false;
    unsigned moving = 0, even = 0, lag = 0, ahead = 0, off = 0;
    double share_sum = 0;
};
std::map<std::string, JudderItem> g_judder;
bool judder_on() {
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_JUDDER"); return (e && *e == '1') || input_replay_active(); }();
    return on;
}
std::string actor_label(psprecomp::Runtime &rt, std::uint32_t actor) {
    const std::uint32_t pl = player00_object(rt);
    char buf[48];
    if (pl && actor == pl + 0x30) return "Richter";
    std::snprintf(buf, sizeof buf, "actor %08X", actor);
    return buf;
}
void judder_values(psprecomp::Runtime &rt, std::vector<std::pair<std::string, std::vector<float>>> &out) {
    auto &m = rt.memory();
    for (int v = 0; v < 2; v++) {
        std::vector<float> x(3);
        for (int k = 0; k < 3; k++) x[std::size_t(k)] = load_f(rt, kCamVecs[v] + std::uint32_t(k) * 4);
        out.push_back({v == 0 ? "camera eye" : "camera target", x});
    }
    for (const std::uint32_t a : g_known_actors) {
        if (!m.contains(a, 0x240u) || (m.load32(a + 0x130) & 1u) == 0u) continue;
        const std::string name = actor_label(rt, a);
        std::vector<float> pos(3);
        for (int k = 0; k < 3; k++) pos[std::size_t(k)] = load_f(rt, a + 0x90 + std::uint32_t(k) * 4);
        out.push_back({name + " position", pos});
        const std::uint32_t model = m.load32(a + 0x40);
        if (!model || !m.contains(model, 0x60u)) continue;
        const std::uint32_t list = m.load32(model + 0x18), n = m.load32(model + 0x2C);
        if (!list || n == 0u || n > 512u || !m.contains(list, n * 4u)) continue;
        std::vector<float> pose;
        for (std::uint32_t i = 0; i < n; i++) {
            const std::uint32_t node = m.load32(list + i * 4u);
            if (!node || !m.contains(node, 0x130u)) continue;
            for (std::uint32_t k = 0; k < 3; k++) pose.push_back(load_f(rt, node + 0x120 + k * 4));
        }
        char buf[24];
        std::snprintf(buf, sizeof buf, " pose (%08X)", model);
        out.push_back({name + buf, pose});
        // Richter's nodes one by one (a hand that shakes on its own hardly moves the
        // whole pose's numbers).
        if (name == "Richter")
            for (std::size_t i = 0; i + 2 < pose.size(); i += 3) {
                std::snprintf(buf, sizeof buf, " node %02zu", i / 3);
                out.push_back({name + buf, std::vector<float>(pose.begin() + long(i), pose.begin() + long(i) + 3)});
            }
    }
}
float judder_dist(const std::vector<float> &x, const std::vector<float> &y) {
    double d = 0;
    for (std::size_t i = 0; i < x.size(); i++) { const double e = double(x[i]) - double(y[i]); d += e * e; }
    return float(std::sqrt(d));
}
void judder_print(bool final_report) {
    std::vector<std::pair<double, std::string>> lines;
    unsigned moving = 0, even = 0;
    for (auto &[name, it] : g_judder) {
        moving += it.moving; even += it.even;
        if (it.moving < 10) continue;
        const double bad = double(it.lag + it.ahead + it.off) / it.moving;
        char buf[256];
        std::snprintf(buf, sizeof buf, "[judder] %-36s %5u moving frames: %3.0f%% even, %3.0f%% lagging, %3.0f%% ahead, %3.0f%% off the path; average share %2.0f%%",
                      name.c_str(), it.moving, 100.0 * it.even / it.moving, 100.0 * it.lag / it.moving, 100.0 * it.ahead / it.moving,
                      100.0 * it.off / it.moving, 100.0 * it.share_sum / it.moving);
        lines.push_back({bad, buf});
    }
    std::sort(lines.begin(), lines.end(), [](auto &x, auto &y) { return x.first > y.first; });
    std::fprintf(stderr, "[judder] %s: %u of %u moving samples even (%.1f%%); worst first:\n", final_report ? "final" : "so far", even, moving,
                 moving ? 100.0 * even / moving : 0.0);
    for (std::size_t i = 0; i < lines.size() && (final_report || i < 12); i++) std::fprintf(stderr, "%s\n", lines[i].second.c_str());
}
// sample: 'A' at H1 (a real frame), 'B' just before the extra draw.
void judder_sample(psprecomp::Runtime &rt, char which) {
    if (!judder_on() || !g_frame_at_60) return;
    std::vector<std::pair<std::string, std::vector<float>>> vals;
    judder_values(rt, vals);
    for (auto &[name, x] : vals) {
        JudderItem &it = g_judder[name];
        if (which == 'B') { it.b = x; it.have_b = it.have_a && it.a.size() == x.size(); continue; }
        if (it.have_a && it.have_b && it.a.size() == x.size() && it.b.size() == x.size()) {
            const float whole = judder_dist(it.a, x);
            const float scale = x.size() > 3 ? 0.02f * float(x.size() / 3) : 0.02f;   // ignore float noise
            if (whole > scale && whole < 400.0f * std::sqrt(float(x.size() / 3))) {
                const float d1 = judder_dist(it.a, it.b), d2 = judder_dist(it.b, x);
                const float share = d1 + d2 > 0 ? d1 / (d1 + d2) : 0.5f;
                static const char *watch = std::getenv("ALJIBAXC_JUDDER_WATCH");    // a name's prefix: every sample logged
                if (watch && name.rfind(watch, 0) == 0)
                    std::fprintf(stderr, "[judder-watch] vc %u %s: real step %.3f, extra frame %.3f + %.3f, share %.2f%s\n",
                                 kernel().vcount(), name.c_str(), whole, d1, d2, share, d1 + d2 > 1.3f * whole + scale ? " OFF" : "");
                ++it.moving;
                it.share_sum += share;
                if (d1 + d2 > 1.3f * whole + scale) ++it.off;
                else if (share < 0.25f) ++it.lag;
                else if (share > 0.75f) ++it.ahead;
                else ++it.even;
            }
        }
        it.a = x; it.have_a = true; it.have_b = false;
    }
    if (static const char *mw = std::getenv("ALJIBAXC_JUDDER_MOTIONS"); mw) {   // Richter's motions at each sample
        const std::uint32_t pl = player00_object(rt);
        if (pl) {
            auto &m = rt.memory();
            const std::uint32_t model = m.load32(pl + 0x30 + 0x40);
            std::string out;
            if (model && m.contains(model, 0x60u)) {
                const std::uint32_t list = m.load32(model + 0x28), n = m.load32(model + 0x3C);
                char buf[96];
                for (std::uint32_t i = 0; i < n && i < 8 && list && m.contains(list + i * 4, 4); i++) {
                    const std::uint32_t mo = m.load32(list + i * 4);
                    if (!mo || !m.contains(mo, 0x60u)) continue;
                    if (i >= 2) break;
                    std::snprintf(buf, sizeof buf, " [%u:", i);
                    out += buf;
                    for (std::uint32_t o = 0x00; o < 0x60; o += 4) {
                        const std::uint32_t w = m.load32(mo + o);
                        const float fv = std::bit_cast<float>(w);
                        if (std::isfinite(fv) && std::fabs(fv) > 1e-6f && std::fabs(fv) < 1e6f) std::snprintf(buf, sizeof buf, " %02X=%.3f", o, double(fv));
                        else std::snprintf(buf, sizeof buf, " %02X=%X", o, w);
                        out += buf;
                    }
                    out += "]";
                }
            }
            std::fprintf(stderr, "[motions] vc %u %c:%s\n", kernel().vcount(), which, out.c_str());
        }
    }
    static unsigned frames = 0;
    if (which == 'A' && ++frames % 600 == 0) judder_print(false);
}

// ALJIBAXC_TRACE_TICK2=vcount,file (diagnostics): at the first real frame from that
// vblank on, every 32-bit word of user RAM that tick 2 changed (H1 to H2), written
// as "address before after" lines: what the game moves only in its second tick.
std::vector<std::uint8_t> g_tick2_before;
int g_tick2_state = 0;   // 0 waiting, 1 snapshot taken, 2 done
void trace_tick2_h1(psprecomp::Runtime &rt) {
    static const char *spec = std::getenv("ALJIBAXC_TRACE_TICK2");
    if (!spec || g_tick2_state != 0 || kernel().vcount() < unsigned(std::atoi(spec))) return;
    g_tick2_before.resize(kUserRamSize);
    rt.memory().copy_out(kUserRam, std::span<std::uint8_t>(g_tick2_before.data(), g_tick2_before.size()));
    g_tick2_state = 1;
}
void trace_tick2_h2(psprecomp::Runtime &rt) {
    static const char *spec = std::getenv("ALJIBAXC_TRACE_TICK2");
    if (!spec || g_tick2_state != 1) return;
    g_tick2_state = 2;
    const char *comma = std::strchr(spec, ',');
    std::FILE *f = std::fopen(comma ? comma + 1 : "tick2.txt", "w");
    if (!f) return;
    std::vector<std::uint8_t> after(kUserRamSize);
    rt.memory().copy_out(kUserRam, std::span<std::uint8_t>(after.data(), after.size()));
    unsigned n = 0;
    for (std::size_t o = 0; o + 4 <= after.size(); o += 4) {
        std::uint32_t a, b; std::memcpy(&a, g_tick2_before.data() + o, 4); std::memcpy(&b, after.data() + o, 4);
        if (a != b) { std::fprintf(f, "%08X %08X %08X\n", unsigned(kUserRam + o), a, b); ++n; }
    }
    std::fclose(f);
    std::fprintf(stderr, "[tick2] vblank %u: %u words changed in tick 2\n", kernel().vcount(), n);
}

// Projectiles (Dracula's dark orbs and fireballs, found in a replay of his fight):
// game objects with their position at +0x00 (x y z, w = 1.0), a copy at +0x10, the
// previous position at +0x5C, and bounds of -1e6 -1e6 1e6 1e6 at +0x8C (characters
// have none). The orbs move in the game's second tick only, so the extra frame
// showed them where the next real frame would and the real frame barely moved:
// a step every other frame. In the extra frame such an object is drawn half way
// from this real frame's place to the one tick 2 gave it; one that moved in tick 1
// only goes on half a step. Found by a scan of the object heap at each real frame.
// ALJIBAXC_FPS60_PROJECTILES=0: off. ALJIBAXC_TRACE_PROJECTILES=1: counts.
struct ProjectileHistory { float now[3]{}, prev[3]{}, tick2[3]{}; unsigned frames = 0; unsigned seen = 0; bool has_tick2 = false; };
std::map<std::uint32_t, ProjectileHistory> g_projectiles;
unsigned g_projectile_frame = 0;
std::vector<float> g_anim_t2, g_anim_t2_prev;   // the effect region after tick 2 (this frame, the last)
constexpr std::uint32_t kObjHeapLo = 0x09000000u, kObjHeapHi = 0x0A000000u;
constexpr std::uint32_t kPopName0 = 0x6B736154u, kPopName1 = 0x726F6353u, kPopName2 = 0x706F5065u;   // "Task" "Scor" "ePop" (see update_score_pops)
std::vector<std::uint32_t> g_scanned_pops;    // score pops found by update_projectiles' heap pass
unsigned g_scanned_pops_v = ~0u;              // at this vblank
bool is_projectile(const psprecomp::GuestMemory &m, std::uint32_t a) {
    return m.load32(a + 0x8C) == 0xC97423F0u && m.load32(a + 0x90) == 0xC97423F0u && m.load32(a + 0x94) == 0x497423F0u &&
           m.load32(a + 0x98) == 0x497423F0u && m.load32(a + 0x0C) == 0x3F800000u && m.load32(a + 0x1C) == 0x3F800000u;
}
void update_projectiles(psprecomp::Runtime &rt) {
    static const bool on = fix_on("ALJIBAXC_FPS60_PROJECTILES");
    if (!on) return;
    auto &m = rt.memory();
    ++g_projectile_frame;
    // The whole heap is scanned every 4th real frame (new projectiles); in between
    // only the ones already known are followed (a scan costs about 1 ms).
    std::vector<std::uint32_t> found;
    if (g_projectile_frame % 4u == 1u) {
        // Through a raw pointer (16 MB in 16-byte steps): with the checked load32 this
        // scan and the score pops' were the biggest host costs of a 60 fps frame
        // (Test harness profile, 2026-12-04: a quarter of the time outside the renderer).
        // One pass finds the score pops too (update_score_pops, right after, takes them).
        if (const std::uint8_t *heap = m.raw_pointer(kObjHeapLo, kObjHeapHi - kObjHeapLo)) {
            auto w = [heap](std::uint32_t off) { std::uint32_t v; std::memcpy(&v, heap + off, 4); return v; };
            g_scanned_pops.clear();
            for (std::uint32_t o = 0; o + 0x30u <= kObjHeapHi - kObjHeapLo; o += 16u) {
                const std::uint32_t w0 = w(o);
                if (w0 == kPopName0 && w(o + 4) == kPopName1 && w(o + 8) == kPopName2) g_scanned_pops.push_back(kObjHeapLo + o);
                if (o + 0xA0u <= kObjHeapHi - kObjHeapLo && w(o + 0x8C) == 0xC97423F0u && w(o + 0x90) == 0xC97423F0u &&
                    w(o + 0x94) == 0x497423F0u && w(o + 0x98) == 0x497423F0u && w(o + 0x0C) == 0x3F800000u && w(o + 0x1C) == 0x3F800000u)
                    found.push_back(kObjHeapLo + o);
            }
            g_scanned_pops_v = kernel().vcount();
        } else
            for (std::uint32_t a = kObjHeapLo; a + 0xA0u <= kObjHeapHi; a += 16u)
                if (m.load32(a + 0x8C) == 0xC97423F0u && is_projectile(m, a)) found.push_back(a);
    } else {
        for (const auto &[a, h] : g_projectiles)
            if (h.seen + 1u == g_projectile_frame && is_projectile(m, a)) found.push_back(a);
    }
    for (const std::uint32_t a : found) {
        ProjectileHistory &h = g_projectiles[a];
        if (h.seen + 1u != g_projectile_frame) { h.frames = 0; h.has_tick2 = false; }   // new, or gone for a while
        std::memcpy(h.prev, h.now, sizeof h.now);
        for (int k = 0; k < 3; k++) h.now[k] = load_f(rt, a + std::uint32_t(k) * 4);
        if (h.frames < 2) ++h.frames;
        h.seen = g_projectile_frame;
    }
    if (g_projectiles.size() > 512)
        for (auto it = g_projectiles.begin(); it != g_projectiles.end();) it = it->second.seen != g_projectile_frame ? g_projectiles.erase(it) : std::next(it);
}
unsigned place_projectiles(psprecomp::Runtime &rt) {
    static const bool on = fix_on("ALJIBAXC_FPS60_PROJECTILES");
    if (!on) return 0;
    auto &m = rt.memory();
    unsigned placed = 0;
    for (const auto &[a, h] : g_projectiles) {
        if (h.seen != g_projectile_frame || !is_projectile(m, a)) continue;
        float cur[3], out[3];
        bool tick2 = false, ok = true;
        for (int k = 0; k < 3; k++) {
            cur[k] = load_f(rt, a + std::uint32_t(k) * 4);
            if (!std::isfinite(cur[k])) ok = false;
            if (cur[k] != h.now[k]) tick2 = true;
        }
        if (!ok) continue;
        static const bool trace_pos = std::getenv("ALJIBAXC_TRACE_PROJECTILE_POS") != nullptr;
        if (trace_pos) std::fprintf(stderr, "[proj] %08X v%u now %.2f cur(tick2) %.2f prev %.2f y %.2f\n", a, kernel().vcount(), double(h.now[0]), double(cur[0]), double(h.prev[0]), double(h.now[1]));
        // Tick 1 moved it too (since the last frame's tick 2): it moves every tick
        // (the fireballs: +6.2 in each), and tick 2's place is the true one for the
        // extra frame. Halving it drew them at uneven quarter and three-quarter steps.
        bool tick1 = false;
        if (h.has_tick2) for (int k = 0; k < 3; k++) if (h.now[k] != h.tick2[k]) tick1 = true;
        std::memcpy(const_cast<ProjectileHistory &>(h).tick2, cur, sizeof cur);
        const_cast<ProjectileHistory &>(h).has_tick2 = true;
        if (tick2 && tick1) continue;
        if (!tick2 && !tick1 && h.has_tick2) continue;            // standing still
        float d2 = 0;
        for (int k = 0; k < 3; k++) {
            const float d = tick2 ? cur[k] - h.now[k] : (h.frames >= 2 ? h.now[k] - h.prev[k] : 0.0f);
            d2 += d * d;
            out[k] = tick2 ? h.now[k] + 0.5f * d : h.now[k] + 0.5f * d;
        }
        if (d2 == 0.0f || d2 > 120.0f * 120.0f) continue;          // still, or a jump
        for (int k = 0; k < 3; k++) { jstore_f(rt, a + std::uint32_t(k) * 4, out[k]); jstore_f(rt, a + 0x10u + std::uint32_t(k) * 4, out[k]); }
        ++placed;
    }
    return placed;
}

// The score that floats up from a money bag ("100", "400"...): a task named
// "TaskScorePop" whose height above the pick-up place (+0x24 from the name, a
// float) is raised by its draw code, once per drawn frame: the extra frame's draw
// is thrown away with its RAM, so the number rose at 30 fps. Found by its name in
// the object heap (16-byte steps, every 4th real frame; the known ones followed
// every frame); in the extra frame its height is half a frame's rise further.
// ALJIBAXC_FPS60_SCORE_POP=0: off.
struct ScorePopHistory { float now{}, prev{}; unsigned seen{}, frames{}; };
std::unordered_map<std::uint32_t, ScorePopHistory> g_score_pops;
unsigned g_score_pop_frame = 0;
constexpr std::uint32_t kPopHeight = 0x24u;
bool is_score_pop(psprecomp::GuestMemory &m, std::uint32_t a) {
    return m.load32(a) == kPopName0 && m.load32(a + 4) == kPopName1 && m.load32(a + 8) == kPopName2;
}
const bool g_score_pop_on = fix_on("ALJIBAXC_FPS60_SCORE_POP");
void update_score_pops(psprecomp::Runtime &rt) {
    if (!g_score_pop_on) return;
    auto &m = rt.memory();
    ++g_score_pop_frame;
    std::vector<std::uint32_t> found;
    if (g_score_pop_frame % 4u == 1u) {
        if (g_scanned_pops_v == kernel().vcount() && g_scanned_pops_v != ~0u) found = g_scanned_pops;   // found by update_projectiles' pass
        else if (const std::uint8_t *heap = m.raw_pointer(kObjHeapLo, kObjHeapHi - kObjHeapLo)) {   // see update_projectiles
            auto w = [heap](std::uint32_t off) { std::uint32_t v; std::memcpy(&v, heap + off, 4); return v; };
            for (std::uint32_t o = 0; o + 0x30u <= kObjHeapHi - kObjHeapLo; o += 16u)
                if (w(o) == kPopName0 && w(o + 4) == kPopName1 && w(o + 8) == kPopName2) found.push_back(kObjHeapLo + o);
        } else
            for (std::uint32_t a = kObjHeapLo; a + 0x30u <= kObjHeapHi; a += 16u)
                if (m.load32(a) == kPopName0 && is_score_pop(m, a)) found.push_back(a);
    } else {
        for (const auto &[a, h] : g_score_pops)
            if (h.seen + 1u == g_score_pop_frame && is_score_pop(m, a)) found.push_back(a);
    }
    for (const std::uint32_t a : found) {
        ScorePopHistory &h = g_score_pops[a];
        if (h.seen + 1u != g_score_pop_frame) h.frames = 0;
        h.prev = h.now;
        h.now = load_f(rt, a + kPopHeight);
        if (h.frames < 2) ++h.frames;
        h.seen = g_score_pop_frame;
    }
    if (g_score_pops.size() > 64)
        for (auto it = g_score_pops.begin(); it != g_score_pops.end();) it = it->second.seen != g_score_pop_frame ? g_score_pops.erase(it) : std::next(it);
}
unsigned place_score_pops(psprecomp::Runtime &rt) {
    if (!g_score_pop_on) return 0;
    auto &m = rt.memory();
    unsigned placed = 0;
    for (const auto &[a, h] : g_score_pops) {
        if (h.seen != g_score_pop_frame || h.frames < 2 || !is_score_pop(m, a)) continue;
        const float cur = load_f(rt, a + kPopHeight), step = h.now - h.prev;
        if (cur != h.now || !std::isfinite(step) || step == 0.0f || std::fabs(step) > 64.0f) continue;   // tick 2 moved it, or still, or a jump
        jstore_f(rt, a + kPopHeight, h.now + 0.5f * step);
        ++placed;
    }
    return placed;
}

// TaskSubWeapon's data is an object of its own, pointed at from +0x40 (the offsets below
// are from it). It usually lies right after the task, at +0xC0, but in a long session
// the heap puts it elsewhere: reading the task itself then found nothing, and the Stop
// Watch and Cross fixes silently stopped working (report_006, Item Crash in stage 3).
std::uint32_t sub_weapon_data(psprecomp::GuestMemory &m, std::uint32_t task) {
    const std::uint32_t d = m.load32(task + 0x40u);
    return d && m.contains(d, 0x500u) ? d : 0u;
}

// The Stop Watch's circles (regular use and Item Crash). TaskSubWeapon (+0x44: 6 use,
// 14 Item Crash) keeps the ring's centre (the camera's target) and twelve circles, each
// with its place from that centre. Both ticks move the circles, so tick 2 leaves them
// half way to the next real frame, but the centre stays that of the real frame's camera,
// while the extra frame's camera is half way to the next one: the whole ring shook
// against the screen while the camera moved, flying circles included (report_008..013).
// Before the extra draw (undone with its RAM) the centre takes the camera's step, and
// the matrix pass leaves these circles as they are. ALJIBAXC_FPS60_STOPWATCH=0: off.
struct RingLayout { std::uint32_t stride, centre; };
constexpr RingLayout kRingUse{0x20u, 0x200u}, kRingCrash{0x50u, 0x440u};
constexpr std::uint32_t kRingCircles = 0x50u;
constexpr BootAddr kRingTasks = kBase + 0x2EE950u;            // the task list (debug_objects.cpp)
constexpr BootAddr kSubWeaponVtable = kBase + 0x2EC80Cu;
const bool g_ring_on = fix_on("ALJIBAXC_FPS60_STOPWATCH");

void place_stopwatch(psprecomp::Runtime &rt) {
    g_ring_places.clear();
    g_ring_left = 0;
    if (!g_ring_on || g_hold_cut || g_after_cut_frame) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks), code = 0;
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u))
        if (m.load32(t) == kSubWeaponVtable) {
            code = m.load32(t + 0x44u);
            if (code == 6u || code == 14u) break;
        }
    if (code != 6u && code != 14u) return;
    t = sub_weapon_data(m, t);
    if (!t) return;
    const RingLayout &l = code == 6u ? kRingUse : kRingCrash;
    float centre[3];
    for (int k = 0; k < 3; ++k) centre[k] = load_f(rt, t + l.centre + std::uint32_t(k) * 4u);
    // Only a centre that is the camera's target: otherwise this is not the ring.
    if (!(std::fabs(centre[0] - g_cam_now[1][0]) < 1.0f && std::fabs(centre[1] - g_cam_now[1][1]) < 1.0f)) return;
    for (int k = 0; k < 3; ++k) {
        centre[k] += g_cam_drawn_step[k];
        jstore_f(rt, t + l.centre + std::uint32_t(k) * 4u, centre[k]);
    }
    for (unsigned i = 0; i < 12u; ++i) {
        const std::uint32_t a = t + kRingCircles + i * l.stride;
        g_ring_places.push_back({centre[0] + load_f(rt, a), centre[1] + load_f(rt, a + 4u), centre[2] + load_f(rt, a + 8u)});
    }
}

// The Cross Item Crash's last cross (TaskSubWeapon, +0x44 = 12): a mesh that rises
// in the middle of the view. Its place (data +0x50, on the play plane; the draw projects
// it from the camera's eye to its depth) takes the camera's x in tick 1, and data +0x380
// keeps tick 1's copy; tick 2 only raises it. The extra frame's camera is half a step
// on, so the cross stayed almost still sideways and zigzagged while Richter walked
// (report_002 after the Stop Watch reports). While it is still rising, its x takes the
// camera's step; once it reaches the camera's height the game leaves it where it is.
// ALJIBAXC_FPS60_ITEM_CROSS=0: off.
const bool g_item_cross_on = fix_on("ALJIBAXC_FPS60_ITEM_CROSS");

void place_item_cross(psprecomp::Runtime &rt) {
    if (!g_item_cross_on || g_hold_cut || g_after_cut_frame || g_cam_drawn_step[0] == 0.0f) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 12u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d) continue;
        const float x = load_f(rt, d + 0x50u), y = load_f(rt, d + 0x54u);
        // Only a cross that sits at the camera's x and has not arrived yet.
        if (!(std::fabs(load_f(rt, d + 0x380u) - g_cam_now[1][0]) < 1.0f && std::fabs(x - g_cam_now[1][0]) < 1.0f)) continue;
        if (!(y < g_cam_now[1][1] - 0.5f)) continue;
        jstore_f(rt, d + 0x50u, x + g_cam_drawn_step[0]);
    }
}

// Maria's Musical Notes Item Crash (TaskSubWeapon, +0x44 = 13; its update is 0x11B934):
// ten notes, 0x40 bytes each from data +0x50, their place first. Every tick puts each note
// that has arrived (+0x8D of the note's record base, or any later state, data +0x2D0) at a
// fixed place in the camera's view rectangle. The camera moves in tick 1 only, so tick 2
// leaves the notes in the real frame's view while the extra frame's is half a step on: they
// shook sideways while the screen scrolled (report_024: 2.1 px in every extra frame, the
// 6.45 units of the camera's half step). They take the camera's step; a note still flying in
// (state 0, not arrived) moves in the world and is left alone.
// ALJIBAXC_FPS60_NOTES_CRASH=0: off.
void place_item_notes(psprecomp::Runtime &rt) {
    if (g_hold_cut || g_after_cut_frame || (g_cam_drawn_step[0] == 0.0f && g_cam_drawn_step[1] == 0.0f)) return;
    if (!scenes::on(scenes::kNotesCrash, corrections_on())) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 13u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d) continue;
        const std::uint32_t state = m.load32(d + 0x2D0u);
        if (state != 0u && state != 2u && state != 3u) continue;   // 4: over, no longer placed
        for (std::uint32_t n = 0; n < 10u; ++n) {
            const std::uint32_t r = d + n * 0x40u;
            if (state == 0u && m.load8(r + 0x8Du) == 0u) continue;
            for (std::uint32_t k = 0; k < 2u; ++k) {
                const float at = load_f(rt, r + 0x50u + k * 4u);
                jstore_f(rt, r + 0x50u + k * 4u, at + g_cam_drawn_step[k]);
            }
            scenes::acted(scenes::kNotesCrash, kernel().vcount());
        }
    }
}

// Maria's Cardinal (Phoenix) Item Crash, TaskSubWeapon +0x44 = 9: while data byte +0x2FF is
// set, 116394 lays ten fireball places at data +0x320 (0x30 apart) around the middle of the
// view, in both ticks. The camera moves in tick 1 only, so tick 2 leaves them in the real
// frame's view while the extra frame's camera is half a step on; the rule for camera
// followers misses them, since they also move on their own. On the raft of area 66 they lay
// 6.0 and 1.8 px off the middle in extra pictures, 0.1 and 0.0 with the camera's step
// (DXC decomp FPS22, change 11). ALJIBAXC_FPS60_PHOENIX_FIREBALLS=0: off.
void place_phoenix_fireballs(psprecomp::Runtime &rt) {
    if (g_hold_cut || g_after_cut_frame || (g_cam_drawn_step[0] == 0.0f && g_cam_drawn_step[1] == 0.0f)) return;
    if (!scenes::on(scenes::kPhoenixFireballs, corrections_on())) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 9u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d || m.load8(d + 0x2FFu) == 0u) continue;
        for (std::uint32_t n = 0; n < 10u; ++n)
            for (std::uint32_t k = 0; k < 2u; ++k) {
                const std::uint32_t at = d + 0x320u + n * 0x30u + k * 4u;
                jstore_f(rt, at, load_f(rt, at) + g_cam_drawn_step[k]);
            }
        scenes::acted(scenes::kPhoenixFireballs, kernel().vcount());
    }
}

// The same crash, Maria let go by the Phoenix: in state +0x2FD = 10 the game lowers her by
// the rise of her bone hd00 (1160B4; its last value at data +0x2F0), in the tick that poses
// her. The extra frame posed her half way and left her place, so she stood 10.7 px high for a
// picture (116.1 against 83.8). Before the extra draw (undone with its RAM): her bone's height
// above her place from 038900 and 021898, and her +0x14 lowered by its difference to +0x2F0;
// the draw rebuilds her matrix (DXC decomp FPS22, change 12). Calls then(ctx) when done.
// Returns false, having called nothing, when there is nothing to do.
// ALJIBAXC_FPS60_PHOENIX_RELEASE=0: off.
constexpr BootAddr kBoneIndex = kBase + 0x38900u, kBoneOf = kBase + 0x21898u;   // a bone's index by name, a model's bone by index
constexpr BootAddr kBoneHd00 = kBase + 0x2C8CECu;                                // the name "hd00"
bool phoenix_release(psprecomp::Runtime &rt, AllegrexContext &ctx, std::function<void(AllegrexContext &)> then) {
    if (!scenes::on(scenes::kPhoenixRelease, corrections_on())) return false;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 9u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d || m.load8(d + 0x2FDu) != 10u || m.load8(d + 0x2FEu) != 0u || !(load_f(rt, d + 0x16Cu) < 9.0f)) return false;
        const std::uint32_t obj = m.load32(d + 0x24u);
        if (!m.contains(obj, 0xA0u)) return false;
        const std::uint32_t model = m.load32(obj + 0x40u);
        if (!model) return false;
        scenes::acted(scenes::kPhoenixRelease, kernel().vcount());
        kernel().call_guest(ctx, kBoneIndex, {obj, kBoneHd00, 0, 0}, [&rt, d, obj, model, then](AllegrexContext &c, std::uint32_t index) {
            kernel().call_guest(c, kBoneOf, {model, index, 0, 0}, [&rt, d, obj, then](AllegrexContext &c2, std::uint32_t bone) {
                if (bone && rt.memory().contains(bone, 0x130u)) {
                    float y = load_f(rt, obj + 0x94u);
                    for (std::uint32_t k = 0; k < 3u; ++k) y += load_f(rt, obj + 0x64u + k * 0x10u) * load_f(rt, bone + 0x120u + k * 4u);
                    const float height = y - load_f(rt, obj + 0x94u), was = load_f(rt, d + 0x2F0u);
                    if (std::fabs(height - was) < 200.0f) jstore_f(rt, obj + 0x14u, load_f(rt, obj + 0x14u) - (height - was));
                }
                then(c2);
            });
        });
        return true;
    }
    return false;
}

// The green knight's iron ball (enemy 25, model e37, stage 5 area 77). Its +0x2A8 callback
// 1C7940 moves the four points of the chain (actor +0x50, 12 bytes apart) in both ticks and
// then makes joints 13 to 17 from them: tick 2 already holds the points half way. The pose
// at half a step lost those joints, CODE_BONES put back tick 2's, which hang on tick 2's
// hand, and BONE_LEARNED shifted single bones in the list: at a throw the chain hung loose
// beside the hand for a picture (report_030 b172). Before the extra draw (undone with its
// RAM) the callback runs once more on the half-pose hand with the moving parts switched off
// (bits 3 to 5 of actor +0x8D, steps (0, 21.7778, 0) cancelling gravity, the ten link
// shares at 2339E0 zero), so it only turns the points into joints; CODE_BONES leaves those
// joints alone. Mean error of the chain 6.56 -> 4.21 in a scripted fight, real pictures
// equal (DXC decomp FPS26, change 15). BONE_LEARNED, wrong in all 597 scored cases on
// scenery of area 0, is off with it unless set. ALJIBAXC_FPS60_KNIGHT_CHAIN=0: off.
constexpr BootAddr kEnemyVtable = kBase + 0x2EC608u, kChainCallback = kBase + 0x1C7940u, kChainShares = kBase + 0x2339E0u;
bool knight_chain_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_KNIGHT_CHAIN");
    return on;
}
// Each living enemy 25 with its chain: the task (actor at +0x40).
template <class F> void for_each_chain_knight(psprecomp::GuestMemory &m, F f) {
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        const std::uint32_t a = t + 0x40u;
        if (m.load32(t) != kEnemyVtable || m.load8(t + 0x30u) != 0x25u || m.load32(a + 0x2A8u) != kChainCallback ||
            (m.load8(a + 0x8Du) & 0x80u) == 0u) continue;
        f(t, a);
    }
}
// The node addresses of joints 13 to 17 of every such knight (CODE_BONES leaves them alone).
std::vector<std::uint32_t> chain_joint_nodes(psprecomp::Runtime &rt) {
    std::vector<std::uint32_t> nodes;
    if (!knight_chain_on()) return nodes;
    auto &m = rt.memory();
    for_each_chain_knight(m, [&](std::uint32_t, std::uint32_t a) {
        const std::uint32_t obj = m.load32(a + 0xB4u);
        if (!m.contains(obj, 0x44u)) return;
        const std::uint32_t model = m.load32(obj + 0x40u);
        if (!m.contains(model, 0x1Cu)) return;
        const std::uint32_t table = m.load32(model + 0x18u);
        if (!m.contains(table, 18u * 4u)) return;
        for (std::uint32_t k = 13u; k < 18u; ++k) nodes.push_back(m.load32(table + k * 4u));
    });
    return nodes;
}
// Bones the game bends itself (DXC decomp FPS21, FPS29, FPS36, change 10). 068D08 calls an
// actor's +0x2A8 callback right after its pose; some turn or move bones of the pose (a joint
// toward the player, a wheel). The half-step pose lost that bend, and CODE_BONES put back tick
// 2's bent nodes, which belong to tick 2's pose. For callbacks that write bones and keep nothing
// from call to call, the callback runs once more before the extra draw (undone with its RAM),
// on the half pose, with 2EE488 at 0 (kind 27 bends in phase 0 only); CODE_BONES leaves that
// model's nodes as posed. Those that keep values (hanging points, trails, timers: a third call
// moves them too far) stay on the old path, as does enemy 25 (KNIGHT_CHAIN).
// ALJIBAXC_FPS60_BEND_CALLBACKS=0: off.
// Those that keep values from call to call get them back first (FPS29, "What the callbacks
// keep"): saved at H1, after tick 1 and before tick 2's call, and put back before the extra
// call, so it repeats tick 2's step on the half pose (BEND_STATEFUL; =0: such callbacks keep the
// old path). Offsets are from the work block, enemy +0x10. Kind 31 bends in phase 0 only and
// leaves its bones alone while its last angle (work +0x50) equals its target (+0x4C): it gets
// the angle from the end of the frame before, as tick 1's call found it. Enemy 07 (counters of
// unknown size), enemy 0F (a second callback, +0x2B0) and enemy 25 (KNIGHT_CHAIN) stay out.
struct BendRange { std::uint32_t at, size; bool absolute; };
struct BendSpec { std::uint32_t callback; std::array<BendRange, 2> keep; bool angle31; };
constexpr BendSpec kBendCallbacks[] = {
    {0x0BA608u, {}, false},                                  // enemies 0C, 3F, 45, 46: a joint turned in both ticks
    {0x0D1440u, {}, false},                                  // kinds 05, 10
    {0x0D1B50u, {}, false},                                  // kinds 06, 11
    {0x203C9Cu, {}, false},                                  // kind 27: bone 3 moved, phase 0 only
    {0x1074BCu, {}, false},                                  // boss part 07: a chain turned by a wave, phase 0
    {0x18EF38u, {}, false},                                  // boss part 0B: bone 6 toward the player, phase 0
    {0x1D5D7Cu, {}, false},                                  // kind 70: four bones, phase 0
    {0x1FC94Cu, {}, false},                                  // kind 7F: bone 3 turned, phase 0
    {0x1E9420u, {}, false},                                  // boss parts 14 to 17 (area 88), both ticks
    {0x213AE0u, {}, false},                                  // boss part 1F: sets mask 400, the same each call
    {0x093104u, {{{0x08u, 0x18u, false}}}, false},          // enemy 00: six times at work +8
    {0x067B20u, {{{0x08u, 0x18u, false}}}, false},          // enemy 01
    {0x093AB0u, {{{0x08u, 0x18u, false}}}, false},          // enemy 02
    {0x0AC2CCu, {{{0x08u, 0x10u, false}}}, false},          // enemy 05: four times
    {0x19C6BCu, {{{0x14u, 0x20u, false}}}, false},          // enemy 1B: eight angles at work +0x14
    {0x0B5C78u, {{{0x10u, 0x04u, false}, {0x484D00u, 0xE10u, true}}}, false},   // boss part 02: its time, the trail of 100 places
    {0x1754ECu, {{{0x08u, 0x28u, false}, {0x30u, 0x28u, false}}}, false},       // kind 0E: five hanging points, their speeds
    {0x1C2AB8u, {{{0x08u, 0x18u, false}, {0x30u, 0x18u, false}}}, false},       // kind 2F: three hanging points, their speeds
    {0x1D18CCu, {}, true},                                   // kind 31: a wheel, phase 0
};
struct BendJob { std::uint32_t enemy, callback, model; };
std::vector<BendJob> g_bend_jobs;     // this extra frame's, found when its poses are final
std::unordered_map<std::uint32_t, std::vector<std::uint8_t>> g_bend_saved;   // enemy -> its kept values at H1
std::unordered_map<std::uint32_t, std::uint32_t> g_angle31_now, g_angle31_before;   // kind 31: work +0x50 at the end of a frame
const BendSpec *bend_spec(std::uint32_t callback) {
    for (const BendSpec &b : kBendCallbacks) if (callback == std::uint32_t(kBase + b.callback)) return &b;
    return nullptr;
}
bool bend_keeps(const BendSpec &b) { return b.keep[0].size != 0u || b.angle31; }
bool bend_stateful_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_BEND_STATEFUL");
    return on;
}
// At H1 of a real frame (after tick 1): the kept values; kind 31's angle moves on a frame.
void note_bend_h1(psprecomp::Runtime &rt) {
    g_bend_saved.clear();
    g_angle31_before.swap(g_angle31_now);
    g_angle31_now.clear();
    if (!fix_on("ALJIBAXC_FPS60_BEND_CALLBACKS") || !bend_stateful_on()) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x400u); ++i, t = m.load32(t + 4u)) {
        const std::uint32_t a = t + 0x40u;
        const BendSpec *b = bend_spec(m.load32(a + 0x2A8u));
        if (!b || b->keep[0].size == 0u) continue;
        std::vector<std::uint8_t> bytes;
        for (const BendRange &r : b->keep) {
            if (r.size == 0u) continue;
            const std::uint32_t at = r.absolute ? std::uint32_t(kBase + r.at) : a + 0x10u + r.at;
            const std::size_t n = bytes.size();
            bytes.resize(n + r.size);
            m.copy_out(at, std::span<std::uint8_t>(bytes.data() + n, r.size));
        }
        g_bend_saved[a] = std::move(bytes);
    }
}
// At H2 (after tick 2): kind 31's angle, which tick 1 of the next frame will find.
void note_bend_h2(psprecomp::Runtime &rt) {
    if (!fix_on("ALJIBAXC_FPS60_BEND_CALLBACKS") || !bend_stateful_on()) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x400u); ++i, t = m.load32(t + 4u)) {
        const std::uint32_t a = t + 0x40u;
        const BendSpec *b = bend_spec(m.load32(a + 0x2A8u));
        if (b && b->angle31) g_angle31_now[a] = m.load32(a + 0x10u + 0x50u);
    }
}
void collect_bend_jobs(psprecomp::Runtime &rt, const std::vector<std::pair<std::uint32_t, float>> &reposed) {
    g_bend_jobs.clear();
    static const bool on = fix_on("ALJIBAXC_FPS60_BEND_CALLBACKS");
    if (!on) return;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x400u); ++i, t = m.load32(t + 4u)) {
        const std::uint32_t a = t + 0x40u, cb = m.load32(a + 0x2A8u);
        const BendSpec *b = bend_spec(cb);
        if (!b) continue;
        if (bend_keeps(*b)) {                                   // only with its values from before tick 2's call
            if (!bend_stateful_on()) continue;
            if (b->angle31 ? !g_angle31_before.count(a) : !g_bend_saved.count(a)) continue;
        }
        const std::uint32_t obj = m.load32(a + 0xB4u);
        if (!m.contains(obj, 0x44u)) continue;
        const std::uint32_t model = m.load32(obj + 0x40u);
        if (std::any_of(reposed.begin(), reposed.end(), [&](const auto &r) { return r.first == model; })) g_bend_jobs.push_back({a, cb, model});
    }
}
bool bend_model(std::uint32_t model) {
    return std::any_of(g_bend_jobs.begin(), g_bend_jobs.end(), [&](const BendJob &j) { return j.model == model; });
}
bool bend_step(psprecomp::Runtime &rt, AllegrexContext &ctx, std::function<void(AllegrexContext &)> then) {
    if (g_bend_jobs.empty()) return false;
    auto &m = rt.memory();
    auto calls = std::make_shared<std::vector<Call>>();
    for (const BendJob &j : g_bend_jobs) {
        const BendSpec *b = bend_spec(j.callback);
        if (b && b->angle31) jstore32(m, j.enemy + 0x10u + 0x50u, g_angle31_before[j.enemy]);
        if (b && b->keep[0].size) {
            const std::vector<std::uint8_t> &bytes = g_bend_saved[j.enemy];
            std::size_t n = 0;
            for (const BendRange &r : b->keep) {
                if (r.size == 0u || n + r.size > bytes.size()) continue;
                const std::uint32_t at = r.absolute ? std::uint32_t(kBase + r.at) : j.enemy + 0x10u + r.at;
                for (std::uint32_t k = 0; k < r.size; k += 4u) {
                    std::uint32_t w; std::memcpy(&w, bytes.data() + n + k, 4);
                    jstore32(m, at + k, w);
                }
                n += r.size;
            }
        }
        calls->push_back({j.callback, {j.enemy, m.load32(j.enemy + 4u), j.enemy + 0x10u, j.enemy + 8u}});
    }
    const std::uint32_t phase = m.load32(kFrameSubstep);
    jstore32(m, kFrameSubstep, 0u);
    chain(ctx, calls, 0, 0, [&rt, phase, then](AllegrexContext &c, std::uint32_t) {
        rt.memory().store32(kFrameSubstep, phase);
        then(c);
    });
    return true;
}

bool chain_step(psprecomp::Runtime &rt, AllegrexContext &ctx, std::function<void(AllegrexContext &)> then) {
    if (!knight_chain_on()) return false;
    auto &m = rt.memory();
    auto calls = std::make_shared<std::vector<Call>>();
    for_each_chain_knight(m, [&](std::uint32_t, std::uint32_t a) {
        const std::uint32_t s = a + 0x10u;
        jstore32(m, s + 0x7Cu, m.load32(s + 0x7Cu) | 0x3800u);
        for (std::uint32_t k = 0; k < 4u; ++k) {
            jstore32(m, s + 0x40u + k * 12u, 0u);
            jstore32(m, s + 0x44u + k * 12u, 0x41AE38E4u);   // 21.7778
            jstore32(m, s + 0x48u + k * 12u, 0u);
        }
        for (std::uint32_t k = 0; k < 10u; ++k) jstore32(m, kChainShares + k * 4u, 0u);
        calls->push_back({kChainCallback, {a, m.load32(a + 4u), s, a + 8u}});
    });
    if (calls->empty()) return false;
    chain(ctx, calls, 0, 0, [then](AllegrexContext &c, std::uint32_t) { then(c); });
    return true;
}

// The feathers of a dying crow (TaskExEfCrowWing, vtable 2ED004; enemies 09 and 3E). Its tick
// 1CD260 steps in phase 0 only, and its draw 1CD5C8 makes every feather's matrix from the
// task. Before the extra draw (undone with its RAM) the tick runs once more with 2EE488 at 0,
// and the six places (x and y at +0x40, 0x10 apart) and angles (+0x298..+0x2AC) are put half
// way between before and after; its counters stay. The matrix pass then leaves these
// feathers as drawn. FEATHERS' history knew neither the start of the task nor the turn at
// step 10: mean error 0.46 -> 0.01 (DXC decomp FPS27, change 16). Not in sessions 0, 3, 6
// and 10 (black screens, pause, leaving). ALJIBAXC_FPS60_FEATHER_STEP=0: off.
constexpr BootAddr kCrowWingVtable = kBase + 0x2ED004u, kCrowWingTick = kBase + 0x1CD260u;
bool g_feathers_stepped = false;   // the feathers of this extra frame are the game's own
bool feather_step(psprecomp::Runtime &rt, AllegrexContext &ctx, std::function<void(AllegrexContext &)> then) {
    g_feathers_stepped = false;
    static const bool on = fix_on("ALJIBAXC_FPS60_FEATHER_STEP");
    if (!on) return false;
    auto &m = rt.memory();
    const std::uint32_t session = m.load32(kGamePhase);
    if (session == 0u || session == 3u || session == 6u || session == 10u) return false;
    struct Half { std::uint32_t at, was; };
    auto calls = std::make_shared<std::vector<Call>>();
    auto halves = std::make_shared<std::vector<Half>>();
    auto counts = std::make_shared<std::vector<Half>>();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x540u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kCrowWingVtable || (m.load32(t + 0x14u) & 2u)) continue;
        for (std::uint32_t o = 0x40u; o < 0xA0u; o += 4u) if (o % 16u < 8u) halves->push_back({t + o, m.load32(t + o)});
        for (std::uint32_t o = 0x298u; o < 0x2B0u; o += 4u) halves->push_back({t + o, m.load32(t + o)});
        for (std::uint32_t o = 0x40u; o < 0x2D0u; o += 4u) journal(m, t + o);
        counts->push_back({t + 0x2C8u, m.load32(t + 0x2C8u)});
        counts->push_back({t + 0x2CCu, m.load32(t + 0x2CCu)});
        if (m.load32(t + 0x2CCu) == 1u && m.load32(t + 0x2C8u) == 59u) m.store32(t + 0x2C8u, 58u);  // its last step must not end the task here
        calls->push_back({kCrowWingTick, {t, 0, 0, 0}});
    }
    if (calls->empty()) return false;
    g_feathers_stepped = true;
    const std::uint32_t phase = m.load32(kFrameSubstep);
    jstore32(m, kFrameSubstep, 0u);
    chain(ctx, calls, 0, 0, [&rt, halves, counts, phase, then](AllegrexContext &c, std::uint32_t) {
        auto &mm = rt.memory();
        for (const Half &h : *halves)
            mm.store32(h.at, std::bit_cast<std::uint32_t>(0.5f * (std::bit_cast<float>(h.was) + std::bit_cast<float>(mm.load32(h.at)))));
        for (const Half &h : *counts) mm.store32(h.at, h.was);
        mm.store32(kFrameSubstep, phase);
        then(c);
    });
    return true;
}

// Maria's Cardinal Item Crash (TaskSubWeapon, +0x44 = 9; its update is 0x114EE8): the
// Phoenix's actor (data +0x50) while it flies in or out (state, data +0x2FD: 1, 5, 12, 13,
// 14). There its place follows a timer (+0x2F8) that is counted down only when
// g_frame_substep is 0, so once a real frame, in tick 1: the extra frame drew it where the
// real frame had it (report_020). Two things kept ACTOR_POS from moving it:
// - its re-animation (kActFn39240) takes the place (+0x90) from the actor's base place
//   (+0x10) again, so the half step has to be written there as well;
// - the raft of game stage 7 area 66 carries it in tick 2 too, and an actor moved by tick 2
//   is left where tick 2 has it (PosHistory).
// It takes half its last real step. 0: none. ALJIBAXC_FPS60_PHOENIX_EXIT=0: off.
// `held` gets the actor in every state (PHOENIX_LIFT, where it is attached_calls' parent).
std::uint32_t phoenix_actor(psprecomp::Runtime &rt, std::uint32_t &held) {
    held = 0;
    const bool on = scenes::on(scenes::kPhoenixExit, corrections_on());
    std::FILE *const ftf = frame_trace();
    const bool lift = scenes::on(scenes::kPhoenixLift, corrections_on());
    if (!on && !lift && !ftf) return 0;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 9u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d) continue;
        const std::uint32_t state = m.load8(d + 0x2FDu);
        if (lift) held = d + 0x50u;
        if (ftf) {
            const auto it = g_pos.find(d + 0x50u);
            std::fprintf(ftf, "v%u phoenix %08X state %u timer %u flags %08X at %.2f %.2f %.2f, tick 2 mover %d, real %.2f %.2f %.2f\n", kernel().vcount(), d + 0x50u, state, m.load32(d + 0x2F8u),
                         m.load32(d + 0x50u + 0x130u), double(load_f(rt, d + 0xE0u)), double(load_f(rt, d + 0xE4u)), double(load_f(rt, d + 0xE8u)), it == g_pos.end() ? -1 : int(it->second.tick2_moves),
                         it == g_pos.end() ? 0.0 : double(it->second.now[0]), it == g_pos.end() ? 0.0 : double(it->second.now[1]), it == g_pos.end() ? 0.0 : double(it->second.now[2]));
        }
        if (!on) return 0;
        return state == 1u || state == 5u || (state >= 12u && state <= 14u) ? d + 0x50u : 0u;
    }
    return 0;
}

// Maria's Dragon (TaskSubWeapon, +0x44 = 4; its actor at data +0x50), while it flies: ACTOR_POS
// moved it half a step, but its re-animation takes the place from the base place (+0x10) again,
// as the Phoenix's does (above), and the extra frame drew it where the real one had. The half
// step is written there as well. 0: none. ALJIBAXC_FPS60_DRAGON_PATH=0: off.
std::uint32_t dragon_actor(psprecomp::Runtime &rt) {
    if (!scenes::on(scenes::kDragonPath, corrections_on())) return 0;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable || m.load32(t + 0x44u) != 4u) continue;
        if (const std::uint32_t d = sub_weapon_data(m, t)) return d + 0x50u;
    }
    return 0;
}

// Maria in a cinematic (report_037): her draw (0x83394) sets her X scale (+0x120) to her facing
// (0xFF878): -1 when the facing byte +0x400 is 0, unless +0x530 says not to mirror her. The
// cinematic sets +0x530 in tick 1 only and the draw clears it, so the extra draw mirrored her, off
// the screen. Facing 0 and a scale of +1 after the real draw mean it was set there: it is set for
// the extra draw too. ALJIBAXC_FPS60_PLAYER_MIRROR=0: off.
constexpr BootAddr kMariaVtable = kBase + 0x2ECB8Cu;             // TaskPlayer01
std::uint32_t maria_object(psprecomp::Runtime &rt) {
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u))
        if (m.load32(t) == kMariaVtable) return t;
    return 0;
}
void keep_player_mirror(psprecomp::Runtime &rt) {
    if (!g_player_unmirrored || !scenes::on(scenes::kPlayerMirror, corrections_on())) return;
    auto &m = rt.memory();
    const std::uint32_t p = maria_object(rt);
    if (p != g_player_unmirrored || (m.load32(p + 0x400u) & 0xFFu) != 0u) return;   // gone, or turned round in tick 2
    jstore32(m, p + 0x530u, (m.load32(p + 0x530u) & ~0xFFu) | 1u);
    scenes::acted(scenes::kPlayerMirror, kernel().vcount());
}
std::uint32_t player_unmirrored(psprecomp::Runtime &rt) {         // at H1, after the real draw
    auto &m = rt.memory();
    const std::uint32_t p = maria_object(rt);
    return p && (m.load32(p + 0x400u) & 0xFFu) == 0u && load_f(rt, p + 0x120u) > 0.0f ? p : 0u;
}

// The skeleton snake (its task's vtable; state +0x48, actor +0xF4) lunges in state 8, its body
// posed by code in tick 1. Tick 2 goes to state 9 when it has arrived: nothing moves from there
// on, and the pose put on by half its last step was 19 units too far for one picture (report_041).
// In that frame its bones stay as the real frame had them (the models returned), and the list's
// bone pass, which does the same with the bone matrices, is stopped for the picture.
// ALJIBAXC_FPS60_SNAKE_STOP=0: off.
constexpr BootAddr kSnakeVtable = kBase + 0x2EC608u;
std::vector<std::uint32_t> g_snakes_lunging;                      // at H1: the tasks in state 8
void note_snakes(psprecomp::Runtime &rt) {
    g_snakes_lunging.clear();
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x100u); ++i, t = m.load32(t + 4u))
        if (m.load32(t) == kSnakeVtable && m.load32(t + 0x48u) == 8u) g_snakes_lunging.push_back(t);
}
std::vector<std::uint32_t> snake_stopped(psprecomp::Runtime &rt) {
    std::vector<std::uint32_t> models;
    if (g_snakes_lunging.empty() || !scenes::on(scenes::kSnakeStop, corrections_on())) return models;
    auto &m = rt.memory();
    for (const std::uint32_t t : g_snakes_lunging) {
        if (!m.contains(t, 0x100u) || m.load32(t) != kSnakeVtable || m.load32(t + 0x48u) != 9u) continue;
        const std::uint32_t a = m.load32(t + 0xF4u);
        if (!a || !m.contains(a, 0x240u)) continue;
        models.push_back(m.load32(a + 0x40u));
        scenes::acted(scenes::kSnakeStop, kernel().vcount());
    }
    return models;
}

// Maria's Turtle (TaskSubWeapon): the models of the shell, which breaks into nine pieces when
// thrown (+0x44 = 3; actor data +0x50) and comes together from eighteen in the Item Crash
// (+0x44 = 11; actors data +0x2C0 and +0x530, its update is 0x11814C). Each piece is a node
// with no motion: every tick the game sets its own matrix (+0xB0) from its distance and a
// small random turn, but only the draw after tick 1 brings the model-space ones (+0xF0) up to
// date. The extra frame drew the old ones: the whole shell for one picture as the crash made
// it (report_027 b173), pieces guessed half a step past where they stop (b201, b203), or left
// at 30 fps where the guess was refused (b250 on; report_028). So the nodes are left as tick 2
// has them and the game's own step (kLibBones) is run on them.
// ALJIBAXC_FPS60_TURTLE_SHELL=0: off.
std::vector<std::uint32_t> turtle_shells(psprecomp::Runtime &rt) {
    std::vector<std::uint32_t> models;
    if (!scenes::on(scenes::kTurtleShell, corrections_on())) return models;
    auto &m = rt.memory();
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x600u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kSubWeaponVtable) continue;
        const std::uint32_t code = m.load32(t + 0x44u);
        if (code != 3u && code != 11u) continue;
        const std::uint32_t d = sub_weapon_data(m, t);
        if (!d) continue;
        for (const std::uint32_t at : {code == 3u ? 0x50u : 0x2C0u, code == 3u ? 0u : 0x530u}) {
            if (!at || !m.contains(d + at, 0x240u) || (m.load32(d + at + 0x130u) & 1u) == 0u) continue;
            const std::uint32_t model = m.load32(d + at + 0x40u);
            if (model && m.contains(model, 0x60u)) models.push_back(model);
        }
    }
    return models;
}

// ALJIBAXC_TRACE_WORDS=hex,hex,... (diagnostics): those floats at H1 (after tick 1)
// and at H2 (after tick 2) of every frame.
void trace_words(psprecomp::Runtime &rt, const char *when) {
    static std::vector<std::uint32_t> addrs = [] {
        std::vector<std::uint32_t> v;
        if (const char *e = std::getenv("ALJIBAXC_TRACE_WORDS"))
            for (const char *p = e; *p;) { char *end; v.push_back(std::uint32_t(std::strtoul(p, &end, 16))); p = *end ? end + 1 : end; }
        return v;
    }();
    if (addrs.empty()) return;
    std::fprintf(stderr, "[words] v%u %s", kernel().vcount(), when);
    for (const std::uint32_t a : addrs) std::fprintf(stderr, " %.2f", double(load_f(rt, a)));
    std::fprintf(stderr, "\n");
}

// A node's place, rotation and scale (+0x80..+0xAF), as floats.
using TickAnimPose = std::array<float, 12>;
TickAnimPose tick_anim_node(psprecomp::Runtime &rt, std::uint32_t node) {
    TickAnimPose p;
    for (std::uint32_t k = 0; k < 12u; k++) p[k] = load_f(rt, node + 0x80u + 4u * k);
    return p;
}
std::unordered_map<std::uint32_t, std::pair<std::uint32_t, TickAnimPose>> g_tick_anim_code_prev;  // node -> vblank, pose set by game code

// Tick 1's sequence after the animation (as add_reanimation).
void tick_anim_after(psprecomp::Runtime &rt, std::vector<Call> &calls, std::uint32_t actor, std::uint32_t model) {
    auto &m = rt.memory();
    const std::uint32_t flags = m.load32(actor + 0x130);
    m.store32(actor + 0x238, m.load32(actor + 0x238) | 0x20002u | ((flags & 0x200000u) ? 0x10001u : 0u));
    if (flags & 8u) {
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        if (flags & 0x40u) calls.push_back({kLibWorld, {model, actor + 0x60, 0, 0}});
        else { calls.push_back({kActFn38BD0, {actor, 0, 0, 0}}); calls.push_back({kActFn3918C, {actor, 0, 0, 0}}); }
    } else if (flags & 0x40u) {
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        calls.push_back({kLibWorld, {model, actor + 0x60, 0, 0}});
    } else {
        calls.push_back({kActFn39240, {actor, 0, 0, 0}});
        calls.push_back({kActFn38BD0, {actor, 0, 0, 0}});
        calls.push_back({kLibBones, {model, 0, 0, 0}});
        calls.push_back({kActFn3918C, {actor, 0, 0, 0}});
    }
}

std::uint32_t g_tick_anim_list_idx = 2u;               // the redrawn list H1 runs (2: none)
bool g_tick_anim_redrawing = false;                    // the draw block runs on into H1
std::vector<std::pair<std::uint32_t, std::vector<std::uint8_t>>> g_tick_anim_refs_game;  // the game's bytes the list reads
bool tick_anim_redraw(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (g_tick_anim_jobs.empty()) return false;
    auto &m = rt.memory();
    const std::vector<TickAnimJob> jobs = std::move(g_tick_anim_jobs);
    g_tick_anim_jobs.clear();
    static const bool allow_cow = std::getenv("ALJIBAXC_FPS60_FULLCOPY") == nullptr;
    g_full_copy = !(allow_cow && g_cow.begin(rt, kUserRam, kUserRamSize));
    if (g_full_copy) {
        g_ram_saved.resize(kUserRamSize);
        m.copy_out(kUserRam, std::span<std::uint8_t>(g_ram_saved.data(), g_ram_saved.size()));
    }
    g_scratch_saved.resize(kScratchSize);
    m.copy_out(kScratch, std::span<std::uint8_t>(g_scratch_saved.data(), kScratchSize));
    const auto rng = vfpu_rng_state();
    kernel().begin_exclusive();
    // Some nodes are placed by game code after the animation (the spear soldier's spear
    // slides along its hands): the animation alone would freeze them. They are found by
    // evaluating up to the game's time again and comparing with what the game has (a step of
    // 0 does not rewrite the nodes).
    struct Pose { std::uint32_t node; TickAnimPose game; };
    auto poses = std::make_shared<std::vector<Pose>>();
    auto same = std::make_shared<std::vector<Call>>();
    auto live = std::make_shared<std::vector<TickAnimJob>>();
    for (const TickAnimJob &j : jobs) {
        if (m.load32(j.actor + 0x40) != j.model) continue;
        live->push_back(j);
        const std::uint32_t list = m.load32(j.model + 0x18), n = m.load32(j.model + 0x2C);
        if (list && n <= 512u && m.contains(list, n * 4u))
            for (std::uint32_t i = 0; i < n; i++) {
                const std::uint32_t node = m.load32(list + i * 4u);
                if (node && m.contains(node, 0x148u)) poses->push_back({node, tick_anim_node(rt, node)});
            }
        tick_anim_restore(m, j.input);
        Call eval{kAnimEval, {j.model, 0xFFFFu, 0, 0}}; eval.f12 = j.full; eval.has_f12 = true;
        same->push_back(eval);
    }
    chain(c, same, 0, 0, [&rt, rng, live, poses](AllegrexContext &c0, std::uint32_t) {
    auto &m0 = rt.memory();
    const std::uint32_t v = kernel().vcount();
    auto code = std::make_shared<std::vector<Pose>>();       // node, its half-step pose
    for (const Pose &p : *poses) {
        const TickAnimPose anim = tick_anim_node(rt, p.node);
        bool set = false;
        for (std::size_t k = 0; k < 12u && !set; k++) set = std::fabs(anim[k] - p.game[k]) > (k < 4u ? 0.5f : 0.01f);
        if (!set) continue;
        TickAnimPose half = p.game;
        const auto it = g_tick_anim_code_prev.find(p.node);
        if (it != g_tick_anim_code_prev.end() && v - it->second.first <= 4u) {
            const TickAnimPose &was = it->second.second;
            float dot = 0.0f, far = 0.0f;
            for (std::size_t k = 4; k < 8; k++) dot += was[k] * p.game[k];
            for (std::size_t k = 0; k < 3; k++) far = std::max(far, std::fabs(was[k] - p.game[k]));
            if (far < 256.0f)                                  // not a jump
                for (std::size_t k = 0; k < 12u; k++) half[k] = 0.5f * (p.game[k] + (k >= 4u && k < 8u && dot < 0.0f ? -was[k] : was[k]));
        }
        code->push_back({p.node, half});
        if (std::FILE *const ftf = frame_trace())
            std::fprintf(ftf, "v%u tickanim node %08X set by game code: %.1f %.1f %.1f, animation %.1f %.1f %.1f, drawn %.1f %.1f %.1f\n", v, p.node, p.game[0], p.game[1], p.game[2], anim[0], anim[1], anim[2], half[0], half[1], half[2]);
    }
    if (g_tick_anim_code_prev.size() > 4096) g_tick_anim_code_prev.clear();
    for (const Pose &p : *poses) g_tick_anim_code_prev[p.node] = {v, p.game};
    auto evals = std::make_shared<std::vector<Call>>();
    for (const TickAnimJob &j : *live) {
        tick_anim_restore(m0, j.input);
        m0.store32(j.model + 0x54, m0.load32(j.model + 0x54) | 4u);  // exact time, not whole keys
        Call eval{kAnimEval, {j.model, 0xFFFFu, 0, 0}}; eval.f12 = j.f12; eval.has_f12 = true;
        evals->push_back(eval);
    }
    chain(c0, evals, 0, 0, [&rt, rng, live, code](AllegrexContext &c1b, std::uint32_t) {
    for (const Pose &p : *code)
        for (std::uint32_t k = 0; k < 12u; k++) rt.memory().store32(p.node + 0x80u + 4u * k, std::bit_cast<std::uint32_t>(p.game[k]));
    auto pre = std::make_shared<std::vector<Call>>();
    for (const TickAnimJob &j : *live) tick_anim_after(rt, *pre, j.actor, j.model);
    chain(c1b, pre, 0, 0, [&rt, rng](AllegrexContext &c1, std::uint32_t) {
    g_tick_anim_redrawing = true;
    kernel().call_guest(c1, kDrawBlock, {0, 0, 0, 0}, [&rt, rng](AllegrexContext &ctx, std::uint32_t) {
        auto &mm = rt.memory();
        const std::uint32_t idx = mm.load32(kListIndex) & 1u, list = kListMain + idx * 0x40000u;
        // Reused every frame: a fresh 256 KiB vector a frame cost a zero fill, allocator churn and page faults.
        static std::vector<std::uint8_t> keep;
        keep.resize(0x40000);
        mm.copy_out(list, std::span<std::uint8_t>(keep.data(), keep.size()));
        std::vector<Range> refs = list_reads(rt, list, list, list + 0x40000u);
        std::vector<std::vector<std::uint8_t>> ref_bytes;
        std::size_t total = 0;
        for (const Range &r : refs) total += r.hi - r.lo;
        if (total > 16u * 1024u * 1024u) refs.clear();
        for (const Range &r : refs) { ref_bytes.emplace_back(r.hi - r.lo); mm.copy_out(r.lo, std::span<std::uint8_t>(ref_bytes.back().data(), r.hi - r.lo)); }
        if (kernel().end_exclusive()) {
            if (g_full_copy) mm.copy_in(kUserRam, std::span<const std::uint8_t>(g_ram_saved.data(), g_ram_saved.size()));
            else g_cow.restore();
            mm.copy_in(kScratch, std::span<const std::uint8_t>(g_scratch_saved.data(), kScratchSize));
            vfpu_rng_set(rng);
        } else {                                                   // another thread ran: RAM kept (as the extra frame does)
            if (!g_full_copy) g_cow.abandon();
        }
        mm.copy_in(list, std::span<const std::uint8_t>(keep.data(), keep.size()));
        g_tick_anim_refs_game.clear();
        for (std::size_t i = 0; i < refs.size(); i++) {
            g_tick_anim_refs_game.emplace_back(refs[i].lo, std::vector<std::uint8_t>(ref_bytes[i].size()));
            mm.copy_out(refs[i].lo, std::span<std::uint8_t>(g_tick_anim_refs_game.back().second.data(), ref_bytes[i].size()));
        }
        // Only now: the ranges can overlap, and all of the game's bytes must be saved first.
        for (std::size_t i = 0; i < refs.size(); i++) {
            mm.copy_in(refs[i].lo, std::span<const std::uint8_t>(ref_bytes[i].data(), ref_bytes[i].size()));
        }
        if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u tickanim real list built again: %08X, %zu ranges kept\n", kernel().vcount(), list, refs.size());
        g_tick_anim_list_idx = idx;
        ctx.pc = kH1;                                              // H1 again: it runs that list
    });
    });
    });
    });
    return true;
}

// ---- Auto 30 fps when 60 does not fit: A TEST AID ONLY (AljibaXC) ----
// Off unless ALJIBAXC_FPS60_AUTO=1. The project is about 60 fps: this is never a default and has no setting.
// It shows what a device could do at 30 (the work per game frame in the log) when 60 does not fit.
// The game waits for the vblank, so a game frame whose work (two ticks, two draws, the snapshot, the
// lists) takes longer than 33 ms slips to three vblanks or more: 20 game frames a second or less, in slow
// motion, although the screen still shows 60 flips (a slow phone in Stage 0: ~43 ms of work). The work is
// measured from H1 to H1 minus the time the kernel idled (waiting for the vblank). When its average stays
// above kShedMs the extra draw is dropped (the game runs at 30 fps, full speed); it is brought back when
// the measured work at 30 times the ratio seen at the switch (what 60 cost over 30) fits under kResumeMs,
// not before `hold` game frames have passed (8 s, doubling up to 60 s when 60 fails again soon after).
struct Fps60Auto {
    bool shed = false, started = false;
    std::chrono::steady_clock::time_point last{};
    std::uint64_t last_idle = 0;
    double work = 0.0;            // average work per game frame (ms) in the current mode
    unsigned frames = 0;          // game frames measured in the current mode
    unsigned skip = 1;            // the first frame after a switch mixes both modes: not counted
    double work60 = 0.0;          // the work at 60 when the extra draw was dropped
    double ratio = 1.7;           // work at 60 / work at 30
    unsigned hold = 0, backoff = 240, since_resume = 1u << 30;
} g_auto;
constexpr double kShedMs = 31.0, kResumeMs = 27.0;
bool fps60_auto_allows_60() {
    Fps60Auto &g = g_auto;
    static const bool env_on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_AUTO"); return e && *e == '1'; }();
    if (!env_on || settings().framerate != 60) { g = Fps60Auto{}; return true; }
    const auto now = std::chrono::steady_clock::now();
    const std::uint64_t idle = kernel().idle_us();
    if (g.started) {
        const double period = std::chrono::duration<double, std::milli>(now - g.last).count();
        const double work = std::max(0.0, period - double(idle - g.last_idle) / 1000.0);
        if (period > 8.0 && period < 150.0) {                       // loads and pauses are not gameplay
            if (g.skip) --g.skip;
            else { g.work = g.frames == 0u ? work : g.work * 0.85 + work * 0.15; ++g.frames; }
        }
    }
    g.started = true; g.last = now; g.last_idle = idle;
    if (!g.shed) {
        if (g.since_resume < (1u << 30)) ++g.since_resume;
        if (g.frames >= 12u && g.work > kShedMs) {
            std::fprintf(stderr, "[fps60-auto] 60 fps does not fit (%.1f ms of work in a 33.3 ms game frame): the extra draw is dropped, the game runs at 30 fps and full speed\n", g.work);
            if (g.since_resume < 300u) g.backoff = std::min(g.backoff * 2u, 1800u);
            else if (g.since_resume >= 900u) g.backoff = 240u;
            g.work60 = g.work; g.shed = true; g.hold = g.backoff; g.frames = 0; g.work = 0.0; g.skip = 1;
        }
    } else {
        if (g.hold) --g.hold;
        if (g.frames >= 12u && g.work > 1.0) {
            g.ratio = std::clamp(g.work60 / g.work, 1.2, 2.6);
            if (!g.hold && g.work * g.ratio < kResumeMs) {
                std::fprintf(stderr, "[fps60-auto] back to 60 fps (work at 30: %.1f ms, about %.1f ms at 60)\n", g.work, g.work * g.ratio);
                g.shed = false; g.since_resume = 0; g.frames = 0; g.work = 0.0; g.skip = 1;
            }
        }
    }
    return !g.shed;
}

// The smear of the Holy Water Item Crash: layer 1 of the fade object (pointer at 2EF62C,
// bit 2 of +0x34) draws the picture shown last (buffer at 2EE89C) over the screen,
// enlarged (0E5CC4), so each picture is made from the one before. An extra picture in
// between fed it twice per step: the smear ran twice as fast as at 30 fps. The real
// picture is held while it runs, and at H1 the last real picture is copied into the
// buffer the new list reads (DXC decomp FPS23, change 13; 87 real pictures of three
// crashes unlike 30 fps before, none after).
// Opt-in, ALJIBAXC_FPS60_SMEAR_HOLD=1: the copy is made in guest VRAM, which needs the
// software renderer drawing in the foreground (ALJIBAXC_GE_ASYNC=0). The Vulkan renderer
// keeps its framebuffers on the GPU and needs the copy made there; not done yet.
bool smear_hold_on() {
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_SMEAR_HOLD"); return e && std::string(e) == "1"; }();
    return on;
}
constexpr BootAddr kFadeObject = kBase + 0x2EF62Cu;                 // pointer to the fade object
// VRAM offsets of the two screen buffers: the last real picture (2EE898) and the one the
// smear reads as "the picture shown last" (2EE89C).
constexpr BootAddr kBufReal = kBase + 0x2EE898u, kBufSmear = kBase + 0x2EE89Cu;
bool smear_on(psprecomp::Runtime &rt) {
    const std::uint32_t fade = rt.memory().load32(kFadeObject);
    return rt.memory().contains(fade, 0x90) && (rt.memory().load32(fade + 0x34u) & 2u);
}
void smear_copy(psprecomp::Runtime &rt) {
    if (!smear_hold_on() || !smear_on(rt)) return;
    constexpr std::uint32_t kVram = 0x04000000u, kSize = 0x88000u;
    auto &m = rt.memory();
    const std::uint32_t from = kVram + m.load32(kBufReal), to = kVram + m.load32(kBufSmear);
    if (!m.contains(from, kSize) || !m.contains(to, kSize)) return;
    static std::vector<std::uint8_t> shown(kSize);
    m.copy_out(from, std::span<std::uint8_t>(shown.data(), shown.size()));
    m.copy_in(to, std::span<const std::uint8_t>(shown.data(), shown.size()));
}

void note_health_bars(psprecomp::Runtime &rt);
void boss_bar_half(psprecomp::Runtime &rt, const Summary2D &extra);
void hook_h1(psprecomp::Runtime &rt, AllegrexContext &c) {
    // Tick animation: first the real list built again with the half-step poses; then H1 is
    // entered once more (RAM as the game left it) and runs that list.
    // The draw block runs on into H1 (it is not a function): the end of that redraw.
    if (g_tick_anim_redrawing) { g_tick_anim_redrawing = false; c.gpr[2] = 0; c.pc = kCallbackRetPc; return; }
    if (!g_phase_b && tick_anim_redraw(rt, c)) return;
    timeline(g_phase_b ? "H1 (extra frame)" : "H1: tick 1 done, its list is drawn", kernel().vcount());
    static const bool trace_player_on = std::getenv("ALJIBAXC_TRACE_PLAYER") != nullptr;
    if (!g_phase_b && trace_player_on) trace_player(rt);
    static const bool trace_steps = std::getenv("ALJIBAXC_FPS60_TRACE_DIRTY") != nullptr;
    if (!g_phase_b && trace_steps) trace_frame_steps(rt);
    if (!g_phase_b) g_rng_calls_h1 = vfpu_rng_calls();
    if (!g_phase_b) { blink_after_real_draw(rt); ++g_real_frame; }
    if (!g_phase_b) trace_tick2_h1(rt);
    if (!g_phase_b) trace_words(rt, "H1");
    if (!g_phase_b) {
        g_timer_h1_prev = g_timer_h1; g_timer_h1 = rt.memory().load32(kRunTimer);
        g_player_unmirrored = player_unmirrored(rt);
        note_snakes(rt);
        note_health_bars(rt);
        smear_copy(rt);
    }
    if (!g_phase_b) {
        // Mode 1: the game draws an extra frame. Mode 0 (hybrid): frames with 3D are
        // interpolated by the renderer; pure-2D screens (menus) get the extra frame.
        const bool drew_3d = renderer_drew_3d_since_last_query();
        g_frame_at_60 = settings().framerate == 60 && fps60_auto_allows_60() && (settings().fps60_mode == 1 || !drew_3d);
        for (int v = 0; v < 4; v++)
            for (int k = 0; k < 3; k++) {
                g_cam_prev2[v][k] = g_cam_prev[v][k];
                g_cam_prev[v][k] = g_cam_now[v][k];
                g_cam_now[v][k] = load_f(rt, kCamVecs[v] + std::uint32_t(k) * 4);
            }
        for (int k = 0; k < 3; k++) { g_up_prev[k] = g_up_now[k]; g_up_now[k] = load_f(rt, kCameraUp + std::uint32_t(k) * 4); }
        g_fov_prev2 = g_fov_prev;
        g_fov_prev = g_fov_now;
        g_fov_now = load_f(rt, kCameraFov);
        // FOV_EXACT: the zoom call is used only while its last forecast came true (see predict_fov).
        if (g_fov_next_ok) g_fov_trusted = g_fov_next == g_fov_now;
        g_fov_next_ok = false;
        if (!g_cam_valid) { std::memcpy(g_cam_prev, g_cam_now, sizeof g_cam_now); std::memcpy(g_cam_prev2, g_cam_now, sizeof g_cam_now); g_cam_valid = true; }
        // How often the camera predicted for the last extra frame is where tick 1 put
        // it (eye and target to 0.01): "[camera]" every 600 real frames with the judder
        // meter on (replays). Where not, something in tick 1 moved the camera after
        // func_0004CB18 (a cutscene's script).
        if (g_cam_next_ok) {
            static unsigned checked = 0, exact = 0;
            float worst = 0;
            for (int v = 0; v < 2; v++)
                for (int k = 0; k < 3; k++) worst = std::max(worst, std::fabs(g_cam_now[v][k] - g_cam_next[v][k]));
            ++checked;
            g_cam_missed = worst >= kCutDistance;
            if (worst <= 0.01f) ++exact;
            else if (std::FILE *const f = frame_trace()) std::fprintf(f, "v%u camera not where predicted (off by up to %.2f)\n", kernel().vcount(), double(worst));
            if (judder_on() && checked % 600 == 0)
                std::fprintf(stderr, "[camera] predicted camera exact in %u of %u real frames\n", exact, checked);
            g_cam_next_ok = false;
        }
        if (g_pos.size() > 1024) g_pos.clear();
        for (const std::uint32_t a : g_known_actors) {
            if (!rt.memory().contains(a + 0x90, 12)) continue;
            PosHistory &h = g_pos[a];
            std::memcpy(h.prev2, h.prev, sizeof h.prev);
            std::memcpy(h.prev, h.now, sizeof h.now);
            for (int k = 0; k < 3; k++) h.now[k] = load_f(rt, a + 0x90 + std::uint32_t(k) * 4);
            if (h.frames < 3) ++h.frames;
        }
        judder_sample(rt, 'A');
        // The characters' animation counters at this real frame.
        const std::uint32_t objs[2] = {player00_object(rt), player01_object(rt)};
        for (int k = 0; k < 2; k++) {
            if (objs[k] != g_pl_obj[k]) { g_pl_obj[k] = objs[k]; g_pl_now[k] = g_pl_prev[k] = objs[k] ? load_f(rt, objs[k] + kPlayerAnim) : 0; continue; }
            g_pl_prev[k] = g_pl_now[k];
            if (objs[k]) g_pl_now[k] = load_f(rt, objs[k] + kPlayerAnim);
        }
        // Every float of the effect region at this real frame.
        const std::size_t n = (kAnimHi - kAnimLo) / 4;
        g_anim_prev2.swap(g_anim_prev);
        g_anim_prev.swap(g_anim_now);
        g_anim_now.resize(n);
        rt.memory().copy_out(kAnimLo, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t *>(g_anim_now.data()), n * 4));
        snapshot_real_nodes(rt);
        note_late_places(rt, g_late_real, true);
        note_bend_h1(rt);                                       // values the bone callbacks keep (BEND_STATEFUL)
        static const bool trace_hit = std::getenv("ALJIBAXC_TRACE_HITBOXES") != nullptr;   // the game's hit box pools, to learn their layout
        if (trace_hit)
            if (std::FILE *const ftf = frame_trace()) {
                const std::uint32_t pool = kBase + 0x480B10;
                // Four list records {vtable, first, last, 0, count} at +0x2580 (pool 0 and 1 active,
                // then their free lists); +0x25D0 the pool being filled; nodes +0x04 next; rect x0 y0 x1 y1 at +0x10.
                auto &mm = rt.memory();
                const unsigned cur = mm.load32(pool + 0x25D0u) & 1u;
                for (unsigned which = 0; which < 2u; which++) {
                    const std::uint32_t rec = pool + 0x2580u + which * 0x14u;
                    // The nodes are a ring of 120 at the start of the manager: `count` from `first`, wrapping at +0x2580.
                    const std::uint32_t first = mm.load32(rec + 4u), count = mm.load32(rec + 16u);
                    if (first < pool || first >= pool + 0x2580u || (first - pool) % 0x50u != 0u || count > 120u) continue;
                    for (std::uint32_t k = 0, n = first; k < count; k++, n = n + 0x50u >= pool + 0x2580u ? pool : n + 0x50u)
                        std::fprintf(ftf, "v%u hitbox pool %u%s rect %.1f %.1f %.1f %.1f owner %08X attrA %08X attrB %08X hit %08X %08X\n", kernel().vcount(), which, which == cur ? " (filled last)" : "",
                                     double(load_f(rt, n + 0x10)), double(load_f(rt, n + 0x14)), double(load_f(rt, n + 0x18)), double(load_f(rt, n + 0x1C)),
                                     mm.load32(n + 0x20), mm.load32(n + 0x28), mm.load32(n + 0x2C), mm.load32(n + 0x30), mm.load32(n + 0x34));
                }
            }
        update_projectiles(rt);
        update_score_pops(rt);
        debug_objects_capture(rt, kListMain + (rt.memory().load32(kListIndex) & 1u) * 0x40000u, g_known_actors);   // debug mode: the objects (debug_objects.cpp)
    }
    if (!g_frame_at_60) {                                          // 30 fps: the original frame
        if (std::FILE *const ftf = frame_trace())                  // the camera as drawn, to compare with 60 fps
            std::fprintf(ftf, "v%u 30 fps frame: cam0 %.2f %.2f %.2f cam1 %.2f %.2f %.2f\n", kernel().vcount(),
                         double(g_cam_now[0][0]), double(g_cam_now[0][1]), double(g_cam_now[0][2]),
                         double(g_cam_now[1][0]), double(g_cam_now[1][1]), double(g_cam_now[1][2]));
        g_actors.clear(); g_tick_anim_posed.clear(); c.pc = kTrampH1; return;
    }
    if (!g_phase_b) {
        // Tick 1's list. As in the original pipeline, a list runs after a buffer swap
        // (the game picks some targets, e.g. its final composite and HUD, for the
        // buffer that will be drawn after the swap): wait for vblank, swap (showing
        // the previous extra frame), then run the list into the new back buffer.
        const std::uint32_t idx = g_tick_anim_list_idx < 2u ? g_tick_anim_list_idx : rt.memory().load32(kListIndex) & 1u;
        g_tick_anim_list_idx = 2u;
        g_real_list_idx = idx;
        if (std::FILE *const ftf = frame_trace()) { std::fprintf(ftf, "v%u real list %08X runs\n", kernel().vcount(), std::uint32_t(kListMain + idx * 0x40000u)); std::fflush(ftf); }
        auto calls = std::make_shared<std::vector<Call>>(std::vector<Call>{
            {kWaitVblank, {0, 0, 0, 0}}, {kGuSwap, {0, 0, 0, 0}}, {kFrameCallback, {kFromLast, 0, 0, 0}},
            {kGuStart, {0, kListKick, 0x200, 0}}, {kGuCallList, {kListMain + idx * 0x40000u, 0, 0, 0}},
            {kGuFlush, {0, 0, 0, 0}}, {kGuSync, {0, 0, 0, 0}}, {kGuSync, {3, 0, 0, 0}}});
        set_frame_role(1);                                         // the renderer keeps this frame's poses
        chain(c, calls, 0, 0, [&rt](AllegrexContext &ctx, std::uint32_t) {
            set_frame_role(0);
            for (const auto &r : g_tick_anim_refs_game)            // tick_anim_redraw: the game's bytes again
                rt.memory().copy_in(r.first, std::span<const std::uint8_t>(r.second.data(), r.second.size()));
            g_tick_anim_refs_game.clear();
            rt.memory().store32(kListIndex, 0xFFFFFFFFu);         // run: the next frame start must not run it again
            ctx.pc = kTrampH1;                                     // continue game_frame at H1
        });
        return;
    }
    // The extra list (draw block run from H2) is only built here. Undo everything the
    // draw changed in RAM except the list itself, and leave it for the next frame's
    // start, which runs "the list built last frame" right after the end-of-frame swap.
    const std::uint32_t idx = rt.memory().load32(kListIndex) & 1u;
    const std::uint32_t list = kListMain + idx * 0x40000u;
    unsigned extra_prims = 0;                                      // how much the extra frame draws (before the restore)
    { unsigned verts = 0; list_prims(rt, list, extra_prims, verts); }
    // 2D half steps, before the list is kept: the game puts most 2D vertices inside
    // the list itself (the fades and portraits of the stage 1 session were changed
    // after the list had been copied, and drawn unchanged).
    unsigned smoothed_2d = 0, smoothed_state = 0;
    if (smooth_2d_on() && !g_hold_cut) {
        g_2d_extra = list_2d(rt, list);
        smoothed_2d = smooth_2d(rt);
        boss_bar_half(rt, g_2d_extra);
        smoothed_state = smooth_state(rt, list);
        if (mesh_on()) smooth_meshes(rt, list);
    }
    if (frame_trace()) {
        g_2d_extra = list_2d(rt, list);                            // as it will be drawn
        if (!g_hold_cut) { g_draws_extra = list_draws(rt, list); g_draws_extra_v = kernel().vcount(); }
    }
    static std::vector<std::uint8_t> keep;                         // reused every frame (see the tick-animation redraw)
    keep.resize(0x40000);
    rt.memory().copy_out(list, std::span<std::uint8_t>(keep.data(), keep.size()));
    static const bool keep_refs = [] { const char *e = std::getenv("ALJIBAXC_FPS60_KEEP_REFS"); return !e || std::string(e) != "0"; }();
    std::vector<Range> refs;
    static std::vector<std::uint8_t> ref_bytes;                    // reused every frame; only read for the ranges in `refs`
    if (keep_refs) {
        refs = list_reads(rt, list, list, list + 0x40000u);
        std::sort(refs.begin(), refs.end(), [](const Range &a, const Range &b) { return a.lo < b.lo; });
        std::vector<Range> merged;                                 // overlapping and touching ranges joined
        for (const Range &r : refs)
            if (!merged.empty() && r.lo <= merged.back().hi) merged.back().hi = std::max(merged.back().hi, r.hi);
            else merged.push_back(r);
        refs.swap(merged);
        std::size_t total = 0;
        for (const Range &r : refs) total += r.hi - r.lo;
        if (total > 16u * 1024u * 1024u) refs.clear();
        ref_bytes.resize(total);
        std::size_t o = 0;
        for (const Range &r : refs) { rt.memory().copy_out(r.lo, std::span<std::uint8_t>(ref_bytes.data() + o, r.hi - r.lo)); o += r.hi - r.lo; }
        static const bool trace = std::getenv("ALJIBAXC_TRACE_REANIM") != nullptr;
        static unsigned frames = 0;
        if (trace && ++frames % 120 == 0) {
            std::fprintf(stderr, "[keep] extra list %08X reads %zu ranges outside itself, %zu bytes:", list, refs.size(), total);
            for (std::size_t i = 0; i < refs.size() && i < 24; i++) std::fprintf(stderr, " %08X+%X", refs[i].lo, refs[i].hi - refs[i].lo);
            std::fprintf(stderr, "\n");
        }
    }
    bool restored = false;                                         // RAM is back to the state after tick 2
    if (kernel().end_exclusive()) {
        restored = true;
        OverheadTimer restore_timer;
        static const bool trace_dirty = std::getenv("ALJIBAXC_FPS60_TRACE_DIRTY") != nullptr;
        static unsigned frames = 0;
        if (trace_dirty && !g_full_copy && ++frames % 120 == 0) g_cow.log_changes(600);   // every ~2 s
        if (g_full_copy) rt.memory().copy_in(kUserRam, std::span<const std::uint8_t>(g_ram_saved.data(), g_ram_saved.size()));
        else g_cow.restore();
        rt.memory().copy_in(kScratch, std::span<const std::uint8_t>(g_scratch_saved.data(), kScratchSize));
        // The VFPU random generator is host state: the draw's rolls are undone too, or
        // the game logic rolls different numbers than at 30 fps (ALJIBAXC_FPS60_KEEP_RNG=1: off).
        static const bool keep_rng = std::getenv("ALJIBAXC_FPS60_KEEP_RNG") != nullptr;
        const std::uint64_t rolls = vfpu_rng_calls() - g_rng_calls_before;
        static const bool trace_rng = std::getenv("ALJIBAXC_TRACE_RNG") != nullptr;
        static unsigned rng_frames = 0;
        if (trace_rng && ++rng_frames % 60 == 0)
            std::fprintf(stderr, "[rng] real frame %llu rolls (tick 1 + draw), tick 2 %llu, extra draw %llu\n",
                         static_cast<unsigned long long>(g_rng_calls_h1 - g_rng_calls_restored),
                         static_cast<unsigned long long>(g_rng_calls_before - g_rng_calls_h1),
                         static_cast<unsigned long long>(rolls));
        if (!keep_rng) vfpu_rng_set(g_rng_saved);
        g_rng_real_start = vfpu_rng_state();
        g_rng_calls_restored = vfpu_rng_calls();
        g_rng_real_start_valid = !keep_rng;
        static unsigned told = 0;
        if (rolls && told < 3) { ++told; std::fprintf(stderr, "[fps60] the extra draw rolled %llu random numbers; %s\n",
                                         static_cast<unsigned long long>(rolls), keep_rng ? "kept (ALJIBAXC_FPS60_KEEP_RNG)" : "undone"); }
    } else {
        if (!g_full_copy) g_cow.abandon();
        g_rng_real_start_valid = false;
        static const bool undo_on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_UNDO_JOURNAL"); return !e || std::string(e) != "0"; }();
        const std::size_t undone = undo_on ? undo_journal(rt.memory()) : 0;
        ++g_lock_broken_frames;                                    // another thread ran: keep its work
        if (g_lock_broken_frames <= 5 || g_lock_broken_frames % 100 == 0)
            std::fprintf(stderr, "[fps60] the extra draw blocked (%u times so far, at vblank %u, %s waited); RAM kept, %zu words of the extra frame's own changes undone\n",
                         g_lock_broken_frames, unsigned(kernel().vcount()), g_lock_broken_by.c_str(), undone);
        if (frame_trace()) ft("  LOCK BROKEN: %s blocked during the extra frame; RAM not restored, %zu words of our own changes undone\n", g_lock_broken_by.c_str(), undone);
    }
    journal_clear();
    if (frame_trace() && !g_extra_hle.empty()) {                    // system calls made while the extra frame was built
        std::string s;
        for (const auto &[name, n] : g_extra_hle) { char b[160]; std::snprintf(b, sizeof b, " %s x%u", name.c_str(), n); if (s.size() < 900) s += b; }
        ft("  system calls during the extra frame:%s\n", s.c_str());
    }
    // Holding: on a cut (tick 1 or 2), or when the real frame draws next to nothing
    // (a black screen) while the extra frame would draw a scene, the extra frame is
    // not shown at all: the real frame stays on screen for both vblanks, as in the
    // original. (Running the real list once more showed the stage without its fade
    // at the end of cinematics, report_009 b110, and the extra frame of a black real
    // frame showed the next view: report_002 b136/b138.) The presenter skips the
    // flip to the buffer the extra frame would have been drawn into
    // (fps60_skip_present). ALJIBAXC_FPS60_HOLD=0: the earlier way (repeat the list).
    static const bool hold_on = fix_on("ALJIBAXC_FPS60_HOLD");
    const bool black_real = g_real_prims <= 4u && extra_prims > 4u * g_real_prims + 16u;
    // Also the first extra frame after a cut, where the camera holds: everything
    // holds with it (stage 0 session: holding only the bones that the extra frame
    // had not moved left 52 others moving, and the cart, Richter and the horses
    // still slid back against the held camera).
    // And the last extra frame before a cut (g_cut_next): the camera keeps this shot's
    // view, but the models tick 2 already placed for the next shot were drawn in it
    // (Stage 2 werewolf cinematic, v3921: the werewolf came down onto the old shot's
    // camera, a huge close-up for one frame). The original shows the old shot's last
    // frame for both vblanks. ALJIBAXC_FPS60_CUT_NEXT_HOLD=0: not held.
    static const bool cut_next_hold = fix_on("ALJIBAXC_FPS60_CUT_NEXT_HOLD");
    const bool held_cut_next = cut_next_hold && g_cut_next;
    // When the world stops (world_stopped), the first stage copies the screen into a
    // picture at VRAM 0x154000 and draws it back: repeating the real list read the other,
    // older buffer (the status display vanished for a picture at the message stone of
    // area 2). Holding the finished picture shows what 30 fps shows (DXC decomp FPS12 and
    // FPS23, change 1). ALJIBAXC_FPS60_HOLD_STOPPED=0: the list repeated as before.
    static const bool hold_stopped = fix_on("ALJIBAXC_FPS60_HOLD_STOPPED");
    const bool hold = hold_on && restored &&
                      (g_hold_cut || g_after_cut_frame || black_real || held_cut_next || (hold_stopped && g_repeat_real) ||
                       (smear_hold_on() && smear_on(rt)));
    if (hold || !restored) restore_shared(rt.memory());            // no extra list will run: back at once
    if (hold) {
        rt.memory().store32(kListIndex, 0xFFFFFFFFu);               // the next frame start runs no list
        g_extra_list_pending = 0;
        g_extra_call_pending = 0;
        // Two held frames running (a cut, then its first frame after): still holding
        // the last one until its flip, then as usual.
        arm_hold_present();
        // A shot change in tick 1: the real frame already shows the new shot. Where
        // that first picture is wrong (the old shot's lighting, report_007) it is left
        // out, and the old shot's last picture stays. ALJIBAXC_FPS60_SHOT_HOLD=0: off.
        if (g_new_shot && scenes::on(scenes::kShotHold, corrections_on())) {
            g_skip_real = true;
            scenes::acted(scenes::kShotHold, kernel().vcount());
        }
    } else if (g_repeat_real && restored) {
        // A cut in tick 2: the next frame start runs tick 1's real list again (RAM is
        // back to the state after tick 2, which still holds that list and everything it
        // reads), so the extra frame shows the real frame once more, as the original
        // would, and the new shot appears at the next real frame.
        const std::uint32_t real = kListMain + g_real_list_idx * 0x40000u;
        rt.memory().store32(kListIndex, g_real_list_idx);
        g_extra_list_pending = real;                               // its GE callbacks withheld, as an extra list's
        g_extra_call_pending = 0;                                  // no bone extrapolation: the real poses
    } else {
        rt.memory().copy_in(list, std::span<const std::uint8_t>(keep.data(), keep.size()));
        std::size_t o = 0;
        for (const Range &r : refs) { rt.memory().copy_in(r.lo, std::span<const std::uint8_t>(ref_bytes.data() + o, r.hi - r.lo)); o += r.hi - r.lo; }
        rt.memory().store32(kListIndex, idx);                      // the next frame start runs the extra list
        g_extra_list_pending = list;
        g_extra_call_pending = list;
    }
    if (std::FILE *const ftf = frame_trace()) {
        ft_2d();
        if (smoothed_2d) ft("  2d: %u groups put half a step on\n", smoothed_2d);
        if (smoothed_state) ft("  colours: %u state words put half a step on\n", smoothed_state);
        if (g_mesh_ahead || g_mesh_lag || g_mesh_unsure || g_trail_held || g_mesh_history) ft("  meshes: %u a full step ahead, drawn half way; %u behind, drawn half a step on; %u not paired plainly, left alone; %u trail pieces held in place; %u history strips shifted half a frame;%s\n", g_mesh_ahead, g_mesh_lag, g_mesh_unsure, g_trail_held, g_mesh_history, g_mesh_log.c_str());
        {
            std::string diff;                                      // colour words that changed between the real frames
            const auto &r = g_state_real, &p = g_state_prev;
            if (r.size() == p.size())
                for (std::size_t i = 0; i < r.size() && diff.size() < 300; i++)
                    if (r[i].word != p[i].word) { char b[40]; std::snprintf(b, sizeof b, " %08X>%08X", p[i].word, r[i].word); diff += b; }
            if (!diff.empty()) ft("  colour words changed:%s\n", diff.c_str());
            else if (r.size() != p.size()) ft("  colour words: %zu then %zu\n", p.size(), r.size());
        }
        ft_view(rt, "extra", list);
        ft_views(rt, "extra", list);
        ft("  extra list %u prims; RAM %s; shows %s\n", extra_prims, restored ? "restored" : "NOT restored (another thread ran)",
           hold ? (g_hold_cut ? "nothing: the real frame is held (cut)" : g_after_cut_frame ? "nothing: the real frame is held (first frame after a cut)" :
                   held_cut_next ? "nothing: the real frame is held (a cut next)" : "nothing: the real frame is held (black real frame)")
                : g_repeat_real && restored ? "the real list again (cut in tick 2)" : "the extra list");
        std::fputs(g_ft.c_str(), ftf);
        std::fflush(ftf);
        g_ft.clear();
    }
    g_repeat_real = false;
    g_hold_cut = false;
    static const bool pose_blend = std::getenv("ALJIBAXC_FPS60_POSE") != nullptr;   // superseded by actor re-animation
    if (pose_blend) set_frame_role(2);                             // its skinned draws blend with this frame's poses
    g_phase_b = false;
    timeline("extra frame built, RAM restored", kernel().vcount());
    c.gpr[2] = 0;
    c.pc = kCallbackRetPc;                                         // "return" from the draw-block call
}

bool camera_interp_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_CAMERA");
    return on;
}
// ALJIBAXC_FPS60_CAMERA_PREDICT=0: the camera goes on half its last step instead
// (as before; it overshot about 2 px whenever the camera stopped).
bool camera_predict_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_CAMERA_PREDICT");
    return on;
}
void hook_h2_extra(psprecomp::Runtime &rt, AllegrexContext &c);

// Where the game puts the camera next. game_frame updates the camera once per real
// frame, at the start of tick 1 (func_0004CB18(&g_camera) at 0x29B9C), before any
// task moves: from the state tick 2 left. Nothing between the end of tick 2 and that
// call touches what it reads (the pad read, the hitbox and effect pool flips and
// func_000633CC's list reset are outside its calls: checked statically). So calling
// it now, on the saved state, gives the next real frame's camera exactly, and the
// extra frame (which shows the state after tick 2) puts its camera half way there.
// The camera block (0x470 bytes) and the sound listener it updates (0x4450D0 +0xC80)
// are put back right after; the rest it writes is its own scratch and constant
// tables (0x3F58E8, set once).
// The field of view of a drawn scene (DXC decomp FPS07, change 4): TaskDemo's states call
// 0C0164 with the task in phase 0, after the camera tick; it steps camera +F4 by the zoom
// records for the scene time at task +78 (the camera clock +2C0 less 0 or 1). Called once
// more with the next time (the clock's step from the camera prediction added), it gives the
// next real frame's value, and the extra frame goes half way. It adds to the last value, so
// camera +F4 is set back first and task +70..+7F saved round it. Which state the task is in
// is not read, so the value is used only while the forecast for this frame came true (it does
// on a still shot before a zoom); otherwise the trend below. The trend missed a zoom's first
// step and overshot its end by half a step. ALJIBAXC_FPS60_FOV_EXACT=0: the trend alone.
constexpr BootAddr kTaskDemoVtable = kBase + 0x2EC8BCu, kSceneZoom = kBase + 0xC0164u;
bool predict_fov(psprecomp::Runtime &rt, AllegrexContext &ctx, std::uint32_t clock_was, const std::vector<std::uint8_t> &cam,
                 std::function<void(AllegrexContext &)> then) {
    static const bool on = fix_on("ALJIBAXC_FPS60_FOV_EXACT") && fix_on("ALJIBAXC_FPS60_FOV");
    if (!on) return false;
    auto &m = rt.memory();
    const std::uint32_t clock_next = m.load32(kCamera + 0x2C0u);
    if (clock_next == clock_was || clock_next == 0xFFFFFFFFu || clock_next - clock_was > 2u) return false;
    std::uint32_t task = 0, t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x100u); ++i, t = m.load32(t + 4u))
        if (m.load32(t) == kTaskDemoVtable && !(m.load32(t + 0x14u) & 2u)) { task = t; break; }
    if (!task) return false;
    auto saved = std::make_shared<std::array<std::uint8_t, 16>>();
    m.copy_out(task + 0x70u, std::span<std::uint8_t>(saved->data(), 16));
    std::uint32_t fov_was;
    std::memcpy(&fov_was, cam.data() + 0xF4u, 4);
    m.store32(kCameraFov, fov_was);
    const std::int16_t time = std::int16_t(m.load32(task + 0x78u) & 0xFFFFu);
    m.store16(task + 0x78u, std::uint16_t(time + std::int16_t(clock_next - clock_was)));
    kernel().call_guest(ctx, kSceneZoom, {task, 0, 0, 0}, [&rt, task, saved, then](AllegrexContext &c, std::uint32_t) {
        g_fov_next = load_f(rt, kCameraFov);
        g_fov_next_ok = true;
        rt.memory().copy_in(task + 0x70u, std::span<const std::uint8_t>(saved->data(), 16));
        then(c);
    });
    return true;
}

constexpr BootAddr kSoundListener = kBase + 0x4450D0 + 0xC80;
constexpr std::uint32_t kSoundListenerSize = 0x14;
void predict_camera(psprecomp::Runtime &rt, AllegrexContext &c) {
    auto cam = std::make_shared<std::vector<std::uint8_t>>(kCameraSize + kSoundListenerSize);
    rt.memory().copy_out(kCamera, std::span<std::uint8_t>(cam->data(), kCameraSize));
    rt.memory().copy_out(kSoundListener, std::span<std::uint8_t>(cam->data() + kCameraSize, kSoundListenerSize));
    kernel().call_guest(c, kCameraUpdate, {std::uint32_t(kCamera), 0, 0, 0}, [&rt, cam](AllegrexContext &ctx, std::uint32_t) {
        for (int v = 0; v < 4; v++)
            for (int k = 0; k < 3; k++) g_cam_next[v][k] = load_f(rt, kCamVecs[v] + std::uint32_t(k) * 4);
        for (int k = 0; k < 3; k++) g_up_next[k] = load_f(rt, kCameraUp + std::uint32_t(k) * 4);
        g_cam_next_ok = true;
        auto restore = [&rt, cam](AllegrexContext &c2) {
            rt.memory().copy_in(kCamera, std::span<const std::uint8_t>(cam->data(), kCameraSize));
            rt.memory().copy_in(kSoundListener, std::span<const std::uint8_t>(cam->data() + kCameraSize, kSoundListenerSize));
            hook_h2_extra(rt, c2);
        };
        std::uint32_t clock_was;
        std::memcpy(&clock_was, cam->data() + 0x2C0u, 4);
        if (!predict_fov(rt, ctx, clock_was, *cam, restore)) restore(ctx);
    });
}

void hook_h2(psprecomp::Runtime &rt, AllegrexContext &c) {
    timeline("H2: tick 2 done", kernel().vcount());
    trace_tick2_h2(rt);
    trace_words(rt, "H2");
    if (!g_frame_at_60) { c.pc = kTrampH2; return; }
    OverheadTimer save_timer;
    static const bool allow_cow = std::getenv("ALJIBAXC_FPS60_FULLCOPY") == nullptr;
    g_full_copy = !(allow_cow && g_cow.begin(rt, kUserRam, kUserRamSize));
    if (g_full_copy) {
        g_ram_saved.resize(kUserRamSize);
        rt.memory().copy_out(kUserRam, std::span<std::uint8_t>(g_ram_saved.data(), g_ram_saved.size()));
    }
    g_scratch_saved.resize(kScratchSize);
    rt.memory().copy_out(kScratch, std::span<std::uint8_t>(g_scratch_saved.data(), kScratchSize));
    g_rng_saved = vfpu_rng_state();
    g_rng_calls_before = vfpu_rng_calls();
    static const bool rng_replay = [] { const char *e = std::getenv("ALJIBAXC_FPS60_RNG_REPLAY"); return e && std::string(e) == "1"; }();
    // Only when tick 2 rolled nothing (the real draw's start state is then known).
    if (rng_replay && g_rng_real_start_valid && g_rng_calls_before == g_rng_calls_h1) vfpu_rng_set(g_rng_real_start);
    // No other thread may run until the restore: its writes (the music thread's
    // stream reads, interrupts) would be undone with the draw's.
    kernel().begin_exclusive();
    journal_clear();
    g_extra_hle.clear();
    g_lock_broken_by.clear();
    timeline("extra: RAM saved", kernel().vcount());
    if (camera_interp_on() && camera_predict_on()) {
        predict_camera(rt, c);
        return;
    }
    g_cam_next_ok = false;
    hook_h2_extra(rt, c);
}

// The game has just stopped the world (Start, the boss orb, a collectible): g_run_timer counts
// every tick the world runs and stands still while it is stopped. When it ran since the last real
// frame but not in tick 2, the next real frame shows this one's poses again, and everything the
// extra frame carries half a step on is past its stop for one picture (report_043). The real frame
// is shown once more instead. Not in a cutscene (game phase 4): the timer stands there too, but
// the actors go on. ALJIBAXC_FPS60_FREEZE_HOLD=0: off.
bool world_stopped(psprecomp::Runtime &rt) {
    if (!scenes::on(scenes::kFreezeHold, corrections_on())) return false;
    auto &m = rt.memory();
    const std::uint32_t phase = m.load32(kGamePhase);
    if (m.load32(kRunTimer) != g_timer_h1 || g_timer_h1 == g_timer_h1_prev || phase == 4u) return false;
    scenes::acted(scenes::kFreezeHold, kernel().vcount());
    if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u the world stopped (game phase %u): the real frame again\n", kernel().vcount(), phase);
    return true;
}

// The health bars' fill. The game moves the shown health towards the real one in tick 2 only
// (0x5AABC: the player's by 2 a frame; 0x5BDA4: the boss's by 1), so the extra frame already had
// the next real frame's bar and that frame showed it again: the fill moved at 30 fps. Both are
// drawn shown * 128 / 92 pixels high. The player's gets the unit in between. The boss's has none:
// its sprite gets the height of the half unit (boss_bar_half), once the list is built.
// ALJIBAXC_FPS60_HEALTH_BARS=0: off.
constexpr BootAddr kPlayerStatus = 0x08AF2950u, kBossGauge = 0x08BF9A74u;   // the first is a pointer
constexpr std::uint32_t kShownHealth = 0x138u, kBossShown = 8u, kBossSlide = 12u;
std::int32_t g_shown_health[2] = {-1, -1}, g_boss_shown = -1;   // as the real frame drew them (-1: not known)
bool g_boss_half = false;
void note_health_bars(psprecomp::Runtime &rt) {
    auto &m = rt.memory();
    const std::uint32_t status = m.load32(kPlayerStatus);
    for (std::uint32_t k = 0; k < 2; k++)
        g_shown_health[k] = m.contains(status + kShownHealth, 8u) ? std::int32_t(m.load32(status + kShownHealth + k * 4u)) : -1;
    g_boss_shown = std::int32_t(m.load32(kBossGauge + kBossShown));
}
// The rolling aura of boss part 04 (effect task 2ECF4C, game areas 16 and 24; DXC decomp
// FPS30, state record 94). Its tick 183648 runs in phase 0 only and steps two opacities
// (+0x2F8, +0x2FC; drawn as the bytes +0x2E3, +0x2E7) by a fixed amount: up by an eighth of
// (target - 96) while the counter +0x34 is below 8, then down by (target - 96) / length
// (+0x302), targets +0x300 and +0x301. At the length the next tick starts again from 96 with
// a new random length: that picture holds. Paused (counter unchanged), nothing moves.
// The texture offsets +0x2F0/+0x2F4 are UV_SCROLL's. ALJIBAXC_FPS60_AURA_STEP=0: off.
constexpr BootAddr kAuraVtable = kBase + 0x2ECF4Cu;
std::unordered_map<std::uint32_t, std::uint16_t> g_aura_count;   // task -> counter at the previous extra frame
void aura_half(psprecomp::Runtime &rt) {
    static const bool on = fix_on("ALJIBAXC_FPS60_AURA_STEP");
    if (!on) return;
    auto &m = rt.memory();
    std::unordered_map<std::uint32_t, std::uint16_t> seen;
    std::uint32_t t = m.load32(kRingTasks);
    for (unsigned i = 0; i < 1024u && t && m.contains(t, 0x304u); ++i, t = m.load32(t + 4u)) {
        if (m.load32(t) != kAuraVtable || (m.load32(t + 0x14u) & 2u)) continue;
        const std::uint16_t count = std::uint16_t(m.load32(t + 0x34u) & 0xFFFFu);
        seen[t] = count;
        const auto was = g_aura_count.find(t);
        if (was == g_aura_count.end() || was->second == count) continue;     // new, or not stepped (pause)
        const unsigned length = m.load8(t + 0x302u);
        if (count == length || length == 0u) continue;                       // the next tick starts again
        for (unsigned k = 0; k < 2u; ++k) {
            const std::uint32_t at = t + 0x2F8u + 4u * k, byte_word = t + 0x2E0u + 4u * k;
            const float range = float(m.load8(t + 0x300u + k)) - 96.0f;
            const float op = load_f(rt, at), step = count < 8u ? range / 8.0f : -range / float(length);
            const float half = op + 0.5f * step;
            jstore_f(rt, at, half);
            const std::uint32_t w = m.load32(byte_word);
            jstore32(m, byte_word, (w & 0x00FFFFFFu) | (std::uint32_t(std::uint8_t(int(half))) << 24));
        }
    }
    g_aura_count.swap(seen);
}

void health_bars_half(psprecomp::Runtime &rt) {
    g_boss_half = false;
    if (!scenes::on(scenes::kHealthBars, corrections_on())) return;
    auto &m = rt.memory();
    const auto in_bar = [](std::int32_t v) { return v >= 0 && v <= 92; };
    const std::uint32_t status = m.load32(kPlayerStatus);
    for (std::uint32_t k = 0; k < 2 && m.contains(status + kShownHealth, 8u); k++) {
        const std::uint32_t at = status + kShownHealth + k * 4u;
        const std::int32_t was = g_shown_health[k], now = std::int32_t(m.load32(at));
        if (!in_bar(was) || !in_bar(now) || std::abs(now - was) != 2) continue;
        jstore32(m, at, std::uint32_t((was + now) / 2));
        scenes::acted(scenes::kHealthBars, kernel().vcount());
    }
    const std::int32_t boss = std::int32_t(m.load32(kBossGauge + kBossShown));
    g_boss_half = in_bar(g_boss_shown) && in_bar(boss) && std::abs(boss - g_boss_shown) == 1;
}
// The boss's fill in the extra list: two corners, (x, 139 - h) and (x + 8, 139), its texture from
// (248, 128 - h) to (256, 128). Its top edge and texture row go to the half unit's height.
void boss_bar_half(psprecomp::Runtime &rt, const Summary2D &extra) {
    if (!g_boss_half) return;
    auto &m = rt.memory();
    const std::int32_t boss = std::int32_t(m.load32(kBossGauge + kBossShown));
    const std::int32_t h = boss * 128 / 92, half = (boss + g_boss_shown) * 128 / 184;
    if (h == half) return;
    const float x = float(462 + std::int32_t(m.load32(kBossGauge + kBossSlide)));
    for (const auto &[key, g] : extra)
        for (std::size_t i = 0; i + 1 < g.v.size(); i++) {
            const Vertex2D &a = g.v[i], &b = g.v[i + 1];
            if (a.pf != 2 || a.x != x || b.x != x + 8.0f || a.y != float(139 - h) || b.y != 139.0f || b.pos != a.pos + 16u) continue;
            const std::uint32_t uv = a.pos - 8u;
            if (m.load16(uv) != 248u || m.load16(uv + 2u) != std::uint16_t(128 - h) || m.load16(uv + 18u) != 128u) continue;
            m.store16(a.pos + 2u, std::uint16_t(139 - half));
            m.store16(uv + 2u, std::uint16_t(128 - half));
            scenes::acted(scenes::kHealthBars, kernel().vcount());
            return;
        }
}

// The owner pointer of an effect group. A group's head (kAnimLo + 0x1C + 0x4D0 n) is the
// origin, +0x30 of its component; the component's own owner is at +0x0C, 0x24 before the
// head. +0x4AC from the head, read before, is +0x0C of the NEXT component: in 43,167 of
// 47,240 entries both hold the same pointer, which hid the slip (DXC decomp FPS35).
// ALJIBAXC_FPS60_PARTICLE_OWN=0: +0x4AC as before.
std::uint32_t group_owner(psprecomp::GuestMemory &m, std::uint32_t head) {
    static const bool own = fix_on("ALJIBAXC_FPS60_PARTICLE_OWN");
    return m.load32(own ? head - 0x24u : head + 0x4ACu);
}

// Effects by the game's own step (DXC decomp FPS35, change 17). The effect manager (pointer at
// 2EF620) steps 192 components (3B3430, 0x4D0 bytes; in use when the word at 3ED030 + 4 n is
// set) in two groups: group 1 (byte 3ED338 + n is 1) moves in tick 2, group 0 not. Each holds
// up to eight entries of 0x90 bytes from +0x50; its definition (manager +0x144, 184 bytes,
// index in the high half of +0x44) gives their count (byte +0), whether they move (+1 zero),
// grow (+0x99, 1 to 5) and turn (+0x98, 1 or 3). The extra frame takes group 1 from this real
// frame (g_anim_now) and group 0 as it is, and puts every live entry half its own step on
// (the speed table 3B2A90 by +0x4F): place by velocity, size by growth, angle by spin. An
// entry waiting (age below 0) or ending within the step stays. One rule for what PARTICLES,
// its PARTICLE_ switches, LAST_AGE, HIT_BURST, OWNER_FAR, JUMP_SPLASH and the age clocks of
// ANIM did: whip flames 0.320 -> 0.318 of the points over a quarter of their way off, Holy Water
// 0.218 -> 0.199, Shaft's fireball 0.527 -> 0.505. Not yet: the test whether tick 2 called
// 0317F8, and 0333F4 for the seven definitions that turn round their origin.
// ALJIBAXC_FPS60_PARTICLE_STEP=0: the earlier particle passes.
constexpr BootAddr kEffectManager = kBase + 0x2EF620u, kComponents = kBase + 0x3B3430u, kComponentUsed = kBase + 0x3ED030u;
constexpr BootAddr kComponentGroup = kBase + 0x3ED338u, kEffectSpeeds = kBase + 0x3B2A90u;
constexpr std::uint32_t kComponentCount = 192u, kComponentSize = 0x4D0u;
bool particle_step_on() {
    static const bool on = fix_on("ALJIBAXC_FPS60_PARTICLE_STEP");
    return on;
}
// The age clock (+0x70) of an entry of a component: left to particle_step.
bool entry_age(std::uint32_t clock) {
    const std::uint32_t first = std::uint32_t(kComponents) + 0x50u + 0x70u;
    if (clock < first || clock >= std::uint32_t(kComponents) + kComponentCount * kComponentSize) return false;
    const std::uint32_t off = (clock - 0x70u - std::uint32_t(kComponents)) % kComponentSize;
    return off >= 0x50u && (off - 0x50u) % 0x90u == 0u && (off - 0x50u) / 0x90u < 8u;
}
void particle_step(psprecomp::Runtime &rt) {
    if (!particle_step_on() || g_hold_cut || g_after_cut_frame || g_anim_now.size() * 4u != kAnimHi - kAnimLo) return;
    auto &m = rt.memory();
    const std::uint32_t manager = m.load32(kEffectManager);
    if (!m.contains(manager, 0x150u)) return;
    const std::uint32_t table = m.load32(manager + 0x144u), current = m.load32(manager + 0x148u) & 0xFFu;
    const auto then = [](std::uint32_t at) { return std::bit_cast<std::uint32_t>(g_anim_now[(at - kAnimLo) / 4u]); };
    if (g_anim_prev.size() != g_anim_now.size()) return;
    const auto stepped = [](std::uint32_t at) { const std::size_t i = (at - kAnimLo) / 4u; return g_anim_now[i] != g_anim_prev[i]; };
    for (std::uint32_t slot = 0; slot < kComponentCount; ++slot) {
        const std::uint32_t c = kComponents + slot * kComponentSize, used = kComponentUsed + slot * 4u;
        if (!m.load32(used) || m.load8(c + 0x4Au) != current || (m.load8(c + 0x4Bu) & 1u)) continue;
        const bool late = m.load8(kComponentGroup + slot) == 1u;
        if (late && (!then(used) || then(c + 0x44u) != m.load32(c + 0x44u) || then(c) != m.load32(c) || then(c + 0xCu) != m.load32(c + 0xCu))) continue;
        const std::uint32_t d = table + (m.load32(c + 0x44u) >> 16) * 184u;
        if (!m.contains(d, 184u)) continue;
        const float half = load_f(rt, kEffectSpeeds + m.load8(c + 0x4Fu) * 4u) * 0.5f;
        const std::uint8_t grow = m.load8(d + 0x99u), turn = m.load8(d + 0x98u), count = std::min<std::uint8_t>(m.load8(d), 8u);
        // ALJIBAXC_TRACE_PARTICLE_STEP=1: each component this step looks at (stderr, "[pstep]").
        static const bool trace = std::getenv("ALJIBAXC_TRACE_PARTICLE_STEP") != nullptr;
        if (trace)
            std::fprintf(stderr, "[pstep] v%u slot %u def %u late %d mode %u flags %02X moves %u grow %u turn %u n %u half %.3f origin %.1f %.1f %.1f"
                         " entry0 %.1f %.1f %.1f speed %.2f %.2f %.2f age %.1f/%d cam %.2f %.2f posmode %u/%d real-frame origin %.1f %.1f %.1f\n",
                         kernel().vcount(), slot, m.load32(c + 0x44u) >> 16, late ? 1 : 0, m.load8(c + 0x48u), m.load8(c + 0x4Bu),
                         unsigned(m.load8(d + 1u)), unsigned(grow), unsigned(turn), unsigned(count), double(half),
                         double(load_f(rt, c + 0x30u)), double(load_f(rt, c + 0x34u)), double(load_f(rt, c + 0x38u)),
                         double(load_f(rt, c + 0x50u)), double(load_f(rt, c + 0x54u)), double(load_f(rt, c + 0x58u)),
                         double(load_f(rt, c + 0x60u)), double(load_f(rt, c + 0x64u)), double(load_f(rt, c + 0x68u)),
                         double(load_f(rt, c + 0xC0u)), int(std::int16_t(m.load32(c + 0xC4u) & 0xFFFFu)),
                         double(g_cam_drawn_step[0]), double(g_cam_drawn_step[1]), unsigned(m.load8(d + 0x9Cu)), int(std::int8_t(m.load8(c + 0x4Eu))),
                         double(std::bit_cast<float>(then(c + 0x30u))), double(std::bit_cast<float>(then(c + 0x34u))), double(std::bit_cast<float>(then(c + 0x38u))));
        // A late component's origin with its entries: owner-following ones (positioning modes 6
        // to 8, +0x48 set) are moved by the draw by the owner's way since the snapshot at +0x30,
        // which the real draw renewed. Entries from the real frame against tick 2's snapshot
        // were moved by the wrong way: the Cross Item Crash's crosses (definitions 1110 to 1113)
        // shook (report_062, report_065).
        if (late) for (std::uint32_t k = 0x30u; k < 0x40u; k += 4u) jstore32(m, c + k, then(c + k));
        for (std::uint32_t e = c + 0x50u, n = count; n--; e += 0x90u) {
            if (late) for (std::uint32_t k = 0; k < 0x90u; k += 4u) jstore32(m, e + k, then(e + k));
            const float age = load_f(rt, e + 0x70u);
            if (!(age >= 0.0f) || int(age + 2.0f * half) >= int(std::int16_t(m.load32(e + 0x74u) & 0xFFFFu))) continue;
            // Only an entry the game stepped since the real frame before: in a pause the speeds
            // stay set while nothing moves, and the half step made the fire shake (report_059).
            if (!stepped(e + 0x70u)) continue;
            const auto add = [&](std::uint32_t to, std::uint32_t by) { jstore_f(rt, e + to, load_f(rt, e + to) + load_f(rt, e + by) * half); };
            if (m.load8(d + 1u) == 0u) for (std::uint32_t k = 0; k < 12u; k += 4u) if (k != 8u || !(m.load8(c + 0x4Bu) & 2u)) add(k, 0x10u + k);
            if (grow > 0u && grow < 6u) for (std::uint32_t k = 0; k < 12u; k += 4u) add(0x30u + k, 0x40u + k);
            if (turn == 1u) add(0x58u, 0x68u);
            if (turn == 3u) for (std::uint32_t k = 0; k < 12u; k += 4u) add(0x50u + k, 0x60u + k);
        }
    }
}

// The extra frame, once RAM is saved (and the camera's next place known).
void hook_h2_extra(psprecomp::Runtime &rt, AllegrexContext &c) {
    OverheadTimer extra_timer;
    scenes::at(rt.memory().load32(kStage), rt.memory().load32(kStageArea), kernel().vcount());
    note_bend_h2(rt);                                           // before the extra frame changes RAM
    aura_half(rt);
    health_bars_half(rt);
    // Active pool clocks (advanced by exactly 1.0 since the previous real frame) read
    // half way to their next value. ALJIBAXC_FPS60_ANIM=0 turns this off (diagnostics).
    static const bool interp_anim = fix_on("ALJIBAXC_FPS60_ANIM");
    // ALJIBAXC_FPS60_ANIM_STEP=x: how far the clocks read ahead in the extra frame (default 0.5).
    static const float anim_step = [] { const char *e = std::getenv("ALJIBAXC_FPS60_ANIM_STEP"); return e ? float(std::atof(e)) : 0.5f; }();
    // Characters: a half-step animation counter does NOT give in-between poses (the game
    // does not blend keyframes on it; tested: more twitching), so this stays off unless
    // ALJIBAXC_FPS60_PLAYER_ANIM=1 (experiments only).
    static const bool interp_player = std::getenv("ALJIBAXC_FPS60_PLAYER_ANIM") != nullptr;
    if (interp_anim && interp_player)
        for (int k = 0; k < 2; k++)
            if (g_pl_obj[k] && g_pl_now[k] - g_pl_prev[k] == 1.0f) jstore_f(rt, g_pl_obj[k] + kPlayerAnim, g_pl_now[k] + 0.5f);
    // Pose blending: the extra list is built with the characters' NEXT animation frame
    // (a real pose); the renderer averages its bone matrices with this frame's, giving
    // the pose half way between. Only while an animation runs (+1.0 per frame).
    static const bool pose_blend = std::getenv("ALJIBAXC_FPS60_POSE") != nullptr;   // superseded by actor re-animation
    static const bool trace_pose = std::getenv("ALJIBAXC_TRACE_POSE") != nullptr;
    static unsigned pose_frames = 0;
    if (trace_pose && g_pl_obj[0] && ++pose_frames % 15 == 0)
        std::fprintf(stderr, "[pose] Richter counter %g (previous real frame %g): next pose %s\n", double(g_pl_now[0]),
                     double(g_pl_prev[0]), g_pl_now[0] - g_pl_prev[0] == 1.0f ? "applied" : "not applied");
    if (pose_blend && !interp_player)
        for (int k = 0; k < 2; k++)
            if (g_pl_obj[k] && g_pl_now[k] - g_pl_prev[k] == 1.0f) jstore_f(rt, g_pl_obj[k] + kPlayerAnim, g_pl_now[k] + 1.0f);
    // Effect particles (0x90-byte records, clock at +0x70: Dracula's fireballs'
    // flames, report_004 at 0x08BB9B00, report_007 at 0x08BB7480): the game moves them once per real frame
    // (+0x00/+0x04/+0x08, x y z), so the extra frame drew them where the last real
    // frame did while the fireball itself moved on: the flames jumped about it.
    // A particle whose clock ran on by 1.0 (the same particle, not a new one) is
    // drawn half a step on. Also when tick 2 moved it: some (Dracula's first-form
    // fireball trail, report_011) move unevenly from tick to tick (+4 then -25),
    // which the original never shows (it draws every other tick); their tick-2
    // place made them shake.
    static const bool interp_particles = fix_on("ALJIBAXC_FPS60_PARTICLES");
    // On by default since 2026-12-09 (report_001, Death's scythe breaking up: its burning
    // pieces, textures 09251440 and 09230840, were drawn a whole step early in every extra
    // frame; with this rule 4 percent of their points are off the half-way point, 100
    // percent before; stage 1's flames 66 -> 3 percent). =0 turns it off.
    // Type 3 records (+0x74 = 0x3.......) are left alone: moved together with the type 2
    // records next to them, the effect drawn from both (texture 09220240, stage 0 intro)
    // went a step backwards (median 3.5 -> 7.5 pixels off the half-way point; 2.0 with
    // type 3 left alone). Measured in the replay of session1 only.
    // Earlier note (it was off by default): measured in a replay of
    // Dracula's fight with the user's settings (--fast, every vblank), the
    // fireball trail's leading edge moved 45 percent of the real step into the
    // extra frame with only the clocks advanced (above), and 70 to 98 percent with
    // the particle positions moved as well: the flames are drawn from their clocks,
    // and moving the positions too counted the step twice (the 30 fps look).
    static const bool trace_particles = std::getenv("ALJIBAXC_TRACE_PARTICLES") != nullptr;
    unsigned particles_moved = 0;
    g_cam_followers.clear();
    g_item_crash_frame = false;
    g_burst_held.clear();
    g_item_crash_records = 0;
    {   // the effect region as tick 2 left it, before any change below
        const std::size_t n = (kAnimHi - kAnimLo) / 4;
        g_anim_t2_prev.swap(g_anim_t2);
        g_anim_t2.resize(n);
        rt.memory().copy_out(kAnimLo, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t *>(g_anim_t2.data()), n * 4));
    }
    const bool have_t2 = g_anim_t2_prev.size() == g_anim_t2.size();
    static const bool camera_rule = fix_on("ALJIBAXC_FPS60_PARTICLE_CAMERA");
    static const bool unowned_rule = fix_on("ALJIBAXC_FPS60_PARTICLE_UNOWNED");
    // The groups (see the owner rule below) whose owner pointer (group_owner) leads to their own owner, one that
    // stays near the origin: the origin after tick 2 and the axes the owner moved on in. A
    // chain's later groups can hold a pointer to something else entirely; they share the
    // origin, so they take the answer from here.
    struct Carried { float origin[3]; bool axis[3]; std::uint32_t owner; };
    std::vector<Carried> chain_owners;
    // Where an owner keeps its position. A group's owner is either the position itself or
    // the game's effect object (Holy Water's flames, report_019: +0x00 its class, +0x04..
    // zero, position at +0x10). Read at +0x00 the latter gave 0 0 0, the group counted as
    // having no owner, and its flames took a whole step on top of the owner's in the
    // extra frame: they crawled along the ground in jerks. ALJIBAXC_FPS60_PARTICLE_OBJECT=0: not.
    static const bool object_owner_rule = fix_on("ALJIBAXC_FPS60_PARTICLE_OBJECT");
    const auto owner_position = [&rt](std::uint32_t owner) {
        constexpr BootAddr kEffectObject = kBase + 0x2EC4F8u;
        auto &m = rt.memory();
        return object_owner_rule && m.contains(owner, 0x20) && m.load32(owner) == kEffectObject ? owner + 0x10u : owner;
    };
    if (camera_rule && have_t2 && interp_particles && g_anim_t2.size() == g_anim_now.size())
        for (std::uint32_t head = std::uint32_t(kAnimLo) + 0x1Cu; head + 0x4D0u <= kAnimHi; head += 0x4D0u) {
            std::uint32_t owner = group_owner(rt.memory(), head);
            if (owner == 0u || !rt.memory().contains(owner, 12)) continue;
            owner = owner_position(owner);
            Carried c;
            c.owner = owner;
            bool near = true;
            for (std::uint32_t k = 0; k < 3; k++) {
                const float o = load_f(rt, owner + k * 4);
                c.origin[k] = g_anim_t2[(head - kAnimLo) / 4 + k];
                c.axis[k] = o != c.origin[k];
                near = near && std::fabs(o - c.origin[k]) < 128.0f;
            }
            if (near) chain_owners.push_back(c);
        }
    if (interp_anim && g_anim_prev.size() == g_anim_now.size()) {
        for (std::size_t i = 0; i < g_anim_now.size(); i++)
            if (g_anim_now[i] - g_anim_prev[i] == 1.0f && std::fabs(g_anim_now[i]) < 1e6f) {
                const std::uint32_t clock = kAnimLo + std::uint32_t(i) * 4;
                if (particle_step_on() && entry_age(clock)) continue;   // an effect entry: particle_step moves it, its age stays
                jstore_f(rt, clock, g_anim_now[i] + anim_step);
                if (!interp_particles || i < 0x70u / 4 || clock + 0x20u > kAnimHi) continue;
                // The splash of Maria's double jump: records with +0x74 = 0x080000NN and +0x78 =
                // 0x10002000, which the test below passes over. Each group steps every other tick,
                // some in tick 1 (left where the real frame had them) and some in tick 2 (drawn
                // where the next real frame has them): the sparkles moved in turns. Half way to
                // tick 2's place, or half their last step on. ALJIBAXC_FPS60_JUMP_SPLASH=0: off.
                if ((rt.memory().load32(clock + 4u) >> 8) == 0x080000u && rt.memory().load32(clock + 8u) == 0x10002000u) {
                    if (!have_t2 || !scenes::on(scenes::kJumpSplash, corrections_on())) continue;
                    const std::size_t j = i - 0x70u / 4;
                    const bool in_tick2 = g_anim_t2[i] != g_anim_now[i];
                    if (!in_tick2 && g_anim_prev[i] < 0.0f) continue;      // born at this real frame: no step yet
                    for (std::size_t k = 0; k < 0x70u / 4; k++) {
                        const float now = g_anim_now[j + k], step = in_tick2 ? g_anim_t2[j + k] - now : now - g_anim_prev[j + k];
                        if (step == 0.0f || !(std::fabs(now) < 1e6f) || !(std::fabs(step) <= 64.0f)) continue;
                        jstore_f(rt, clock - 0x70u + std::uint32_t(k) * 4, now + anim_step * step);
                    }
                    scenes::acted(scenes::kJumpSplash, kernel().vcount());
                    ++particles_moved;
                    continue;
                }
                // A particle record (layout seen in report_004, 007 and 008, whose pools sit
                // at different offsets): +0x74 is 0xN00000NN (type, count), +0x84..+0x8F are
                // zero. (Only +0x74 ending in 0x0005 missed the fireball's own glow layers.)
                if ((rt.memory().load32(clock + 4u) & 0x0FFFFF00u) != 0u || rt.memory().load32(clock + 0x14u) != 0u ||
                    rt.memory().load32(clock + 0x18u) != 0u || rt.memory().load32(clock + 0x1Cu) != 0u) continue;
                // +0x74's low byte is the particle's life: the game last draws it at age
                // NN-1 and then replaces it. Moving such a record at all in the extra frame
                // flared it for one in-between: the puffs beside the splash under Stage 3's
                // stream (age alone held back: no change; nothing moved: gone). It is left
                // as the game has it. ALJIBAXC_FPS60_LAST_AGE=0: off.
                // The burst where Richter's whip hits (report_047) is three such types: at the
                // age equal to its life the game draws each once more in the same place, so
                // moving it on at the age before made the burst step back, then vanish.
                // ALJIBAXC_FPS60_HIT_BURST=0: off.
                const std::uint32_t kind = rt.memory().load32(clock + 4u), life = kind & 0xFFu;
                const bool burst = kind == 0x20000003u || kind == 0x20000004u || kind == 0x70000007u;
                const scenes::Fix age_fix = burst && scenes::on(scenes::kHitBurst, corrections_on()) ? scenes::kHitBurst : scenes::kLastAge;
                const bool last_age = life != 0u && g_anim_now[i] + 1.0f == float(life) && scenes::on(age_fix, corrections_on());
                if (last_age) {
                    jstore_f(rt, clock, g_anim_now[i]);
                    scenes::acted(age_fix, kernel().vcount());
                    if (age_fix == scenes::kHitBurst) g_burst_held.push_back({g_anim_now[i - 0x70u / 4], g_anim_now[i - 0x70u / 4 + 1], g_anim_now[i - 0x70u / 4 + 2]});
                }
                const bool type3 = (rt.memory().load32(clock + 4u) >> 28) == 3u;   // see above
                // Born at this real frame (clock -1 -> 0): at the frame before, the record
                // still held the particle it replaced, so "now - prev" is the jump from that
                // one to the new one, not motion, and half of it again put the new flame off
                // its place (Stage 1 area 7's braziers, 2026-12-10: pieces below and beside
                // the bowl; 88 of the 90 wrong guesses in a replay were such births).
                // ALJIBAXC_FPS60_PARTICLE_BIRTHS=1: moved as before.
                static const bool move_births = [] { const char *e = std::getenv("ALJIBAXC_FPS60_PARTICLE_BIRTHS"); return e && std::string(e) == "1"; }();
                const std::size_t j = i - 0x70u / 4;               // the record's +0x00
                // A position whose last step is the record's own velocity (+0x10..+0x18) is
                // the same particle moving, however big the step: the Cross Item Crash's
                // giant crosses rise 82 a frame, past sane()'s limits, so every other
                // picture showed them a whole step on. Theirs also move while the clock is
                // still below zero. ALJIBAXC_FPS60_PARTICLE_VELOCITY=0: not.
                static const bool velocity_rule = fix_on("ALJIBAXC_FPS60_PARTICLE_VELOCITY");
                const auto at_velocity = [j](std::size_t k, float d) {
                    const float v = g_anim_now[j + 4u + k];
                    return velocity_rule && d != 0.0f && std::fabs(d) <= 256.0f && std::fabs(d - v) <= 0.02f * std::fabs(v) + 0.1f;
                };
                const auto flies = [&](std::size_t k) {   // only past sane()'s 64: the rest stays as it was
                    const float d = g_anim_now[j + k] - g_anim_prev[j + k];
                    return std::fabs(d) > 64.0f && at_velocity(k, d);
                };
                // Type 3 records and births get no step of their own; in a group tied to the
                // view they still go with the camera (below).
                const bool own_step = !type3 && (move_births || g_anim_prev[i] >= 0.0f || flies(0) || flies(1) || flies(2));
                // Every value of the record that is a plain number and changed since the
                // last real frame, not only x y z: the drawn flame is built from its size,
                // stretch, fade and offsets too (+0x14 to +0x6C changed once per real frame
                // in report_004/005, drawn frozen or a step early in the extra frame), and
                // a half-moved record drew a flame off its path. Angles that wrapped round,
                // flags and packed bytes (tiny or huge as floats) are left alone.
                const auto plain = [](float v) { return v == 0.0f || (std::fabs(v) > 1e-6f && std::fabs(v) < 1e6f); };
                bool moved = false;
                // Where the game's second tick already moved a value (Dracula's dark orbs,
                // measured in a replay: the extra frame drew them where the next real frame
                // would, then the real frame barely moved: a step every other frame), it is
                // drawn half way from this real frame's value to that one. Values tick 2
                // left alone go on half a step from the real frame before.
                const auto sane = [](float a, float b) {
                    const float d = a - b;
                    return std::fabs(d) <= 64.0f && std::fabs(d) <= 0.5f * std::max(std::fabs(a), std::fabs(b)) + 2.0f;
                };
                // Records carried by an owner (Stage 2 area 12, the fishmen's pink fireball,
                // 2026-12-10): the pool is groups of 0x4D0 bytes from the manager's +0x1C,
                // a header (+0x00 x y z, the origin) then 8 records at +0x20, and a trailer
                // whose owner pointer (group_owner) may point at the owner's position. Such a group's origin is set
                // from its owner in tick 1 (its records' x y z carried with it) and stays
                // put in tick 2, while the owner moves on; the draw adds the owner's offset
                // from the origin, so in the extra frame the records were already moved by
                // the owner's tick-2 step. Half their whole step on top of it drew the
                // fireball 1.15 steps on in world space (0.77 on screen), every other picture
                // a long jump. Their x y z go on half of their own step (relative to the
                // origin) instead; the owner's step comes with the draw. Only where the
                // origin moved between real frames and not in tick 2.
                // ALJIBAXC_FPS60_PARTICLE_OWNER=0: moved as before.
                static const bool owner_rule = fix_on("ALJIBAXC_FPS60_PARTICLE_OWNER");
                float origin_step[3] = {0.0f, 0.0f, 0.0f};
                float unowned_step[3] = {0.0f, 0.0f, 0.0f};   // the origin's step, for a group with no owner (below)
                bool will_hold = false;                        // such a group is left behind on the next frame
                // A group whose origin moved exactly as the camera's target did is tied to
                // the view on that axis (the Cross Item Crash's crosses, sideways): its
                // records go where the extra frame's camera goes, not half their own last
                // step on. The owner rule held them at this real frame's x, so they shook
                // while the camera moved. Their owner rises on both ticks but follows the
                // camera on tick 1 only, so the owner rule is also taken axis by axis.
                // ALJIBAXC_FPS60_PARTICLE_CAMERA=0: as before.
                bool follows[3] = {false, false, false};
                std::uint32_t drawn_from = 0;   // the owner whose offset from the origin the draw adds
                bool whip_flame = false;        // a group of Richter's Item Crash flame: left as tick 2 drew it (kOwnerFar)
                if (owner_rule && have_t2) {
                    constexpr std::uint32_t kGroup = 0x4D0;
                    const std::uint32_t kGroup0 = std::uint32_t(kAnimLo) + 0x1Cu;
                    const std::uint32_t rec = clock - 0x70u, off = (rec - kGroup0) % kGroup;
                    const std::uint32_t head = rec - off;
                    if (rec >= kGroup0 + 0x20u && off >= 0x20u && (off - 0x20u) % 0x90u == 0 && (off - 0x20u) / 0x90u < 8 &&
                        head + kGroup <= kAnimHi) {
                        const std::size_t h = (head - kAnimLo) / 4;
                        bool moved_real = false, moved_t2 = false;
                        if (scenes::on(scenes::kOwnerFar, corrections_on())) {
                            const std::uint32_t own = group_owner(rt.memory(), head);
                            if (own != 0u && rt.memory().contains(own, 12)) {
                                const std::uint32_t at = owner_position(own);
                                float fastest = 0.0f;
                                for (std::size_t k = 0; k < 3; k++) fastest = std::max(fastest, std::fabs(g_anim_now[h + k] - g_anim_prev[h + k]));
                                whip_flame = fastest >= 12.0f && (load_f(rt, at) != 0.0f || load_f(rt, at + 4) != 0.0f || load_f(rt, at + 8) != 0.0f);
                                if (whip_flame) { scenes::acted(scenes::kOwnerFar, kernel().vcount()); if (++g_item_crash_records >= 60u) g_item_crash_frame = true; }
                            }
                        }
                        for (std::size_t k = 0; k < 3; k++) {
                            const float en = g_anim_now[h + k], ep = g_anim_prev[h + k], et = g_anim_t2[h + k];
                            if (!(std::fabs(en) < 1e6f) || !(std::fabs(ep) < 1e6f)) { moved_real = false; moved_t2 = true; break; }
                            if (en != ep) moved_real = true;
                            if (et != en) moved_t2 = true;
                        }
                        // Not every group of a chain keeps the owner pointer (the fireball's
                        // fourth group had none, its origin moving with the others). Where
                        // there is one, the draw adds nothing on an axis where the owner has
                        // not moved on from the origin in tick 2.
                        if (moved_real && !moved_t2) {
                            std::uint32_t owner = group_owner(rt.memory(), head);
                            const bool have_owner = owner != 0u && rt.memory().contains(owner, 12);
                            if (have_owner) owner = owner_position(owner);
                            bool carried[3] = {true, true, true};
                            bool known = false;   // carried[] is an owner's answer, axis by axis
                            if (have_owner) {
                                bool any = false, near = true;
                                for (std::uint32_t k = 0; k < 3; k++) {
                                    const float o = load_f(rt, owner + k * 4);
                                    carried[k] = o != g_anim_t2[h + k];
                                    any = any || carried[k];
                                    near = near && std::fabs(o - g_anim_t2[h + k]) < 128.0f;
                                }
                                known = camera_rule && near;
                                if (known) drawn_from = owner;
                                else carried[0] = carried[1] = carried[2] = any;
                            }
                            if (!known)
                                for (const Carried &c : chain_owners)
                                    if (c.origin[0] == g_anim_t2[h] && c.origin[1] == g_anim_t2[h + 1] && c.origin[2] == g_anim_t2[h + 2]) {
                                        std::memcpy(carried, c.axis, sizeof carried);
                                        drawn_from = c.owner;
                                        known = true;
                                        break;
                                    }
                            // No owner anywhere in the chain (the pointer is empty, or leads
                            // to nothing near the origin): the draw adds nothing, so the
                            // records take their whole step. The falling candle's flame
                            // (Stage 3, report_004; its pointer led to 0 0 0) stood still
                            // in every extra frame while the candle fell on.
                            // Not on the origin's first step, though: the candle breaking off
                            // jumps into its fall, and the candle's mesh does not carry that
                            // jump on in the next extra frame, so its flame flew off it
                            // (report_007). ALJIBAXC_FPS60_PARTICLE_UNOWNED=0: taken as
                            // carried, as before.
                            bool going = false;
                            if (g_anim_prev2.size() == g_anim_now.size())
                                for (std::size_t k = 0; k < 3; k++) going = going || g_anim_prev[h + k] != g_anim_prev2[h + k];
                            // Richter's Item Crash without a subweapon (report_036): the whip's flame groups
                            // have a live owner (the whip) that is far from their origin. Taken as unowned
                            // they went half a step on while the groups the owner rule carried stayed,
                            // and the flame came apart (kOwnerFar, fps60_scenes.hpp).
                            // Only a fast origin (12 units a real frame or more) with an owner that is
                            // somewhere: a pointer to an empty place (0 0 0) is another case.
                            bool owner_far = have_owner && scenes::on(scenes::kOwnerFar, corrections_on());
                            if (owner_far) {
                                float fastest = 0.0f;
                                for (std::size_t k = 0; k < 3; k++) fastest = std::max(fastest, std::fabs(g_anim_now[h + k] - g_anim_prev[h + k]));
                                const bool somewhere = load_f(rt, owner) != 0.0f || load_f(rt, owner + 4) != 0.0f || load_f(rt, owner + 8) != 0.0f;
                                owner_far = fastest >= 12.0f && somewhere;
                            }
                            if (owner_far && !known && going) scenes::acted(scenes::kOwnerFar, kernel().vcount());
                            if (!known && going && camera_rule && unowned_rule && !owner_far) {
                                carried[0] = carried[1] = carried[2] = false;
                                for (std::size_t k = 0; k < 3; k++) unowned_step[k] = g_anim_now[h + k] - g_anim_prev[h + k];
                                // The game drags these records along with the origin, but
                                // not on a frame where one of them is born by the next
                                // frame's first tick (report_012: the falling candle's tail,
                                // held one frame in four). A group whose clocks run in tick
                                // 2 is not held. A record about to be born reads -1.
                                for (std::size_t r = 0; r < 8; r++) {
                                    const std::size_t c = h + 0x20u / 4 + r * (0x90u / 4) + 0x70u / 4;
                                    will_hold = will_hold || (g_anim_now[c] == -1.0f && g_anim_t2[c] == -1.0f);
                                }
                            }
                            for (std::size_t k = 0; k < 3; k++) {
                                const float step = g_anim_now[h + k] - g_anim_prev[h + k];
                                follows[k] = camera_rule && (!known || !carried[k]) && step != 0.0f &&   // no owner of its own: the view's
                                             std::fabs(step - (g_cam_now[1][k] - g_cam_prev[1][k])) < 0.25f;
                                if (carried[k] || follows[k]) origin_step[k] = step;
                                // With an owner, the owner goes with the camera: the draw adds its
                                // offset from the origin to the records, and draws the crosses'
                                // glow at the owner itself, which no record holds.
                                if (follows[k] && drawn_from != 0u) {
                                    const std::uint32_t at = drawn_from + std::uint32_t(k) * 4;
                                    bool have = false;
                                    for (const CamFollower &f : g_cam_followers) have = have || f.at == at;
                                    if (!have) g_cam_followers.push_back({at, k, load_f(rt, at)});
                                }
                            }
                        }
                    }
                }
                if (whip_flame) continue;
                if (!own_step) {
                    for (std::size_t k = 0; k < 3; k++)
                        if (follows[k] && drawn_from == 0u && plain(g_anim_now[j + k]))
                            g_cam_followers.push_back({clock - 0x70u + std::uint32_t(k) * 4, k, g_anim_now[j + k]});
                    continue;
                }
                // Was this record left behind on the last frame, while its origin moved?
                float rec2 = 0.0f, step2 = 0.0f;
                for (std::size_t k = 0; k < 3; k++)
                    if (unowned_step[k] != 0.0f) {
                        const float d = g_anim_now[j + k] - g_anim_prev[j + k];
                        rec2 += d * d;
                        step2 += unowned_step[k] * unowned_step[k];
                    }
                const bool held = step2 > 4.0f && rec2 < 0.25f * step2;
                if (last_age) continue;
                for (std::size_t k = 0; k < 0x70u / 4; k++) {
                    const std::uint32_t at = clock - 0x70u + std::uint32_t(k) * 4;
                    const float now = g_anim_now[j + k], prev = g_anim_prev[j + k], cur = g_anim_t2[j + k];
                    if (k < 3 && origin_step[k] != 0.0f) {
                        if (now == prev || !plain(now) || !plain(prev)) continue;
                        const float own = (now - prev) - origin_step[k];
                        if (std::fabs(own) > 64.0f && !at_velocity(k, own)) continue;   // the falling crosses: 169
                        if (follows[k] && drawn_from == 0u) g_cam_followers.push_back({at, k, now + anim_step * own});   // + the camera's, once placed
                        else jstore_f(rt, at, now + anim_step * own);
                        moved = true;
                        continue;
                    }
                    // An unowned group's records: their own step, plus the origin's if the
                    // game drags them on the next frame.
                    if (k < 3u && unowned_step[k] != 0.0f) {
                        if (!plain(now) || !plain(prev)) continue;
                        const float own = (now - prev) - (held ? 0.0f : unowned_step[k]);
                        const float next = own + (will_hold ? 0.0f : unowned_step[k]);
                        if ((std::fabs(own) > 64.0f && !at_velocity(k, own)) || std::fabs(next) > 256.0f) continue;
                        jstore_f(rt, at, now + anim_step * next);
                        moved = true;
                        continue;
                    }
                    // Half a step on from this real frame along the last real step,
                    // whatever tick 2 did: the game moves these unevenly between its two
                    // ticks (Dracula's fireball trail, replay with the user's settings:
                    // +25 in tick 1, -1 in tick 2), so tick 2's value is no in-between.
                    (void)cur; (void)have_t2;
                    const bool fast = k < 3u && flies(k);   // past sane()'s 64 a frame: its own velocity
                    if (now == prev || !plain(now) || !plain(prev) || !(fast || sane(now, prev))) continue;
                    if (trace_particles && fast && !sane(now, prev)) std::fprintf(stderr, "[fast-particle] v%u %08X axis %zu step %.1f\n", kernel().vcount(), at, k, double(now - prev));
                    jstore_f(rt, at, now + anim_step * (now - prev));
                    moved = true;
                }
                if (!moved) continue;
                ++particles_moved;
            }
    }
    static unsigned particle_frames = 0;
    if (trace_particles && ++particle_frames % 60 == 0) std::fprintf(stderr, "[particles] %u moved half a step in the extra frame\n", particles_moved);
    // ALJIBAXC_TRACE_PARTICLE_RECORDS=v0:v1: every record laid out like a particle in those
    // vblanks (clock before/now, +0x74, x y z now and as drawn), moved or not.
    {
        static const auto prange = [] {
            std::pair<unsigned, unsigned> r{1u, 0u};
            if (const char *e = std::getenv("ALJIBAXC_TRACE_PARTICLE_RECORDS")) std::sscanf(e, "%u:%u", &r.first, &r.second);
            return r;
        }();
        const unsigned v = kernel().vcount();
        if (v >= prange.first && v <= prange.second && g_anim_prev.size() == g_anim_now.size()) {
            auto &m = rt.memory();
            // ALJIBAXC_TRACE_EFFECT_DIFF=lo:hi (hex): every word there that differs between
            // the real frame before, this real frame and tick 2.
            static const auto drange = [] {
                std::pair<std::uint32_t, std::uint32_t> r{0u, 0u};
                if (const char *e = std::getenv("ALJIBAXC_TRACE_EFFECT_DIFF")) std::sscanf(e, "%x:%x", &r.first, &r.second);
                return r;
            }();
            if (drange.second > drange.first && have_t2)
                for (std::uint32_t a = std::max<std::uint32_t>(drange.first, kAnimLo) & ~3u; a < drange.second && a < kAnimHi; a += 4) {
                    const std::size_t i = (a - kAnimLo) / 4;
                    const float p = g_anim_prev[i], n = g_anim_now[i], t = g_anim_t2[i];
                    std::uint32_t pb, nb, tb; std::memcpy(&pb, &p, 4); std::memcpy(&nb, &n, 4); std::memcpy(&tb, &t, 4);
                    if (pb != nb || nb != tb)
                        std::fprintf(stderr, "[ediff] v%u %08X prev %g now %g tick2 %g (%08X %08X %08X)\n", v, a, double(p), double(n), double(t), pb, nb, tb);
                }
            for (std::size_t i = 0x70u / 4; i < g_anim_now.size(); i++) {
                const std::uint32_t clock = kAnimLo + std::uint32_t(i) * 4;
                if (clock + 0x20u > kAnimHi) break;
                const std::uint32_t t = m.load32(clock + 4u);
                if ((t & 0x0FFFFF00u) != 0u || (t >> 28) == 0u || m.load32(clock + 0x14u) != 0u || m.load32(clock + 0x18u) != 0u || m.load32(clock + 0x1Cu) != 0u) continue;
                const float cn = g_anim_now[i], cp = g_anim_prev[i];
                if (!(std::fabs(cn) < 1e6f) || (cn == 0.0f && cp == 0.0f)) continue;
                const std::size_t j = i - 0x70u / 4;
                std::fprintf(stderr, "[prec] v%u %08X clock %g -> %g type %08X xyz %.1f %.1f %.1f (prev %.1f %.1f %.1f) drawn %.1f %.1f %.1f\n", v,
                             clock - 0x70u, double(cp), double(cn), t, double(g_anim_now[j]), double(g_anim_now[j + 1]), double(g_anim_now[j + 2]),
                             double(g_anim_prev[j]), double(g_anim_prev[j + 1]), double(g_anim_prev[j + 2]),
                             double(load_f(rt, clock - 0x70u)), double(load_f(rt, clock - 0x6Cu)), double(load_f(rt, clock - 0x68u)));
                // ALJIBAXC_TRACE_PARTICLE_FULL=hex address: that record's every word
                // (+0x00..+0x6C) at the real frame before, this real frame, after tick 2
                // and as drawn.
                static const std::uint32_t full = [] { const char *e = std::getenv("ALJIBAXC_TRACE_PARTICLE_FULL"); return e ? std::uint32_t(std::strtoul(e, nullptr, 16)) : 0u; }();
                if (clock - 0x70u == full && have_t2) {
                    const auto row = [&](const char *what, auto get) {
                        std::fprintf(stderr, "[prec-full] v%u %-5s", v, what);
                        for (std::size_t k = 0; k < 0x74u / 4; k++) std::fprintf(stderr, " %g", double(get(k)));
                        std::fprintf(stderr, "\n");
                    };
                    row("prev", [&](std::size_t k) { return g_anim_prev[j + k]; });
                    row("now", [&](std::size_t k) { return g_anim_now[j + k]; });
                    row("tick2", [&](std::size_t k) { return g_anim_t2[j + k]; });
                    row("drawn", [&](std::size_t k) { return load_f(rt, clock - 0x70u + std::uint32_t(k) * 4); });
                }
            }
        }
    }
    {
        const unsigned popped = place_score_pops(rt);
        static const bool trace_pops = std::getenv("ALJIBAXC_TRACE_SCORE_POP") != nullptr;
        if (trace_pops && popped) std::fprintf(stderr, "[score-pop] v%u %u placed half a rise further\n", kernel().vcount(), popped);
        const unsigned placed = place_projectiles(rt);
        static const bool trace_proj = std::getenv("ALJIBAXC_TRACE_PROJECTILES") != nullptr;
        static unsigned proj_frames = 0;
        if (trace_proj && ++proj_frames % 30 == 0) std::fprintf(stderr, "[projectiles] %zu known, %u placed half way in the extra frame\n", g_projectiles.size(), placed);
    }
    // The original always draws after tick 1, with the substep at 0: draw code that
    // checks it (only drawing on substep 0) must see the same here. Restored with RAM.
    jstore32(rt.memory(), kFrameSubstep, 0);
    // Camera half way along its motion; a cut (large jump) keeps the new position.
    // ALJIBAXC_FPS60_CAMERA=0 leaves the camera as tick 1 set it (diagnostics).
    const bool interp_camera = camera_interp_on();
    // A camera the game moved in tick 2 as well (in-game cutscenes: run17's capture
    // showed the extra frame's view far off the real ones) is the real view of the
    // extra frame: kept as it is. Only a camera tick 2 left alone is placed half way.
    static const bool trace_cam = std::getenv("ALJIBAXC_TRACE_REANIM") != nullptr;
    static unsigned cam_frames = 0;
    const bool log_cam = trace_cam && ++cam_frames % 120 == 0;
    bool cut_in_tick2 = false;
    std::FILE *const ftf = frame_trace();
    if (!g_shared_saved.empty()) {                                  // the extra list never ran (should not happen)
        restore_shared(rt.memory());
        if (ftf) ft("  2d: shared vertices put back late\n");
    }
    {
        unsigned verts = 0;
        list_prims(rt, kListMain + g_real_list_idx * 0x40000u, g_real_prims, verts);
        if (ftf) {
            g_ft.clear(); ft("v%u extra frame: real list %u prims %u vertices\n", kernel().vcount(), g_real_prims, verts);
            ft_view(rt, "real", kListMain + g_real_list_idx * 0x40000u);
            ft_views(rt, "real", kListMain + g_real_list_idx * 0x40000u);
            std::vector<Draw3D> now = list_draws(rt, kListMain + g_real_list_idx * 0x40000u);
            check_inbetween(now);
            g_draws_real.swap(now);
            g_draws_extra.clear();
        }
        if (ftf || smooth_2d_on()) {
            g_2d_prev2.swap(g_2d_prev); g_2d_prev2_v = g_2d_prev_v;
            g_2d_prev.swap(g_2d_real); g_2d_prev_v = g_2d_real_v;
            g_2d_real = list_2d(rt, kListMain + g_real_list_idx * 0x40000u);
            g_2d_real_v = kernel().vcount();
            learn_rest_2d(g_2d_real, g_2d_prev, g_2d_real_v, g_2d_prev_v);
            if (mesh_on()) {
                g_mesh_prev2.swap(g_mesh_prev); g_mesh_prev2_v = g_mesh_prev_v;
                g_mesh_prev.swap(g_mesh_real); g_mesh_prev_v = g_mesh_real_v;
                g_mesh_real = list_draws(rt, kListMain + g_real_list_idx * 0x40000u, true);
                g_mesh_real_v = kernel().vcount();
            }
            g_state_prev.swap(g_state_real); g_state_prev_v = g_state_real_v;
            g_state_real = list_state(rt, kListMain + g_real_list_idx * 0x40000u);
            g_state_real_v = g_2d_real_v;
        }
    }
    bool cut_in_tick1 = false;
    g_glide = (g_glide << 1 | (camera_glides(rt) ? 1u : 0u)) & 7u;
    g_after_cut_frame = false;
    g_cut_next = false;
    g_cam_pred_step[0] = g_cam_pred_step[1] = -1.0f;
    for (int v = 0; v < 4 && interp_camera; v++) {
        bool moved_in_tick2 = false;
        for (int k = 0; k < 3; k++)
            if (load_f(rt, kCamVecs[v] + std::uint32_t(k) * 4) != g_cam_now[v][k]) moved_in_tick2 = true;
        if (log_cam)
            std::fprintf(stderr, "[camera] vector %d: previous %.2f %.2f %.2f, tick 1 %.2f %.2f %.2f, tick 2 %.2f %.2f %.2f%s\n", v,
                         double(g_cam_prev[v][0]), double(g_cam_prev[v][1]), double(g_cam_prev[v][2]), double(g_cam_now[v][0]),
                         double(g_cam_now[v][1]), double(g_cam_now[v][2]), double(load_f(rt, kCamVecs[v])), double(load_f(rt, kCamVecs[v] + 4)),
                         double(load_f(rt, kCamVecs[v] + 8)), moved_in_tick2 ? " (moved in tick 2: kept)" : "");
        if (moved_in_tick2) {
            // A cut in tick 2 (skipping Dracula's dialogue: tick 2 put the gameplay
            // camera back, tick 1 of the next frame starts the fade to black; the
            // original, drawing after tick 1 only, goes from the close-up straight to
            // black, and the extra frame flashed the stage view): the extra frame keeps
            // the real frame's view, and the cut shows at the next real frame, as in
            // the original. ALJIBAXC_FPS60_CAMERA_CUT_HOLD=0: not.
            static const bool hold_cut = fix_on("ALJIBAXC_FPS60_CAMERA_CUT_HOLD");
            float jump = 0, before = 0;
            for (int k = 0; k < 3; k++) {
                const float d = load_f(rt, kCamVecs[v] + std::uint32_t(k) * 4) - g_cam_now[v][k], e = g_cam_now[v][k] - g_cam_prev[v][k];
                jump += d * d; before += e * e;
            }
            jump = std::sqrt(jump); before = std::sqrt(before);
            const bool cut = !g_glide && hold_cut && jump >= kCutDistance && jump > 3.0f * before + 32.0f;
            if (cut) cut_in_tick2 = true;
            if (ftf) ft("  cam%d moved in tick 2 (jump %.2f, before %.2f): %s; tick1 %.2f %.2f %.2f tick2 %.2f %.2f %.2f\n", v, double(jump), double(before),
                        cut ? "CUT, repeat the real frame" : "kept", double(g_cam_now[v][0]), double(g_cam_now[v][1]), double(g_cam_now[v][2]),
                        double(load_f(rt, kCamVecs[v])), double(load_f(rt, kCamVecs[v] + 4)), double(load_f(rt, kCamVecs[v] + 8)));
            continue;
        }
        // A cut: a jump much larger than the camera's motion the frame before. (A
        // fixed 64-unit limit took cutscene cameras, moving 50-100 units a frame, for
        // cuts: their extra frames kept the previous view, the camera judders.)
        float dist = 0, before = 0;
        for (int k = 0; k < 3; k++) {
            const float d = g_cam_now[v][k] - g_cam_prev[v][k], e = g_cam_prev[v][k] - g_cam_prev2[v][k];
            dist += d * d; before += e * e;
        }
        dist = std::sqrt(dist); before = std::sqrt(before);
        const bool cut = !g_glide && dist >= kCutDistance && dist > 3.0f * before + 32.0f;
        // The step after a cut starts from the cut's first view, which in cutscenes is
        // not on the new shot's path (report_000 b162: the extra frame carried that
        // step on, the camera lurched for a frame): no half step then.
        const bool after_cut = !g_glide && !cut && before >= kCutDistance && before > 3.0f * dist + 32.0f;
        if (cut && v < 2) cut_in_tick1 = true;
        if (after_cut && v < 2) g_after_cut_frame = true;
        if (ftf) ft("  cam%d still in tick 2 (step %.2f, before %.2f): %s; prev %.2f %.2f %.2f tick1 %.2f %.2f %.2f\n", v, double(dist), double(before),
                    cut ? "cut in tick 1, not moved" : after_cut ? "first step after a cut, not moved" : "half a step on", double(g_cam_prev[v][0]), double(g_cam_prev[v][1]), double(g_cam_prev[v][2]),
                    double(g_cam_now[v][0]), double(g_cam_now[v][1]), double(g_cam_now[v][2]));
        if (cut || after_cut) continue;
        // ALJIBAXC_FPS60_RIDE_CAM=0: the game's own prediction there too.
        static bool ride_cam_acted = false;
        const bool ride_cam = g_cam_next_ok && scenes::on(scenes::kRideCam, corrections_on());
        if (ride_cam && !ride_cam_acted) { ride_cam_acted = true; scenes::acted(scenes::kRideCam, kernel().vcount()); }
        if (g_cam_next_ok && !ride_cam) {
            // Half way to where the game puts the camera next (no guess: the camera
            // stops, turns and meets the room's edges exactly as the game will). A cut
            // coming at the next real frame: the extra frame keeps this one's view.
            float ahead = 0;
            for (int k = 0; k < 3; k++) { const float d = g_cam_next[v][k] - g_cam_now[v][k]; ahead += d * d; }
            ahead = std::sqrt(ahead);
            const bool cut_next = !(g_glide & 1u) && ahead >= kCutDistance && ahead > 3.0f * dist + 32.0f;
            if (ftf) ft("  cam%d next step %.2f: %s\n", v, double(ahead), cut_next ? "a cut next, kept" : "half way to it");
            if (cut_next && v < 2 && !(g_missed_no_cut_on && g_cam_missed)) g_cut_next = true;
            if (cut_next) continue;
            for (int k = 0; k < 3; k++)
                jstore_f(rt, kCamVecs[v] + std::uint32_t(k) * 4, g_cam_now[v][k] + (g_cam_next[v][k] - g_cam_now[v][k]) * 0.5f);
            if (v < 2) {
                float l1 = 0;
                for (int k = 0; k < 3; k++) l1 += std::fabs(g_cam_now[v][k] - g_cam_prev[v][k]);
                g_cam_pred_step[v] = l1;
            }
            continue;
        }
        for (int k = 0; k < 3; k++) {
            const std::uint32_t a = kCamVecs[v] + std::uint32_t(k) * 4;
            jstore_f(rt, a, g_cam_now[v][k] + (g_cam_now[v][k] - g_cam_prev[v][k]) * 0.5f);
        }
    }
    // The field of view (ALJIBAXC_FPS60_FOV=0: not): a zoom (report_016: the Dullahan
    // cinematic's zoom out to the stage, 5 to 10 degrees) stepped at 30 fps. Half
    // way along the zoom's own trend: the last step, changed as it changed the frame
    // before (the zoom eases in and out; a plain last step overshoots where it ends).
    // Not across a cut (a step of 5 degrees or more, or one that is not part of a
    // ramp), nor when tick 2 moved it (the extra frame then has its own value).
    static const bool fov_on = fix_on("ALJIBAXC_FPS60_FOV");
    if (interp_camera && fov_on && !cut_in_tick2 && load_f(rt, kCameraFov) == g_fov_now && g_fov_next_ok && g_fov_trusted &&
        std::fabs(g_fov_next - g_fov_now) < 0.09f) {
        // FOV_EXACT: half way to the zoom's next value (predict_fov).
        jstore_f(rt, kCameraFov, g_fov_now + 0.5f * (g_fov_next - g_fov_now));
        if (ftf) ft("  field of view %.6f -> %.6f (exact)\n", double(g_fov_now), double(g_fov_now + 0.5f * (g_fov_next - g_fov_now)));
    } else if (interp_camera && fov_on && !cut_in_tick2 && load_f(rt, kCameraFov) == g_fov_now) {
        const float d1 = g_fov_now - g_fov_prev, d2 = g_fov_prev - g_fov_prev2;
        if (d1 * d2 > 0.0f && std::fabs(d1) <= 2.0f * std::fabs(d2) && std::fabs(d1) < 0.09f && std::fabs(d2) < 0.09f) {
            const float next = std::clamp(2.0f * d1 - d2, std::min(0.0f, 2.0f * d1), std::max(0.0f, 2.0f * d1));
            jstore_f(rt, kCameraFov, g_fov_now + 0.5f * next);
            if (ftf) ft("  field of view %.6f -> %.6f\n", double(g_fov_now), double(g_fov_now + 0.5f * next));
        }
    }
    // The roll (ALJIBAXC_FPS60_CAMERA_UP=0: not): the view is built from eye, target and
    // the up vector, so a rolling shot with only the first two placed half way tilted to
    // and fro every frame (report_021). Half way to the predicted vector; where the game
    // rolls it after the camera update (no change predicted), half the last step on.
    static const bool up_on = fix_on("ALJIBAXC_FPS60_CAMERA_UP");
    if (interp_camera && up_on && !cut_in_tick1 && !cut_in_tick2 && !g_after_cut_frame && !g_cut_next) {
        float now[3], to[3], last = 0, ahead = 0, dot = 0, len0 = 0, len1 = 0;
        bool still = true;
        for (int k = 0; k < 3; k++) {
            now[k] = load_f(rt, kCameraUp + std::uint32_t(k) * 4);
            if (now[k] != g_up_now[k]) still = false;          // tick 2 set it: kept
            ahead += std::fabs(g_up_next[k] - g_up_now[k]);
            last += std::fabs(g_up_now[k] - g_up_prev[k]);
        }
        const bool predicted = g_cam_next_ok && ahead > 0.0f;
        for (int k = 0; k < 3; k++) {
            to[k] = predicted ? g_up_next[k] : 2.0f * g_up_now[k] - g_up_prev[k];
            dot += to[k] * g_up_now[k]; len0 += g_up_now[k] * g_up_now[k]; len1 += to[k] * to[k];
        }
        // Not across a flip or a jump (more than 20 degrees a real frame).
        if (still && (predicted || last > 0.0f) && len0 > 0.0f && len1 > 0.0f && dot > 0.94f * std::sqrt(len0 * len1)) {
            for (int k = 0; k < 3; k++) jstore_f(rt, kCameraUp + std::uint32_t(k) * 4, g_up_now[k] + (to[k] - g_up_now[k]) * 0.5f);
            if (ftf)
                ft("  up %.4f %.4f %.4f -> %s %.4f %.4f %.4f\n", double(g_up_now[0]), double(g_up_now[1]), double(g_up_now[2]),
                   predicted ? "predicted" : "last step", double(to[0]), double(to[1]), double(to[2]));
        }
    }
    for (int k = 0; k < 3; k++) g_cam_drawn_step[k] = load_f(rt, kCamVecs[1] + std::uint32_t(k) * 4) - g_cam_now[1][k];
    g_repeat_real = cut_in_tick2 || world_stopped(rt);
    g_hold_cut = cut_in_tick2 || cut_in_tick1;
    g_new_shot = cut_in_tick1 && !cut_in_tick2;
    place_stopwatch(rt);
    place_item_cross(rt);
    place_item_notes(rt);
    place_phoenix_fireballs(rt);
    particle_step(rt);
    for (const CamFollower &f : g_cam_followers) jstore_f(rt, f.at, f.value + g_cam_drawn_step[f.axis]);
    if (g_hold_cut || g_after_cut_frame) g_cut_v = kernel().vcount();
    if (cut_in_tick2) {                                       // every camera vector back to tick 1's
        for (int v = 0; v < 4; v++)
            for (int k = 0; k < 3; k++) jstore_f(rt, kCamVecs[v] + std::uint32_t(k) * 4, g_cam_now[v][k]);
        if (trace_cam) std::fprintf(stderr, "[camera] cut in tick 2 at vblank %u: the extra frame repeats the real frame\n", kernel().vcount());
    }
    g_phase_b = true;
    // Actors' in-between poses (see add_reanimation), then the draw block.
    static const bool reanim = fix_on("ALJIBAXC_FPS60_REANIM");
    static const bool exact_time = [] { const char *e = std::getenv("ALJIBAXC_FPS60_REANIM_ROUND"); return !e || std::string(e) != "1"; }();
    auto calls = std::make_shared<std::vector<Call>>();
    unsigned reanimated = 0;
    bool richter = false;
    const std::uint32_t pl = player00_object(rt);
    if (reanim)
        for (const std::uint32_t a : g_actors) {
            if (g_tick_anim_posed.count(a)) continue;              // posed in tick 2 already (tick_anim)
            const bool ok = add_reanimation(rt, *calls, a, exact_time);
            if (ok) { ++reanimated; richter |= a == pl; }
            if (ftf) ft_actor(rt, 'a', a, ok);
        }
    // Actors posed from a time other code sets (flag 4). ALJIBAXC_FPS60_REANIM_SCRIPTED=0: not.
    static const bool scripted_on = fix_on("ALJIBAXC_FPS60_REANIM_SCRIPTED");
    unsigned scripted = 0;
    if (reanim && scripted_on) {
        for (const std::uint32_t a : g_noanim)
            if (std::find(g_actors.begin(), g_actors.end(), a) == g_actors.end()) {
                const bool ok = add_reanimation(rt, *calls, a, exact_time, true);
                if (ok) ++scripted;
                if (ftf) ft_actor(rt, 's', a, ok);
            }
        if (g_scripted_prev.size() > 256) g_scripted_prev.clear();
    }
    // Actors moved only in tick 1 (see PosHistory), and attached actors.
    static const bool actor_pos = fix_on("ALJIBAXC_FPS60_ACTOR_POS");
    unsigned placed = 0, attached = 0;
    // Attached actors (a whip in a hand) are rebuilt from their parent's node after
    // the nodes are final (see finish: extrapolated nodes are written there).
    auto attached_calls = std::make_shared<std::vector<Call>>();
    {
        std::vector<std::uint32_t> all = g_actors;
        for (const std::uint32_t a : g_noanim) if (std::find(all.begin(), all.end(), a) == all.end()) all.push_back(a);
        auto &m = rt.memory();
        static const bool tick2_movers = fix_on("ALJIBAXC_FPS60_TICK2_MOVERS");
        g_tick2_places.clear();
        g_held_places.clear(); g_held_actors.clear();
        std::uint32_t phoenix_held = 0;
        const std::uint32_t phoenix = phoenix_actor(rt, phoenix_held);
        const std::uint32_t dragon = dragon_actor(rt);
        if (reanim && actor_pos)
            for (const std::uint32_t a : all) {
                auto it = g_pos.find(a);
                if (it == g_pos.end() && a == dragon) {            // just thrown: its first step is known one frame sooner
                    PosHistory &first = g_pos[a];
                    for (int k = 0; k < 3; k++) first.now[k] = load_f(rt, a + 0x90 + std::uint32_t(k) * 4);
                    first.frames = 1;
                    continue;
                }
                if (it == g_pos.end() || it->second.frames < 2 || !m.contains(a, 0x240u)) continue;
                PosHistory &h = it->second;
                const std::uint32_t flags = m.load32(a + 0x130);
                if ((flags & 1u) == 0u) continue;
                float cur[3], d2 = 0, e2 = 0, dot = 0;
                bool same = true;
                for (int k = 0; k < 3; k++) {
                    cur[k] = load_f(rt, a + 0x90 + std::uint32_t(k) * 4);
                    if (cur[k] != h.now[k]) same = false;
                    const float d = h.now[k] - h.prev[k], e = h.prev[k] - h.prev2[k]; d2 += d * d; e2 += e * e; dot += d * e;
                }
                if (tick2_movers) {
                    const std::uint32_t model = m.load32(a + 0x40);
                    if (model != h.model) { h.model = model; h.tick2_moves = false; }
                    if (!same) h.tick2_moves = true;
                    const bool flight = a == phoenix && h.tick2_moves;   // its path waits for tick 1: carried on whatever tick 2 did
                    if (flight) same = true;
                    // The Dragon's actor lies at the same address at every throw: put in place in a
                    // tick 2 once, it counted as moved by tick 2 in all later flights (report_044).
                    const bool thrown = a == dragon && same;
                    if (h.tick2_moves && !flight && !thrown) {
                        std::array<std::uint32_t, 3> p;
                        for (int k = 0; k < 3; k++) p[std::size_t(k)] = (std::bit_cast<std::uint32_t>(cur[k]) >> 8) & 0xFFFFFFu;
                        g_tick2_places.push_back(p);
                        if (same && d2 != 0.0f && ftf) ft("  k %08X moves in tick 2 as well: its tick-2 place kept\n", a);
                        continue;
                    }
                }
                if (!same || d2 == 0.0f || d2 > 200.0f * 200.0f) continue;   // moved in tick 2, still, or a jump
                // A shake (the camera rig behind Richter on the cart, report_005 of the
                // stage 0 session: a few units of random offset every real frame): steps
                // that turn by more than 60 degrees are not carried on, the extra frame
                // made the shake twice as wide. Starting to move (no step before) is.
                const bool new_throw = a == dragon && e2 > 200.0f * 200.0f;   // its step before was the last throw's
                if (h.frames >= 3 && e2 > 0.0f && !new_throw && dot < 0.5f * std::sqrt(d2 * e2)) continue;
                for (int k = 0; k < 3; k++) jstore_f(rt, a + 0x90 + std::uint32_t(k) * 4, h.now[k] + (h.now[k] - h.prev[k]) * 0.5f);
                if (a == phoenix || a == dragon) {                 // see phoenix_actor, dragon_actor
                    for (std::uint32_t k = 0; k < 3u; k++) jstore_f(rt, a + 0x10 + k * 4, load_f(rt, a + 0x10 + k * 4) + load_f(rt, a + 0x90 + k * 4) - cur[k]);
                    scenes::acted(a == phoenix ? scenes::kPhoenixExit : scenes::kDragonPath, kernel().vcount());
                }
                ++placed;
                if (ftf) ft_actor(rt, 'p', a, true);
                const std::uint32_t model = m.load32(a + 0x40);
                if (std::any_of(g_reposed_models.begin(), g_reposed_models.end(), [&](auto &r) { return r.first == model; })) continue;   // its calls rebuild it
                if (flags & 0x40u) { if (model && m.contains(model, 0x60u)) calls->push_back({kLibWorld, {model, a + 0x60, 0, 0}}); }
                else calls->push_back({kActFn38BD0, {a, 0, 0, 0}});
            }
        // The Phoenix takes hold of Maria in tick 2 (report_020 b184): attached now, she would be
        // drawn at the height she hangs from, 121 units up, still standing: the pose that goes
        // with it comes with the next real frame. For that picture she hangs from nothing (her
        // own re-animation follows the parent, +0x48, too) and stays in her place.
        // ALJIBAXC_FPS60_PHOENIX_LIFT=0: not.
        static std::uint32_t lifted = 0, lifted_by = 0;            // who hung from it in the last extra frame
        std::uint32_t hangs = 0;
        if (reanim && actor_pos && !calls->empty())
            for (const std::uint32_t a : all) {
                if (!m.contains(a, 0x240u)) continue;
                const std::uint32_t flags = m.load32(a + 0x130), parent = m.load32(a + 0x48);
                if ((flags & 1u) == 0u || (flags & 0x40u) || parent == 0u || !m.contains(parent, 0x240u)) continue;
                if (parent == phoenix_held) {
                    hangs = a;
                    if (lifted != a || lifted_by != parent) { jstore32(m, a + 0x48, 0u); scenes::acted(scenes::kPhoenixLift, kernel().vcount()); if (ftf) ft("  t %08X just taken by the Phoenix: left in place\n", a); continue; }
                }
                attached_calls->push_back({kActFn38BD0, {a, 0, 0, 0}});
                ++attached;
                if (ftf) ft("  t %08X on %08X\n", a, parent);
            }
        lifted = hangs; lifted_by = hangs ? phoenix_held : 0u;
        g_known_actors = all;
        g_parent_models.clear();                                   // models with an actor attached (see the nodes kept as tick 2)
        for (const std::uint32_t a : all) {
            if (!m.contains(a, 0x240u)) continue;
            const std::uint32_t flags = m.load32(a + 0x130), parent = m.load32(a + 0x48);
            if ((flags & 1u) == 0u || (flags & 0x40u) || parent == 0u || !m.contains(parent, 0x240u)) continue;
            g_parent_models.push_back(m.load32(parent + 0x40));
        }
    }
    static const bool trace_reanim = std::getenv("ALJIBAXC_TRACE_REANIM") != nullptr;
    static unsigned reanim_frames = 0;
    if (++reanim_frames % (trace_reanim ? 120u : 600u) == 0)
        std::fprintf(stderr, "[reanim] extra frame: %u of %zu animated actors (and %u posed by other code) given their in-between pose, %u placed half way, %u attached%s%s (hook passes %u)\n",
                     reanimated, g_actors.size(), scripted, placed, attached, richter ? ", Richter among them" : "", reanim ? "" : " (off: ALJIBAXC_FPS60_REANIM=0)",
                     g_tick2_hits);
    // ALJIBAXC_TRACE_REANIM=1: every 120 frames, each actor's motions in tick 2, before
    // and after its half-step animation (printed once the calls have run).
    const bool probe_now = trace_reanim && reanim_frames % 120 == 0;
    auto probe = std::make_shared<std::vector<std::string>>();
    std::vector<std::uint32_t> probe_actors;
    if (probe_now) {
        std::fprintf(stderr, "[reanim] Richter object %08X (+0xAF8 = %08X); step per actor:", pl, pl ? rt.memory().load32(pl + 0xAF8) : 0u);
        for (std::size_t i = 0; i < g_actors.size(); i++) {
            const std::uint32_t a = g_actors[i];
            std::fprintf(stderr, " %08X(flags %08X step %g, Richter%+d)", a, rt.memory().load32(a + 0x130),
                         double(load_f(rt, a + 0x114) * (load_f(rt, a + 0x110) * load_f(rt, a + 0x118))), int(std::int64_t(a) - std::int64_t(pl)));
        }
        std::fprintf(stderr, "\n[reanim] not animated by func_00039360 (flag 4):");
        for (const std::uint32_t a : g_noanim) {
            const std::uint32_t mdl = rt.memory().contains(a + 0x40, 4) ? rt.memory().load32(a + 0x40) : 0u;
            std::fprintf(stderr, " %08X(flags %08X model %08X)", a, rt.memory().load32(a + 0x130), mdl);
        }
        std::fprintf(stderr, "\n");
        for (std::size_t i = 0; i < g_actors.size() && i < 8; i++) {
            probe_actors.push_back(g_actors[i]);
            probe->push_back((i < g_probe_tick2.size() ? g_probe_tick2[i] : std::string("?")) + "\n          after tick 2: " +
                             motion_state(rt, g_actors[i]));
        }
    }
    g_probe_tick2.clear();
    std::vector<std::uint32_t> tick_models;                        // tick_anim's: their pose is the game's own
    for (const std::uint32_t a : g_tick_anim_posed) if (rt.memory().contains(a, 0x240u)) tick_models.push_back(rt.memory().load32(a + 0x40));
    g_actors.clear(); g_tick_anim_posed.clear();
    g_noanim.clear();
    // Diagnostics (ALJIBAXC_TRACE_REANIM_WRITES=1): every ~2 s, list what the re-animation
    // wrote (copy-on-write snapshot, before the draw block), with Richter's object.
    static const bool trace_writes = std::getenv("ALJIBAXC_TRACE_REANIM_WRITES") != nullptr;
    static unsigned write_frames = 0;
    const bool log_now = trace_writes && !calls->empty() && !g_full_copy && ++write_frames % 120 == 0;
    auto run_draw = [&rt](AllegrexContext &ctx) {
        auto go = [](AllegrexContext &c) {
            timeline("extra: the game's draw starts", kernel().vcount());
            kernel().call_guest(c, kDrawBlock, {0, 0, 0, 0}, [](AllegrexContext &ctx2, std::uint32_t) {
                ctx2.pc = kTrampH2;                                // continue game_frame at H2
            });
        };
        // Before the draw, each only when it has something to do: the crow feathers' half step,
        // the knight's chain made into joints, bones the game bends itself, Maria let go by the Phoenix.
        std::function<void(AllegrexContext &)> release = [&rt, go](AllegrexContext &c) { if (!phoenix_release(rt, c, go)) go(c); };
        std::function<void(AllegrexContext &)> bend = [&rt, release](AllegrexContext &c) { if (!bend_step(rt, c, release)) release(c); };
        std::function<void(AllegrexContext &)> knight = [&rt, bend](AllegrexContext &c) { if (!chain_step(rt, c, bend)) bend(c); };
        if (!feather_step(rt, ctx, knight)) knight(ctx);
    };
    static const bool code_bones = fix_on("ALJIBAXC_FPS60_CODE_BONES");
    auto snaps = std::make_shared<std::vector<NodeSnap>>();
    auto checks = std::make_shared<std::vector<Call>>();
    if (code_bones) {
        std::sort(g_reposed_models.begin(), g_reposed_models.end());
        g_reposed_models.erase(std::unique(g_reposed_models.begin(), g_reposed_models.end()), g_reposed_models.end());
        for (const auto &rm : g_reposed_models) {
            const std::uint32_t model = rm.first;
            if (std::any_of(snaps->begin(), snaps->end(), [&](const NodeSnap &n) { return n.model == model; })) continue;
            snapshot_nodes(rt, model, *snaps);
            Call same{kAnimEval, {model, 0xFFFFu, 0, 0}};
            same.f12 = 0.0f; same.has_f12 = true;
            checks->push_back(same);
            checks->push_back({kLibBones, {model, 0, 0, 0}});
        }
    }
    // Actors not re-posed (posed by other code: Richter's cape in the cart cutscene,
    // a dying enemy): all their nodes are extrapolated from their last two real
    // frames. ALJIBAXC_FPS60_EXTRAPOLATE=0: they keep the real frame's pose.
    keep_player_mirror(rt);
    const std::vector<std::uint32_t> stopped = snake_stopped(rt);
    g_hold_all_bones = !stopped.empty();
    const std::vector<std::uint32_t> shells = turtle_shells(rt);
    for (const std::uint32_t model : shells) {
        checks->push_back({kLibBones, {model, 0, 0, 0}});
        scenes::acted(scenes::kTurtleShell, kernel().vcount());
    }
    if (code_bones && reanim)
        for (const std::uint32_t a : g_known_actors) {
            auto &m = rt.memory();
            if (!m.contains(a, 0x240u) || (m.load32(a + 0x130) & 1u) == 0u) continue;
            const std::uint32_t model = m.load32(a + 0x40);
            if (std::any_of(tick_models.begin(), tick_models.end(), [&](std::uint32_t x) { return x == model; })) continue;  // tick_anim's
            if (std::find(shells.begin(), shells.end(), model) != shells.end()) continue;                                    // turtle_shells'
            if (!model || std::any_of(snaps->begin(), snaps->end(), [&](const NodeSnap &n) { return n.model == model; })) continue;
            const std::size_t first = snaps->size();
            snapshot_nodes(rt, model, *snaps);
            for (std::size_t i = first; i < snaps->size(); i++) (*snaps)[i].code = true;
        }
    auto model_steps = std::make_shared<std::vector<std::pair<std::uint32_t, float>>>(g_reposed_models);
    g_reposed_models.clear();
    const bool trace_nodes = trace_reanim && reanim_frames % 120 == 0;
    // Richter's own models (body, and cape/whip attached to him): kNodeFlags is for Shaft
    // and made Richter's in-between poses overshoot in Stage 7 (reports 058, 065 vs 066).
    auto richter_models = std::make_shared<std::vector<std::uint32_t>>();
    if (pl && rt.memory().contains(pl, 0x240u)) {
        richter_models->push_back(rt.memory().load32(pl + 0x40));
        // Whip, cape...: any actor attached to another one, and the models they hang from.
        for (const std::uint32_t a : g_known_actors) {
            auto &m = rt.memory();
            if (!m.contains(a, 0x240u)) continue;
            const std::uint32_t flags = m.load32(a + 0x130), parent = m.load32(a + 0x48);
            // Richter's animated actor sits inside his object (pl + 0x30, report_065 trace).
            if ((a >= pl && a < pl + 0x400u) || parent == pl || ((flags & 1u) && !(flags & 0x40u) && parent && m.contains(parent, 0x240u))) richter_models->push_back(m.load32(a + 0x40));
        }
        for (const std::uint32_t pm : g_parent_models) richter_models->push_back(pm);
    }
    auto finish = [&rt, log_now, run_draw, probe, probe_actors, snaps, trace_nodes, attached_calls, model_steps, richter_models, stopped](AllegrexContext &ctx, std::uint32_t) {
        // Node flag 0x20000000 as the real frame has it (kNodeFlags, fps60_scenes.hpp).
        if (scenes::on(scenes::kNodeFlags, corrections_on())) {
            auto &m = rt.memory();
            for (const NodeSnap &n : *snaps) {
                if (std::find(richter_models->begin(), richter_models->end(), n.model) != richter_models->end()) continue;
                const std::uint32_t now = m.load32(n.node + 0x18);
                if ((now ^ n.flags18) & 0x20000000u) {
                    jstore32(m, n.node + 0x18, now ^ 0x20000000u);
                    scenes::acted(scenes::kNodeFlags, kernel().vcount());
                    static std::set<std::uint32_t> seen_models;
                    if (std::getenv("ALJIBAXC_TRACE_NODEFLAGS") && seen_models.insert(n.model).second)
                        std::fprintf(stderr, "[nodeflags] model %08X flipped (v%u); skipped models: %zu, first %08X\n", n.model, kernel().vcount(),
                                     richter_models->size(), richter_models->empty() ? 0u : richter_models->front());
                }
            }
        }
        if (timeline_on()) {
            char what[96]; std::snprintf(what, sizeof what, "extra: re-animation done, bones next (%zu nodes)", snaps->size());
            timeline(what, kernel().vcount());
        }
        // ALJIBAXC_TRACE_REANIM: per re-posed model, what the checks found and whether
        // the half step changed its nodes at all.
        if (trace_nodes) {
            std::vector<std::uint32_t> models;
            for (const NodeSnap &n : *snaps) if (std::find(models.begin(), models.end(), n.model) == models.end()) models.push_back(n.model);
            for (std::size_t k = 0; k < models.size() && k < 12; k++) {
                unsigned nodes = 0, flag4 = 0, d0 = 0, db = 0, code_n = 0, changed = 0;
                std::array<std::uint8_t, kNodeHi - kNodeLo> now{};
                for (const NodeSnap &n : *snaps) {
                    if (n.model != models[k]) continue;
                    ++nodes; flag4 += (n.flags140 & 4u) != 0; d0 += n.diff0; db += n.diff_back; code_n += n.code;
                    rt.memory().copy_out(n.node + kNodeLo, std::span<std::uint8_t>(now.data(), now.size()));
                    changed += std::memcmp(now.data(), n.bytes.data(), now.size()) != 0;
                }
                std::fprintf(stderr, "[reanim] model %08X: %u nodes (%u with flag 4), differ at its time %u, one step back %u; kept as tick 2 %u; the half step changed %u\n",
                             models[k], nodes, flag4, d0, db, code_n, changed);
            }
        }
        static const bool extrapolate = fix_on("ALJIBAXC_FPS60_EXTRAPOLATE");
        // ALJIBAXC_FPS60_EXTRAPOLATE=whole (test, stage 0 session): a node is extrapolated
        // as a whole or not at all (any component that jumped or turned keeps the whole
        // node as the real frame had it): component by component, a node could come out
        // half moved (a shin apart from its thigh).
        static const bool whole = [] { const char *e = std::getenv("ALJIBAXC_FPS60_EXTRAPOLATE"); return e && std::string(e) == "whole"; }();
        unsigned code = 0, extrapolated = 0, stepped = 0;
        // Nodes the half step left exactly as the real frame had them, though they
        // moved between the last two real frames (channels keyed in steps, or set by
        // other code the motions happen to reproduce): extrapolated as well, with
        // the nodes hanging from them.
        // OFF by default since the stage 0 session (ALJIBAXC_FPS60_EXTRAPOLATE_STEPPED=1:
        // on): in the cart cutscene the half step moved some of Richter's nodes and
        // left others, which were then extrapolated on their own: his shins came
        // apart from his thighs and he slid against the camera (the "pull"). With
        // it off (run D) both were gone.
        static const bool stepped_on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_EXTRAPOLATE_STEPPED"); return e && std::string(e) == "1"; }();
        if (extrapolate && stepped_on) {
            std::array<std::uint8_t, kNodeHi - kNodeLo> now{};
            for (NodeSnap &n : *snaps) {
                if (n.code) continue;
                auto prev = g_node_prev.find(n.node);
                if (prev == g_node_prev.end() || prev->second.model != n.model) continue;
                rt.memory().copy_out(n.node + kNodeLo, std::span<std::uint8_t>(now.data(), now.size()));
                if (std::memcmp(now.data(), n.bytes.data(), now.size()) == 0 &&
                    std::memcmp(prev->second.bytes.data(), n.bytes.data(), now.size()) != 0) { n.code = true; ++stepped; }
            }
            std::unordered_set<std::uint32_t> coded;
            for (const NodeSnap &n : *snaps) if (n.code) coded.insert(n.node);
            for (bool grew = true; grew;) {
                grew = false;
                for (NodeSnap &n : *snaps)
                    if (!n.code && n.parent && coded.count(n.parent)) { n.code = true; coded.insert(n.node); grew = true; }
            }
        }
        // REANIM_AHEAD: a model whose motion jumps between this real pose and the next
        // (a cut keyed in the motion itself: the stage 0 cinematic moves models
        // thousands of units in one key) came out half way through the jump, far
        // from both real frames. When a node's half step is far longer than its
        // last real step (model-space translation, +0x120), the model is left to
        // the extrapolation from its real frames, as without REANIM_AHEAD.
        // Smaller jumps (report_048: Annette running, her motion snapping back at a
        // shot change, ~8 units a frame forward, then drawn 13 units backward) are
        // caught on the whole model's travel (mean node translation): a half step
        // against the last real step and longer than half of it cannot be motion
        // (it would need the next step to reverse at over the same speed).
        if (!g_ahead_list.empty()) {
            for (const std::uint32_t model : g_ahead_list) {
                bool jump = false, all_prev = true;
                // WHIRL_BONES: how far the model's fastest bone went in its last step. In a whirl of
                // bones flying hundreds of units a picture, a half step within that is no cut.
                double fastest = 0;
                if (scenes::on(scenes::kWhirlBones, corrections_on()))
                    for (const NodeSnap &n : *snaps) {
                        const auto prev = g_node_prev.find(n.node);
                        if (n.model != model || prev == g_node_prev.end() || prev->second.model != model) continue;
                        float r[3], o[3];
                        std::memcpy(r, n.bytes.data() + 0x120 - kNodeLo, sizeof r);
                        std::memcpy(o, prev->second.bytes.data() + 0x120 - kNodeLo, sizeof o);
                        fastest = std::max(fastest, std::sqrt(double(r[0] - o[0]) * (r[0] - o[0]) + double(r[1] - o[1]) * (r[1] - o[1]) + double(r[2] - o[2]) * (r[2] - o[2])));
                    }
                double ch[3] = {0, 0, 0}, cl[3] = {0, 0, 0};
                unsigned count = 0;
                for (const NodeSnap &n : *snaps) {
                    if (n.model != model || jump) continue;
                    float r[3], o[3] = {0, 0, 0};
                    std::memcpy(r, n.bytes.data() + 0x120 - kNodeLo, sizeof r);
                    auto prev = g_node_prev.find(n.node);
                    const bool has_prev = prev != g_node_prev.end() && prev->second.model == n.model;
                    if (has_prev) std::memcpy(o, prev->second.bytes.data() + 0x120 - kNodeLo, sizeof o);
                    all_prev = all_prev && has_prev;
                    double half = 0, last = 0;
                    for (int i = 0; i < 3; i++) {
                        const double h = double(load_f(rt, n.node + 0x120 + 4u * std::uint32_t(i))) - r[i], l = double(r[i]) - o[i];
                        half += h * h; last += l * l;
                        ch[i] += h; cl[i] += l;
                    }
                    ++count;
                    half = std::sqrt(half); last = has_prev ? std::sqrt(last) : 0.0;
                    if (!std::isfinite(half) || (half > 4.0 * last + 30.0 && half > 0.75 * fastest)) jump = true;
                }
                if (!jump && all_prev && count) {
                    double dot = 0, hh = 0, ll = 0;
                    for (int i = 0; i < 3; i++) { ch[i] /= count; cl[i] /= count; dot += ch[i] * cl[i]; hh += ch[i] * ch[i]; ll += cl[i] * cl[i]; }
                    if (dot < 0.0 && std::sqrt(hh) > 0.5 * std::sqrt(ll) + 1.0) jump = true;
                }
                if (trace_ahead_now()) {
                    double hh = 0, ll = 0, dot = 0;
                    for (int i = 0; i < 3; i++) { hh += ch[i] * ch[i]; ll += cl[i] * cl[i]; dot += ch[i] * cl[i]; }
                    std::fprintf(stderr, "[ahead] v%u model %08X guard: mean half step %.2f, last step %.2f, cos %.2f%s\n", kernel().vcount(), model,
                                 std::sqrt(hh), std::sqrt(ll), (hh > 0 && ll > 0) ? dot / std::sqrt(hh * ll) : 0.0, jump ? " -> JUMP (extrapolated)" : "");
                }
                if (!jump) continue;
                ++g_ahead_jumps;
                for (NodeSnap &n : *snaps) if (n.model == model) n.code = true;
            }
            g_ahead_list.clear();
        }
        // The knight's chain joints keep the half pose: chain_step makes them from it (KNIGHT_CHAIN).
        const std::vector<std::uint32_t> chain_nodes = chain_joint_nodes(rt);
        collect_bend_jobs(rt, *model_steps);                    // their models keep the half pose (BEND_CALLBACKS)
        std::unordered_set<std::uint32_t> moved_models;        // a node of theirs written below (SKIN_REDO)
        for (const NodeSnap &n : *snaps) {
            if (!n.code || std::find(chain_nodes.begin(), chain_nodes.end(), n.node) != chain_nodes.end() || bend_model(n.model)) continue;
            ++code;
            std::array<std::uint8_t, kNodeHi - kNodeLo> out = n.bytes;
            auto prev = g_node_prev.find(n.node);
            if (extrapolate && prev != g_node_prev.end() && prev->second.model == n.model &&
                std::find(stopped.begin(), stopped.end(), n.model) == stopped.end()) {
                // Component by component: one that jumped (or is not a number) keeps
                // A(n). (A whole node used to keep A(n) for one such component: run
                // "stage0", Richter's nodes 10 and 19 lagged in every extra frame.)
                static const bool steady = [] { const char *e = std::getenv("ALJIBAXC_FPS60_EXTRAPOLATE_STEADY"); return e && std::string(e) == "1"; }();
                std::array<float, (kNodeHi - kNodeLo) / 4> a{}, b{}, o{};
                std::memcpy(a.data(), prev->second.bytes.data(), sizeof a);
                std::memcpy(b.data(), n.bytes.data(), sizeof b);
                const bool has_older = prev->second.has_older;
                if (has_older) std::memcpy(o.data(), prev->second.older.data(), sizeof o);
                // Which tick moves the node (2026-12-10, report_006, the peeping eye's
                // tail in Stage 2: its 4 code-posed nodes move only in tick 2). Here b is
                // the state after tick 2 and a after the last tick 2; r is what the real
                // frame drew (after tick 1). Moved only by tick 2: b is already the next
                // real frame's pose (the tail was drawn a full step early, then held: 30
                // fps), so it is drawn half way from r to b. Moved by both ticks: b is
                // the game's own in-between, kept. Moved only by tick 1 (b == r): put on
                // from its last real step, as before.
                // ALJIBAXC_FPS60_NODE_TICKS=0: always put on from the last step.
                static const bool node_ticks = [] { const char *e = std::getenv("ALJIBAXC_FPS60_NODE_TICKS"); return !e || std::string(e) != "0"; }();
                if (node_ticks) {
                    const auto real = g_node_real.find(n.node);
                    if (real != g_node_real.end() && real->second.model == n.model && kernel().vcount() - real->second.v <= 3u) {
                        const bool tick1 = std::memcmp(real->second.bytes.data(), prev->second.bytes.data(), real->second.bytes.size()) != 0;
                        const bool tick2 = std::memcmp(n.bytes.data(), real->second.bytes.data(), real->second.bytes.size()) != 0;
                        if (tick2) {
                            if (!tick1) {
                                std::array<float, (kNodeHi - kNodeLo) / 4> r{};
                                std::memcpy(r.data(), real->second.bytes.data(), sizeof r);
                                // Whole or not at all (a jump anywhere: the real frame's pose).
                                bool jumped = false;
                                for (std::size_t i = 0; i < r.size(); i++) {
                                    const float d = b[i] - r[i];
                                    if (!std::isfinite(d) || std::fabs(d) > 100.0f) jumped = true;
                                }
                                for (std::size_t i = 0; i < r.size(); i++) b[i] = jumped ? r[i] : r[i] + 0.5f * (b[i] - r[i]);
                                ++g_nodes_tick2;
                            } else ++g_nodes_both_ticks;
                            std::memcpy(out.data(), b.data(), sizeof b);
                            rt.memory().copy_in(n.node + kNodeLo, std::span<const std::uint8_t>(out.data(), out.size()));
                            if (out != n.bytes) moved_models.insert(n.model);
                            rt.memory().store32(n.node + 0x18, n.flags18);
                            rt.memory().store32(n.node + 0x140, n.flags140);
                            continue;
                        }
                    }
                }
                bool node_ok = true;
                std::array<float, (kNodeHi - kNodeLo) / 4> moved = b;
                std::array<bool, (kNodeHi - kNodeLo) / 4> kept{};
                for (std::size_t i = 0; i < a.size(); i++) {
                    const float d = b[i] - a[i];
                    bool ok = std::isfinite(d) && std::fabs(d) <= 100.0f;
                    kept[i] = !ok;
                    if (ok && steady && has_older && d != 0.0f) {
                        const float d0 = a[i] - o[i];
                        if (!(d * d0 > 0.0f) || std::fabs(d) > 2.0f * std::fabs(d0) + 1e-4f) ok = false;
                    }
                    // (whole: a component that barely moved does not keep the node back;
                    // its tiny wobble flipped held Death's scythe between extrapolated and
                    // not, every other frame.)
                    if (!ok) { if (!whole || std::fabs(d) > 0.01f) node_ok = false; if (!whole) continue; }
                    moved[i] += 0.5f * d;
                }
                // Its matrices (local +0xB0, model space +0xF0, rows of 4) must keep the
                // length of their axes: put on in straight lines, a fast turn stretches
                // them. Found with the test harness (every bone of every extra
                // frame checked against the real frames around it): the horses' legs
                // turn about 50 degrees a frame at a gallop and stop at the end of each
                // stride; twice a stride a leg came out 25% longer and turned about 50
                // degrees too far (the "twisted hind leg"). Such a node, turning steadily
                // (its last turn at most twice the one before, plus 5 degrees: a wheel),
                // is turned on by half its last turn as a turn; otherwise (a leg at the
                // end of its swing) it is held as the real frame had it (that leg moves
                // at 30 fps for the frame; held, the spinning wheels did too). Not in a
                // model another actor hangs from: held so, Death's arms left the scythe
                // in his hand behind (it is rebuilt from the hand) and it broke in two.
                // ALJIBAXC_FPS60_NODE_SHAPE=0: off.
                static const bool node_shape = fix_on("ALJIBAXC_FPS60_NODE_SHAPE");
                if (node_shape && std::find(g_parent_models.begin(), g_parent_models.end(), n.model) == g_parent_models.end()) {
                    auto stretched = [&](std::size_t at) {
                        for (int r = 0; r < 3; r++) {
                            float lb = 0, lm = 0;
                            for (int c = 0; c < 3; c++) { const float x = b[at + r * 4 + c], y = moved[at + r * 4 + c]; lb += x * x; lm += y * y; }
                            if (lb > 1e-12f && (lm > 1.1025f * lb || lm < 0.9025f * lb)) return true;   // 5%
                        }
                        return false;
                    };
                    constexpr std::size_t kLocal = (0xB0 - kNodeLo) / 4, kModel = (0xF0 - kNodeLo) / 4;
                    auto steady_turn = [&](std::size_t at) {
                        if (!has_older) return false;
                        const double t0 = turn_angle(&o[at], &a[at]), t1 = turn_angle(&a[at], &b[at]);
                        return t0 >= 0 && t1 >= 0 && t1 <= 2.0 * t0 + 5.0;
                    };
                    bool held = false;
                    for (const std::size_t at : {kLocal, kModel})
                        if (stretched(at)) {
                            if (steady_turn(at)) half_turn_on(&a[at], &b[at], &moved[at]);
                            else held = true;
                        }
                    if (held) { moved = b; ++g_nodes_held; }
                }
                // A node matrix (local +0xB0, model space +0xF0) moves whole or not at all
                // (2026-12-10, report_007, Stage 2 bull breaking the wall): the debris
                // pieces' meshes sit far from their nodes, so while they tumble their
                // matrices' translation jumps more than 100 units a real frame (kept, as a
                // jump) though the pieces move about 15; with the turn put on and the
                // translation kept, the pieces were thrown off (some behind the camera:
                // gone for a frame). ALJIBAXC_FPS60_NODE_PARTIAL=1: component by component.
                static const bool partial = [] { const char *e = std::getenv("ALJIBAXC_FPS60_NODE_PARTIAL"); return e && std::string(e) == "1"; }();
                if (!partial) {
                    constexpr std::size_t kLocalM = (0xB0 - kNodeLo) / 4, kModelM = (0xF0 - kNodeLo) / 4;
                    for (const std::size_t at : {kLocalM, kModelM}) {
                        if (at + 16 > moved.size()) continue;
                        if (std::any_of(kept.begin() + std::ptrdiff_t(at), kept.begin() + std::ptrdiff_t(at + 16), [](bool k) { return k; })) {
                            std::copy(b.begin() + std::ptrdiff_t(at), b.begin() + std::ptrdiff_t(at + 16), moved.begin() + std::ptrdiff_t(at));
                            ++g_nodes_held;
                        }
                    }
                }
                if (!whole) b = moved;
                else if (node_ok) b = moved;
                std::memcpy(out.data(), b.data(), sizeof b);
                ++extrapolated;
            }
            rt.memory().copy_in(n.node + kNodeLo, std::span<const std::uint8_t>(out.data(), out.size()));
            if (out != n.bytes) moved_models.insert(n.model);
            rt.memory().store32(n.node + 0x18, n.flags18);
            rt.memory().store32(n.node + 0x140, n.flags140);
        }
        // A new skin for bones moved here (DXC decomp FPS18, change 9). The draw (01C5B8) makes a
        // skinned node's (+0x18 bit 0x400) skin matrices from its bones only while bit 0x20000000
        // is set, and clears it; the flags put back above are tick 2's, cleared by the real draw.
        // So the bones of a model posed by code moved and its skin did not (the bridge serpent,
        // Dracula's second form): the bone pass then patched the bone words in the list. The bit
        // is set on every skinned node of a model with a node written here, so the game makes the
        // skin from the same bones its attached objects use. Not where kNodeFlags keeps the real
        // frame's bit (Shaft). ALJIBAXC_FPS60_SKIN_REDO=0: off.
        static const bool skin_redo = fix_on("ALJIBAXC_FPS60_SKIN_REDO");
        if (skin_redo && !moved_models.empty() && !scenes::on(scenes::kNodeFlags, corrections_on()))
            for (const NodeSnap &n : *snaps)
                if (moved_models.count(n.model) && (n.flags18 & 0x400u))
                    rt.memory().store32(n.node + 0x18, rt.memory().load32(n.node + 0x18) | 0x20000000u);
        static const bool npc_travel = [] {
            const char *e = std::getenv("ALJIBAXC_FPS60_NPC_TRAVEL");
            return e && std::strcmp(e, "1") == 0;
        }();
        if (npc_travel) smooth_cinematic_npc_travel(rt, *snaps);
        // This real frame's nodes, for the next extra frame.
        if (g_node_prev.size() > 8192) g_node_prev.clear();
        for (const NodeSnap &n : *snaps) {
            NodePrev &p = g_node_prev[n.node];
            if (p.model == n.model) { p.older = p.bytes; p.has_older = true; } else p.has_older = false;
            p.model = n.model;
            std::memcpy(p.bytes.data(), n.bytes.data(), p.bytes.size());
        }
        g_extrapolated = extrapolated;
        if (trace_nodes) std::fprintf(stderr, "[reanim] bones: %zu nodes, %u extrapolated (%u of them left unchanged by the half step); %u models drawn one step back, %u one step ahead (%u jumps so far); code nodes moved only by tick 2 %u, by both ticks %u (so far)\n", snaps->size(), extrapolated, stepped, g_back_models, g_ahead_models, g_ahead_jumps, g_nodes_tick2, g_nodes_both_ticks);

        for (std::size_t i = 0; i < probe_actors.size(); i++)
            std::fprintf(stderr, "[reanim] actor %08X in tick 2: %s\n          after the half step: %s\n", probe_actors[i],
                         (*probe)[i].c_str(), motion_state(rt, probe_actors[i]).c_str());
        if (log_now) {
            const std::uint32_t pl = player00_object(rt);
            std::fprintf(stderr, "[rw] Richter object %08X (bone matrices expected at +0xCC0 = %08X, pointer at +0xAF8 = %08X)\n",
                         pl, pl + 0xCC0, pl ? rt.memory().load32(pl + 0xAF8) : 0);
            if (pl) g_cow.log_pages_and_range(pl, pl + 0x4000, "rw");   // all pages; Richter's area in detail
        }
        // Models whose half-step pose is far from the last real steps' extrapolation: the
        // motion at time + step (the next real pose) is evaluated for them, to tell a limb
        // turning back (the half step is between the two real poses) from a pose that is
        // not (report_000 of the stage 4 spear soldier). Their nodes are put back as
        // the half step left them. ALJIBAXC_FPS60_HOLD_HISTORY=0: not.
        g_probe_next.clear();
        auto probe_calls = std::make_shared<std::vector<Call>>();
        auto saved_nodes = std::make_shared<std::vector<std::pair<std::uint32_t, std::array<std::uint8_t, kNodeHi - kNodeLo>>>>();
        auto probe_models = std::make_shared<std::vector<std::uint32_t>>();
        static const bool hist_probe = fix_on("ALJIBAXC_FPS60_HOLD_HISTORY");
        if (hist_probe)
            for (const NodeSnap &n : *snaps) {
                if (n.code || std::find(probe_models->begin(), probe_models->end(), n.model) != probe_models->end()) continue;
                float e[48];
                for (unsigned k = 0; k < 48; k++) e[k] = load_f(rt, n.node + kNodeLo + k * 4u);
                double hs = 0;
                if (history_dev(n, e, hs) <= 0.0 && !whirl_model(n.model, *snaps)) continue;
                for (const auto &ms : *model_steps)
                    if (ms.first == n.model) {
                        probe_models->push_back(n.model);
                        Call ev{kAnimEval, {n.model, 0xFFFFu, 0, 0}};
                        ev.f12 = ms.second * 0.5f; ev.has_f12 = true;
                        probe_calls->push_back(ev);
                        probe_calls->push_back({kLibBones, {n.model, 0, 0, 0}});
                        break;
                    }
            }
        for (const NodeSnap &n : *snaps)
            if (std::find(probe_models->begin(), probe_models->end(), n.model) != probe_models->end()) {
                std::array<std::uint8_t, kNodeHi - kNodeLo> b{};
                rt.memory().copy_out(n.node + kNodeLo, std::span<std::uint8_t>(b.data(), b.size()));
                saved_nodes->push_back({n.node, b});
            }
        auto rest = [&rt, run_draw, snaps, attached_calls, saved_nodes](AllegrexContext &ctx2) {
            for (const auto &sn : *saved_nodes) {
                std::array<std::uint8_t, kNodeHi - kNodeLo> next{};
                rt.memory().copy_out(sn.first + kNodeLo, std::span<std::uint8_t>(next.data(), next.size()));
                g_probe_next[sn.first] = next;
                rt.memory().copy_in(sn.first + kNodeLo, std::span<const std::uint8_t>(sn.second.data(), sn.second.size()));
            }
            g_held_models = hold_off_path_models(rt, *snaps);
            whirl_bones(rt, *snaps);
            item_crash_hand(rt, *snaps);
            g_probe_next.clear();
            g_ahead_now.clear();
            g_held_bone_blocks = 0;
            timeline("extra: bones done, attached actors next", kernel().vcount());
            chain(ctx2, attached_calls, 0, 0, [&rt, run_draw](AllegrexContext &ctx3, std::uint32_t) {
                run_blend_jobs(rt);
                note_held_places(rt);
                note_late_places(rt, g_late_extra, false);
                trace_model_nodes(rt, 'E');
                judder_sample(rt, 'B');
                run_draw(ctx3);
            });
        };
        chain(ctx, probe_calls, 0, 0, [rest](AllegrexContext &ctx2, std::uint32_t) { rest(ctx2); });
    };
    // The check (step 0) first. A model whose nodes all come out as tick 2 left them
    // is posed at its current time: the half step goes from there. Otherwise a
    // second check one step back: cutscene actors are posed by other code before
    // their time advances (run "stage0": all their poses lagged), so what was drawn
    // is the pose one step back, and the half step from there is the in-between
    // pose. Nodes that match neither are moved by other code (the Peeping Eye's
    // tail) and keep tick 2's matrices.
    // The checks at the time and one step back allow the same few roundings as the
    // step-ahead check below (2026-12-11, report_013/015, Richter: byte for byte, his
    // nodes missed the step-0 check in nearly every extra frame by 1e-7 to 3e-5 at
    // values in the hundreds, one or two last bits; 2-18 of his 20 nodes were taken for
    // nodes other code poses and extrapolated in straight lines: overshoots on landing,
    // jumping and stopping, limbs stretched and twisted in fast turns).
    // ALJIBAXC_FPS60_CHECK_ROUNDING=0: byte for byte, as before.
    static const bool check_rounding = fix_on("ALJIBAXC_FPS60_CHECK_ROUNDING");
    auto differs = [&rt](NodeSnap &n) {
        std::array<std::uint8_t, kNodeHi - kNodeLo> now{};
        rt.memory().copy_out(n.node + kNodeLo, std::span<std::uint8_t>(now.data(), now.size()));
        if (!check_rounding) return std::memcmp(now.data(), n.bytes.data(), now.size()) != 0;
        // Model-space places are sums down the parent chain: their roundings follow the
        // largest number in the node (a small coordinate carries a large one's last bit),
        // so the allowance is scaled by the node's largest value, not each value's own.
        float scale = 1.0f;
        for (std::size_t o = 0; o + 4 <= now.size(); o += 4) {
            float b; std::memcpy(&b, n.bytes.data() + o, 4);
            if (std::isfinite(b) && std::fabs(b) < 1e6f) scale = std::max(scale, std::fabs(b));
        }
        for (std::size_t o = 0; o + 4 <= now.size(); o += 4) {
            if (std::memcmp(now.data() + o, n.bytes.data() + o, 4) == 0) continue;
            float a, b; std::memcpy(&a, now.data() + o, 4); std::memcpy(&b, n.bytes.data() + o, 4);
            if (!std::isfinite(a) || !std::isfinite(b)) return true;
            if (std::fabs(a - b) > 4.0f * FLT_EPSILON * std::max({scale, std::fabs(a), std::fabs(b)})) return true;
        }
        return false;
    };
    // The step-ahead check (REANIM_AHEAD): the pose at time + step against the real
    // one, as floats, within a few roundings of each value. The game's evaluation at
    // a key time (rounded, the real frame) and ours (exact) can differ in the last
    // bit: the Stage 1 dragon (report_003) matched to 0.0005 units at ~4000 (one
    // rounding) on one extra frame in four, all 49 moving nodes "differed", and the
    // dragon was extrapolated - a step backward each time.
    // ALJIBAXC_FPS60_AHEAD_EXACT=1: byte for byte, as before 2026-12-10.
    static const bool ahead_exact = [] { const char *e = std::getenv("ALJIBAXC_FPS60_AHEAD_EXACT"); return e && std::string(e) == "1"; }();
    auto differs_fwd = [&rt](NodeSnap &n) {
        std::array<std::uint8_t, kNodeHi - kNodeLo> now{};
        rt.memory().copy_out(n.node + kNodeLo, std::span<std::uint8_t>(now.data(), now.size()));
        if (ahead_exact) return std::memcmp(now.data(), n.bytes.data(), now.size()) != 0;
        // WHIRL_BONES: a place near 0 that comes from numbers of thousands (the bone's distance)
        // is rounded as they are: 0.0005 off, the giant skeleton's bones counted as code-posed.
        float far = 1.0f;
        if (scenes::on(scenes::kWhirlBones, corrections_on()))
            for (std::size_t o = 0x120 - kNodeLo; o < 0x12C - kNodeLo; o += 4) {
                float a; std::memcpy(&a, n.bytes.data() + o, 4);
                if (std::isfinite(a)) far = std::max(far, std::fabs(a));
            }
        for (std::size_t o = 0; o + 4 <= now.size(); o += 4) {
            if (std::memcmp(now.data() + o, n.bytes.data() + o, 4) == 0) continue;
            float a, b; std::memcpy(&a, now.data() + o, 4); std::memcpy(&b, n.bytes.data() + o, 4);
            if (!std::isfinite(a) || !std::isfinite(b)) return true;
            if (std::fabs(a - b) > 4.0f * FLT_EPSILON * std::max({far, std::fabs(a), std::fabs(b)})) return true;
        }
        return false;
    };
    if (timeline_on()) {
        char what[96]; std::snprintf(what, sizeof what, "extra: set up; checks next (%zu calls, %zu re-posing calls)", checks->size(), calls->size());
        timeline(what, kernel().vcount());
    }
    // The crossfade between two motions (func_0002194C: model+0x44 the blend time
    // left, +0x40 the motion blended in, each motion's weight +0x40) counts down by
    // |step| in every evaluation, also the checks' step back and forward below:
    // they used up the blend, and the half step snapped to the new motion (Richter
    // jerked at each change of pose: walk -> stand, crouch...). Kept as tick 2 left
    // it and put back before the half step.
    struct XFade { std::uint32_t model, cur, left; std::vector<std::pair<std::uint32_t, std::uint32_t>> w; };
    auto xfades = std::make_shared<std::vector<XFade>>();
    for (const auto &ms : *model_steps) {
        auto &m = rt.memory();
        XFade x{ms.first, m.load32(ms.first + 0x40), m.load32(ms.first + 0x44), {}};
        const std::uint32_t list = m.load32(ms.first + 0x28), n = m.load32(ms.first + 0x3C);
        for (std::uint32_t i = 0; i < n && i < 64 && list && m.contains(list + i * 4, 4); i++) {
            const std::uint32_t mo = m.load32(list + i * 4);
            if (mo && m.contains(mo, 0x44u)) x.w.push_back({mo + 0x40, m.load32(mo + 0x40)});
        }
        xfades->push_back(std::move(x));
    }
    chain(c, checks, 0, 0, [&rt, calls, snaps, finish, differs, differs_fwd, model_steps, xfades](AllegrexContext &ctx, std::uint32_t) {
        timeline("extra: checks done", kernel().vcount());
        auto back = std::make_shared<std::vector<Call>>();
        std::vector<std::uint32_t> mismatched;
        for (NodeSnap &n : *snaps) {
            n.diff0 = differs(n);
            if (n.diff0 && std::find(mismatched.begin(), mismatched.end(), n.model) == mismatched.end()) mismatched.push_back(n.model);
        }
        // Diagnostics (with ALJIBAXC_TRACE_AHEAD): the nodes the step-0 check missed, per
        // model (index in the model, largest float difference from what tick 2 left and
        // its byte offset in the node).
        if (trace_ahead_now())
            for (const std::uint32_t model : mismatched) {
                std::string which;
                unsigned idx = 0;
                for (const NodeSnap &n : *snaps) {
                    if (n.model != model) continue;
                    if (n.diff0) {
                        float mx = 0; std::uint32_t at = 0;
                        for (std::uint32_t o = 0; o + 4 <= std::uint32_t(kNodeHi - kNodeLo); o += 4) {
                            float b; std::memcpy(&b, n.bytes.data() + o, 4);
                            const float a = load_f(rt, n.node + kNodeLo + o);
                            if (std::isfinite(a) && std::isfinite(b) && std::fabs(a - b) > mx) { mx = std::fabs(a - b); at = kNodeLo + o; }
                        }
                        char buf[48]; std::snprintf(buf, sizeof buf, " n%u(%.3g@+%X)", idx, double(mx), at);
                        which += buf;
                    }
                    ++idx;
                }
                std::fprintf(stderr, "[ahead] v%u model %08X step-0 misses:%s\n", kernel().vcount(), model, which.c_str());
            }
        for (const std::uint32_t model : mismatched)
            for (const auto &ms : *model_steps)
                if (ms.first == model) {
                    Call e{kAnimEval, {model, 0xFFFFu, 0, 0}};
                    e.f12 = -ms.second; e.has_f12 = true;
                    back->push_back(e);
                    back->push_back({kLibBones, {model, 0, 0, 0}});
                    break;
                }
        chain(ctx, back, 0, 0, [&rt, calls, snaps, finish, differs, differs_fwd, model_steps, mismatched, xfades](AllegrexContext &ctx2, std::uint32_t) {
            timeline("extra: back checks done", kernel().vcount());
            for (NodeSnap &n : *snaps)
                if (std::find(mismatched.begin(), mismatched.end(), n.model) != mismatched.end()) n.diff_back = differs(n);
            // Models drawn one step AHEAD of their motion time (Stage 1 cinematic: Annette
            // and the skeleton, TaskNpc): the real frame shows the pose at time + step,
            // so neither the check at the time nor one step back reproduces it, and all
            // their nodes were extrapolated as posed by other code (held where they
            // started to move, overshooting where they stopped). The motion at time +
            // step is evaluated (from time - step, where the back check left it); if it
            // reproduces more nodes, the half step goes on from there (time + 1.5 step:
            // half way to the next real pose, from the game's own curves).
            // ALJIBAXC_FPS60_REANIM_AHEAD=0: off. (A trial until report_016: the
            // Dullahan cinematic's fist, extrapolated, was drawn well past where
            // the hand stopped on the spear.)
            static const bool ahead_on = fix_on("ALJIBAXC_FPS60_REANIM_AHEAD");
            auto fwd = std::make_shared<std::vector<Call>>();
            auto fwd_models = std::make_shared<std::vector<std::uint32_t>>();
            if (ahead_on)
                for (const std::uint32_t model : mismatched) {
                    unsigned d0 = 0, db = 0;
                    for (const NodeSnap &n : *snaps) if (n.model == model) { d0 += n.diff0; db += n.diff_back; }
                    if (db < d0) continue;                                 // drawn one step back: as before
                    for (const auto &ms : *model_steps)
                        if (ms.first == model) {
                            Call e{kAnimEval, {model, 0xFFFFu, 0, 0}};
                            e.f12 = 2.0f * ms.second; e.has_f12 = true;
                            fwd->push_back(e);
                            fwd->push_back({kLibBones, {model, 0, 0, 0}});
                            fwd_models->push_back(model);
                            break;
                        }
                }
          chain(ctx2, fwd, 0, 0, [&rt, calls, snaps, finish, differs, differs_fwd, model_steps, mismatched, xfades, fwd_models](AllegrexContext &ctx2b, std::uint32_t) {
            for (NodeSnap &n : *snaps) {
                n.diff_fwd = std::find(fwd_models->begin(), fwd_models->end(), n.model) != fwd_models->end() ? differs_fwd(n) : true;
                if (n.diff_fwd && trace_ahead_now()) {           // diagnostics: how far off (largest float difference)
                    float mx = 0;
                    for (std::uint32_t o = 0; o + 4 <= std::uint32_t(kNodeHi - kNodeLo); o += 4) {
                        float a, b; std::memcpy(&b, n.bytes.data() + o, 4); a = load_f(rt, n.node + kNodeLo + o);
                        if (std::isfinite(a) && std::isfinite(b)) mx = std::max(mx, std::fabs(a - b));
                    }
                    n.fwd_err = mx;
                }
            }
            auto final_calls = std::make_shared<std::vector<Call>>();
            unsigned back_models = 0, ahead_models = 0;
            g_ahead_list.clear(); g_ahead_now.clear();
            for (const std::uint32_t model : mismatched) {
                unsigned d0 = 0, db = 0, df = 0, count = 0;
                for (const NodeSnap &n : *snaps) if (n.model == model) { d0 += n.diff0; db += n.diff_back; df += n.diff_fwd; ++count; }
                const bool checked_fwd = std::find(fwd_models->begin(), fwd_models->end(), model) != fwd_models->end();
                note_code_posed(model, count > 0 && d0 == count && db == count && df == count);
                const bool is_back = db < d0;
                const bool is_ahead = checked_fwd && df < d0;
                back_models += is_back;
                ahead_models += is_ahead;
                if (is_ahead) { g_ahead_list.push_back(model); g_ahead_now.push_back(model); }
                if (trace_ahead_now()) {
                    float mx = 0; for (const NodeSnap &n : *snaps) if (n.model == model) mx = std::max(mx, n.fwd_err);
                    std::fprintf(stderr, "[ahead] v%u model %08X nodes %u differ: step0 %u back %u fwd %u (largest fwd difference %g)%s -> %s\n",
                                 kernel().vcount(), model, count, d0, db, df, double(mx), checked_fwd ? "" : " (fwd not checked)",
                                 is_back ? "back" : is_ahead ? "ahead" : "code nodes");
                }
                for (NodeSnap &n : *snaps) if (n.model == model) n.code = is_back ? n.diff_back : is_ahead ? n.diff_fwd : n.diff0;
                // A node's model-space matrix builds on its parent's: under an
                // extrapolated parent, a node the motions reproduce is extrapolated too
                // (run "stage0": Richter's right hand, re-posed half a step under
                // extrapolated arm nodes, shook after his backflip onto the cart).
                // Extrapolating the whole model also moved its root nodes, which the
                // motions do reproduce: the whole cutscene juddered again.
                std::unordered_set<std::uint32_t> coded;
                for (const NodeSnap &n : *snaps) if (n.model == model && n.code) coded.insert(n.node);
                for (bool grew = !coded.empty(); grew;) {
                    grew = false;
                    for (NodeSnap &n : *snaps) {
                        if (n.model != model || n.code || n.parent == 0u || !coded.count(n.parent)) continue;
                        n.code = true; coded.insert(n.node); grew = true;
                    }
                }
                if (!is_back && !is_ahead)                             // its time back to where it was
                    for (const auto &ms : *model_steps)
                        if (ms.first == model) {
                            Call e{kAnimEval, {model, 1u, 0, 0}};
                            e.f12 = checked_fwd ? -ms.second : ms.second;   // from time + step / time - step
                            e.has_f12 = true;
                            final_calls->push_back(e);
                            break;
                        }
            }
            g_back_models = back_models;
            g_ahead_models = ahead_models;
            timeline("extra: re-animation next", kernel().vcount());
            static const bool keep_xfade = fix_on("ALJIBAXC_FPS60_KEEP_XFADE");
            chain(ctx2b, final_calls, 0, 0, [&rt, calls, finish, xfades](AllegrexContext &ctx3, std::uint32_t) {
                if (keep_xfade)
                    for (const XFade &x : *xfades) {
                        jstore32(rt.memory(), x.model + 0x40, x.cur);
                        jstore32(rt.memory(), x.model + 0x44, x.left);
                        for (const auto &w : x.w) jstore32(rt.memory(), w.first, w.second);
                    }
                chain(ctx3, calls, 0, 0, finish);
            });
          });
        });
    });
}
}  // namespace

bool code_posed_drawn() { return g_code_posed_seen != 0 && kernel().vcount() - g_code_posed_seen < 120u; }
double fps60_overhead_ms() { return g_overhead_ms; }
bool fps60_in_extra_frame() { return g_phase_b; }

// Skinned models posed by other code (code_posed: the bridge serpent, Boss
// Rush's first boss, whose body follows its path) are left out of the
// re-animation, and the draw block turns their nodes into bone matrices the same
// in the extra frame as in the real one: they moved at 30 fps and shook against
// everything else at 60 (report_001_3: the spiral around the bridge). In the
// extra frame's list, a bone matrix word that is exactly what the last real
// frame drew at that place in its list (the index-th bone word) is extrapolated
// half a frame (A(n) + (A(n) - A(n-1)) / 2) when it moved the same way between
// the two real frames before (no turn, no sudden speed-up: those keep A(n), as
// would a cut). A word the re-animation changed is left alone.
// Dracula's second form is the same (report_000: all 344 of its draws drew
// the real frame's bones in the extra frame), so this now runs for every model.
// The fireballs (report_001) went the other way: their extra frame drew the
// next real frame's bones (a full step early, then a repeat). A word whose
// extra-frame value is a full step on from the last real one (within 20% of
// the step before, same direction) is drawn half way there instead.
// ALJIBAXC_FPS60_BONE_EXTRAPOLATE: unset or 1, always; 2, only while a code-posed
// model is drawn; 0 never. ALJIBAXC_FPS60_BONE_HALVE_AHEAD=0: full steps kept.
// ALJIBAXC_TRACE_BONES=1: counts; ALJIBAXC_TRACE_BONES_FILE=path: every word (vblank,
// extra, index, value).
static bool g_drawing_extra = false;
// Each bone matrix word of the real lists by its place in the list: its last three values.
struct BoneWord { std::uint32_t cur = 0, prev = 0, older = 0; unsigned cur_v = 0, prev_v = 0, older_v = 0, cur_frame = 0, tick2_v = 0; };
static std::vector<BoneWord> g_bone_words;
// How well each bone matrix's in-betweens have fared (report_020: the links of the
// knight's ball and chain are placed by each draw, and came out a little behind the
// real frame before them while the real frames moved on: the ball dragged back and
// forth). When the last two were far from half way and half a step on would have
// been less than half as far off, the next one is put half a step on.
// Judged and placed at the centre of the vertices the matrix moves: putting only the
// place words on, under axes of another moment, threw the links of the chain in the
// knight's hand 30 units aside while the draw had them right (report_030).
// ALJIBAXC_FPS60_BONE_LEARNED=0: off.
struct BoneLearned { unsigned drawn_v = 0, judged_v = 0, wrong = 0; bool waiting = false; float drawn[3]{}, on[3]{}; };
static std::unordered_map<std::uint32_t, BoneLearned> g_bone_learned;
static float bone_distance(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}
// Where a bone matrix puts `pivot` (its place words where it has no pivot); `word`
// gives its 12 words as floats.
template <class Words> static void bone_point(const Words &word, const float *pivot, float c[3]) {
    for (unsigned k = 0; k < 3u; ++k) {
        c[k] = word(9u + k);
        if (pivot)
            for (unsigned r = 0; r < 3u; ++r) c[k] += pivot[r] * word(r * 3u + k);
    }
}
// The bone pass's choices in the extra list being run (frame trace, written when it ends).
static unsigned g_bp_same = 0, g_bp_done = 0, g_bp_halved = 0, g_bp_cut = 0, g_bp_moved = 0, g_bp_lagging = 0, g_bp_misshapen = 0, g_bp_turned = 0;
void fps60_set_drawing_extra(bool extra) { g_drawing_extra = extra; }
bool fps60_bone_keyed() {
    // ALJIBAXC_FPS60_BONE_KEY=0: a bone matrix's history by its place in the list, as
    // before (report_018: flames appearing as a skeleton burned moved its bones onto
    // other histories, and they were drawn at 30 fps). The whole-skeleton pass
    // (ALJIBAXC_FPS60_BONE_SKELETON=1) needs the places.
    static const bool on = fix_on("ALJIBAXC_FPS60_BONE_KEY") &&
                           !(std::getenv("ALJIBAXC_FPS60_BONE_SKELETON") && std::string(std::getenv("ALJIBAXC_FPS60_BONE_SKELETON")) == "1");
    return on;
}
static unsigned g_bone_cleared_frame = 0;
std::uint32_t fps60_bone_slot(std::uint64_t key) {
    static std::unordered_map<std::uint64_t, std::uint32_t> slots;
    if (const auto it = slots.find(key); it != slots.end()) return it->second;
    if ((slots.size() + 1u) * 12u > 65536u) { slots.clear(); g_bone_words.clear(); g_bone_learned.clear(); g_bone_cleared_frame = g_real_frame; }   // long sessions: start again
    const std::uint32_t at = std::uint32_t(slots.size()) * 12u;
    slots.emplace(key, at);
    return at;
}
std::uint32_t fps60_uv_offset(std::uint64_t key, std::uint32_t data, bool extra_list) {
    // report_021: the scrolling textures of the effects where Death appears stepped at
    // 30 fps (the game sets their offset in one of the two ticks only).
    static const bool on = fix_on("ALJIBAXC_FPS60_UV_SCROLL");
    if (!on || !g_frame_at_60) return data;
    struct History { float cur = 0, prev = 0, older = 0; unsigned cur_v = 0, prev_v = 0, older_v = 0; };
    static std::unordered_map<std::uint64_t, History> history;
    const unsigned v = kernel().vcount();
    const float e = std::bit_cast<float>(data << 8);
    if (!std::isfinite(e)) return data;
    if (!extra_list) {
        if (history.size() > 4096u) history.clear();
        History &h = history[key];
        if (h.cur_v != v) { h.older = h.prev; h.older_v = h.prev_v; h.prev = h.cur; h.prev_v = h.cur_v; }
        h.cur = e; h.cur_v = v;
        return data;
    }
    const auto it = history.find(key);
    if (it == history.end()) return data;
    const History &h = it->second;
    const auto near = [](unsigned a, unsigned b) { return b != 0u && a > b && a - b <= 4u; };
    if (v - h.cur_v > 4u || !near(h.cur_v, h.prev_v) || !near(h.prev_v, h.older_v)) return data;
    const auto wrap = [](float d) { return d - std::floor(d + 0.5f); };
    // A steady scroll: the same small step twice. (A sprite sheet's cells are 1/8 of the
    // texture or more: half a cell would show parts of two pictures.)
    const float step = wrap(h.cur - h.prev), before = wrap(h.prev - h.older);
    if (std::fabs(step - before) > 0.001f || std::fabs(step) < 1e-4f || std::fabs(step) > 0.07f) return data;
    // The extra list has the real frame's value, or the next one already.
    const float ahead = wrap(e - h.cur);
    if (std::fabs(ahead) > 1e-4f && std::fabs(ahead - step) > 0.001f) return data;
    return std::bit_cast<std::uint32_t>(h.cur + step * 0.5f) >> 8;
}
bool fps60_bone_new(std::uint32_t index) {
    // report_022: Death's second form was made in tick 2, so the extra frame drew its
    // model before the game had posed it (standing, a frame before it floats in).
    // Off by default since 2026-12-31 (DXC decomp FPS37, change 18b): the re-animation now
    // poses such an actor half a step on in that very picture (frame traces of report_063 and
    // report_067: Death out of the cloak, actor "ok", and his 797 draws hidden all the same),
    // and a model the game makes in tick 2 is posed at once by 038414. Hiding only took a
    // posed model out of one picture. ALJIBAXC_FPS60_NEW_MODELS=1: hidden, as before.
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_NEW_MODELS"); return e && std::string(e) == "1"; }();
    // Age in game frames, not vblanks: after a hitch every model looked new for a picture.
    if (!on || !g_frame_at_60 || g_real_frame - g_bone_cleared_frame <= 4u) return false;
    const bool unseen = index >= g_bone_words.size() || g_bone_words[index].cur_frame == 0u || g_real_frame - g_bone_words[index].cur_frame > 4u;
    // KEEP_NEW_MODEL: rooms where a model made in tick 2 is drawn all the same.
    if (unseen && scenes::on(scenes::kKeepNewModel, corrections_on())) {
        scenes::acted(scenes::kKeepNewModel, kernel().vcount());
        return false;
    }
    return unseen;
}
bool fps60_drawing_extra() { return g_drawing_extra; }

// SHAFT_ORBS (report_023, report_032): the two green orbs over Shaft's head, told by
// their texture in his room. The extra list draws them where they were two real frames
// before (they stepped back and forth), and where the cinematic hands over to gameplay
// it has one between the two. So the extra frame's place is taken from the real frames
// alone: on along the curve while they move smoothly, held where the last one drew them
// when they stop, start to turn sharply or jump. ALJIBAXC_FPS60_SHAFT_ORBS=0: left.
bool fps60_shaft_orb(std::uint32_t texture, const float at[3], bool extra, float out[3]) {
    constexpr std::uint32_t kOrbTexture = 0x0977AA40u, kOrbTextureMaria = 0x09829480u;   // loaded elsewhere with Maria (report_045)
    if ((texture != kOrbTexture && texture != kOrbTextureMaria) || !g_frame_at_60 || !scenes::on(scenes::kShaftOrbs, corrections_on()) || at[0] < 1000.0f)
        return false;
    struct Frame { unsigned frame{}, n{}; float p[4][3]{}; };
    static Frame hist[3];                       // this real frame's orbs, and the two before
    if (!extra) {
        if (hist[0].frame != g_real_frame) { hist[2] = hist[1]; hist[1] = hist[0]; hist[0] = {}; hist[0].frame = g_real_frame; }
        if (hist[0].n < 4u) { std::memcpy(hist[0].p[hist[0].n], at, sizeof(float) * 3); ++hist[0].n; }
        return false;
    }
    if (hist[0].n == 0u || g_real_frame - hist[0].frame > 1u) return false;
    // Which orb: the game draws them in one order in every list (nearness will not do,
    // they pass close by each other as they circle). Should the order change, as it does
    // at the hand-over, the step below is too long and the place is held.
    static unsigned extra_frame = ~0u, extra_n = 0;
    if (extra_frame != g_real_frame) { extra_frame = g_real_frame; extra_n = 0; }
    const unsigned k = extra_n++;
    if (k >= hist[0].n) return false;
    const auto near = [](const float *p, const float *q) { return std::hypot(p[0] - q[0], p[1] - q[1], p[2] - q[2]) < 60.0f; };
    const float *const b = hist[0].p[k];
    const float *const a = hist[0].frame - hist[1].frame == 1u && k < hist[1].n && near(hist[1].p[k], b) ? hist[1].p[k] : nullptr;
    const float *const o = a && hist[1].frame - hist[2].frame == 1u && k < hist[2].n && near(hist[2].p[k], a) ? hist[2].p[k] : nullptr;
    std::memcpy(out, b, sizeof(float) * 3);
    if (a && o) {
        float v2 = 0, c2 = 0;
        for (unsigned j = 0; j < 3; ++j) {
            const float step = b[j] - a[j], change = step - (a[j] - o[j]);
            v2 += step * step; c2 += change * change;
        }
        if (v2 > 1e-3f && std::sqrt(c2) <= 0.5f * std::sqrt(v2) + 4.0f)
            for (unsigned j = 0; j < 3; ++j)            // half a frame on, on the curve of the last three
                out[j] = 1.875f * b[j] - 1.25f * a[j] + 0.375f * o[j];
    }
    scenes::acted(scenes::kShaftOrbs, kernel().vcount());
    return true;
}

// BACKDROP (report_034): the moon over the Stage 7 bridge and the mask drawn before it
// (two quads of one texture) are fixed to the camera. The matrix pass knows them by their
// place in the list, which shifts as bats come and go; unrecognised, a quad stayed where
// the last real frame had it while the camera went on, and the moon shook. So each is put
// where that real frame had it as seen by the camera (and half its own slide on: the mask
// creeps across the moon). ALJIBAXC_FPS60_BACKDROP=0: left.
bool fps60_backdrop(std::uint32_t texture, const float at[3], const float view[12], bool extra, float out[3]) {
    constexpr std::uint32_t kMoonTexture = 0x09561240u;
    if (texture != kMoonTexture || !g_frame_at_60 || !scenes::on(scenes::kBackdrop, corrections_on()) || at[2] > -5000.0f)
        return false;
    struct Frame { unsigned frame{}, n{}; float seen[2][3]{}; };
    static Frame hist[2];                       // this real frame's quads in view space, and the one before
    if (!extra) {
        if (hist[0].frame != g_real_frame) { hist[1] = hist[0]; hist[0] = {}; hist[0].frame = g_real_frame; }
        if (hist[0].n < 2u) {
            float *const e = hist[0].seen[hist[0].n++];
            for (unsigned i = 0; i < 3; ++i) e[i] = at[0] * view[i] + at[1] * view[3 + i] + at[2] * view[6 + i] + view[9 + i];
        }
        return false;
    }
    if (hist[0].n == 0u || g_real_frame - hist[0].frame > 1u) return false;
    static unsigned extra_frame = ~0u, extra_n = 0;      // the mask, then the moon, in every list
    if (extra_frame != g_real_frame) { extra_frame = g_real_frame; extra_n = 0; }
    const unsigned k = extra_n++;
    if (k >= hist[0].n) return false;
    float want[3];
    std::memcpy(want, hist[0].seen[k], sizeof want);
    if (hist[0].frame - hist[1].frame == 1u && k < hist[1].n) {
        const float *const a = hist[1].seen[k];
        if (std::hypot(want[0] - a[0], want[1] - a[1], want[2] - a[2]) < 20.0f)
            for (unsigned j = 0; j < 3; ++j) want[j] += 0.5f * (want[j] - a[j]);
    }
    for (unsigned k3 = 0; k3 < 3; ++k3)                  // back to the world through this list's camera
        out[k3] = (want[0] - view[9]) * view[3 * k3] + (want[1] - view[10]) * view[3 * k3 + 1] + (want[2] - view[11]) * view[3 * k3 + 2];
    scenes::acted(scenes::kBackdrop, kernel().vcount());
    return true;
}

namespace {
constexpr unsigned kScytheBones = 5, kBoneMatrixWords = 12;
using ScythePalette = std::array<std::uint32_t, kScytheBones * kBoneMatrixWords>;
struct ScytheHistory {
    std::uint32_t task{}, model{};
    unsigned frame{}, samples{};
    ScythePalette current{}, previous{}, older{}, oldest{};
} g_scythe;

float scythe_float(std::uint32_t word) { return std::bit_cast<float>(word << 8); }
bool trace_scythe_fix() {
    static const bool on = std::getenv("ALJIBAXC_TRACE_SCYTHE_FIX") != nullptr ||
                           std::getenv("ALJIBAXC_TRACE_SCYTHE_UPLOAD") != nullptr;
    return on;
}
}  // namespace

bool fps60_scythe_bones(psprecomp::Runtime &rt, std::uint32_t pc, std::uint32_t stall,
                        bool extra, std::uint32_t *out) {
    auto &h = g_scythe;
    if (!g_frame_at_60 || g_after_cut_frame) return false;
    const auto packet = (pc & 0x0FFFFFFFu) - 8u;
    const unsigned v = kernel().vcount();
    auto &m = rt.memory();
    unsigned remaining = 512;
    std::uint32_t task = 0, model = 0;
    for (auto t = m.load32(kBase + 0x2EE950); remaining && t && m.contains(t, 0x84u);
         t = m.load32(t + 4u), --remaining) {
        const auto vt = m.load32(t);
        if (!vt || !m.contains(vt, 0x1Cu) || m.load32(vt + 0x14u) != 0x08893A74u ||
            m.load32(vt + 0x18u) != 0x08892620u) continue;
        if (task) return false; // ambiguous owner
        // The draw thunk receives task+40, but that is a controller. The
        // render actor reported by the task is at task+320.
        if (!m.contains(t, 0x324u)) continue;
        const auto actor = m.load32(t + 0x320u);
        if (!actor || !m.contains(actor, 0x44u)) continue;
        task = t;
        model = m.load32(actor + 0x40u);
        if (!model || !m.contains(model, 0x30u)) return false;
    }
    if (!task || !model || task != h.task || model != h.model) {
        h = {};
        if (!task || !model || extra) return false;
        h.task = task;
        h.model = model;
        if (trace_scythe_fix())
            std::fprintf(stderr, "[scythe-fragments] matched task %08X model %08X packet %08X at v%u\n",
                         task, model, packet, v);
    }
    constexpr unsigned stride = (kBoneMatrixWords + 1) * 4;
    if (!m.contains(packet, 4 + kScytheBones * stride) ||
        (stall && (stall & 0x0FFFFFFFu) >= packet && (stall & 0x0FFFFFFFu) < packet + 4 + kScytheBones * stride)) return false;
    ScythePalette raw;
    for (unsigned b = 0; b < kScytheBones; ++b) {
        const unsigned at = packet + 4 + b * stride;
        if (m.load32(at) != (0x2A000000u | b * kBoneMatrixWords)) return false;
        for (unsigned j = 0; j < kBoneMatrixWords; ++j) {
            const auto word = m.load32(at + 4 + j * 4);
            if (word >> 24 != 0x2Bu || !std::isfinite(scythe_float(word))) return false;
            raw[b * kBoneMatrixWords + j] = word & 0xFFFFFFu;
        }
    }
    bool separated = false;
    for (unsigned b = 1; b < kScytheBones; ++b)
        for (unsigned j = 9; j < 12; ++j)
            separated |= scythe_float(raw[b * kBoneMatrixWords + j]) != scythe_float(raw[j]);
    if (!extra) {
        if (!separated) h.samples = 0;
        else if (!h.samples || v != h.frame) {
            if (!h.samples || v - h.frame > 4u) h.samples = 0;
            h.oldest = h.older;
            h.older = h.previous;
            h.previous = h.current;
            h.current = raw;
            h.samples = std::min(h.samples + 1u, 4u);
        }
        h.frame = v;
        return false; // regular frames still update the general bone history
    }
    if (!separated || !h.samples || v - h.frame > 4u || raw != h.current) return false;
    if (trace_scythe_fix()) std::fprintf(stderr, "[scythe-fragments] v%u flight poses %u\n", v, h.samples);
    std::copy(raw.begin(), raw.end(), out);
    if (h.samples == 1) return true; // no valid motion history on the first flight pose
    const auto encode = [](float f) { return std::bit_cast<std::uint32_t>(f) >> 8; };
    static const bool four_poses = [] {
        const char *e = std::getenv("ALJIBAXC_FPS60_SCYTHE_FOUR_POSES");
        return e && std::strcmp(e, "1") == 0;
    }();
    for (unsigned b = 0; b < kScytheBones; ++b) {
        const unsigned i = b * kBoneMatrixWords;
        float a[12]{}, c[12]{}, o[12]{}, oldest[12]{}, rotated[12]{};
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned j = 0; j < 3; ++j) {
                a[r * 4 + j] = scythe_float(h.previous[i + r * 3 + j]);
                c[r * 4 + j] = rotated[r * 4 + j] = scythe_float(raw[i + r * 3 + j]);
                o[r * 4 + j] = scythe_float(h.older[i + r * 3 + j]);
                oldest[r * 4 + j] = scythe_float(h.oldest[i + r * 3 + j]);
            }
        const double turn = turn_angle(a, c), last = turn_angle(o, a);
        // A fragment that disappears changes its pose abruptly. Keep the new
        // pose and avoid carrying acceleration across that discontinuity.
        const auto steady_turn = [](double previous, double current) {
            return previous > 0.5 && current <= 2 * previous + 5 && current >= 0.5 * previous - 5;
        };
        if (!(turn > 0.5 && turn < 170.0) || (h.samples >= 3 && !steady_turn(last, turn))) continue;
        const bool use_four = four_poses && h.samples == 4 && steady_turn(turn_angle(oldest, o), last);
        half_turn_on(a, c, rotated);
        for (unsigned r = 0; r < 3; ++r)
            for (unsigned j = 0; j < 3; ++j) out[i + r * 3 + j] = encode(rotated[r * 4 + j]);
        for (unsigned j = 9; j < 12; ++j) {
            const float now = scythe_float(raw[i + j]), prev = scythe_float(h.previous[i + j]);
            const float before = scythe_float(h.older[i + j]);
            float predicted = h.samples >= 3 ? now + 0.875f * (now - prev) - 0.375f * (prev - before)
                                             : now + 0.5f * (now - prev);
            if (use_four) {
                const float oldest_value = scythe_float(h.oldest[i + j]);
                predicted += 0.3125f * ((now - prev) - 2.0f * (prev - before) + (before - oldest_value));
            }
            out[i + j] = encode(predicted);
        }
    }
    return true;
}

// A bone matrix put on in straight lines is still the same shape: its three axes keep
// their lengths (within 5%). Found with the test harness: at the stage 0 cut
// from the cutscene to the cart fight, the scythe's five bones had a history that
// spanned the switch to its gameplay animation; put half a step on, their axes grew
// by 20-55% and the scythe was drawn stretched and in pieces for one frame. A fast
// turn put on in straight lines shrinks the same way. Such a matrix is left as the
// extra list has it. `cand` is the 12-word result, `real` the real frame's words.
// ALJIBAXC_FPS60_BONE_SHAPE=0: off.
// A bone whose place moves farther than this between two real frames has changed owner
// (see fps60_bone_block).
constexpr float kBoneJump = 512.0f;
bool bone_shape_kept(const std::uint32_t *cand, const std::uint32_t *real) {
    static const bool on = fix_on("ALJIBAXC_FPS60_BONE_SHAPE");
    if (!on) return true;
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    for (int c = 0; c < 3; c++) {
        float lr = 0, lc = 0;
        for (int r = 0; r < 3; r++) { const float a = f(real[c * 3 + r]), b = f(cand[c * 3 + r]); lr += a * a; lc += b * b; }
        if (lr < 1e-12f) continue;
        const float ratio = std::sqrt(lc / lr);
        if (!(ratio > 0.95f && ratio < 1.05f)) return false;
    }
    return true;
}
// A tumbling body (ALJIBAXC_FPS60_BONE_BODY=0: off). Past about 120 degrees a real
// frame neither the way nor the amount of a bone's turn can be told, and its bones
// judged one by one came apart (report_029: the leaping ninja skeletons). `body` is
// the character the bone belongs to (its world matrix in the real list); where at
// least 4 of its bones and 3 in 10 turned that fast, the in-between draws the whole
// character posed as the real frame did (bones are relative to the character, which
// the world matrix pass still moves), each moved half their mean step on. The
// players' own models are never held (body 0).
struct BodyBone { std::uint32_t index, body; float step[3]; bool tumbles; };
static std::vector<BodyBone> g_body;
static std::unordered_map<std::uint32_t, std::array<float, 3>> g_body_shift;   // bone -> its body's half step
static bool g_body_judged = false;
static void judge_bodies() {
    g_body_judged = true;
    g_body_shift.clear();
    if (std::none_of(g_body.begin(), g_body.end(), [](const BodyBone &b) { return b.tumbles; })) return;
    struct Body { unsigned size = 0, fast = 0; float sum[3]{}; };
    std::unordered_map<std::uint32_t, Body> bodies;
    for (const BodyBone &b : g_body) {
        Body &o = bodies[b.body];
        ++o.size; o.fast += b.tumbles;
        for (unsigned k = 0; k < 3; ++k) o.sum[k] += b.step[k];
    }
    for (const BodyBone &b : g_body) {
        const Body &o = bodies[b.body];
        if (b.body == 0u || o.fast < 4u || o.fast * 10u < o.size * 3u) continue;   // 0: a player
        g_body_shift[b.index] = {0.5f * o.sum[0] / float(o.size), 0.5f * o.sum[1] / float(o.size), 0.5f * o.sum[2] / float(o.size)};
    }
}
// A late model's bones (see late_model): the real list gets the previous real frame's
// matrices, the extra list the middle of the previous and the latest. False: no steady
// history, the bones stay as the list has them.
bool late_bones(std::vector<BoneWord> &words, std::uint32_t index, unsigned n, unsigned v, std::uint32_t *out, bool extra) {
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    const auto bits24 = [](float x) { std::uint32_t bits; std::memcpy(&bits, &x, 4); return (bits >> 8) & 0xFFFFFFu; };
    std::vector<std::uint32_t> res(out, out + n);
    for (unsigned m = 0; m < n; m += 12u) {
        float A[12], B[12];
        double d = 0;
        for (unsigned k = 0; k < 12u; ++k) {
            const BoneWord &w = words[index + m + k];
            if (v - w.cur_v > 4u || w.cur_v <= w.prev_v || w.cur_v - w.prev_v > 4u) return false;
            A[k] = f(w.prev); B[k] = f(w.cur);
            if (!std::isfinite(A[k]) || !std::isfinite(B[k])) return false;
            d += std::fabs(B[k] - A[k]);
        }
        if (d > 1500.0) return false;                       // a different bone, or a jump
        if (!extra || g_late_hold) for (unsigned k = 0; k < 12u; ++k) res[m + k] = words[index + m + k].prev;
        else { float M[12]; mid_bone(A, B, M); for (unsigned k = 0; k < 12u; ++k) res[m + k] = bits24(M[k]); }
    }
    std::copy(res.begin(), res.end(), out);
    return true;
}
void fps60_bone_block(std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n, bool extra_list,
                      const float *pivot, std::uint32_t body) {
    static const int mode = [] { const char *e = std::getenv("ALJIBAXC_FPS60_BONE_EXTRAPOLATE"); return !e ? (corrections_on() ? 1 : 0) : std::string(e) == "1" ? 1 : std::string(e) == "2" ? -1 : 0; }();
    static const bool halve_ahead = fix_on("ALJIBAXC_FPS60_BONE_HALVE_AHEAD");
    static const bool trace = std::getenv("ALJIBAXC_TRACE_BONES") != nullptr;
    static std::FILE *dumpf = [] { const char *e = std::getenv("ALJIBAXC_TRACE_BONES_FILE"); return e ? std::fopen(e, "w") : nullptr; }();
    for (unsigned k = 0; k < n; ++k) out[k] = in[k] & 0xFFFFFFu;
    if (mode == 0 && !trace && !dumpf) return;
    const unsigned v = kernel().vcount();
    if (dumpf) for (unsigned k = 0; k < n; ++k) std::fprintf(dumpf, "%u %d %u %06X\n", v, extra_list ? 1 : 0, index + k, out[k]);
    using Word = BoneWord;
    auto &words = g_bone_words;
    static unsigned n_real = 0, n_extra = 0, n_same = 0, n_done = 0, n_halved = 0, last_v = 0;
    if (trace && v / 120 != last_v / 120) {
        std::fprintf(stderr, "[bones] vblank %u: real matrices %u, extra %u (%u as the real frame drew them), %u extrapolated, %u halved\n",
                     v, n_real, n_extra, n_same, n_done, n_halved);
        n_real = n_extra = n_same = n_done = n_halved = 0;
    }
    last_v = v;
    if (n == 0u || index + n > 65536u) return;
    if (index + n > words.size()) words.resize(index + n);
    // Off with the knight's chain step (KNIGHT_CHAIN) unless set: see chain_step.
    static const bool learned_on = std::getenv("ALJIBAXC_FPS60_BONE_LEARNED") ? fix_on("ALJIBAXC_FPS60_BONE_LEARNED")
                                                                              : corrections_on() && !knight_chain_on();
    const bool learns = learned_on && n == 12u && fps60_bone_keyed();   // needs the same bone each frame
    static const bool at_centre = fix_on("ALJIBAXC_FPS60_BONE_PIVOT");
    const float *const centre = at_centre ? pivot : nullptr;
    if (!extra_list) {
        if (trace) ++n_real;
        if (learns) {                                    // the next real frame: how far off was the in-between?
            const auto it = g_bone_learned.find(index);
            if (it != g_bone_learned.end() && it->second.waiting && v > it->second.drawn_v && v - it->second.drawn_v <= 4u) {
                BoneLearned &l = it->second;
                float last[3], now[3], mid[3];
                bone_point([&](unsigned w) { return scythe_float(words[index + w].cur); }, centre, last);
                bone_point([&](unsigned w) { return scythe_float(out[w]); }, centre, now);
                for (unsigned k = 0; k < 3; ++k) mid[k] = 0.5f * (last[k] + now[k]);
                if (v - l.judged_v > 8u || bone_distance(last, now) > kBoneJump) l.wrong = 0;
                const float off = bone_distance(l.drawn, mid);
                l.wrong = off > 6.0f && bone_distance(l.on, mid) < 0.5f * off ? l.wrong + 1u : 0u;
                l.judged_v = v; l.waiting = false;
            }
        }
        for (unsigned k = 0; k < n; ++k) {
            Word &w = words[index + k];
            if (w.cur_v != v) { w.older = w.prev; w.older_v = w.prev_v; w.prev = w.cur; w.prev_v = w.cur_v; }
            w.cur = out[k]; w.cur_v = v; w.cur_frame = g_real_frame;
        }
        if (g_late_bones && n % 12u == 0u) late_bones(words, index, n, v, out, false);
        static const bool body_on = fix_on("ALJIBAXC_FPS60_BONE_BODY");
        if (body_on && pivot && n == 12u) {
            if (g_body_judged || g_body.size() >= 4096u) { g_body.clear(); g_body_judged = false; }
            const auto at = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
            BodyBone b{index, body, {}, false};
            float A[12]{}, B[12]{};
            bool timed = true;
            for (unsigned k = 0; k < 3; ++k) {
                float a = at(words[index + 9 + k].prev), c = at(words[index + 9 + k].cur);
                for (unsigned r = 0; r < 3; ++r) {
                    const Word &w = words[index + r * 3 + k];
                    A[r * 4 + k] = at(w.prev); B[r * 4 + k] = at(w.cur);
                    a += pivot[r] * at(w.prev); c += pivot[r] * at(w.cur);
                    timed = timed && v - w.prev_v <= 4u;
                }
                b.step[k] = c - a;
            }
            if (timed && std::fabs(b.step[0]) + std::fabs(b.step[1]) + std::fabs(b.step[2]) <= kBoneJump) {
                b.tumbles = turn_angle(A, B) > 120.0;
                g_body.push_back(b);
            }
        }
        return;
    }
    if (trace) ++n_extra;
    if (mode == 0 || (mode < 0 && !code_posed_drawn())) return;
    if (g_hold_all_bones) return;
    if (!g_hold_bones && g_late_bones && n % 12u == 0u && late_bones(words, index, n, v, out, true)) return;
    if (g_hold_bones) {
        ++g_held_bone_blocks;
        return;
    }   // a model held as the real frame drew it (hold_off_path_models)
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    const auto bits24 = [](float x) { std::uint32_t bits; std::memcpy(&bits, &x, 4); return (bits >> 8) & 0xFFFFFFu; };
    const auto near = [](unsigned a, unsigned b) { return a > b && a - b <= 4u; };
    if (!g_body_judged) judge_bodies();
    if (n == 12u && !g_body_shift.empty()) {
        if (const auto it = g_body_shift.find(index); it != g_body_shift.end() && v - words[index].cur_v <= 4u) {
            for (unsigned k = 0; k < 12u; ++k) out[k] = words[index + k].cur;
            for (unsigned k = 0; k < 3u; ++k) out[9 + k] = bits24(f(out[9 + k]) + it->second[k]);
            return;
        }
    }
    // The whole matrix is judged at once: deciding word by word mixed moved and
    // unmoved parts of one matrix (Dracula's second form shook, report_002).
    bool same = true, timed = true, timed3 = true;
    float step = 0.0f, step0 = 0.0f, ahead = 0.0f, dot = 0.0f;
    for (unsigned k = 0; k < n; ++k) {
        const Word &w = words[index + k];
        if (out[k] != w.cur) same = false;
        if (v - w.cur_v > 4u || !near(w.cur_v, w.prev_v)) timed = false;
        if (!near(w.prev_v, w.older_v)) timed3 = false;
        const float o = f(w.older), a = f(w.prev), b = f(w.cur), e = f(out[k]);
        if (!std::isfinite(o) || !std::isfinite(a) || !std::isfinite(b) || !std::isfinite(e)) return;
        step += std::fabs(b - a); step0 += std::fabs(a - o); ahead += std::fabs(e - b); dot += (e - b) * (b - a);
    }
    if (!timed || step == 0.0f) return;
    if (!same) ++g_bp_moved; else ++g_bp_same;
    if (learns) {
        BoneLearned &l = g_bone_learned[index];
        l.waiting = false;
        if (!same && timed3) {
            float older[3], prev[3], cur[3];
            bone_point([&](unsigned w) { return f(words[index + w].older); }, centre, older);
            bone_point([&](unsigned w) { return f(words[index + w].prev); }, centre, prev);
            bone_point([&](unsigned w) { return f(words[index + w].cur); }, centre, cur);
            bone_point([&](unsigned w) { return f(out[w]); }, centre, l.drawn);
            for (unsigned k = 0; k < 3; ++k) l.on[k] = cur[k] + 0.5f * (cur[k] - prev[k]);
            l.drawn_v = v; l.waiting = true;
            const float last = bone_distance(prev, cur), before = bone_distance(older, prev);
            if (l.wrong >= 2u && v - l.judged_v <= 8u && !g_after_cut_frame && last >= 2.0f && last <= kBoneJump &&
                before >= 0.5f * last && before <= 2.0f * last) {
                for (unsigned k = 0; k < 3; ++k) {
                    float t = l.on[k];                        // the centre there, the axes as drawn
                    if (centre)
                        for (unsigned r = 0; r < 3; ++r) t -= centre[r] * f(out[r * 3 + k]);
                    out[9 + k] = bits24(t);
                }
                ++g_bp_done;
                return;
            }
        }
    }
    // A bone matrix takes a vertex from the bind pose, so its vertices lie away from
    // its origin: the place words alone say little about where a turning limb or
    // piece is. Where it goes is judged and set at `pivot`, the centre of the vertices
    // it moves: the centre half a step on, the place following from how the matrix is
    // turned (with the place half a step on as a straight line, the red skeleton's
    // spinning pieces landed up to 20 units off and jumped, report_028).
    // ALJIBAXC_FPS60_BONE_PIVOT=0: the place words alone, as before.
    static const bool pivot_on = fix_on("ALJIBAXC_FPS60_BONE_PIVOT");
    const bool pivoted = pivot_on && pivot && n == 12u;
    // The place words that put the centre where the half step (`lin`, all 12 words
    // half a step on) has it, with the axes `turned`.
    const auto place_for = [&](const float *lin, const float *turned, std::uint32_t *to) {
        for (unsigned k = 0; k < 3; ++k) {
            float t = lin[9 + k];
            for (unsigned r = 0; r < 3; ++r) t += pivot[r] * (lin[r * 3 + k] - turned[r * 3 + k]);
            to[9 + k] = bits24(t);
        }
    };
    if (same) {
        // Drawn as the last real frame drew it: half a step on, unless the last
        // step was a jump (more than 3 times the one before: a cut, a new pose).
        if (trace) ++n_same;
        // Annette's dash (kBoneAccel, fps60_scenes.hpp): a speed-up is not a cut.
        const bool accel_ok = scenes::on(scenes::kBoneAccel, corrections_on());
        if (!timed3 || step > (accel_ok ? 6.0f * step0 + 30.0f : 3.0f * step0) + 1e-4f) return;
        // A place that jumped far between the real frames is another model's bone in this
        // slot, not motion (Stage 2 werewolf transformation, v3609: as the wolf model came
        // in, 21 slots went to other bones about 4400 units away, turned 76-180 degrees;
        // turned on, they were drawn as shards across the screen for a frame). Everything
        // else turned on in the werewolf session moved under 100 units and turned under
        // 66 degrees a real frame. Left as the extra list has it.
        // ALJIBAXC_FPS60_BONE_JUMP=0: not checked.
        static const bool jump_check = fix_on("ALJIBAXC_FPS60_BONE_JUMP");
        if (jump_check && n == 12u) {
            float moved = 0.0f;
            for (unsigned k = 9; k < 12; ++k) { const float d = f(words[index + k].cur) - f(words[index + k].prev); moved += d * d; }
            if (moved > kBoneJump * kBoneJump) { ++g_bp_misshapen; return; }
        }
        // The step before was a jump (a cut): the last step starts from the cut's
        // first view, which in cutscenes is off the shot's path (stage 0 session: the
        // cart, Richter and the horses went on backwards half a step, while the camera
        // held for that frame, the "pull"). Not carried on, as the camera.
        // Only in the frame where the camera itself holds (its first step after a
        // cut): judged per matrix (the step before much larger than the last), it
        // held single limbs that slowed down, for a frame (stage 0 session: Richter's
        // leg darted up, his arm and the cart jumped).
        static const bool after_cut_hold = fix_on("ALJIBAXC_FPS60_BONE_AFTER_CUT");
        if (after_cut_hold && g_after_cut_frame) { ++g_bp_cut; return; }
        std::uint32_t cand[12], real[12];
        for (unsigned k = 0; k < n; ++k) {
            const Word &w = words[index + k];
            const float a = f(w.prev), b = f(w.cur);
            cand[k] = bits24(b + 0.5f * (b - a)); real[k] = w.cur;
        }
        if (n == 12u && !bone_shape_kept(cand, real)) {
            // Turning (2026-12-08, report_001: the scythe Death throws spins about 31
            // degrees a real frame, in bones only tick 1 sets): put on in straight lines
            // it changed shape and was left, so it spun at 30 fps. When it turned
            // steadily (its last turn within half to twice the one before, give or take
            // 5 degrees: a horse's leg slowing to a stop at the end of its swing is
            // left), its axes are turned on by half its last turn and its place moves
            // on half a step. ALJIBAXC_FPS60_BONE_TURN=0: left, as before.
            static const bool turn_on = fix_on("ALJIBAXC_FPS60_BONE_TURN");
            if (!turn_on) { ++g_bp_misshapen; return; }
            float lin[12];
            for (unsigned k = 0; k < 12u; ++k) {
                const float a = f(words[index + k].prev), b = f(words[index + k].cur);
                lin[k] = b + 0.5f * (b - a);
            }
            float A[12], B[12], O[12], H[12];
            for (unsigned r = 0; r < 3; ++r)
                for (unsigned c = 0; c < 3; ++c) {
                    const Word &w = words[index + r * 3 + c];
                    A[r * 4 + c] = f(w.prev); B[r * 4 + c] = f(w.cur); O[r * 4 + c] = f(w.older); H[r * 4 + c] = B[r * 4 + c];
                }
            const double t0 = turn_angle(O, A), t1 = turn_angle(A, B);
            // A limb speeding up is not turning steadily: the knight's arms (Stage 3, report_004:
            // turns of 36 then 47 degrees after 19 and 22) turned on half a last turn folded into
            // the chest for a frame. Under 60 degrees a real frame the last turn may be at most
            // 1.5 times the one before (+5); faster spins (the scythe, Stage 2) keep the 2.0.
            // ALJIBAXC_FPS60_BONE_TURN_ACCEL=0: 2.0 for all, as before.
            static const bool accel_limit = fix_on("ALJIBAXC_FPS60_BONE_TURN_ACCEL");
            double up = (accel_limit && t1 < 60.0) ? 1.5 : 2.0;
            double slack = 5.0;
            if (accel_ok) { up = 3.5; slack = 60.0; }   // also a limb setting off from rest (1.4 then 55 degrees)
            if (!(t0 >= 0 && t1 > 0.5 && t1 <= up * t0 + slack && t1 >= 0.5 * t0 - 5.0)) { ++g_bp_misshapen; return; }
            // Over 170 degrees a real frame, where half_turn_on cannot tell the turn's way
            // and leaves the axes as they are (only the place went on: in the werewolf
            // transformation three other models' bones, 180 degrees off, moved half of a
            // 270-unit jump). Left as the extra list has it (ALJIBAXC_FPS60_BONE_JUMP).
            // Turns of 90-115 degrees that sped up steadily (Stage 2) are still turned on.
            // A tumbling body: which way and how far it goes on cannot be told either
            // (report_019: the ambushing ninja skeletons turned 130-155 degrees a real
            // frame in their leap, then the other way or not at all; turned on by half
            // of it their limbs flew apart for a frame). ALJIBAXC_FPS60_BONE_TUMBLE=0:
            // turned on up to 170 degrees, as before.
            static const bool tumble_on = fix_on("ALJIBAXC_FPS60_BONE_TUMBLE");
            if (jump_check && (t1 > 170.0 || (tumble_on && t1 > 120.0))) { ++g_bp_misshapen; return; }
            half_turn_on(A, B, H);
            for (unsigned r = 0; r < 3; ++r)
                for (unsigned c = 0; c < 3; ++c) cand[r * 3 + c] = bits24(H[r * 4 + c]);
            if (!bone_shape_kept(cand, real)) { ++g_bp_misshapen; return; }
            if (pivoted) {
                float turned[9];
                for (unsigned k = 0; k < 9; ++k) turned[k] = f(cand[k]);
                place_for(lin, turned, cand);
            }
            ++g_bp_turned;
            if (accel_ok && (t1 > 1.5 * t0 + 5.0)) scenes::acted(scenes::kBoneAccel, v);
            if (std::FILE *ftf = frame_trace())
                std::fprintf(ftf, "v%u bone %u turned on: last turn %.1f deg, the one before %.1f; place %.2f %.2f %.2f -> %.2f %.2f %.2f; times %u %u %u\n", v, index, t1, t0,
                             double(f(words[index + 9].prev)), double(f(words[index + 10].prev)), double(f(words[index + 11].prev)),
                             double(f(words[index + 9].cur)), double(f(words[index + 10].cur)), double(f(words[index + 11].cur)),
                             words[index].older_v, words[index].prev_v, words[index].cur_v);
        }
        for (unsigned k = 0; k < n; ++k) out[k] = cand[k];
        ++g_bp_done;
        if (trace) ++n_done;
        return;
    }
    // Moved by tick 2, but by much less than half the step between the real frames,
    // in the same direction, while it moved steadily (the step before within half to
    // twice this one): it moves unevenly over the two ticks (Death's scythe through
    // the trees: about a sixth of the step in tick 2, the rest in tick 1; the extra
    // frame drew it nearly where the real one had, then it leapt: a zigzag). Half a
    // step on from the real frame instead.
    // OFF by default since its test: it fired on Richter's legs as he landed on the
    // cart (slowing down looks the same) and bent his body; it did not fire on the
    // scythe. ALJIBAXC_FPS60_BONE_LAGGING=1: on.
    static const bool lagging_on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_BONE_LAGGING"); return e && std::string(e) == "1"; }();
    if (lagging_on && timed3 && ahead < 0.25f * step && dot >= 0.0f && step0 > 0.5f * step && step0 < 2.0f * step && step > 8.0f) {
        for (unsigned k = 0; k < n; ++k) {
            const Word &w = words[index + k];
            const float a = f(w.prev), b = f(w.cur);
            out[k] = bits24(b + 0.5f * (b - a));
        }
        ++g_bp_lagging;
        return;
    }
    // A full step ahead (the next real frame's pose, early): half way there.
    if (!halve_ahead || ahead < 0.8f * step || ahead > 1.25f * step || dot < 0.8f * ahead * step) return;
    {
        std::uint32_t cand[12], real[12];
        for (unsigned k = 0; k < n && k < 12u; ++k) {
            const float b = f(words[index + k].cur), e = f(out[k]);
            cand[k] = bits24(b + 0.5f * (e - b)); real[k] = words[index + k].cur;
        }
        if (n == 12u && !bone_shape_kept(cand, real)) { ++g_bp_misshapen; return; }
        for (unsigned k = 0; k < n && k < 12u; ++k) out[k] = cand[k];
    }
    ++g_bp_halved;
    if (trace) ++n_halved;
}
// A whole skeleton of the extra list at once (all the bone matrices uploaded before
// a draw; hle_av reads them ahead). The bone pass judged each matrix on its own: in
// cutscene animations the second tick moves some of a body's bones in some frames
// and not others (a repeating pattern: the bone log of the stage 0 session), so
// guessed and game-posed bones met in one body and a limb came apart for a frame
// (Richter's leg on the cart, his arm, the scythe in Death's hands). Now one choice
// for the whole body:
// - a bone jumped (a cut, a snap) or has no steady history: all as the extra list has them;
// - any bone that moved between the real frames was left by the second tick as the
//   real frame had it: the body is posed on whole frames: every bone half a step on
//   from its last two real frames (A(n) + (A(n) - A(n-1)) / 2);
// - otherwise the second tick posed it: kept (all of it a full step ahead: half way).
// Returns false when it cannot judge (then the matrices go one by one, as before).
// ALJIBAXC_FPS60_BONE_SKELETON=1: on (off by default, see below).
bool fps60_bone_skeleton(std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n) {
    // OFF by default since its test: bones of fast-turning limbs (the horses' legs at a
    // gallop) put half a step on as straight lines broke the bodies apart. =1: on.
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_FPS60_BONE_SKELETON"); return e && std::string(e) == "1"; }();
    static const int mode = [] { const char *e = std::getenv("ALJIBAXC_FPS60_BONE_EXTRAPOLATE"); return !e ? (corrections_on() ? 1 : 0) : std::string(e) == "1" ? 1 : std::string(e) == "2" ? -1 : 0; }();
    if (!on || mode == 0 || n == 0u || n % 12u != 0u || index + n > g_bone_words.size()) return false;
    const unsigned v = kernel().vcount();
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    const auto bits24 = [](float x) { std::uint32_t bits; std::memcpy(&bits, &x, 4); return (bits >> 8) & 0xFFFFFFu; };
    const auto near = [](unsigned a, unsigned b) { return a > b && a - b <= 4u; };
    for (unsigned k = 0; k < n; ++k) out[k] = in[k] & 0xFFFFFFu;
    bool any_left = false, all_ahead = true, any_moving = false;
    for (unsigned m = 0; m < n; m += 12u) {
        bool same = true, timed = true, timed3 = true;
        float step = 0, step0 = 0, ahead = 0, dot = 0;
        for (unsigned k = m; k < m + 12u; ++k) {
            const BoneWord &w = g_bone_words[index + k];
            if (out[k] != w.cur) same = false;
            if (v - w.cur_v > 4u || !near(w.cur_v, w.prev_v)) timed = false;
            if (!near(w.prev_v, w.older_v)) timed3 = false;
            const float o = f(w.older), a = f(w.prev), b = f(w.cur), e = f(out[k]);
            if (!std::isfinite(o) || !std::isfinite(a) || !std::isfinite(b) || !std::isfinite(e)) return false;
            step += std::fabs(b - a); step0 += std::fabs(a - o); ahead += std::fabs(e - b); dot += (e - b) * (b - a);
        }
        if (!timed) return false;                                  // new, or not drawn the frames before: one by one
        if (step == 0.0f) continue;                                // still: whatever the list has
        any_moving = true;
        if (!timed3 || step > 3.0f * step0 + 1e-4f) { ++g_bp_cut; return true; }   // a jump: the body as the list has it
        if (same) any_left = true;
        if (same || ahead < 0.8f * step || ahead > 1.25f * step || dot < 0.8f * ahead * step) all_ahead = false;
    }
    if (!any_moving) return true;
    if (g_after_cut_frame) { ++g_bp_cut; return true; }
    if (any_left) {                                                // posed on whole frames: all bones half a step on
        for (unsigned k = 0; k < n; ++k) {
            const BoneWord &w = g_bone_words[index + k];
            const float a = f(w.prev), b = f(w.cur);
            out[k] = bits24(b + 0.5f * (b - a));
        }
        g_bp_done += n / 12u;
        return true;
    }
    if (all_ahead) {                                               // the next real frame's pose, early: half way
        for (unsigned k = 0; k < n; ++k) {
            const float b = f(g_bone_words[index + k].cur), e = f(out[k]);
            out[k] = bits24(b + 0.5f * (e - b));
        }
        g_bp_halved += n / 12u;
        return true;
    }
    g_bp_moved += n / 12u;                                         // the second tick posed it: kept
    return true;
}
// A held extra frame (see hook_h1): the real frame stays on screen for both vblanks.
// A present shows the buffer that was on display before that vblank's flip, so
// a frame reaches the screen one present after its flip. Armed at H2 of frame n
// (state 1): the next flip shows extra n-1 (passed), the one after shows real n
// (passed), the third would show the buffer extra n was not drawn into (skipped:
// real n again, until the next flip, real n+1). A hold armed again at H2 of frame
// n+1 (a cut, then its first frame after) finds state 3 and becomes 4: skip, pass
// real n+1, skip. (Until 2026-12-10 only one flip was passed: the real frame of
// the cut was the one skipped, and the last picture of the old shot stayed up for
// five vblanks at every shot change, the new shot's first two frames never shown:
// report_048 b251-b253.) ALJIBAXC_FPS60_HOLD_EARLY=1: that earlier way.
bool fps60_skip_present(bool flipped) {
    static unsigned held = 0;
    static const bool early = [] { const char *e = std::getenv("ALJIBAXC_FPS60_HOLD_EARLY"); return e && std::string(e) == "1"; }();
    if (early) {
        switch (g_hold_state) {
        case 0: return false;
        case 1: if (flipped) g_hold_state = 2; return false;
        case 2: if (flipped) { g_hold_state = 3; held = 1; return true; } return false;
        case 4: if (flipped || ++held > 4u) { g_hold_state = 2; return false; } return true;
        default:
            if (flipped || ++held > 4u) { g_hold_state = 0; return false; }
            return true;
        }
    }
    // The flip that would show real n: passed, or (g_skip_real) left out too: state 7,
    // the old picture stays until the next flip, the buffer extra n was not drawn into.
    const auto real_n = [] {
        if (!g_skip_real) { g_hold_state = 3; return false; }
        g_skip_real = false; g_hold_state = 7; held = 1; return true;
    };
    switch (g_hold_state) {
    case 0: return false;
    case 1: if (flipped) g_hold_state = 2; return false;              // extra n-1 shown
    case 2: return flipped && real_n();                               // real n
    case 7: if (flipped) { g_hold_state = 5; held = 1; return true; } if (++held > 4u) { g_hold_state = 0; return false; } return true;
    case 8: if (flipped || ++held > 4u) { g_hold_state = 6; held = 1; } return true;   // 7, held again
    case 3: if (flipped) { g_hold_state = 5; held = 1; return true; } return false;
    case 4: if (flipped) { g_hold_state = 6; held = 1; return true; } return false;
    case 5: if (flipped || ++held > 4u) { g_hold_state = 0; return false; } return true;
    default:                                                           // 6: held, then as state 3
        return (flipped || ++held > 4u) ? real_n() : true;
    }
}
// Arming a hold at H2 (see fps60_skip_present).
void arm_hold_present() {
    static const bool early = [] { const char *e = std::getenv("ALJIBAXC_FPS60_HOLD_EARLY"); return e && std::string(e) == "1"; }();
    if (early) { g_hold_state = g_hold_state == 3 ? 4 : 1; return; }
    g_hold_state = g_hold_state == 3 ? 4 : g_hold_state == 7 ? 8 : g_hold_state == 0 ? 1 : g_hold_state;
}
bool fps60_take_extra_list(std::uint32_t start) {
    if (g_extra_list_pending == 0 || ((start ^ g_extra_list_pending) & 0x0FFFFFFFu) != 0) return false;
    g_extra_list_pending = 0;
    if (std::FILE *const ftf = frame_trace()) { std::fprintf(ftf, "v%u extra list %08X runs\n", kernel().vcount(), start); std::fflush(ftf); }
    return true;
}
void fps60_withheld_callback() { ++g_extra_callbacks_withheld; }
// ---- World and view matrices (the matrix pass) ---------------------------------
// Found by running the stage 0 intro in the test harness and saving every frame: the
// green disc Death throws at the cart (the scythe's spinning blur, 0955BCC0 /
// 095576C0) is an afterimage: the game draws it with the scythe's place one real
// frame back (its world matrix, which only tick 1 updates) and the view of one
// frame back (the list's third view matrix, the camera the last draw used). In
// the extra frame its world matrix was the real frame's (the disc stood still)
// and its view the real frame's current one (a full step on), while the camera,
// flying with it, was half a step on: the disc was drawn 100-180 pixels to one
// side every other frame (the zigzag). As the bone pass does for bone matrices,
// in the extra list a world or view matrix (12 words, matched by its place in the
// list: the index-th world or view upload) that
// - is the real frame's while it moves steadily is put half a step on,
// - is a full step on from the real frame's (the next one, early) is put half way.
// A step much larger than the one before (a jump, a cut) or the first frame after a
// cut: left as it is. A world matrix that turns fast is turned on by half its last
// turn when that is steady (MATRIX_TURN), and otherwise keeps its 3x3 part (put on
// in straight lines a spin would shrink); view matrices are judged whole (their
// translation depends on their turn). ALJIBAXC_FPS60_MATRICES=0: off.
// World matrices are judged by where they put the centre of the mesh they are used
// for (the GE walker reads it ahead in the extra list), not by their translation
// alone (2026-12-10, report_007, Stage 2 bull breaking the wall): the debris pieces'
// meshes sit thousands of units from their matrices' origin, so while they tumble the
// translation swings 1000-3000 units a real frame though the pieces move about 15; a
// fast-turning matrix kept its 3x3 part and had its translation put half a step on,
// throwing pieces hundreds of units off (some behind the camera: gone for a frame).
// Centred, the step is the piece's own, and a kept 3x3 part keeps the centre where
// the half step puts it. Where no centre is found, the origin stands in (as before).
// ALJIBAXC_FPS60_MATRIX_ORIGIN=1: translations alone, as before.
static bool matrix_origin_only() {
    static const bool v = [] { const char *e = std::getenv("ALJIBAXC_FPS60_MATRIX_ORIGIN"); return e && std::string(e) == "1"; }();
    return v;
}
bool fps60_matrix_wants_centre() {
    static const bool v = fix_on("ALJIBAXC_FPS60_MATRICES") && !matrix_origin_only();
    return v;
}
static std::vector<BoneWord> g_mat_words[2];        // 0 world, 1 view
static unsigned g_mp_on[2] = {}, g_mp_halved[2] = {};
std::string fps60_stopwatch_state() {
    char b[128];
    std::snprintf(b, sizeof b, "stopwatch %s circles %zu left %u camstep %.2f stage %u area %u", g_ring_on ? "on" : "OFF",
                  g_ring_places.size(), g_ring_left, double(g_cam_drawn_step[0]), scenes::g_stage, scenes::g_area);
    return b;
}

// The dying crows' feathers (report_015): each TaskExEfCrowWing holds six, positions at
// +0x40 + 0x10 n, drawn by a world matrix apiece that keeps its feather's depth exactly
// and sways round its x and y. The matrix pass matches matrices by their place in the
// list, which shifts as other things come and go, so a feather took another's history
// and was held for three real frames; its turns and drag also read as the jumps and
// stops that pass holds back. A feather's matrix has a history of its own, is not held,
// and turns half a step too. ALJIBAXC_FPS60_FEATHERS=0: by place in the list, as before.
static std::map<std::uint32_t, std::array<BoneWord, 12>> g_feather_words;
static std::uint32_t feather_of(const std::uint32_t *words, unsigned v) {
    static std::vector<std::pair<std::uint32_t, std::array<float, 3>>> feathers;
    static unsigned listed_v = ~0u;
    if (!g_mem) return 0;
    auto &m = *g_mem;
    if (listed_v != v) {
        listed_v = v;
        feathers.clear();
        unsigned remaining = 1024;
        for (auto t = m.load32(kBase + 0x2EE950u); remaining && t && m.contains(t, 0xA0u); t = m.load32(t + 4u), --remaining) {
            if (m.load32(t) != kBase + 0x2ED004u) continue;
            for (std::uint32_t at = t + 0x40u; at < t + 0xA0u; at += 0x10u)
                feathers.push_back({at, {std::bit_cast<float>(m.load32(at)), std::bit_cast<float>(m.load32(at + 4u)),
                                         std::bit_cast<float>(m.load32(at + 8u))}});
        }
    }
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    for (const auto &[id, at] : feathers) {
        std::uint32_t z;
        std::memcpy(&z, &at[2], 4);
        if ((z >> 8) == words[11] && std::fabs(f(words[9]) - at[0]) < 64.0f && std::fabs(f(words[10]) - at[1]) < 64.0f) return id;
    }
    return 0;
}

// GLYPHS: the red glyphs of a boss summoning, up to 150 quads with a world matrix apiece.
// Tick 2 does not move them, so the matrix pass must, but it knows them by their place in
// the list, which shifts as glyphs appear: one took another's history and was drawn on top
// of it (gone from the in-between) or past where it stops. A glyph is near where its last
// two real frames point (within 0.3 of a unit while they gather, 6 while they rush at the
// boss's place, up to 80 units a frame): each is followed by that and keeps a history of its
// own, as the feathers do. One seen only once has no direction yet, and the rush starts at
// 35 units a frame: it is taken to be the one drawn at the same place in the order, which
// mostly holds from frame to frame. ALJIBAXC_FPS60_GLYPHS=0: off.
static std::uint32_t g_world_texture;
void fps60_set_world_texture(std::uint32_t texture) { g_world_texture = texture; }
static std::uint32_t glyph_of(const std::uint32_t *words, bool extra_list) {
    constexpr std::uint32_t kGlyphTexture = 0x0953BAC0u;
    if (g_world_texture != kGlyphTexture || !scenes::on(scenes::kGlyphs, corrections_on())) return 0;
    struct Track { std::uint32_t id; std::array<float, 3> now, before; unsigned frame, drawn, order; bool two; };
    static std::vector<Track> tracks;
    static std::uint32_t next_id = 0x80000000u;            // apart from the feathers' (guest addresses)
    std::array<float, 3> at;
    for (unsigned k = 0; k < 3; ++k) { const std::uint32_t bits = words[9 + k] << 8; std::memcpy(&at[k], &bits, 4); }
    const auto distance = [](const std::array<float, 3> &a, const std::array<float, 3> &b) {
        return std::hypot(a[0] - b[0], a[1] - b[1], a[2] - b[2]);
    };
    if (extra_list) {                                      // where the real list just had it
        for (Track &t : tracks)
            if (t.frame == g_real_frame && t.drawn != g_real_frame && distance(t.now, at) < 0.05f) {
                t.drawn = g_real_frame;
                return t.id;
            }
        return 0;
    }
    std::erase_if(tracks, [](const Track &t) {
        if (g_real_frame - t.frame <= 1u) return false;
        g_feather_words.erase(t.id);
        return true;
    });
    static unsigned counted_frame = 0, drawn_so_far = 0;
    if (counted_frame != g_real_frame) { counted_frame = g_real_frame; drawn_so_far = 0; }
    const unsigned order = drawn_so_far++;
    Track *best = nullptr;
    float nearest = 0;
    const auto take = [&](Track &t, float d, float limit) {
        if (d < limit && (!best || d < nearest)) { best = &t; nearest = d; }
    };
    for (Track &t : tracks) {                              // where its own motion points
        if (g_real_frame - t.frame != 1u || !t.two) continue;
        std::array<float, 3> next;
        for (unsigned k = 0; k < 3; ++k) next[k] = 2.0f * t.now[k] - t.before[k];
        take(t, distance(next, at), 6.0f + 0.2f * distance(t.now, t.before));
    }
    if (!best)                                             // one just seen, close by
        for (Track &t : tracks)
            if (g_real_frame - t.frame == 1u && !t.two) take(t, distance(t.now, at), 20.0f);
    if (!best)                                             // the one drawn at this place before
        for (Track &t : tracks)
            if (g_real_frame - t.frame == 1u && t.order == order) take(t, distance(t.now, at), 120.0f);
    if (!best) {
        if (tracks.size() >= 512u) return 0;
        tracks.push_back({next_id++, at, at, g_real_frame, ~0u, order, false});
        return tracks.back().id;
    }
    best->before = best->now; best->now = at; best->frame = g_real_frame; best->order = order; best->two = true;
    scenes::acted(scenes::kGlyphs, kernel().vcount());
    return best->id;
}

void fps60_matrix_block(int kind, std::uint32_t index, const std::uint32_t *in, std::uint32_t *out, unsigned n, bool extra_list,
                        const float *centre) {
    static const bool on = fix_on("ALJIBAXC_FPS60_MATRICES");
    for (unsigned k = 0; k < n; ++k) out[k] = in[k] & 0xFFFFFFu;
    // A crow feather that feather_step put half way: the game drew it there, left as drawn.
    // (Its world matrix: no bone matrices of an earlier model's follow it.)
    if (extra_list && g_feathers_stepped && kind == 0 && n == 12u && feather_of(out, kernel().vcount() * 2u + 1u)) {
        g_hold_bones = false; g_late_bones = false; g_late_world = nullptr; g_late_hold = false;
        return;
    }
    if (kind == 0 && n == 12u) {   // a held model's world matrix: its bone matrices follow (hold_off_path_models)
        g_hold_bones = false;
        g_late_bones = false;
        const unsigned v = kernel().vcount();
        g_late_world = nullptr;
        g_late_hold = false;
        for (const auto &p : extra_list ? g_late_extra : g_late_real)
            if (g_frame_at_60 && out[9] == p.place[0] && out[10] == p.place[1] && out[11] == p.place[2]) { g_late_bones = true; g_late_world = &p; if (extra_list) { const auto pp = g_late_pop.find(p.root_actor); g_late_hold = pp != g_late_pop.end() && pp->second; } break; }
        if (g_late_world && g_late_world->child) {   // a piece on the soldier: its world matrix is late as well (the soldier's place is not)
            const LateActor &l = *g_late_world;
            const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
            const auto bits24 = [](float x) { std::uint32_t bits; std::memcpy(&bits, &x, 4); return (bits >> 8) & 0xFFFFFFu; };
            LateHist &h = g_late_hist[l.actor];
            if (g_late_hist.size() > 256u) g_late_hist.clear();
            float cur[12];
            for (unsigned k = 0; k < 12u; k++) cur[k] = f(out[k]);
            if (!extra_list) {
                if (h.cur_v != v) {
                    std::memcpy(h.prev, h.cur, sizeof h.prev); std::memcpy(h.rp_prev, h.rp_cur, sizeof h.rp_prev); h.prev_v = h.cur_v; h.cur_v = v;
                    std::memcpy(h.cur, cur, sizeof h.cur); std::memcpy(h.rp_cur, l.root, sizeof h.rp_cur);
                }
            }
            const bool steady = h.prev_v != 0u && h.cur_v > h.prev_v && h.cur_v - h.prev_v <= 4u && v >= h.cur_v && v - h.cur_v <= 4u;
            float d = 0;
            for (unsigned k = 0; k < 3u; k++) d += std::fabs(h.rp_cur[k] - h.rp_prev[k]);
            if (steady && d < 200.0f) {
                float M[12];
                float root_then[3];
                if (!extra_list || g_late_hold) { std::memcpy(M, h.prev, sizeof M); for (unsigned k = 0; k < 3u; k++) root_then[k] = h.rp_prev[k]; }
                else { mid_bone(h.prev, h.cur, M); for (unsigned k = 0; k < 3u; k++) root_then[k] = 0.5f * (h.rp_prev[k] + h.rp_cur[k]); }
                for (unsigned k = 0; k < 3u; k++) M[9 + k] += l.root[k] - root_then[k];
                for (unsigned k = 0; k < 12u; k++) out[k] = bits24(M[k]);
                if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u late piece %08X world: %s\n", v, l.actor, extra_list ? "middle" : "the real frame before");
            }
            return;
        }
        if (!extra_list) {
            if (g_real_world_v != v) { g_real_world.clear(); g_real_world_v = v; }
            if (g_real_world.size() < 4096) {
                std::pair<std::array<std::uint32_t, 3>, std::array<std::uint32_t, 9>> w;
                for (unsigned k = 0; k < 3; k++) w.first[k] = out[9 + k];
                for (unsigned k = 0; k < 9; k++) w.second[k] = out[k];
                g_real_world.push_back(w);
            }
        } else {
            std::size_t held = g_held_places.size();
            for (std::size_t j = 0; j < g_held_places.size(); j++)
                if (out[9] == g_held_places[j][0] && out[10] == g_held_places[j][1] && out[11] == g_held_places[j][2]) { held = j; break; }
            if (held < g_held_places.size()) {
                g_hold_bones = true;
                static const bool trace_world = std::getenv("ALJIBAXC_TRACE_WORLD") != nullptr;
                if (trace_world) {
                    std::fprintf(stderr, "[world] v%u GE matrix words:", v);
                    for (unsigned k = 0; k < 12; k++) { const std::uint32_t bits = out[k] << 8; float r; std::memcpy(&r, &bits, 4); std::fprintf(stderr, " %.4g", double(r)); }
                    std::fprintf(stderr, "\n");
                }
                if (held < g_held_blended.size() && g_held_blended[held]) {
                    if (std::FILE *const ftf = frame_trace()) std::fprintf(ftf, "v%u blended world @%u: as the extra frame has it\n", v, index);
                } else {
                // Drawn turned as the real frame drew it (the hand it hangs from turns a
                // long way in the crack), at the extra frame's place (it stays in his hand).
                const auto &rp = g_held_real_places[held];
                const std::array<std::uint32_t, 9> *rot = nullptr;
                unsigned found = 0;
                if (v - g_real_world_v <= 4u)
                    for (const auto &w : g_real_world)
                        if (w.first == rp) { if (!found) rot = &w.second; ++found; }
                const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
                float b4[16]{}, a4[16]{};
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) b4[r * 4 + c] = f(out[unsigned(r * 3 + c)]);
                if (found == 1) for (unsigned k = 0; k < 9; k++) out[k] = (*rot)[k];
                for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) a4[r * 4 + c] = f(out[unsigned(r * 3 + c)]);
                if (std::FILE *const ftf = frame_trace())
                    std::fprintf(ftf, "v%u held world @%u: %s, turned back %.1f deg\n", v, index,
                                 found == 1 ? "real frame's found by place" : found ? "several at the real place, left" : "not found at the real place, left",
                                 turn_angle(b4, a4));
                }
            }
        }
    }
    if (!on || n != 12u || index + n > 65536u || kind < 0 || kind > 1) return;
    const unsigned v = kernel().vcount();
    auto &words = g_mat_words[kind];
    if (index + n > words.size()) words.resize(index + n);
    static const bool feathers_on = fix_on("ALJIBAXC_FPS60_FEATHERS");
    std::uint32_t feather = feathers_on && kind == 0 ? feather_of(out, v * 2u + (extra_list ? 1u : 0u)) : 0u;
    if (!feather && kind == 0) feather = glyph_of(out, extra_list);   // a history of its own, too
    BoneWord *const hist = feather ? g_feather_words[feather].data() : words.data() + index;
    if (!extra_list) {
        for (unsigned k = 0; k < n; ++k) {
            BoneWord &w = hist[k];
            if (w.cur_v != v) { w.older = w.prev; w.older_v = w.prev_v; w.prev = w.cur; w.prev_v = w.cur_v; }
            w.cur = out[k]; w.cur_v = v; w.cur_frame = g_real_frame;
        }
        return;
    }
    const auto f = [](std::uint32_t x) { float r; const std::uint32_t b = x << 8; std::memcpy(&r, &b, 4); return r; };
    const auto bits24 = [](float x) { std::uint32_t bits; std::memcpy(&bits, &x, 4); return (bits >> 8) & 0xFFFFFFu; };
    const auto near = [](unsigned a, unsigned b) { return a > b && a - b <= 4u; };
    // A Stop Watch circle: drawn where place_stopwatch put it, nothing to add.
    if (kind == 0 && !g_ring_places.empty()) {
        const float x = f(out[9]), y = f(out[10]), z = f(out[11]);
        for (const auto &p : g_ring_places)
            if (std::fabs(p[0] - x) < 0.5f && std::fabs(p[1] - y) < 0.5f && std::fabs(p[2] - z) < 0.5f) { ++g_ring_left; return; }
    }
    bool same = true;
    float tstep = 0, tstep0 = 0, rstep = 0, tahead = 0, rahead = 0, dot = 0, s2 = 0, e2 = 0;
    for (unsigned k = 0; k < n; ++k) {
        const BoneWord &w = hist[k];
        if (v - w.cur_v > 4u || !near(w.cur_v, w.prev_v) || (!feather && !near(w.prev_v, w.older_v))) return;   // no steady history
        const float o = f(w.older), a = f(w.prev), b = f(w.cur), e = f(out[k]);
        if (!std::isfinite(o) || !std::isfinite(a) || !std::isfinite(b) || !std::isfinite(e)) return;
        if (out[k] != w.cur) same = false;
        if (k < 9u) { rstep += std::fabs(b - a); rahead += std::fabs(e - b); }
    }
    // A world matrix tick 2 moved in the last extra frame and leaves alone now has come to
    // rest: half a step on would put it past its stop (the Stage 2 bridge cinematic: the
    // chain and ball hung 14 and 22 px past where they land, for one picture).
    // ALJIBAXC_FPS60_TICK2_STOP=0: put on, as before.
    static const bool stop_hold = fix_on("ALJIBAXC_FPS60_TICK2_STOP");
    const bool rested = stop_hold && kind == 0 && !feather && same && near(v, hist[9].tick2_v);
    if (kind == 0 && !same) hist[9].tick2_v = v;
    // Where each matrix puts the mesh's centre (its translation when there is none):
    // older, previous and this real frame's, and the extra list's own.
    const bool centred = kind == 0 && centre != nullptr && !matrix_origin_only();
    float po[3], pa[3], pb[3], pe[3];
    {
        const auto place = [&](auto get, float p[3]) {
            for (unsigned j = 0; j < 3; ++j) {
                p[j] = get(9u + j);
                if (centred) p[j] += get(j) * centre[0] + get(3u + j) * centre[1] + get(6u + j) * centre[2];
            }
        };
        place([&](unsigned k) { return f(hist[k].older); }, po);
        place([&](unsigned k) { return f(hist[k].prev); }, pa);
        place([&](unsigned k) { return f(hist[k].cur); }, pb);
        place([&](unsigned k) { return f(out[k]); }, pe);
        if (!std::isfinite(po[0] + po[1] + po[2] + pa[0] + pa[1] + pa[2] + pb[0] + pb[1] + pb[2] + pe[0] + pe[1] + pe[2])) return;
    }
    for (unsigned j = 0; j < 3; ++j) {
        const float a = pa[j], b = pb[j], o = po[j], e = pe[j];
        tstep += std::fabs(b - a); tstep0 += std::fabs(a - o); tahead += std::fabs(e - b);
        dot += (e - b) * (b - a); s2 += (b - a) * (b - a); e2 += (e - b) * (e - b);
    }
    if (tstep < 0.01f && rstep < 1e-4f) return;                            // still
    if ((!feather && tstep > 3.0f * tstep0 + 1e-3f) || tstep > 4000.0f || g_after_cut_frame) return;   // a jump, a cut
    // Its last two steps must not go back and forth. A matrix is matched by its place
    // in the list, and in Stage 1 objects (lamps,
    // background pieces, enemies) change places in it: a place holding object A, then
    // B, then A again read as A moving to B and back, and the object was drawn half way
    // to the other one for a frame (user report: objects darting around the screen,
    // gone with ALJIBAXC_FPS60_MATRICES=0).
    // Only world matrices, and only a step straight back (cos < -0.5): a camera cut
    // just before is no reason (the stage 0 disc throw, two frames after a cut).
    if (kind == 0 && !feather && tstep >= 0.01f) {
        float d0 = 0, p2 = 0;
        for (unsigned j = 0; j < 3; ++j) {
            const float o = po[j], a = pa[j], b = pb[j];
            d0 += (b - a) * (a - o); p2 += (a - o) * (a - o);
        }
        if (d0 < -0.5f * std::sqrt(s2 * p2)) return;                     // back where it was
        // Nor a step much smaller than the one before: a place that held three objects
        // in turn (stage 1, a skeleton's sack: nothing at 0, then depth 745, then 0.5)
        // read as moving, and the sack was put half a step on, out of the picture.
        // Not just after a camera cut, where the step before spans the cut (the stage
        // 0 disc, thrown two frames after one, needs its half step).
        const bool near_cut = g_cut_v != 0u && v - g_cut_v <= 6u;
        if (!near_cut && tstep0 > 3.0f * tstep + 1e-3f) return;
        // Nor one that is slowing sharply: an eased motion (a door swinging open) that stops
        // at its end has no half step left to take, and drawn half a step on it overshot for
        // a frame (report_023 b141: the door's centre went 21 units past where it stopped).
        // Held at the real frame's place instead. ALJIBAXC_FPS60_DECEL_HOLD=0: not.
        static const bool decel_hold = fix_on("ALJIBAXC_FPS60_DECEL_HOLD");
        if (decel_hold && !near_cut && tstep < 0.75f * tstep0) return;
    }
    // A world matrix whose turn-and-size part changed by more than half its size in a
    // real frame, or whose size changed by over 25%, is another object in the same
    // place in the list (stage 1: places held the sky, a 180-degree-flipped piece and
    // others in turn; put half a step on, the sky moved down and the top of the
    // screen showed black for a frame; found replaying the user's recording).
    if (kind == 0) {
        float sp = 0, sc = 0;
        for (unsigned k = 0; k < 9; ++k) { sp += std::fabs(f(hist[k].prev)); sc += std::fabs(f(hist[k].cur)); }
        if (rstep > 0.5f * std::max(sp, sc) || sc > 1.25f * sp || sp > 1.25f * sc) return;
    }
    const unsigned from = (kind == 0 && !feather && rstep >= 0.15f) ? 9u : 0u;
    // ALJIBAXC_TRACE_MATRICES=v0:v1: each world/view matrix the pass moves in those vblanks
    // (list place, decision, translation before/now/drawn, steps).
    static const auto trace_range = [] {
        std::pair<unsigned, unsigned> r{1u, 0u};
        if (const char *e = std::getenv("ALJIBAXC_TRACE_MATRICES")) std::sscanf(e, "%u:%u", &r.first, &r.second);
        return r;
    }();
    const bool trace = v >= trace_range.first && v <= trace_range.second;
    const auto trace_out = [&](const char *what) {
        if (!trace) return;
        std::fprintf(stderr, "[mat] v%u %s %u %s: prev %.1f %.1f %.1f now %.1f %.1f %.1f drawn %.1f %.1f %.1f | tstep %.2f before %.2f rstep %.3f\n",
                     v, kind ? "view" : "world", index / 12u, what,
                     double(f(hist[9].prev)), double(f(hist[10].prev)), double(f(hist[11].prev)),
                     double(f(hist[9].cur)), double(f(hist[10].cur)), double(f(hist[11].cur)),
                     double(f(out[9])), double(f(out[10])), double(f(out[11])), double(tstep), double(tstep0), double(rstep));
    };
    // The raft ride (RIDE_CAM, reports 008 and 010 and the trace of the ride): the 3D views
    // are built from an orbit the game turns in tick 2 only (the extra frame's turn is
    // already the next real frame's) and from an eye that tick 2 half moves, so the extra
    // frame's views were 8 to 18 px off the middle of the real frames, in every layer.
    // The real frames' own steady motion carried half a step on is within 1 px of it:
    // the 3x3 part and the eye (where the view puts the camera) each go half their last
    // real step on, and the translation is rebuilt from them. Not across a jump.
    if (kind == 1 && n == 12u && scenes::on(scenes::kRideCam, corrections_on())) {
        float Mc[9], Mp[9], tc[3], tp[3], ec[3], ep[3];
        for (unsigned k = 0; k < 9u; ++k) { Mc[k] = f(hist[k].cur); Mp[k] = f(hist[k].prev); }
        for (unsigned j = 0; j < 3u; ++j) { tc[j] = f(hist[9 + j].cur); tp[j] = f(hist[9 + j].prev); }
        for (unsigned r = 0; r < 3u; ++r) {
            ec[r] = -(Mc[3 * r] * tc[0] + Mc[3 * r + 1] * tc[1] + Mc[3 * r + 2] * tc[2]);
            ep[r] = -(Mp[3 * r] * tp[0] + Mp[3 * r + 1] * tp[1] + Mp[3 * r + 2] * tp[2]);
        }
        float eye_step = 0;
        for (unsigned r = 0; r < 3u; ++r) eye_step += (ec[r] - ep[r]) * (ec[r] - ep[r]);
        eye_step = std::sqrt(eye_step);
        if (rstep < 0.2f && eye_step < 400.0f && std::isfinite(eye_step)) {
            float Mn[9], en[3];
            for (unsigned k = 0; k < 9u; ++k) { Mn[k] = Mc[k] + 0.5f * (Mc[k] - Mp[k]); out[k] = bits24(Mn[k]); }
            for (unsigned r = 0; r < 3u; ++r) en[r] = ec[r] + 0.5f * (ec[r] - ep[r]);
            for (unsigned c = 0; c < 3u; ++c) out[9 + c] = bits24(-(en[0] * Mn[c] + en[1] * Mn[3 + c] + en[2] * Mn[6 + c]));
            ++g_mp_on[kind];
            scenes::acted(scenes::kRideCam, v);
            return;
        }
    }
    if (same && kind == 1) {
        // The view that follows the camera, moving as the camera did in its last real step,
        // is made by the game from the camera vectors the extra frame placed (half way to
        // where the game puts the camera next, a stop included): left as it is.
        static const bool cam_view = fix_on("ALJIBAXC_FPS60_CAMERA_VIEW");
        if (cam_view)
            for (const float cs : g_cam_pred_step)
                if (cs >= 0.0f && std::fabs(tstep - cs) <= 0.02f * cs + 0.05f) { trace_out("left (camera predicted)"); return; }
    }
    if (rested) { trace_out("left (tick 2 no longer moves it)"); return; }
    if (same) {
        // An actor the game moves in both ticks, at its tick-2 place (see PosHistory):
        // where tick 2 left it is the in-between place, not a step missed.
        if (kind == 0)
            for (const auto &p : g_tick2_places)
                if (out[9] == p[0] && out[10] == p[1] && out[11] == p[2]) { trace_out("left (moved by tick 2)"); return; }
        // A fast turn that goes on steadily is turned on by half the last one
        // (report_038: the glyph behind Shaft, whose position words never change,
        // was left at the real frame's angle and moved by its middle's travel
        // instead, so it bobbed 4 px on every other picture). Where the position
        // words did not change the game turns it about its origin, and they stay;
        // otherwise the middle, where known, goes half its step on. Not a turn
        // that has just ended square to the axes: that is a thing arriving (bridge
        // recording: turned to exactly 90 degrees and stopped, and half a step on
        // put it 30 px past for a frame). ALJIBAXC_FPS60_MATRIX_TURN=0: the 3x3
        // part kept, as below.
        const bool turn_on = scenes::on(scenes::kMatrixTurn, corrections_on());
        if (from == 9u && turn_on) {
            float A[12]{}, B[12]{}, O[12]{}, H[12]{};
            for (unsigned r = 0; r < 3; ++r)
                for (unsigned c = 0; c < 3; ++c) {
                    const BoneWord &w = hist[r * 3 + c];
                    O[r * 4 + c] = f(w.older); A[r * 4 + c] = f(w.prev); B[r * 4 + c] = f(w.cur); H[r * 4 + c] = B[r * 4 + c];
                }
            const double t0 = turn_angle(O, A), t1 = turn_angle(A, B);
            bool about_origin = true;
            for (unsigned k = 9; k < 12u; ++k)
                about_origin &= hist[k].older == hist[k].cur && hist[k].prev == hist[k].cur;
            bool square = true;                              // every axis of B along a world axis
            for (unsigned r = 0; r < 3; ++r) {
                const float len = std::sqrt(B[r * 4] * B[r * 4] + B[r * 4 + 1] * B[r * 4 + 1] + B[r * 4 + 2] * B[r * 4 + 2]);
                for (unsigned c = 0; c < 3; ++c) {
                    const float part = std::fabs(B[r * 4 + c]);
                    square &= part <= 0.002f * len || part >= 0.998f * len;
                }
            }
            if (!square && t0 >= 0 && t1 > 0.5 && t1 <= 120.0 && t1 <= 2.0 * t0 + 5.0 && t1 >= 0.5 * t0 - 5.0 && (about_origin || centred)) {
                half_turn_on(A, B, H);
                for (unsigned r = 0; r < 3; ++r)
                    for (unsigned c = 0; c < 3; ++c) out[r * 3 + c] = bits24(H[r * 4 + c]);
                for (unsigned j = 0; j < 3; ++j) {
                    float t = f(hist[9 + j].cur);
                    if (!about_origin) {
                        t = pb[j] + 0.5f * (pb[j] - pa[j]);
                        for (unsigned r = 0; r < 3; ++r) t -= H[r * 4 + j] * centre[r];
                    }
                    out[9 + j] = bits24(t);
                }
                scenes::acted(scenes::kMatrixTurn, v);
                ++g_mp_on[kind];
                trace_out(about_origin ? "turned on about its origin" : "turned on about its middle");
                return;
            }
        }
        for (unsigned k = from; k < n; ++k) {
            const BoneWord &w = hist[k];
            const float a = f(w.prev), b = f(w.cur);
            // 3x3 part kept: the translation takes the centre's step (the same as its
            // own step when there is no centre).
            out[k] = bits24(from == 9u ? b + 0.5f * (pb[k - 9u] - pa[k - 9u]) : b + 0.5f * (b - a));
        }
        ++g_mp_on[kind];
        trace_out(centred ? "half a step on (centre)" : "half a step on");
        return;
    }
    // A full step on: within 20% of the last step, the same way.
    if (tstep < 0.01f || tahead < 0.8f * tstep || tahead > 1.25f * tstep || dot < 0.8f * std::sqrt(s2 * e2)) return;
    if (kind == 1 && (rahead < 0.6f * rstep || rahead > 1.6f * rstep + 1e-3f)) return;
    for (unsigned k = from; k < n; ++k) {
        const float b = f(hist[k].cur), e = f(out[k]);
        // 3x3 part kept (the extra list's): the centre half way back to the real
        // frame's (the same as the translations' half way when there is no centre).
        out[k] = bits24(from == 9u ? e + 0.5f * (pb[k - 9u] - pe[k - 9u]) : b + 0.5f * (e - b));
    }
    ++g_mp_halved[kind];
    trace_out(centred ? "halved (centre)" : "halved");
}
void fps60_extra_list_done() {
    if (g_mem && !g_shared_saved.empty()) restore_shared(*g_mem);
    if (std::FILE *const ftf = frame_trace()) {
        std::fprintf(ftf, "v%u extra list ran; bone matrices that moved: %u drawn as the real frame (%u put half a step on, %u of them turned; %u held after a cut), %u moved by the extra frame (%u a full step ahead, halved; %u lagging, put half a step on; %u left, as put on they changed shape); world matrices %u put half a step on, %u halved; view matrices %u put half a step on, %u halved\n",
                     kernel().vcount(), g_bp_same, g_bp_done, g_bp_turned, g_bp_cut, g_bp_moved, g_bp_halved, g_bp_lagging, g_bp_misshapen, g_mp_on[0], g_mp_halved[0], g_mp_on[1], g_mp_halved[1]);
        std::fflush(ftf);
    }
    g_bp_same = g_bp_done = g_bp_halved = g_bp_cut = g_bp_moved = g_bp_lagging = g_bp_misshapen = g_bp_turned = 0;
    g_mp_on[0] = g_mp_on[1] = g_mp_halved[0] = g_mp_halved[1] = 0;
}
bool fps60_is_extra_list_call(std::uint32_t target) {
    if (g_extra_call_pending == 0 || ((target ^ g_extra_call_pending) & 0x0FFFFFFFu) != 0) return false;
    g_extra_call_pending = 0;
    return true;
}
void fps60_note_extra_hle(const std::string &name) {
    if (!g_phase_b || g_extra_hle.size() > 200) return;
    const Thread *t = kernel().current();
    ++g_extra_hle[name + (t ? " [" + t->name + "]" : std::string())];
}
void fps60_report() {
    if (g_lock_broken_frames) std::fprintf(stderr, "[fps60] extra frames whose draw blocked (RAM not restored): %u\n", g_lock_broken_frames);
    if (g_extra_callbacks_withheld) std::fprintf(stderr, "[fps60] extra lists' GE callbacks withheld: %u\n", g_extra_callbacks_withheld);
    if (judder_on() && !g_judder.empty()) judder_print(true);
}

bool install_fps60(psprecomp::Runtime &rt) {
    g_mem = &rt.memory();
    g_orig_h1 = rt.lookup_function(kH1);
    g_orig_h2 = rt.lookup_function(kH2);
    if (!g_orig_h1 || !g_orig_h2) {
        std::fprintf(stderr, "[fps60] needs AOT code generated with the game_frame hooks; 30 fps only\n");
        return false;
    }
    rt.register_function(kTrampH1, [](psprecomp::Runtime &r, AllegrexContext &c) { c.pc = kH1; g_orig_h1(r, c); }, "fps60_continue_h1");
    rt.register_function(kTrampH2, [](psprecomp::Runtime &r, AllegrexContext &c) { c.pc = kH2; g_orig_h2(r, c); }, "fps60_continue_h2");
    rt.register_function(kH1, &hook_h1, "fps60_h1");
    kernel().set_exclusive_broken_hook([](const char *thread) { g_lock_broken_by = thread ? thread : "?"; });
    rt.register_function(kH2, &hook_h2, "fps60_h2");
    g_scythe = {};
    // Actors' in-between poses: the tick-2 animation skip in func_00039360.
    g_orig_actor_tick2 = rt.lookup_function(kActorTick2);
    if (g_orig_actor_tick2) rt.register_function(kActorTick2, &hook_actor_tick2, "fps60_actor_tick2");
    static const bool blink_on = fix_on("ALJIBAXC_FPS60_BLINK");
    g_orig_draw_effect = blink_on ? rt.lookup_function(kDrawEffect) : nullptr;
    if (g_orig_draw_effect) rt.register_function(kDrawEffect, &hook_draw_effect, "fps60_draw_effect");
    g_orig_actor_noanim = rt.lookup_function(kActorNoAnim);
    if (g_orig_actor_noanim) rt.register_function(kActorNoAnim, &hook_actor_noanim, "fps60_actor_noanim");
    std::fprintf(stderr, "[fps60] actors' in-between poses: %s\n", g_orig_actor_tick2 ? "on (needs AOT code generated with hook 0x0883D478)" : "unavailable");
    if (!corrections_on()) std::fprintf(stderr, "[fps60] corrections off (ALJIBAXC_FPS60_CORRECTIONS=0): the extra frame is the game's draw after tick 2 as it is\n");
    std::fprintf(stderr, "[fps60] hooks installed; framerate %d (F10 or RECOMP SETTINGS switches 30/60)\n", settings().framerate);
    return true;
}
bool fps60_extra_frames_active() { return g_frame_at_60; }
bool fps60_auto_shedding() { return g_auto.shed; }
}  // namespace aljibaxc
