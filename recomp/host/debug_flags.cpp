// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode: the game's saved event and progress flags (docs/RESEARCH.md, "Event
// and progress flags"). They live in the save block (0x37011C): each file has a
// record of 0x1FC bytes from 0x3701AC (whose first word is the file in use), read
// and written through small getters and setters (0x2CA54 .. 0x2D46C). What each
// group is, from those setters' callers:
//   +0x11 + stage (13)  stages reached: Stage Select lists them (setter 0x2CB04,
//                       called by TaskGame state 0x17 at a stage's checkpoints).
//   +0x0D + n (4)       set by four stage objects (0x2C54A0 entries 12-15, 0x2CA84);
//                       TaskGame shows a notice when 0, 2 or 3 is set; setting 0 also
//                       sets +0x1E + 15. Probably the four rescues (not checked).
//   +0x1E + n (16)      set to 1 at checkpoint areas (table 0x2C0BB8 by area: the
//                       boss areas and the ones after them) and to 2 by Stage Select
//                       once shown (0x9A118).
//   +0x2E + n (16)      set by stage objects (n 2, 9, 11, 13) and TaskGame (0, 14, 15).
//   +0x3E + n (3)       extras unlocked (PC Engine, SOTN, Peke), also at save +0x10
//                       (set_extra_unlocked, 0x2CDE8; decomp/unlock.c).
//   +0x140 + n (49)     progress flags, also at save +0x40 (progress_flag_set,
//                       0x2D46C; decomp/events.c): 0-11 set at checkpoint areas
//                       (table 0x2C0C40 by area), 12-48 by pickups 0x29-0x4D; all 49
//                       set the completion bytes (save +0x71, record +0x171, 3 each).
// Changing a flag changes the save in memory: it is saved when the game next saves.
#include "debug_flags.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include <cstdio>
#include <mutex>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kBase = 0x08804000;
constexpr BootAddr kSave = kBase + 0x37011C;
constexpr BootAddr kFileIndex = kBase + 0x3701AC;
constexpr std::uint32_t kRecordSize = 0x1FC;
constexpr int kLoadChanges = 6;   // more flags than this changing in one vblank: a file was loaded

struct Group {
    const char *name, *help;
    std::uint32_t record;   // offset in the file's record
    int count, max_value;
    std::uint32_t mirror;   // offset in the save block of the game-wide copy, 0 none
};
const Group kGroups[] = {
    {"Stages reached", "Stage Select's list (record +0x11 + stage). The game sets one at the stage's checkpoints.", 0x11, 13, 1, 0},
    {"Rescues?", "Record +0x0D + n, set by four stage objects; the game shows a notice for 0, 2 and 3.\n"
                 "Probably the four rescues (not checked yet).", 0x0D, 4, 1, 0},
    {"Stage marks", "Record +0x1E + n: 1 when a boss area (or the one after) is reached, 2 once Stage Select has shown it.", 0x1E, 16, 2, 0},
    {"Events", "Record +0x2E + n, set by stage objects (2, 9, 11, 13) and by the game task (0, 14, 15).", 0x2E, 16, 1, 0},
    {"Extras unlocked", "PC Engine games, Symphony of the Night, Peke (record +0x3E and save +0x10).", 0x3E, 3, 1, 0x10},
    {"Progress", "Record +0x140 + n and save +0x40 + n: 0-11 set at checkpoint areas, 12-48 by pickups.\n"
                 "All 49 set the completion bytes.", 0x140, 49, 1, 0x40},
};
constexpr int kGroupCount = int(sizeof kGroups / sizeof kGroups[0]);

psprecomp::Runtime *g_rt = nullptr;
std::mutex g_mutex;
std::uint32_t g_file = ~0u;
std::vector<int> g_last[kGroupCount];
std::vector<unsigned> g_when[kGroupCount];   // vcount of the last change, 0 never

