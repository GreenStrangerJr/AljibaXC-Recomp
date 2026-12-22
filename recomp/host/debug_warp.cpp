// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, part 3: going straight to a stage and area, through the game's own
// area change (no save states). Found with the Claude-side harness (docs/RESEARCH.md,
// "Stages, areas and the checkpoint").
//
// TaskGame (virtual table 0x2EC5BC; state at +0x30, 0x1B while playing) changes area
// when something asks for one with func_00060C7C(entrance x, entrance y, area), the
// way doors and stage ends do: 0x3F6DCC, 0x3F6DD0 and 0x2C1208 (-1: none). State 0x1B
// sees the request and goes to 0x29, which after 5 ticks takes the new area into
// g_area (0x2EE47C) and goes on to 0x17 (same resources: the area group table
// 0x2C06E0 gives the same group) or to 0x09 (loads the group's resources first).
// State 0x17 sets g_stage (0x2EE484) from the area (table 0x2C0910) and, at a
// checkpoint area, writes the checkpoint and progress flags into the save.
//
// Within a stage that is all a warp needs. Between stages whose areas share a group
// (stages 1, 4 and 5 are all group 1) state 0x29 would pick 0x17 and the new stage's
// resources would never load (the game crashed on the first model it drew), so for
// another stage the warp does what 0x29 does at its end, but on to 0x09: on its
// fourth tick (it decides on the fifth) the area, no request left, state 0x09 with
// its counters at 0. Going to 0x09 straight from 0x1B crashed the same way: the area's
// objects have to see 0x29 first. The game's own path to 0x09
// (continuing after a game over, 0x54180) is the same.
//
// The save: state 0x17 marks the stage reached (save record +0x11 + stage, which
// Stage Select shows) and sets other progress flags. With "keep save progress" the
// save block (0x37011C, 0x20AD0 bytes) is put back as it was before the warp once
// the new area is playing, except the file's checkpoint (record +0x1C4..+0x1E3),
// which has to match where the player now is (dying in stage 4 goes back to it).
#include "debug_warp.hpp"
#include "input_replay.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include <cstdio>
#include <mutex>
#include <vector>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kBase = 0x08804000;
constexpr BootAddr kTaskManager = kBase + 0x2EE950;
constexpr BootAddr kTaskGameVtable = kBase + 0x2EC5BC;
constexpr BootAddr kSession = kBase + 0x2EE470;       // g_game_session: 0 the normal game
constexpr BootAddr kGameMode = kBase + 0x2EE46C;      // 2 while playing
constexpr BootAddr kStage = kBase + 0x2EE484;
constexpr BootAddr kArea = kBase + 0x2EE47C;
constexpr BootAddr kEntranceX = kBase + 0x3F6DCC, kEntranceY = kBase + 0x3F6DD0, kNextArea = kBase + 0x2C1208;
constexpr BootAddr kStageFirstArea = kBase + 0x2C0768;   // u8 per stage
constexpr BootAddr kAreaStage = kBase + 0x2C0910;        // u8 per area
constexpr BootAddr kSaveBlock = kBase + 0x37011C;
constexpr std::uint32_t kSaveBlockSize = 0x20AD0;
constexpr BootAddr kFileIndex = kBase + 0x3701AC;        // the file in use; records from here, 0x1FC each
constexpr std::uint32_t kRecordSize = 0x1FC, kCheckpointFrom = 0x1C4, kCheckpointTo = 0x1E4;
// The sub-weapon the player holds: the game's byte (subweapon_get / _set, 0x50D24 /
// 0x50E18), which a new area copies to the player, and the player's own copy at
// +0x405 (the pickup, 0x89478, writes both). Player: the task of class
// TaskPlayer00 (Richter) or TaskPlayer01 (Maria). Both use the same two bytes, each
// with codes of their own (Maria's read from her pickups, TaskObject +0xA4, in
// report_020: 1 the bird, 2 cat, 3 turtle, 4 dragon, 5 notes, 6 egg).
constexpr BootAddr kSubWeapon = kBase + 0x3F5A2C;
constexpr BootAddr kRichterVtable = kBase + 0x2ECB38, kMariaVtable = kBase + 0x2ECB8C;
constexpr std::uint32_t kHeldAt = 0x405;
constexpr int kSubWeapons = 7, kMariaSubWeapons = 6;
constexpr int kStages = 13, kAreas = 105;
constexpr std::uint32_t kPlaying = 0x1B, kAreaChange = 0x29, kLoadResources = 0x09;
constexpr unsigned kStartTimeout = 120, kArriveTimeout = 3600;   // stage 0 plays its opening (about 1300) first   // vblanks

