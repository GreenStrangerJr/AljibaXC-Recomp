// SPDX-License-Identifier: GPL-2.0-or-later
// Symphony of the Night's compiled (AOT) code.
//
// PS.ELF is a small program; almost all of the game is in overlays it loads
// itself into six fixed slots (res/ps/PSPBIN/*.bin, or the same files inside
// the PACK archives): dra (the engine, 0x090DC980), the stage or boss
// (0x09237680, 52 of them), the player (ric/maria, 0x092A6200), the familiar
// (tt_*, 0x092E7600) and the two weapon slots (w0_*, w1_*). Each is translated
// ahead of time on its own (tools/sotn/sotn_overlays wraps it in an ELF;
// psp_recomp --prefix ps_<name>), so the same addresses have several compiled
// versions. After every load the game calls sceKernelIcacheInvalidateAll;
// then each slot's header ("MWo3", load address, code size, file name) says
// which overlay is there, an FNV-1a hash of its code confirms the bytes are the
// ones compiled, and that overlay's code replaces the slot's previous one in
// the runtime's table. Anything unknown runs in the interpreter.
//
// Every release has its own PS.ELF and overlays (the US ones: us_ps_*,
// sotn_overlays_us.inc), loaded into its own slots; the hash tells them apart.
// Korea runs the USA's, plus its own versions of the overlays that differ
// (us_ps_kr_*, in the same table: tools/release_aot.py --korea-iso).
#include "sotn_overlays.hpp"
#include "release.hpp"
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#define SOTN_DECLARE(ident, name, base, start, end, hash) void register_##ident##_functions(Runtime &runtime);
#ifdef ALJIBAXC_AOT_PS
#include "sotn_overlays.inc"
namespace psprecomp {
void register_ps_main_functions(Runtime &runtime);
SOTN_OVERLAYS(SOTN_DECLARE)
}  // namespace psprecomp
#endif
#ifdef ALJIBAXC_AOT_US_PS
#include "sotn_overlays_us.inc"
namespace psprecomp {
void register_us_ps_main_functions(Runtime &runtime);
SOTN_OVERLAYS_US(SOTN_DECLARE)
}  // namespace psprecomp
#endif
#undef SOTN_DECLARE

