// SPDX-License-Identifier: GPL-2.0-or-later
// Diagnostics: which game functions write a memory range.
//   ALJIBAXC_TRACE_WRITE_RANGE=lo:hi            guest addresses, hex
//   ALJIBAXC_TRACE_WRITE_TEX=095348C0,0959D2C0  the vertex data of draws with these
//                                          textures (Vulkan renderer: ALJIBAXC_GPU=1)
// In one frame every ~2 s, every call between compiled units (PSPRecomp's
// chained-call hooks) checksums each watched range before and after; a change
// means the callee, or something it called, wrote there. Nested calls finish
// first, so the innermost writer is listed first. Each sample also says
// whether a range changed at all since the previous sample.
#include "write_watch.hpp"
#include "release.hpp"
#include "input_replay.hpp"
#include "fps60.hpp"
#include "kernel.hpp"
#include <psprecomp/allegrex_context.hpp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace aljibaxc {
using psprecomp::AllegrexContext;
namespace {
constexpr std::uint32_t kBase = 0x08804000u;
constexpr BootAddr kFrameCount = kBase + 0x2EE490u;     // +1 per vblank
struct Range { std::uint32_t lo, hi, texture; std::uint64_t last_sample_sum; };
std::vector<Range> g_ranges;
std::vector<std::uint32_t> g_textures;
psprecomp::Runtime *g_rt = nullptr;
bool g_sampling = false;
unsigned g_last_sample = ~0u, g_lines = 0;
unsigned long g_pre = 0, g_post = 0, g_compared = 0, g_all_pre = 0;
std::vector<std::vector<std::uint64_t>> g_stack;            // per depth: sums before the call
std::FILE *g_log = nullptr;                                 // the report's watch.txt, if any
bool g_hooks = false;
bool g_scythe_uploads = false;
constexpr std::uint32_t kBoneEmitter = 0x088223BC;
// stderr, and the report's file when one is open.
template <typename... A> void log(const char *fmt, A... a) {
    std::fprintf(stderr, fmt, a...);
    if (g_log) { std::fprintf(g_log, fmt, a...); std::fflush(g_log); }
}
// Between-events detection: the sums at the previous hook event and what that
// event was, so a write made by code running between two cross-unit calls (in
// the caller itself) is located too.
std::vector<std::uint64_t> g_prev;
std::uint32_t g_prev_target = 0, g_prev_depth = 0; bool g_prev_was_call = false;


std::uint64_t sum(const Range &r) {
    std::uint64_t h = 1469598103934665603ull;
    auto &m = g_rt->memory();
    for (std::uint32_t a = r.lo & ~3u; a < r.hi; a += 4) { h ^= m.load32(a); h *= 1099511628211ull; }
    return h;
}

void between(AllegrexContext &c, std::uint32_t target, std::uint32_t depth, bool is_call) {
    g_prev.resize(g_ranges.size());
    for (std::size_t i = 0; i < g_ranges.size(); ++i) {
        const std::uint64_t s = sum(g_ranges[i]);
        if (g_prev[i] != 0 && s != g_prev[i] && g_lines < 2000u) {
            ++g_lines;
            log("[watch]   range %08X-%08X (texture %08X) written between %s %08X (depth %u) and %s %08X (depth %u); "
                                 "now ra=%08X pc=%08X; read %llu, word now %08X%s\n", g_ranges[i].lo, g_ranges[i].hi, g_ranges[i].texture,
                         g_prev_was_call ? "the call of" : "the return from", g_prev_target, g_prev_depth,
                         is_call ? "the call of" : "the return from", target, depth, c.gpr[31], c.pc,
                         static_cast<unsigned long long>(input_replay_reads()), g_rt->memory().load32(g_ranges[i].lo & ~3u),
                         fps60_in_extra_frame() ? " (extra frame)" : "");
        }
        g_prev[i] = s;
    }
    g_prev_target = target; g_prev_depth = depth; g_prev_was_call = is_call;
}

void update_sampling() {
    const std::uint32_t frame = g_rt->memory().load32(kFrameCount);
    // ALJIBAXC_WATCH_READS=lo:hi (replays): watch every frame between those pad reads
    // instead of one frame every ~2 s.
    static const std::pair<std::uint64_t, std::uint64_t> reads = [] {
        unsigned long long lo = 0, hi = 0;
        if (const char *e = std::getenv("ALJIBAXC_WATCH_READS")) std::sscanf(e, "%llu:%llu", &lo, &hi);
        return std::pair<std::uint64_t, std::uint64_t>(lo, hi);
    }();
    if (reads.second > reads.first) {
        const std::uint64_t r = input_replay_reads();
        const bool on = r >= reads.first && r < reads.second && !g_ranges.empty();
        if (on && !g_sampling) { g_lines = 0; log("[watch] ---- watching from pad read %llu ----\n", static_cast<unsigned long long>(r)); }
        g_sampling = on;
        return;
    }
    static const bool every = std::getenv("ALJIBAXC_WATCH_EVERY_FRAME") != nullptr;   // every frame, not one in 120
    if (every) { g_sampling = !g_ranges.empty(); return; }
    const bool on = frame % 120u == 0u && !g_ranges.empty();
    if (on && frame / 120u != g_last_sample) {
        g_last_sample = frame / 120u; g_lines = 0;
        log("[watch] ---- frame %u ---- (last sample: %lu calls seen, %lu returns, %lu compared; %lu calls in all)\n",
                     frame, g_pre, g_post, g_compared, g_all_pre);
        g_pre = g_post = g_compared = 0;
        for (auto &r : g_ranges) {
            const std::uint64_t s = sum(r);
            log("[watch] range %08X-%08X (%s %08X): %s since the last sample\n", r.lo, r.hi,
                (r.texture & 0x80000000u) ? "image of texture" : "vertices, texture", r.texture & 0x0FFFFFFFu,
                         r.last_sample_sum == 0 ? "first look" : s != r.last_sample_sum ? "CHANGED" : "unchanged");
            r.last_sample_sum = s;
        }
    }
    g_sampling = on;
}

void trace_scythe_upload(psprecomp::Runtime &rt, const AllegrexContext &c,
                        std::uint32_t target, bool entering) {
    if (!g_scythe_uploads) return;
    auto &m = rt.memory();
    constexpr std::uint32_t kDrawReturn = 0x0884E2FC;
    constexpr std::uint32_t kRenderContext = 0x08AF0000;
    const bool extra = fps60_in_extra_frame();
    const unsigned v = kernel().vcount();
    if (entering && c.gpr[31] == kDrawReturn && target != kBoneEmitter) {
        const std::uint32_t task = c.gpr[4];
        if (!m.contains(task, 4)) return;
        const std::uint32_t vt = m.load32(task);
        if (!vt || !m.contains(vt, 0x1Cu) || m.load32(vt + 0x14u) != 0x08893A74u) return;
        log("[scythe-upload] v%u %c task %08X draw %08X cursor %08X\n",
            v, extra ? 'E' : 'R', task, target, m.load32(kRenderContext + 8280u));
    } else if (target == kBoneEmitter) {
        const std::uint32_t packets = m.load32(kRenderContext + 8452u);
        const std::uint32_t index = m.load32(kRenderContext + 8460u);
        const std::uint32_t slot = packets + 48u + index * 4u;
        const std::uint32_t packet = packets && m.contains(slot, 4) ? m.load32(slot) : 0u;
        log("[scythe-upload] v%u %c emitter %s cursor %08X packet %08X source %08X count %u\n",
            v, extra ? 'E' : 'R', entering ? "enter" : "leave",
            m.load32(kRenderContext + 8280u), packet,
            m.load32(kRenderContext + 8376u), m.load32(kRenderContext + 8380u));
    }
}

void pre_call(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t target, std::uint32_t depth) {
    if (g_scythe_uploads) trace_scythe_upload(rt, c, target, true);
    if (g_ranges.empty()) return;
    ++g_all_pre;
    update_sampling();
    if (!g_sampling) return;
    ++g_pre;
    between(c, target, depth, true);
    if (g_stack.size() <= depth) g_stack.resize(depth + 1u);
    auto &sums = g_stack[depth];
    sums.resize(g_ranges.size());
    for (std::size_t i = 0; i < g_ranges.size(); ++i) sums[i] = sum(g_ranges[i]);
}

void post_call(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t target, std::uint32_t depth) {
    if (g_scythe_uploads && target == kBoneEmitter) trace_scythe_upload(rt, c, target, false);
    if (g_ranges.empty()) return;
    if (g_sampling) { ++g_post; between(c, target, depth, false); }
    if (!g_sampling || depth >= g_stack.size() || g_stack[depth].size() != g_ranges.size()) return;
    ++g_compared;
    for (std::size_t i = 0; i < g_ranges.size(); ++i) {
        if (sum(g_ranges[i]) == g_stack[depth][i] || g_lines >= 2000u) continue;
        ++g_lines;
        log("[watch]   func_%08X (guest %08X) wrote range %08X-%08X (texture %08X); depth %u, returns to %05X\n",
                     target >= kBase ? target - kBase : target, target, g_ranges[i].lo, g_ranges[i].hi, g_ranges[i].texture, depth,
                     c.gpr[31] >= kBase + 8u ? c.gpr[31] - kBase - 8u : c.gpr[31],
                     static_cast<unsigned long long>(input_replay_reads()), g_rt->memory().load32(g_ranges[i].lo & ~3u),
                     fps60_in_extra_frame() ? " (extra frame)" : "");
    }
}

// The outer dispatches (a unit entered from the run loop) as depth 1000, so a
// write made there directly, not inside a cross-unit call, is caught too.
void pre_dispatch(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t pc, std::int32_t) { pre_call(rt, c, pc, 1000u); }
void post_dispatch(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t pc, std::int32_t) { post_call(rt, c, pc, 1000u); }
}  // namespace