psprecomp::Runtime *g_rt = nullptr;
std::mutex g_mutex;
int g_phase = 0;   // 0 none, 1 asked (waiting for 0x29), 2 changing area
int g_target = 0;
bool g_keep = true;
unsigned g_since = 0;
std::vector<std::uint8_t> g_save;
std::string g_status;

std::uint32_t game_task(psprecomp::GuestMemory &m) {
    std::uint32_t t = m.contains(kTaskManager, 4) ? m.load32(kTaskManager) : 0u;
    for (unsigned i = 0; i < 1024 && t && m.contains(t, 0x40u); i++, t = m.load32(t + 4u))
        if (m.load32(t) == std::uint32_t(kTaskGameVtable)) return t;
    return 0;
}

int stage_of(psprecomp::GuestMemory &m, int area) { return m.load8(kAreaStage + area); }

// The player's task (0: none), and whether it is Maria.
std::uint32_t player_task(psprecomp::GuestMemory &m, bool *maria = nullptr) {
    std::uint32_t t = m.contains(kTaskManager, 4) ? m.load32(kTaskManager) : 0u;
    for (unsigned i = 0; i < 1024 && t && m.contains(t, kHeldAt + 1u); i++, t = m.load32(t + 4u)) {
        const std::uint32_t vtable = m.load32(t);
        const bool is_maria = vtable == std::uint32_t(kMariaVtable);
        if (!is_maria && vtable != std::uint32_t(kRichterVtable)) continue;
        if (maria) *maria = is_maria;
        return t;
    }
    return 0;
}

std::string subweapon_unavailable_locked() {
    if (!g_rt) return "the game is not running";
    auto &m = g_rt->memory();
    if (!game_task(m)) return "only in a stage of the main game";
    if (!player_task(m)) return "only while Richter or Maria is in the stage";
    return "";
}

void put_save_back(psprecomp::GuestMemory &m) {
    if (g_save.size() != kSaveBlockSize) return;
    const std::uint32_t file = m.load32(kFileIndex);
    const std::uint32_t record = std::uint32_t(kFileIndex) - std::uint32_t(kSaveBlock) + file * kRecordSize;
    for (std::uint32_t i = 0; i < kSaveBlockSize; i++) {
        if (file < 3 && i >= record + kCheckpointFrom && i < record + kCheckpointTo) continue;
        if (i >= std::uint32_t(kFileIndex) - std::uint32_t(kSaveBlock) && i < std::uint32_t(kFileIndex) - std::uint32_t(kSaveBlock) + 4) continue;
        m.store8(kSaveBlock + i, g_save[i]);
    }
}

void step() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_phase || !g_rt) return;
    auto &m = g_rt->memory();
    const std::uint32_t game = game_task(m);
    ++g_since;
    char b[160];
    if (!game) {
        if (g_phase == 2 && g_keep) put_save_back(m);
        g_phase = 0; g_status = "stopped: the game left the stage"; return;
    }
    const std::uint32_t state = m.load32(game + 0x30);
    if (g_phase == 1) {
        if (state == kAreaChange) {
            // 0x29 counts its ticks at +0x40 and decides at 5: take over at 4, after the
            // game has run it (the objects see the area ending) and before it decides.
            if (m.load32(game + 0x40) < 4u) return;
            if (stage_of(m, g_target) != int(m.load32(kStage))) {   // another stage: load its resources
                m.store32(kArea, std::uint32_t(g_target));
                m.store32(kNextArea, 0xFFFFFFFFu);
                m.store32(game + 0x30, kLoadResources);
                m.store32(game + 0x38, 0);
                m.store32(game + 0x40, 0);
            }
            g_phase = 2; g_since = 0;
        } else if (g_since > kStartTimeout) {
            if (m.load32(kNextArea) == std::uint32_t(g_target)) m.store32(kNextArea, 0xFFFFFFFFu);
            std::snprintf(b, sizeof b, "did not start (game state %X)", state);
            g_status = b; g_phase = 0;
        }
        return;
    }
    if (state == kPlaying && int(m.load32(kArea)) == g_target) {
        if (g_keep) put_save_back(m);
        std::snprintf(b, sizeof b, "arrived: stage %u, area %d%s", m.load32(kStage), g_target, g_keep ? " (save progress kept)" : "");
        g_status = b; g_phase = 0;
        std::fprintf(stderr, "[warp] %s\n", b);
    } else if (g_since > kArriveTimeout) {   // the area has loaded by now: its save changes are made
        if (g_keep) put_save_back(m);
        std::snprintf(b, sizeof b, "not playing after %u vblanks (state %X, area %u)", kArriveTimeout, state, m.load32(kArea));
        g_status = b; g_phase = 0;
        std::fprintf(stderr, "[warp] %s\n", b);
    }
}