namespace aljibaxc {
namespace {

struct Overlay {
    const char *name;
    std::uint32_t base, text_start, text_end;
    std::uint64_t hash;
    void (*install)(psprecomp::Runtime &);
};

#define SOTN_ENTRY(ident, name, base, start, end, hash) {name, base, start, end, hash, &psprecomp::register_##ident##_functions},
#ifdef ALJIBAXC_AOT_PS
const Overlay kOverlays[] = {SOTN_OVERLAYS(SOTN_ENTRY)};
#endif
#ifdef ALJIBAXC_AOT_US_PS
const Overlay kOverlaysUs[] = {SOTN_OVERLAYS_US(SOTN_ENTRY)};
#endif
#undef SOTN_ENTRY

// The running release's PS.ELF code, overlays and slots (install_sotn_aot).
struct Set { void (*install_main)(psprecomp::Runtime &); const Overlay *overlays; std::size_t count; std::array<std::uint32_t, 6> slots; };
const Set *g_set = nullptr;
#ifdef ALJIBAXC_AOT_PS
const Set kSetEurope{&psprecomp::register_ps_main_functions, kOverlays, std::size(kOverlays),
                     {0x090DC980u, 0x09237680u, 0x092A6200u, 0x092E7600u, 0x092F2E00u, 0x092F6C00u}};
#endif
#ifdef ALJIBAXC_AOT_US_PS
const Set kSetUsa{&psprecomp::register_us_ps_main_functions, kOverlaysUs, std::size(kOverlaysUs),
                  {0x090CA700u, 0x091CBF80u, 0x09228A00u, 0x0925E680u, 0x09267B00u, 0x0926AA80u}};
#endif

// The slots the game loads overlays into (the release's, set by install_sotn_aot), and what is installed in each.
struct Slot {
    std::uint32_t base = 0;
    const Overlay *installed = nullptr;
    std::uint32_t start = 0, end = 0;       // registered range (empty: none)
    std::uint64_t seen_hash = 0;            // the code last checked here
};
std::array<Slot, 6> g_slots{};
bool g_armed = false;
bool g_trace = false;

std::uint64_t fnv1a(const psprecomp::GuestMemory &m, std::uint32_t start, std::uint32_t end) {
    std::uint64_t h = 1469598103934665603ull;
    const std::uint8_t *p = m.raw_pointer(start, end - start);
    if (!p) return 0;
    for (std::uint32_t i = 0; i < end - start; ++i) { h ^= p[i]; h *= 1099511628211ull; }
    return h;
}

// The title screen (overlay sel) plays the heavy door (sound 0x63D) when START is
// pressed and again when START GAME or QUIT is chosen. The PS1 version has no such
// choice and plays it once, so the first one is left out: PlaySfx (in dra), called
// from the title's PRESS START state, told apart by its return address. The hook is
// there only while sel is loaded; sounds in play never go through it.
// ALJIBAXC_SOTN_DOOR_TWICE=1: both, as the PSP game has it.
constexpr std::uint32_t kDoorSound = 0x63Du;
struct TitleDoor { std::uint32_t play_sfx, start_return; };
constexpr TitleDoor kDoorEurope{0x09142FC8u, 0x09241654u}, kDoorUsa{0x0911E960u, 0x091D33E8u};   // Korea: the USA's files
TitleDoor g_door{};
psprecomp::Runtime::RecompiledFunction g_orig_play_sfx = nullptr;

void hook_play_sfx(psprecomp::Runtime &rt, psprecomp::AllegrexContext &c) {
    if (c.gpr[31] == g_door.start_return && (c.gpr[4] & 0xFFFFu) == kDoorSound) { c.pc = c.gpr[31]; return; }
    c.pc = g_door.play_sfx;
    g_orig_play_sfx(rt, c);
}

// After the slots changed: the hook on while both compiled overlays are in, else the game's own back.
void update_title_door(psprecomp::Runtime &rt) {
    const auto has = [](const Slot &slot, const char *name) { return slot.installed && std::strcmp(slot.installed->name, name) == 0; };
    static const bool twice = std::getenv("ALJIBAXC_SOTN_DOOR_TWICE") != nullptr;
    const bool wanted = !twice && has(g_slots[0], "dra") && has(g_slots[1], "sel");
    const auto now = rt.lookup_function(g_door.play_sfx);
    if (wanted && now && now != &hook_play_sfx) {
        g_orig_play_sfx = now;
        rt.register_function(g_door.play_sfx, &hook_play_sfx, "sotn_title_door");
    } else if (!wanted && now == &hook_play_sfx) {
        rt.register_function(g_door.play_sfx, g_orig_play_sfx, "recomp_unit_ps_dra_sfx");   // recomp_unit_: compiled code (chaining)
    }
}

}  // namespace

bool install_sotn_aot(psprecomp::Runtime &rt) {
    g_set = nullptr;
#ifdef ALJIBAXC_AOT_PS
    if (current_release().code == Release::Europe) g_set = &kSetEurope;
#endif
#ifdef ALJIBAXC_AOT_US_PS
    if (current_release().code == Release::Usa) g_set = &kSetUsa;   // and Korea
#endif
    if (!g_set) return false;                                     // no compiled code for this release: the interpreter
    if (std::getenv("ALJIBAXC_SOTN_INTERPRET")) return false;      // the whole game in the interpreter (diagnostics)
    g_set->install_main(rt);
    g_door = current_release().code == Release::Europe ? kDoorEurope : kDoorUsa;
    for (std::size_t i = 0; i < g_slots.size(); ++i) g_slots[i] = Slot{g_set->slots[i]};
    g_armed = !std::getenv("ALJIBAXC_SOTN_NO_OVERLAY_AOT");      // overlays in the interpreter, PS.ELF compiled
    g_trace = std::getenv("ALJIBAXC_TRACE_OVERLAYS") != nullptr;
    std::fprintf(stderr, "[sotn-aot] PS.ELF compiled (%s); %zu compiled overlays%s\n", current_release().name, g_set->count,
                 g_armed ? "" : " (off: ALJIBAXC_SOTN_NO_OVERLAY_AOT)");
    return true;
}

void sotn_code_loaded(psprecomp::Runtime &rt) {
    if (!g_armed || !g_set) return;
    auto &m = rt.memory();
    for (Slot &slot : g_slots) {
        const std::uint8_t *h = m.raw_pointer(slot.base, 0x40);
        const Overlay *found = nullptr;
        std::uint64_t hash = 0;
        std::string name;
        if (h && std::memcmp(h, "MWo3", 4) == 0) {
            std::uint32_t base, text;
            std::memcpy(&base, h + 8, 4);
            std::memcpy(&text, h + 12, 4);
            char n[33] = {};
            std::memcpy(n, h + 0x20, 32);
            name = n;
            if (const auto dot = name.find('.'); dot != std::string::npos) name.resize(dot);
            if (base == slot.base && text > 0 && text < 0x200000u) {
                hash = fnv1a(m, base + 0x80u, base + 0x80u + text);
                if (slot.installed && hash == slot.seen_hash) continue;          // unchanged
                for (const Overlay *o = g_set->overlays; o != g_set->overlays + g_set->count; ++o)
                    if (o->base == base && o->text_end - o->text_start == text && o->hash == hash && name == o->name) { found = o; break; }
            }
        }
        if (found == slot.installed && (found || slot.start == slot.end)) { slot.seen_hash = hash; continue; }
        if (slot.start < slot.end) rt.unregister_functions(slot.start, slot.end);
        slot.installed = found;
        slot.seen_hash = hash;
        slot.start = slot.end = 0;
        if (found) {
            found->install(rt);
            slot.start = found->text_start;
            slot.end = found->text_end;
        }
        if (g_trace || (!found && !name.empty()))
            std::fprintf(stderr, "[sotn-aot] slot %08X: %s%s\n", slot.base, name.empty() ? "(no overlay)" : name.c_str(),
                         found ? " compiled" : (name.empty() ? "" : " - no matching compiled code, interpreted"));
    }
    update_title_door(rt);
}

}  // namespace aljibaxc