bool write_watch_texture(std::uint32_t texture) {
    for (auto t : g_textures) if (t == texture) return true;
    return false;
}

void write_watch_note(std::uint32_t texture, std::uint32_t address, std::uint32_t bytes) {
    address &= 0x1FFFFFFFu;
    if (!g_rt || !g_rt->memory().contains(address, bytes)) return;
    for (auto &r : g_ranges) {                            // grow a nearby range of the same texture
        if (r.texture == texture && address + bytes + 0x1000u >= r.lo && address <= r.hi + 0x1000u) {
            if (address < r.lo) r.lo = address;
            if (address + bytes > r.hi) r.hi = address + bytes;
            // A grown range has new memory in it: start its comparisons afresh,
            // or the growth itself reads as a write.
            r.last_sample_sum = 0;
            g_prev.clear();
            g_stack.clear();
            return;
        }
    }
    if (g_ranges.size() < 16u) {
        g_ranges.push_back({address, address + bytes, texture, 0});
        if (texture & 0x80000000u)
            log("[watch] watching the image data of texture %08X (%08X-%08X)\n", texture & 0x0FFFFFFFu, address, address + bytes);
        else
            log("[watch] watching vertex data of texture %08X from %08X\n", texture, address);
        g_prev.clear();
        g_stack.clear();
    }
}

