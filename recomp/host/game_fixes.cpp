// SPDX-License-Identifier: GPL-2.0-or-later
// Places where the game leans on the PSP's own arithmetic and goes wrong with exact
// numbers. Each is put right in the game's objects, once per vblank, and nowhere else.
//
// The fish of Stage 2 (TaskObject, kind 0x47 at +0xA0; update 0x1353D8; docs/RESEARCH.md,
// "The fish in the golden skeleton's arena"). It swims 750 units from its home (+0x30),
// then turns by 0x3DB2B8C3 radian a tick (5 degrees and 1.3e-6 of a degree) until
// int(heading + 0.1) is a multiple of 180. With exact sines 36 steps end a hair past 180,
// which reads as -179.99, so int() gives -179: it went all the way round, made that
// place its new home and swam on the same way, out of its water and through the boss
// arena. A sine a little short (its last two bits cut) stops it at 180. So a turning
// fish's heading is kept a fiftieth of a degree short of its 5-degree step, well inside
// the game's own tolerance. ALJIBAXC_FISH_TURN=0: as the game does it here.
#include "game_fixes.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kBase = 0x08804000;
constexpr BootAddr kTaskManager = kBase + 0x2EE950;
constexpr BootAddr kTaskObjectVtable = kBase + 0x2EC670;
constexpr std::uint32_t kFish = 0x47;
constexpr std::uint32_t kKindAt = 0xA0, kFlagsAt = 0xB4, kActorAt = 0xBC, kStateAt = 0x52D;   // flags bit 0: turning
constexpr std::uint32_t kTurnAt = 0xA0;                                                        // the actor's own 4x4, x axis first

void turn_fish(psprecomp::GuestMemory &m) {
    std::uint32_t t = m.contains(kTaskManager, 4) ? m.load32(kTaskManager) : 0u;
    for (unsigned i = 0; i < 1024 && t && m.contains(t, 0x540u); i++, t = m.load32(t + 4u)) {
        if (m.load32(t) != std::uint32_t(kTaskObjectVtable) || m.load32(t + kKindAt) != kFish) continue;
        if (m.load8(t + kStateAt) != 1u || (m.load32(t + kFlagsAt) & 1u) == 0u) continue;
        const std::uint32_t actor = m.load32(t + kActorAt);
        if (!actor || !m.contains(actor, kTurnAt + 0x40u)) continue;
        const std::uint32_t x = actor + kTurnAt, z = x + 0x20u;
        const auto get = [&m](std::uint32_t a) { return std::bit_cast<float>(m.load32(a)); };
        const auto put = [&m](std::uint32_t a, double v) { m.store32(a, std::bit_cast<std::uint32_t>(float(v))); };
        constexpr double kDegree = 3.14159265358979323846 / 180.0, kShort = 0.02;
        const double heading = std::atan2(double(get(z)), double(get(z + 8u))) / kDegree;
        const double step = std::round(heading / 5.0) * 5.0, off = heading - step;
        if (!(std::fabs(off) < 1.0) || off <= -0.5 * kShort) continue;                         // already short, or not on a step
        const double to = (step - kShort) * kDegree, s = std::sin(to), c = std::cos(to);
        put(x, c); put(x + 8u, -s); put(z, s); put(z + 8u, c);
        static bool told = false;
        if (!told) { told = true; std::fprintf(stderr, "[fix] v%u the Stage 2 fish turns back (FISH_TURN)\n", kernel().vcount()); }
    }
}

} // namespace

void game_fixes_install(psprecomp::Runtime &rt) {
    const char *e = std::getenv("ALJIBAXC_FISH_TURN");
    if (e && std::strcmp(e, "0") == 0) return;
    kernel().add_vblank_hook([&rt] { turn_fish(rt.memory()); });
}

} // namespace aljibaxc
