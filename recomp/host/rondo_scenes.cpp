// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, Rondo of Blood: playing a cutscene on demand, to compare it with the PC Engine.
// The game starts these scenes itself from a stage, through variables of its zero page, and
// loads their data on the way; this writes the same variables once, in play. When a scene is
// over the game goes on to a stage, so another can follow.
// ALJIBAXC_RONDO_SCENE=N (0 to 9, the order below): scene N as soon as a new game reaches a stage; the prologue is left.
// It changes the stage reached and the character: use a memory stick folder of its own.
// Addresses: docs/RESEARCH.md, "Rondo of Blood: playing any cutscene".
#include "rondo_scenes.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include <cstdio>
#include <cstdlib>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kZeroPageEurope = 0x08CF7200, kZeroPageUsa = kZeroPageEurope - 0x7D80;
constexpr std::uint32_t kMode = 0x30, kSubmode = 0x31, kLeave = 0x37, kStage = 0x81, kEvent = 0x9A, kCharacter = 0x9F;
constexpr std::uint8_t kModeStage = 5, kModeScene = 9, kModePrologue = 0x0A, kPlay = 1;
constexpr std::uint8_t kEventRescue = 2, kEventEnding = 4;            // kEvent: which scene a stage breaks off for
constexpr unsigned kSettled = 30;                                      // vblanks in play before a scene is started

struct Scene { const char *name; int stage, character; std::uint8_t event; };   // -1: as it is; event 0: by leaving the stage
constexpr Scene kScenes[] = {
    {"Richter: Maria rescued", 4, 0, kEventRescue},
    {"Richter: Terah rescued", 7, 0, kEventRescue},
    {"Richter: Iris rescued", 9, 0, kEventRescue},
    {"Richter: Annette rescued", 5, 0, kEventRescue},
    {"Richter: ending", -1, 0, kEventEnding},
    {"Maria: Terah rescued", 7, 1, kEventRescue},
    {"Maria: Iris rescued", 9, 1, kEventRescue},
    {"Maria: Annette rescued", 5, 1, kEventRescue},
    {"Maria: ending", -1, 1, kEventEnding},
    {"Dracula and Annette", 0x8A, -1, 0},
};
constexpr int kCount = int(sizeof kScenes / sizeof kScenes[0]);

psprecomp::GuestMemory *memory = nullptr;
std::uint32_t zero_page = kZeroPageEurope;
int wanted = -1;
unsigned in_play = 0;
bool left = false;                                   // the scene on screen has been told to end
std::string status;

void vblank() {
    if (wanted < 0) return;
    const auto get = [](std::uint32_t at) { return memory->load8(zero_page + at); };
    const auto set = [](std::uint32_t at, std::uint8_t value) { memory->store8(zero_page + at, value); };
    const std::uint8_t mode = get(kMode);
    if (mode == kModeScene || mode == kModePrologue) {
        in_play = 0;
        if (!left && get(kSubmode) != 0u) { set(kLeave, 1); left = true; }
        return;
    }
    left = false;
    in_play = mode == kModeStage && get(kSubmode) == kPlay && get(kLeave) == 0u && (get(kEvent) & 7u) == 0u ? in_play + 1u : 0u;
    if (in_play < kSettled) return;
    const Scene &scene = kScenes[wanted];
    if (scene.stage >= 0) set(kStage, std::uint8_t(scene.stage));
    if (scene.character >= 0) set(kCharacter, std::uint8_t(scene.character));
    if (scene.event) set(kEvent, std::uint8_t(get(kEvent) | scene.event));
    else set(kLeave, 1);
    status = std::string("Started: ") + scene.name;
    std::fprintf(stderr, "[rondo] v%u scene %d, %s\n", kernel().vcount(), wanted, scene.name);
    wanted = -1; in_play = 0;
}

} // namespace

void rondo_scenes_install(psprecomp::Runtime &rt) {
    memory = &rt.memory();
    if (current_release().code == Release::Usa) zero_page = kZeroPageUsa;
    if (const char *scene = std::getenv("ALJIBAXC_RONDO_SCENE"); scene && *scene) rondo_scene_request(std::atoi(scene));
    kernel().add_vblank_hook([] { vblank(); });
}

std::vector<std::string> rondo_scene_names() {
    std::vector<std::string> names;
    if (memory) for (const Scene &scene : kScenes) names.emplace_back(scene.name);
    return names;
}

void rondo_scene_request(int scene) {
    if (!memory || scene < 0 || scene >= kCount) return;
    wanted = scene; in_play = 0; left = false;
    status = std::string("Waiting for a stage: ") + kScenes[scene].name;
}

std::string rondo_scene_status() { return status; }

} // namespace aljibaxc