std::string unavailable_locked() {
    if (!g_rt) return "the game is not running";
    auto &m = g_rt->memory();
    if (g_phase) return "a warp is under way";
    const std::uint32_t game = game_task(m);
    if (!game) return "only in a stage of the main game";
    if (m.load32(kSession) != 0) return "only in the main game (not demos, ad hoc or the extra modes)";
    if (m.load32(game + 0x30) != kPlaying || m.load32(kGameMode) != 2) return "only while playing (not during a door, cutscene or menu)";
    if (m.load32(kNextArea) != 0xFFFFFFFFu) return "the game is changing area";
    return "";
}

}  // namespace

std::vector<WarpStage> debug_warp_stages() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<WarpStage> out;
    if (!g_rt) return out;
    auto &m = g_rt->memory();
    if (!m.contains(kAreaStage, kAreas)) return out;
    for (int s = 0; s < kStages; s++) {
        WarpStage w; w.stage = s; w.first_area = m.load8(kStageFirstArea + s);
        while (w.first_area + w.areas < kAreas && stage_of(m, w.first_area + w.areas) == s) w.areas++;
        if (w.areas) out.push_back(w);
    }
    return out;
}

void debug_warp_install(psprecomp::Runtime &rt) {
    g_rt = &rt;
    kernel().add_vblank_hook([] { step(); });
    input_replay_on_warp([](int area, bool keep) { return debug_warp_request(area, keep); });
    input_replay_on_subweapon([](int code) { return debug_subweapon_give(code); });
}

std::string debug_subweapon_unavailable() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return subweapon_unavailable_locked();
}

std::string debug_subweapon_give(int code) {
    std::lock_guard<std::mutex> lock(g_mutex);
    const std::string why = subweapon_unavailable_locked();
    if (!why.empty()) return why;
    auto &m = g_rt->memory();
    bool maria = false;
    const std::uint32_t player = player_task(m, &maria);
    if (code < 0 || code > (maria ? kMariaSubWeapons : kSubWeapons)) return "no such sub-weapon";
    m.store8(kSubWeapon, std::uint8_t(code));
    m.store8(player + kHeldAt, std::uint8_t(code));
    input_note_subweapon(code);
    return "";
}

int debug_subweapon_held() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!subweapon_unavailable_locked().empty()) return -1;
    auto &m = g_rt->memory();
    return int(m.load8(player_task(m) + kHeldAt));
}

bool debug_subweapon_maria() {
    std::lock_guard<std::mutex> lock(g_mutex);
    bool maria = false;
    return subweapon_unavailable_locked().empty() && player_task(g_rt->memory(), &maria) && maria;
}

std::string debug_warp_unavailable() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return unavailable_locked();
}

std::string debug_warp_request(int area, bool keep_save) {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::string why = unavailable_locked();
    if (!why.empty()) return why;
    if (area < 0 || area >= kAreas) return "no such area";
    auto &m = g_rt->memory();
    g_save.resize(kSaveBlockSize);
    for (std::uint32_t i = 0; i < kSaveBlockSize; i++) g_save[i] = m.load8(kSaveBlock + i);
    m.store32(kEntranceX, 0);
    m.store32(kEntranceY, 0);
    m.store32(kNextArea, std::uint32_t(area));
    g_target = area; g_keep = keep_save; g_phase = 1; g_since = 0;
    char b[96];
    std::snprintf(b, sizeof b, "going to stage %d, area %d", stage_of(m, area), area);
    g_status = b;
    std::fprintf(stderr, "[warp] %s\n", b);
    input_note_warp(area, keep_save);       // in the recording: a replay asks for it at the same pad read
    return "";
}

std::string debug_warp_status() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_status;
}

}  // namespace aljibaxc
