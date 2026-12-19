// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostics (ALJIBAXC_TRACE_QUADS=1). The game draws its flat textured quads (vertex
// type 0x19E: 16-bit texture coordinates, 8888 colour, float positions) through
// one wrapper, func_00030D3C, which sets that vertex type and jumps to the
// generic draw function. Thirteen functions call it; func_0003536C (the model
// library's 3D sprite routine) seven times. In one frame every ~2 s this logs
// each call of the wrapper with its caller and arguments and the first two
// vertices as stored, and each call of the thirteen callers with their
// arguments: comparing a scene where trees sway with one where they do not
// shows whether the frozen trees' quads are drawn again each frame, by which
// function, and whether anything in them changes.
#include "quad_probe.hpp"
#include "release.hpp"
#include <psprecomp/allegrex_context.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace aljibaxc {
using psprecomp::AllegrexContext;
namespace {
constexpr std::uint32_t kBase = 0x08804000u;
constexpr BootAddr kFrameCount = kBase + 0x2EE490u;     // +1 per vblank
constexpr std::uint32_t kQuadWrapper = 0x30D3Cu;
constexpr std::uint32_t kFuncs[] = {0x30D3Cu, 0x3536Cu, 0x77EB8u, 0x8BBD0u, 0x8DEF4u, 0xC525Cu, 0xC7F14u,
                                    0xCDE74u, 0xE8898u, 0x10A94Cu, 0x112C4Cu, 0x11C1B4u, 0x12C70Cu, 0x1640DCu};
constexpr int kN = int(sizeof(kFuncs) / sizeof(kFuncs[0]));

psprecomp::Runtime::RecompiledFunction g_orig[kN] = {};
psprecomp::Runtime *g_rt = nullptr;
unsigned g_last_sample = ~0u, g_lines = 0;

bool sampling() {
    const std::uint32_t frame = g_rt->memory().load32(kFrameCount);
    if (frame % 120u != 0u) return false;
    if (frame / 120u != g_last_sample) {
        g_last_sample = frame / 120u; g_lines = 0;
        std::fprintf(stderr, "[quads] ---- frame %u ----\n", frame);
    }
    return g_lines < 400u;
}

std::uint32_t caller_offset(std::uint32_t ra) { return ra >= kBase + 8u ? ra - kBase - 8u : ra; }

template <int I>
void wrapper(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (sampling()) {
        ++g_lines;
        const std::uint32_t ra = c.gpr[31];
        if (kFuncs[I] == kQuadWrapper) {
            // gfx_func_00003CB4(a0, a1 = vertex type, a2, a3, ...): print the
            // arguments and, for each that points into RAM, its first 2 vertices
            // (20 bytes each: u16 u, u16 v, colour, float x, y, z).
            std::fprintf(stderr, "[quads] quad draw from %05X: a0=%08X a2=%08X a3=%08X t0=%08X", caller_offset(ra), c.gpr[4],
                         c.gpr[6], c.gpr[7], c.gpr[8]);
            for (const std::uint32_t p : {c.gpr[6], c.gpr[7], c.gpr[8]}) {
                if (!rt.memory().contains(p, 40u)) continue;
                std::fprintf(stderr, " | @%08X:", p);
                for (std::uint32_t v = 0; v < 2u; ++v) {
                    const std::uint32_t q = p + v * 20u;
                    const std::uint32_t uv = rt.memory().load32(q), col = rt.memory().load32(q + 4u);
                    float x, y, z; std::uint32_t w;
                    w = rt.memory().load32(q + 8u); std::memcpy(&x, &w, 4);
                    w = rt.memory().load32(q + 12u); std::memcpy(&y, &w, 4);
                    w = rt.memory().load32(q + 16u); std::memcpy(&z, &w, 4);
                    std::fprintf(stderr, " (uv %u,%u col %08X pos %.2f,%.2f,%.2f)", uv & 0xFFFFu, uv >> 16, col, x, y, z);
                }
                break;
            }
            std::fprintf(stderr, "\n");
        } else {
            std::fprintf(stderr, "[quads] func_%08X from %05X: a0=%08X a1=%08X a2=%08X a3=%08X f12=%.3f f13=%.3f f14=%.3f\n",
                         kFuncs[I], caller_offset(ra), c.gpr[4], c.gpr[5], c.gpr[6], c.gpr[7], c.fpr[12], c.fpr[13], c.fpr[14]);
        }
    }
    g_orig[I](rt, c);
}

template <int... Is>
void install_all(psprecomp::Runtime &rt, std::integer_sequence<int, Is...>) {
    ((g_orig[Is] = rt.lookup_function(kBase + kFuncs[Is]),
      g_orig[Is] ? rt.register_function(kBase + kFuncs[Is], &wrapper<Is>, "quad_probe") : void()), ...);
}
}  // namespace

void install_quad_probe(psprecomp::Runtime &rt) {
    if (!std::getenv("ALJIBAXC_TRACE_QUADS")) return;
    g_rt = &rt;
    install_all(rt, std::make_integer_sequence<int, kN>{});
    int n = 0; for (auto *f : g_orig) n += f != nullptr;
    std::fprintf(stderr, "[quads] tracing %d of %d functions (flat-quad draws), one frame every ~2 s\n", n, kN);
}
}  // namespace aljibaxc
