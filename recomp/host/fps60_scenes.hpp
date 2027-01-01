// SPDX-License-Identifier: GPL-2.0-or-later
// 60 fps, layer 3: corrections made for one scene, on only there (the layers are
// listed at the top of fps60.cpp). A new correction starts here; it moves to the
// shared layers once a second scene needs it and a full replay check agrees.
//
// The stage and area are the game's own numbers (debug_warp.cpp; the log and an
// F12 report's before.txt give them). ALJIBAXC_FPS60_SCOPES=0 runs every scene
// correction everywhere (to compare); a correction's own switch, when set, wins
// (=1 on everywhere, =0 off).
#pragma once
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>

namespace aljibaxc::fps60_scenes {

enum Fix { kMatrixTurn, kTrailParked, kBallCore, kShaftOrbs, kKeepNewModel, kBackdrop, kGlyphs, kLastAge, kShotHold, kRideCam, kNodeFlags, kOwnerFar, kBoneAccel, kNotesCrash, kPhoenixExit, kTurtleShell, kPhoenixLift, kDragonPath, kJumpSplash, kFreezeHold, kPlayerMirror, kSnakeStop, kWhirlBones, kHitBurst, kHealthBars, kPhoenixFireballs, kPhoenixRelease, kTitleClock, kEffectFade, kEaseEnd, kFixes };
inline constexpr const char *kNames[kFixes] = {"MATRIX_TURN", "TRAIL_PARKED", "BALL_CORE", "SHAFT_ORBS", "KEEP_NEW_MODEL", "BACKDROP", "GLYPHS", "LAST_AGE", "SHOT_HOLD", "RIDE_CAM", "NODE_FLAGS", "OWNER_FAR", "BONE_ACCEL", "NOTES_CRASH", "PHOENIX_EXIT", "TURTLE_SHELL", "PHOENIX_LIFT", "DRAGON_PATH", "JUMP_SPLASH", "FREEZE_HOLD", "PLAYER_MIRROR", "SNAKE_STOP", "WHIRL_BONES", "HIT_BURST", "HEALTH_BARS", "PHOENIX_FIREBALLS", "PHOENIX_RELEASE", "TITLE_CLOCK", "EFFECT_FADE", "EASE_END"};

// One row for each place a correction runs in.
struct Scene { Fix fix; std::uint32_t stage, area; };
inline constexpr std::uint32_t kAnyArea = ~0u;           // every area of the stage
inline constexpr std::uint32_t kAnyStage = ~0u;          // every stage (with kAnyArea)

inline constexpr Scene kScenes[] = {
    // A matrix turned on by half its steady turn (the glyph behind Shaft,
    // report_038; also 30 px of smoothing in the werewolf's area). Not in stage 2
    // area 9, where it put the bridge past its stop.
    {kMatrixTurn, 10u, 89u},
    {kMatrixTurn, 2u, 16u},
    // What Shaft's fireball leaves behind (report_036). Elsewhere it moved
    // particles that had not been left behind (stage 8 area 71).
    {kTrailParked, 10u, 89u},
    // Shaft's fireball: its layers are known by lying together, so that one stray quad
    // of the same texture no longer makes a trail of the whole ball (held at 30 fps).
    {kBallCore, 10u, 89u},
    // Shaft's two green orbs (report_023, report_032): placed from their own real path.
    {kShaftOrbs, 10u, 89u},
    // The big knight's sword breaking (report_027): the breaking blade is a new model, and
    // leaving it out of the in-between left no sword for that picture. Seen right by the
    // user with the rule off. The knight is met throughout Stage 7 (game stage 11).
    {kKeepNewModel, 11u, kAnyArea},
    // The Stage 7 bridge's moon and the mask that shapes it (report_034): placed on screen.
    {kBackdrop, 11u, kAnyArea},
    // The red glyphs that summon the Stage 4' boss (game stage 5 area 47): followed one by one.
    {kGlyphs, 5u, 47u},
    // The splash under Stage 3's alternate-route stream (area 25): particles on their last frame.
    {kLastAge, 3u, 25u},
    // Iris's cutscene (report_007): the first picture of a new shot still has the old
    // shot's lighting on them, so the old shot stays for that picture too.
    {kShotHold, 7u, 65u},
    // The raft ride (reports 008 and 010): the game's own next camera, run once, is
    // capped at about 25 units a step where the camera really moves 30 to 60, so the
    // extra frame sat 0.65 of the way and the scenery went short, long, short, long.
    // The last real step carried on is within 1 unit of the next one there.
    {kRideCam, 7u, 66u},
    {kRideCam, 7u, 68u},
    // Ghost Shaft at the Stage 7 fight's start (reports 030 and 031): re-evaluating his
    // motion sets a flag on a part (node +0x18, 0x20000000) that the game clears, and the
    // robe's back showed through. The flag is kept as the real frame has it.
    {kNodeFlags, 11u, kAnyArea},
    // Richter's Item Crash without a subweapon (report_036): the flame's particle groups hang
    // from the whip, far from their origin; taken as having no owner they moved half a step on
    // while the groups next to them stayed, and the flame came apart in every other picture.
    {kOwnerFar, 11u, kAnyArea},
    {kOwnerFar, 10u, 89u},
    // Annette's boss fight (Stage 7 area 99, the user's report_007, b169-b174): as she speeds up into
    // a dash, her limbs speed up at different moments, and the bone rules that read a sudden
    // acceleration as a cut (a step over 3 times the one before) or as a limb that is not turning
    // steadily (a turn over 1.5 times the one before) left some of them as the real frame drew them
    // while the rest moved half a step: half her body stood still for a picture. Here those two
    // rules allow a speed-up of 6 times plus 30 units (turns: 3.5 times plus 60 degrees, for a limb
    // setting off from rest); the jump check that guards a teleport stays.
    {kBoneAccel, 11u, 99u},
    // Maria's Musical Notes Item Crash (report_024, area 67): the notes are kept in place on the
    // screen from the camera of the real frame (place_item_notes).
    // Also seen in Stage 1 (report_029, area 3). Every stage: known by the weapon's own code.
    {kNotesCrash, kAnyStage, kAnyArea},
    // Maria's Cardinal Item Crash (report_020, area 65): the Phoenix's flight in and out runs on a
    // timer that only tick 1 counts (phoenix_actor). Every stage, as the notes.
    {kPhoenixExit, kAnyStage, kAnyArea},
    // The same crash (report_020 b184): Maria in the picture where the Phoenix takes hold of her.
    {kPhoenixLift, kAnyStage, kAnyArea},
    // Maria's Turtle, thrown and as an Item Crash (report_027, report_028, area 3): the shell's
    // pieces drawn where tick 2 left them (turtle_shells). Every stage, as the notes.
    {kTurtleShell, kAnyStage, kAnyArea},
    // Maria's Dragon, thrown (stage 5 area 44): its half step also goes to the base place its
    // re-animation copies the place from (dragon_actor). Every stage, as the notes.
    {kDragonPath, kAnyStage, kAnyArea},
    // The splash of Maria's double jump (stage 12 area 101): each of its particle groups steps in
    // one tick only, some in tick 1 and some in tick 2. Every stage, as the notes.
    {kJumpSplash, kAnyStage, kAnyArea},
    // The game stops the world (Start, the boss orb, a collectible): the picture before the stop
    // carried everything half a step past it (world_stopped). Every stage: known by the game's timer.
    {kFreezeHold, kAnyStage, kAnyArea},
    // The Dracula cinematic (report_037, area 101): Maria drawn mirrored, off the screen, in every
    // extra frame (keep_player_mirror).
    {kPlayerMirror, 12u, kAnyArea},
    // The skeleton snake's lunge (report_041, stage 5 area 44): its body half a step past the end
    // (snake_stopped). Every stage: known by the enemy's own code.
    {kSnakeStop, kAnyStage, kAnyArea},
    // The giant skeleton's whirlwind of bones (report_040, area 17): bones flying 200-470 units a
    // picture were held by the checks meant for cuts, and its core shook (whirl_bones;
    // differs_fwd and finish's jump guard).
    {kWhirlBones, 2u, kAnyArea},
    // The burst where Richter's whip hits (report_047, stage 2 area 9): particles on their last age,
    // as LAST_AGE. Every stage: the player's own weapon, known by the particles' types.
    {kHitBurst, kAnyStage, kAnyArea},
    // The fill of the player's and the boss's health bars, which the game moves in tick 2 only
    // (health_bars_half). Every stage: known by the values the game draws them from.
    {kHealthBars, kAnyStage, kAnyArea},
    // Maria's Cardinal Item Crash on the raft (area 66; DXC decomp FPS22, change 11): the ten
    // fireballs are laid around the middle of the view in both ticks, the camera moves in tick 1
    // only (place_phoenix_fireballs). Every stage, as the notes: known by the weapon's own state.
    {kPhoenixFireballs, kAnyStage, kAnyArea},
    // The same crash (DXC decomp FPS22, change 12): Maria jumped 10 px in the picture where the
    // Phoenix lets her go (phoenix_release). Every stage, as the notes.
    {kPhoenixRelease, kAnyStage, kAnyArea},
    // The stage title's own draw clock (title_clock; DXC decomp change 3): first seen at the start
    // of Stage 1 (game stage 1, every area).
    {kTitleClock, 1u, kAnyArea},
    // Effect fades half way in the extra frame (effect_fade): the bursts of the boss gauge's shatter
    // (report_084, game stage 1 area 7).
    {kEffectFade, 1u, 7u},
    // 2D motions easing to a stop not carried past it (smooth_2d): the pause's score box flip
    // (report_086, game stage 1 area 7).
    {kEaseEnd, 1u, 7u},
};

inline std::uint32_t g_stage = ~0u, g_area = ~0u;        // as of the extra frame being built

inline bool here(Fix f) {
    for (const Scene &s : kScenes)
        if (s.fix == f && (s.stage == g_stage || s.stage == kAnyStage) && (s.area == g_area || s.area == kAnyArea)) return true;
    return false;
}

inline bool on(Fix f, bool corrections) {
    static const std::array<int, kFixes> set = [] {
        std::array<int, kFixes> r{};
        for (int i = 0; i < kFixes; ++i) {
            char name[48];
            std::snprintf(name, sizeof name, "ALJIBAXC_FPS60_%s", kNames[i]);
            const char *e = std::getenv(name);
            r[std::size_t(i)] = e ? (std::strcmp(e, "0") != 0 ? 1 : 0) : -1;
        }
        return r;
    }();
    static const bool everywhere = [] { const char *e = std::getenv("ALJIBAXC_FPS60_SCOPES"); return e && std::strcmp(e, "0") == 0; }();
    if (set[std::size_t(f)] >= 0) return set[std::size_t(f)] != 0;
    return corrections && (everywhere || here(f));
}

// Called once for each extra frame.
inline void at(std::uint32_t stage, std::uint32_t area, unsigned vblank) {
    if (stage == g_stage && area == g_area) return;
    g_stage = stage;
    g_area = area;
    std::fprintf(stderr, "[scene] v%u stage %u area %u\n", vblank, stage, area);
}

// A scene correction changed something: said once for each stage and area.
inline void acted(Fix f, unsigned vblank) {
    static std::set<std::uint64_t> said;
    if (said.insert(std::uint64_t(f) << 48 | std::uint64_t(g_stage) << 24 | g_area).second)
        std::fprintf(stderr, "[scene] v%u %s first acted: stage %u area %u\n", vblank, kNames[f], g_stage, g_area);
}

}  // namespace aljibaxc::fps60_scenes