bool record_base(psprecomp::GuestMemory &m, std::uint32_t &record) {
    if (!m.contains(kSave, 0x20AD0)) return false;
    const std::uint32_t file = m.load32(kFileIndex);
    if (file > 2) return false;
    record = std::uint32_t(kFileIndex) + file * kRecordSize;
    return true;
}

void watch() {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_rt) return;
    auto &m = g_rt->memory();
    std::uint32_t record = 0;
    if (!record_base(m, record)) return;
    const std::uint32_t file = m.load32(kFileIndex);
    bool fresh = file != g_file;
    g_file = file;
    // Loading or starting a file changes many flags at once: that is not an event,
    // so it only sets what the changes are measured from.
    int changes = 0;
    for (int g = 0; g < kGroupCount; g++) {
        const Group &gr = kGroups[g];
        g_last[g].resize(gr.count, 0);
        g_when[g].resize(gr.count, 0);
        for (int i = 0; i < gr.count; i++) changes += m.load8(record + gr.record + i) != g_last[g][i];
    }
    if (!changes) return;
    if (changes > kLoadChanges && !fresh) {
        std::fprintf(stderr, "[flags] v%u file %u loaded (%d flags differ)\n", kernel().vcount(), file, changes);
        fresh = true;
    }
    for (int g = 0; g < kGroupCount; g++) {
        const Group &gr = kGroups[g];
        for (int i = 0; i < gr.count; i++) {
            const int v = m.load8(record + gr.record + i);
            if (fresh) g_when[g][i] = 0;
            else if (v != g_last[g][i]) {
                g_when[g][i] = kernel().vcount();
                std::fprintf(stderr, "[flags] v%u %s %d: %d -> %d\n", kernel().vcount(), gr.name, i, g_last[g][i], v);
            }
            g_last[g][i] = v;
        }
    }
}

}  // namespace

void debug_flags_install(psprecomp::Runtime &rt) {
    g_rt = &rt;
    kernel().add_vblank_hook([] { watch(); });
}

std::vector<FlagGroupView> debug_flags_view() {
    std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<FlagGroupView> out;
    if (!g_rt) return out;
    auto &m = g_rt->memory();
    std::uint32_t record = 0;
    if (!record_base(m, record)) return out;
    const unsigned now = kernel().vcount();
    for (int g = 0; g < kGroupCount; g++) {
        const Group &gr = kGroups[g];
        FlagGroupView v;
        v.name = gr.name; v.help = gr.help; v.max_value = gr.max_value;
        for (int i = 0; i < gr.count; i++) {
            v.values.push_back(m.load8(record + gr.record + i));
            const unsigned when = i < int(g_when[g].size()) ? g_when[g][i] : 0;
            v.changed_ago.push_back(when ? now - when : ~0u);
        }
        out.push_back(std::move(v));
    }
    return out;
}

void debug_flags_set(int group, int index, int value) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (!g_rt || group < 0 || group >= kGroupCount) return;
    const Group &gr = kGroups[group];
    if (index < 0 || index >= gr.count || value < 0 || value > gr.max_value) return;
    auto &m = g_rt->memory();
    std::uint32_t record = 0;
    if (!record_base(m, record)) return;
    m.store8(record + gr.record + index, std::uint8_t(value));
    if (gr.mirror) m.store8(kSave + gr.mirror + index, std::uint8_t(value));
    if (gr.record == 0x140 && value) {   // progress_flag_set: all 49 set the completion bytes
        int total = 0;
        for (int i = 0; i < gr.count; i++) total += m.load8(kSave + 0x40 + i);
        if (total == gr.count)
            for (int i = 0; i < 3; i++) { m.store8(kSave + 0x71 + i, 1); m.store8(record + 0x171 + i, 1); }
    }
    // Ours, not the game's: the watch must not report it as the game's change.
    if (int(g_last[group].size()) > index) g_last[group][index] = value;
    std::fprintf(stderr, "[flags] set by debug: %s %d = %d\n", gr.name, index, value);
}

}  // namespace aljibaxc