void write_watch_log_to(std::FILE *file) { g_log = file; }
void write_watch_clear() { g_ranges.clear(); g_stack.clear(); g_prev.clear(); }

void write_watch_start(psprecomp::Runtime &rt) {
    g_rt = &rt;
    if (g_hooks) return;
    g_hooks = true;
    psprecomp::set_runtime_pre_chained_call_hook(&pre_call);
    psprecomp::set_runtime_post_chained_call_hook(&post_call);
    psprecomp::set_runtime_pre_dispatch_hook(&pre_dispatch);
    psprecomp::set_runtime_post_dispatch_hook(&post_dispatch);
}

void install_write_watch(psprecomp::Runtime &rt) {
    const char *range = std::getenv("ALJIBAXC_TRACE_WRITE_RANGE");
    const char *tex = std::getenv("ALJIBAXC_TRACE_WRITE_TEX");
    g_scythe_uploads = std::getenv("ALJIBAXC_TRACE_SCYTHE_UPLOAD") != nullptr;
    if (!range && !tex && !g_scythe_uploads) return;
#if defined(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH) || defined(PSPRECOMP_AOT_PRODUCTION_FASTPATHS)
    std::fputs("[watch] not available: this build has the AOT production fast paths (ALJIBAXC_AOT_PRODUCTION)\n", stderr);
    return;
#endif
    g_rt = &rt;
    if (range) {
        unsigned lo = 0, hi = 0;
        if (std::sscanf(range, "%x:%x", &lo, &hi) == 2 && hi > lo) g_ranges.push_back({lo & 0x1FFFFFFFu, hi & 0x1FFFFFFFu, 0, 0});
    }
    if (tex) {
        std::string list = tex;
        for (std::size_t p = 0; p < list.size();) {
            std::size_t q = list.find(',', p); if (q == std::string::npos) q = list.size();
            g_textures.push_back(std::uint32_t(std::strtoul(list.substr(p, q - p).c_str(), nullptr, 16)) & 0x0FFFFFFFu);
            p = q + 1;
        }
    }
    write_watch_start(rt);
    log("[watch] write watch on: %zu fixed range(s), %zu texture(s); one frame every ~2 s\n", g_ranges.size(), g_textures.size());
}
}  // namespace aljibaxc
