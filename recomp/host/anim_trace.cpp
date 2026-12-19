// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostics (ALJIBAXC_TRACE_ANIM=1): logs calls into the game's GMO model library
// (animation evaluation and the matrix update after it) with their arguments,
// the float time ($f12) and the caller, in one frame every ~2 s, together with
// Richter's object and animation counter. Wrappers are registered at the
// functions' addresses, so calls from other units and through pointers reach
// them; calls within the same compiled unit do not.
#include "anim_trace.hpp"
#include "release.hpp"
#include "frontend.hpp"
#include <psprecomp/allegrex_context.hpp>
#include <bit>
#include <cstdio>
#include <cstdlib>

namespace aljibaxc {
using psprecomp::AllegrexContext;
namespace {
constexpr std::uint32_t kBase = 0x08804000u;
constexpr BootAddr kFrameCount = kBase + 0x2EE490u;   // +1 per vblank
struct Target { std::uint32_t off; const char *name; };
constexpr Target kTargets[] = {
    {0x21464, "anim_eval(0x21464)"}, {0x22058, "slot_eval(0x22058)"}, {0x21504, "entry(0x21504)"},
    {0x1B928, "lib(0x1B928)"},       {0x2161C, "after1(0x2161C)"},    {0x214FC, "after2(0x214FC)"},
};
constexpr int kN = int(sizeof kTargets / sizeof kTargets[0]);
psprecomp::Runtime::RecompiledFunction g_orig[kN] = {};
psprecomp::Runtime *g_rt = nullptr;
unsigned g_lines = 0, g_last_sample = ~0u;

bool sampling() {
    const std::uint32_t frame = g_rt->memory().load32(kFrameCount) / 2;
    const std::uint32_t sample = frame / 120;
    if (frame % 120 != 0) return false;
    if (sample != g_last_sample) {
        g_last_sample = sample; g_lines = 0;
        const std::uint32_t pl = player00_object(*g_rt);
        const float t = pl ? std::bit_cast<float>(g_rt->memory().load32(pl + 0x14C)) : 0.0f;
        std::fprintf(stderr, "[anim] frame %u: Richter object %08X, counter +0x14C = %g\n", frame, pl, double(t));
    }
    return g_lines < 80;
}

template <int I>
void wrapper(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (sampling()) {
        ++g_lines;
        const std::uint32_t ra = c.gpr[31];
        std::fprintf(stderr, "[anim]   %-18s a0=%08X a1=%08X a2=%08X a3=%08X f12=%g f13=%g  caller=%05X\n", kTargets[I].name,
                     c.gpr[4], c.gpr[5], c.gpr[6], c.gpr[7], double(c.fpr[12]), double(c.fpr[13]),
                     ra >= kBase ? ra - kBase - 8 : ra);
    }
    g_orig[I](rt, c);
}

template <int... Is>
void install_all(psprecomp::Runtime &rt, std::integer_sequence<int, Is...>) {
    ((g_orig[Is] = rt.lookup_function(kBase + kTargets[Is].off),
      g_orig[Is] ? rt.register_function(kBase + kTargets[Is].off, &wrapper<Is>, kTargets[Is].name) : void()), ...);
}
}  // namespace

void install_anim_trace(psprecomp::Runtime &rt) {
    if (!std::getenv("ALJIBAXC_TRACE_ANIM")) return;
    g_rt = &rt;
    install_all(rt, std::make_integer_sequence<int, kN>{});
    int n = 0; for (auto *f : g_orig) n += f != nullptr;
    std::fprintf(stderr, "[anim] tracing %d model-library functions\n", n);
}
}  // namespace aljibaxc
