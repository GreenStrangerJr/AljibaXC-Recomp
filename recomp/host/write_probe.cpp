// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostics (ALJIBAXC_TRACE_WRITERS=1): which functions write Richter's bone-matrix
// buffer (the 20 4x4 matrices the drawing code uploads, found through the pointer
// at his object + 0xAF8, 0x500 bytes).
//
// Every function of the model library / API layer and of the player code
// (probe_functions.inc) gets a wrapper that checksums the buffer before and after
// the original runs. In one frame every ~2 s, each call during which the buffer
// changed is logged with its nesting depth, caller and logic tick; nested calls
// finish first, so the innermost writer of a chain is listed first. Calls inside
// one compiled unit do not go through the dispatcher and are not seen
// individually (they show up as part of their cross-unit caller).
#include "write_probe.hpp"
#include "release.hpp"
#include "frontend.hpp"
#include <psprecomp/allegrex_context.hpp>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace aljibaxc {
using psprecomp::AllegrexContext;
namespace {
constexpr std::uint32_t kBase = 0x08804000u;
constexpr BootAddr kFrameCount = kBase + 0x2EE490u;     // +1 per vblank
constexpr BootAddr kFrameSubstep = kBase + 0x2EE488u;   // 0 in tick 1, 1 in tick 2
constexpr std::uint32_t kFuncs[] = {
#include "probe_functions.inc"
};
constexpr int kN = int(sizeof kFuncs / sizeof kFuncs[0]);
psprecomp::Runtime::RecompiledFunction g_orig[kN] = {};
psprecomp::Runtime *g_rt = nullptr;
int g_depth = 0;
unsigned g_lines = 0, g_last_sample = ~0u;
std::uint32_t g_buffer = 0;                                    // this sample's buffer address

std::uint64_t checksum(std::uint32_t addr) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::uint32_t o = 0; o < 0x500; o += 4) { h ^= g_rt->memory().load32(addr + o); h *= 1099511628211ull; }
    return h;
}

bool sampling() {
    const std::uint32_t frame = g_rt->memory().load32(kFrameCount) / 2;
    if (frame % 120 != 0) return false;
    const std::uint32_t sample = frame / 120;
    if (sample != g_last_sample) {
        g_last_sample = sample; g_lines = 0;
        const std::uint32_t pl = player00_object(*g_rt);
        g_buffer = pl ? g_rt->memory().load32(pl + 0xAF8) : 0;
        if (g_buffer && !g_rt->memory().contains(g_buffer, 0x500)) g_buffer = 0;
        std::fprintf(stderr, "[writers] frame %u: Richter object %08X, bone-matrix buffer %08X\n", frame, pl, g_buffer);
    }
    return g_buffer != 0 && g_lines < 80;
}

template <int I>
void wrapper(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!sampling()) { g_orig[I](rt, c); return; }
    const std::uint32_t ra = c.gpr[31], a0 = c.gpr[4];
    const std::uint32_t buffer = g_buffer;
    const std::uint64_t before = checksum(buffer);
    ++g_depth;
    g_orig[I](rt, c);
    --g_depth;
    if (checksum(buffer) != before && g_lines < 80) {
        ++g_lines;
        std::fprintf(stderr, "[writers]   func_%08X wrote the buffer (depth %d, caller %05X, tick %u, a0=%08X)\n", kFuncs[I], g_depth,
                     ra >= kBase ? ra - kBase - 8 : ra, rt.memory().load32(kFrameSubstep) + 1, a0);
    }
}

template <int... Is>
void install_all(psprecomp::Runtime &rt, std::integer_sequence<int, Is...>) {
    ((g_orig[Is] = rt.lookup_function(kBase + kFuncs[Is]),
      g_orig[Is] ? rt.register_function(kBase + kFuncs[Is], &wrapper<Is>, "write_probe") : void()), ...);
}
}  // namespace

void install_write_probe(psprecomp::Runtime &rt) {
    if (!std::getenv("ALJIBAXC_TRACE_WRITERS")) return;
    g_rt = &rt;
    install_all(rt, std::make_integer_sequence<int, kN>{});
    int n = 0; for (auto *f : g_orig) n += f != nullptr;
    std::fprintf(stderr, "[writers] probing %d of %d functions for writes to Richter's bone-matrix buffer\n", n, kN);
}
}  // namespace aljibaxc
