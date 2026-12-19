// SPDX-License-Identifier: GPL-2.0-or-later
// Software renderer for the PSP GE - our own implementation of the GE's
// documented command set, drawing into guest VRAM.
#include "ge_soft.hpp"
#include "fps60.hpp"
#include "settings.hpp"
#include "gpu_raster.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <string>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <cstring>

namespace aljibaxc {
namespace {
#if defined(_MSC_VER)
#define ALJIBAXC_INLINE __forceinline
#else
#define ALJIBAXC_INLINE inline __attribute__((always_inline))
#endif

float f24(std::uint32_t d) { return std::bit_cast<float>(d << 8); }
std::uint8_t c5(std::uint32_t v) { return std::uint8_t((v << 3) | (v >> 2)); }
std::uint8_t c6(std::uint32_t v) { return std::uint8_t((v << 2) | (v >> 4)); }
std::uint8_t c4(std::uint32_t v) { return std::uint8_t(v * 17); }

// RGBA8 packed as R | G<<8 | B<<16 | A<<24
ALJIBAXC_INLINE std::uint32_t pack(int r, int g, int b, int a) {
    auto c = [](int x) { return std::uint32_t(std::clamp(x, 0, 255)); };
    return c(r) | (c(g) << 8) | (c(b) << 16) | (c(a) << 24);
}
std::uint32_t expand16(std::uint32_t fmt, std::uint32_t v) {      // 0 565, 1 5551, 2 4444
    switch (fmt) {
    case 0: return pack(c5(v & 31), c6((v >> 5) & 63), c5((v >> 11) & 31), 255);
    case 1: return pack(c5(v & 31), c5((v >> 5) & 31), c5((v >> 10) & 31), (v >> 15) ? 255 : 0);
    default: return pack(c4(v & 15), c4((v >> 4) & 15), c4((v >> 8) & 15), c4((v >> 12) & 15));
    }
}
std::uint32_t encode16(std::uint32_t fmt, std::uint32_t c) {
    std::uint32_t r = c & 255, g = (c >> 8) & 255, b = (c >> 16) & 255, a = c >> 24;
    switch (fmt) {
    case 0: return (r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11);
    case 1: return (r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | ((a >> 7) << 15);
    default: return (r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | ((a >> 4) << 12);
    }
}
std::uint32_t rgb24(std::uint32_t d, std::uint32_t a) { return (d & 0xFFFFFF) | (a << 24); }
ALJIBAXC_INLINE bool cmp(std::uint32_t func, int a, int b) {
    switch (func) {
    case 0: return false; case 1: return true; case 2: return a == b; case 3: return a != b;
    case 4: return a < b; case 5: return a <= b; case 6: return a > b; default: return a >= b;
    }
}
const bool kNoCull = std::getenv("ALJIBAXC_NO_CULL") != nullptr;
const bool kNoZTest = std::getenv("ALJIBAXC_NO_ZTEST") != nullptr;   // diagnostics only
}  // namespace
// Texture filtering setting: 0 as the game sets it, 1 nearest, 2 bilinear.
int g_texture_filter = 0;
namespace {

// Persistent worker pool for row-parallel rasterization. Rows of one draw are
// independent (each pixel is written by exactly one row), and draws still run
// one after another, so the output is identical to serial rendering.
class RowPool {
    std::function<void(int)> owned_;                       // start(): the function the workers run
public:
    explicit RowPool(unsigned n) {
        for (unsigned i = 0; i < n; i++) workers_.emplace_back([this] { loop(); });
    }
    ~RowPool() {
        { std::lock_guard<std::mutex> l(m_); stop_ = true; ++gen_; }
        cv_.notify_all();
        for (auto &t : workers_) t.join();
    }
    unsigned size() const { return unsigned(workers_.size()); }
    // Asynchronous: the workers take all rows of fn (owned here); wait() for the end.
    void start(int y0, int y1, std::function<void(int)> fn) {
        wait();
        {
            std::lock_guard<std::mutex> l(m_);
            owned_ = std::move(fn);
            fn_ = &owned_; next_.store(y0); last_ = y1; busy_ = unsigned(workers_.size()); ++gen_;
        }
        cv_.notify_all();
    }
    void wait() {
        std::unique_lock<std::mutex> l(m_);
        done_cv_.wait(l, [this] { return busy_ == 0; });
        if (fn_ == &owned_) { fn_ = nullptr; owned_ = nullptr; }
    }
    void run(int y0, int y1, const std::function<void(int)> &fn) {
        wait();
        {
            std::lock_guard<std::mutex> l(m_);
            fn_ = &fn; next_.store(y0); last_ = y1; busy_ = unsigned(workers_.size()); ++gen_;
        }
        cv_.notify_all();
        work();                                             // the caller renders too
        std::unique_lock<std::mutex> l(m_);
        done_cv_.wait(l, [this] { return busy_ == 0; });
        fn_ = nullptr;
    }
private:
    void work() {
        for (;;) {
            int y = next_.fetch_add(2);                     // two rows at a time
            if (y > last_) break;
            (*fn_)(y);
            if (y + 1 <= last_) (*fn_)(y + 1);
        }
    }
    void loop() {
        std::uint64_t seen = 0;
        for (;;) {
            {
                std::unique_lock<std::mutex> l(m_);
                cv_.wait(l, [&] { return gen_ != seen; });
                seen = gen_;
                if (stop_) return;
            }
            work();
            { std::lock_guard<std::mutex> l(m_); if (--busy_ == 0) done_cv_.notify_one(); }
        }
    }
    std::vector<std::thread> workers_;
    std::mutex m_;
    std::condition_variable cv_, done_cv_;
    const std::function<void(int)> *fn_{};
    std::atomic<int> next_{0};
    int last_{-1};
    unsigned busy_{0};
    std::uint64_t gen_{0};
    bool stop_{false};
};

RowPool &row_pool() {
    static RowPool pool([] {
        unsigned n = std::thread::hardware_concurrency();
        if (const char *e = std::getenv("ALJIBAXC_RENDER_THREADS")) n = unsigned(std::max(1, std::atoi(e)));
        n = std::clamp(n, 1u, 8u);
        std::fprintf(stderr, "[ge] render threads: %u\n", n);
        return n - 1;                                       // workers besides the calling thread
    }());
    return pool;
}

}  // namespace


namespace {
// Half-way blend of two 3x4 matrices (PSP layout: 3 columns of 3 + translation):
// the 3x3 part is averaged and each column re-scaled to the mean of the two column
// lengths, so large rotations (a backflip) do not shrink the model mid-way.
void blend_mat34(float *dst, const float *a, const float *b, bool keep_dst_translation) {
    for (int c = 0; c < 3; c++) {
        float m[3], la = 0, lb = 0, lm = 0;
        for (int r = 0; r < 3; r++) {
            m[r] = 0.5f * (a[c * 3 + r] + b[c * 3 + r]);
            la += a[c * 3 + r] * a[c * 3 + r]; lb += b[c * 3 + r] * b[c * 3 + r]; lm += m[r] * m[r];
        }
        const float want = 0.5f * (std::sqrt(la) + std::sqrt(lb)), have = std::sqrt(lm);
        const float k = have > 1e-6f ? want / have : 1.0f;
        for (int r = 0; r < 3; r++) dst[c * 3 + r] = m[r] * k;
    }
    if (!keep_dst_translation)
        for (int r = 0; r < 3; r++) dst[9 + r] = 0.5f * (a[9 + r] + b[9 + r]);
}
float det3(const float *m) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[3] * (m[1] * m[8] - m[2] * m[7]) + m[6] * (m[1] * m[5] - m[2] * m[4]);
}
// True when the rotation parts are close enough to blend: same handedness (not a
// mirror flip, e.g. turning around) and every column within ~90 degrees.
bool blendable(const float *a, const float *b) {
    if ((det3(a) < 0) != (det3(b) < 0)) return false;
    for (int c = 0; c < 3; c++) {
        float dot = 0;
        for (int r = 0; r < 3; r++) dot += a[c * 3 + r] * b[c * 3 + r];
        if (dot <= 0) return false;
    }
    return true;
}
}  // namespace
namespace { SoftGe *g_instance = nullptr; bool g_drew_3d = false; }
bool renderer_drew_3d_since_last_query() { const bool r = g_drew_3d; g_drew_3d = false; return r; }
void note_drew_3d() { g_drew_3d = true; }
namespace { std::function<void(int)> g_role_listener; }
void set_frame_role_listener(std::function<void(int)> listener) { g_role_listener = std::move(listener); }
void set_frame_role(int role) {
    if (g_instance) g_instance->on_role(role);
    if (g_role_listener) g_role_listener(role);
}

void SoftGe::on_role(int role) {
    flush();
    role_ = role;
    if (role == 1) {
        ov_states_.clear(); ov_jobs_.clear(); ov_tex_.clear();
        // previous real frame's records, in the order the extra frame matched them
        pose_prev_a_.clear();
        for (const auto &b : pose_b_pre_) {
            for (const auto &a : pose_a_)
                if (a.key.vaddr == b.key.vaddr && a.key.iaddr == b.key.iaddr && a.key.vtype == b.key.vtype && a.key.count == b.key.count) { pose_prev_a_.push_back(a); break; }
        }
        pose_a_.clear(); pose_check_cursor_ = 0;
    }
    if (role == 2) {
        extra_2d_ = 0; extra_done_ = false; extra_fb_seen_ = false;
        pose_cursor_ = 0; pose_blended_ = 0; pose_changed_ = 0; pose_skinned_ = 0;
        trace_prediction(); pose_b_pre_.clear(); pose_checked_ = pose_predicted_ok_ = 0;
    }
}

void SoftGe::record_overlay() {
    std::vector<std::pair<const std::uint32_t *, std::size_t>> seen;   // texture copies made this frame
    for (const Job &j : jobs_) {
        const DrawState &S = states_[j.state];
        if (!((S.R[0x12] >> 23) & 1)) {                          // a 3D draw: the 2D layer starts again
            ov_states_.clear(); ov_jobs_.clear(); ov_tex_.clear(); seen.clear();
            continue;
        }
        DrawState c = S;
        if (S.texp && S.tw > 0 && S.th > 0) {
            std::size_t k = 0;
            for (; k < seen.size() && seen[k].first != S.texp; k++) {}
            if (k == seen.size()) {
                ov_tex_.emplace_back(S.texp, S.texp + std::size_t(S.tw) * std::size_t(S.th));
                seen.push_back({S.texp, ov_tex_.size() - 1});
            }
            c.texp = ov_tex_[seen[k].second].data();
        }
        ov_states_.push_back(c);
        Job o = j; o.state = std::uint32_t(ov_states_.size() - 1);
        ov_jobs_.push_back(o);
    }
}

void SoftGe::push_job(const Job &j) {
    jobs_.push_back(j);
    ++jobs_queued_;
    const int n = j.kind == 1 ? 2 : 3;
    for (int i = 0; i < n; i++) {
        if (prim_box_[2] < prim_box_[0]) { prim_box_[0] = prim_box_[2] = j.v[i].x; prim_box_[1] = prim_box_[3] = j.v[i].y; continue; }
        prim_box_[0] = std::min(prim_box_[0], j.v[i].x); prim_box_[2] = std::max(prim_box_[2], j.v[i].x);
        prim_box_[1] = std::min(prim_box_[1], j.v[i].y); prim_box_[3] = std::max(prim_box_[3], j.v[i].y);
    }
}

void SoftGe::note_vram_write(std::uint32_t base, std::uint32_t stride, std::uint32_t bpp, int x0, int y0, int x1, int y1) {
    if (x1 < x0 || y1 < y0 || base < 0x04000000u || base >= 0x04200000u) return;
    vram_writes_.push_back({base, std::max<std::uint32_t>(stride, 1), bpp, x0, y0, x1, y1, ++vram_gen_});
}

bool SoftGe::vram_written_since(std::uint32_t base, std::uint32_t stride, std::uint32_t bpp, int x0, int y0, int x1, int y1,
                                std::uint64_t gen) const {
    const std::uint64_t lo = std::uint64_t(base) + (std::uint64_t(std::max(y0, 0)) * stride + std::uint64_t(std::max(x0, 0))) * bpp;
    const std::uint64_t hi = std::uint64_t(base) + (std::uint64_t(std::max(y1, 0)) * stride + std::uint64_t(std::max(x1, 0)) + 1) * bpp;
    for (const auto &w : vram_writes_) {
        if (w.gen <= gen) continue;
        if (w.base == base && w.stride == stride && w.bpp == bpp) {   // same buffer layout: rectangles
            if (w.x0 <= x1 && x0 <= w.x1 && w.y0 <= y1 && y0 <= w.y1) return true;
            continue;
        }
        const std::uint64_t wlo = std::uint64_t(w.base) + (std::uint64_t(w.y0) * w.stride + std::uint64_t(w.x0)) * w.bpp;
        const std::uint64_t whi = std::uint64_t(w.base) + (std::uint64_t(w.y1) * w.stride + std::uint64_t(w.x1) + 1) * w.bpp;
        if (wlo < hi && lo < whi) return true;                      // other layout: byte ranges
    }
    return false;
}

void SoftGe::trace_prediction() {
    static const bool on = std::getenv("ALJIBAXC_TRACE_POSE") != nullptr;
    static unsigned n = 0;
    auto median = [](std::vector<float> v) { if (v.empty()) return 0.0f; std::nth_element(v.begin(), v.begin() + std::ptrdiff_t(v.size() / 2), v.end()); return v[v.size() / 2]; };
    if (on && pose_checked_ && ++n % 15 == 0)
        std::fprintf(stderr, "[pose] next-pose check: %u parts; median bone change: counter+1 effect %.4f | real frame-to-frame %.4f | prediction error %.4f\n",
                     pose_checked_, double(median(d_effect_)), double(median(d_step_)), double(median(d_error_)));
    d_effect_.clear(); d_step_.clear(); d_error_.clear();
}

void SoftGe::interp_list_start() {
    list_open_ = true;
    if (gpu_) gpu_->invalidate_all(rt_.memory());             // the CPU may have written VRAM since the last list
    interp_ = settings().framerate == 60 && settings().fps60_mode == 0;
    if (!interp_) { for (auto &sl : interp_slots_) sl.pending = false; xprev_.clear(); return; }
    wait_async();
    flush();
    list_state_ = save_state();
    list_vram_.resize(0x200000);
    rt_.memory().copy_out(0x04000000u, std::span<std::uint8_t>(list_vram_.data(), list_vram_.size()));
    list_cmds_.clear(); xcur_.clear(); list_has_3d_ = false;
}

void SoftGe::interp_list_end() {
    list_open_ = false;
    if (!interp_) return;
    if (list_has_3d_ && !xprev_.empty() && !list_cmds_.empty()) {
        wait_async(); flush();                                   // the real frame is complete
        std::vector<std::uint8_t> vram_after(0x200000);
        rt_.memory().copy_out(0x04000000u, std::span<std::uint8_t>(vram_after.data(), vram_after.size()));
        const auto state_after = save_state();
        rt_.memory().copy_in(0x04000000u, std::span<const std::uint8_t>(list_vram_.data(), list_vram_.size()));
        if (gpu_) gpu_->invalidate_all(rt_.memory());
        load_state(list_state_);
        replaying_ = true; xcursor_ = 0; interp_matched_ = interp_draws_ = 0; replay_targets_.clear();
        const auto tr0 = std::chrono::steady_clock::now();
        for (const GeCmd &k : list_cmds_) ge_command(k.pc, k.cmd, k.data);
        flush(); wait_async();
        if (gpu_) gpu_->sync_all(rt_.memory());
        stats.replay_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tr0).count();
        // An in-between image for every buffer the list drew into (the one the game
        // displays next is among them; the others are replaced by later lists).
        for (const DrawTarget &t : replay_targets_) {
            InterpImage *slot = nullptr;
            for (auto &sl : interp_slots_) if (sl.pending && ((sl.fb ^ t.fb) & 0x01FFFFFFu) == 0) { slot = &sl; break; }
            if (!slot) for (auto &sl : interp_slots_) if (!sl.pending) { slot = &sl; break; }
            if (!slot) { slot = &interp_slots_[interp_next_slot_]; interp_next_slot_ = (interp_next_slot_ + 1) % 6; }
            read_fb(t.fb, t.width ? t.width : 512, t.fmt, slot->img);
            slot->fb = t.fb; slot->pending = true;
        }
        replaying_ = false;
        rt_.memory().copy_in(0x04000000u, std::span<const std::uint8_t>(vram_after.data(), vram_after.size()));
        if (gpu_) gpu_->invalidate_all(rt_.memory());
        load_state(state_after);
        static const bool trace = std::getenv("ALJIBAXC_TRACE_INTERP") != nullptr;
        static unsigned n = 0;
        static const bool trace_all = trace && std::string(std::getenv("ALJIBAXC_TRACE_INTERP")) == "2";
        if (trace && (++n == 1 || n % 60 == 0 || trace_all))
            std::fprintf(stderr, "[interp] in-between image: %u of %u 3D draws matched to the previous frame\n", interp_matched_, interp_draws_);
    }
    if (list_has_3d_) xprev_.swap(xcur_);
}

void SoftGe::read_fb(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt, std::vector<std::uint32_t> &out) {
    auto &m = rt_.memory();
    fb &= 0x0FFFFFFFu;
    if (!width) width = 512;
    const std::uint32_t bpp = fmt == 3 ? 4 : 2;
    out.assign(480 * 272, 0xFF000000u);
    std::vector<std::uint8_t> row(480 * bpp);
    for (std::uint32_t y = 0; y < 272; y++) {
        const std::uint32_t a = fb + y * width * bpp;
        if (!m.contains(a, row.size())) continue;
        m.copy_out(a, std::span<std::uint8_t>(row.data(), row.size()));
        for (std::uint32_t x = 0; x < 480; x++) {
            const std::uint8_t *p = row.data() + x * bpp;
            const std::uint32_t c = bpp == 4 ? (p[0] | (p[1] << 8) | (p[2] << 16)) : (expand16(fmt, std::uint32_t(p[0] | (p[1] << 8))) & 0xFFFFFF);
            out[y * 480 + x] = c | 0xFF000000u;
        }
    }
}

void SoftGe::trace_pose() {
    static const bool on = std::getenv("ALJIBAXC_TRACE_POSE") != nullptr;
    static unsigned n = 0;
    if (on && ++n % 15 == 0)
        std::fprintf(stderr, "[pose] extra frame: %u skinned draws, %u matched, %u with a different pose (real frame had %zu)\n",
                     pose_skinned_, pose_blended_, pose_changed_, pose_a_.size());
}

void SoftGe::finish_extra_frame() {
    if (extra_done_) return;
    extra_done_ = true;
    if (!hud_carry_) return;
    static const bool trace = std::getenv("ALJIBAXC_TRACE_HUD") != nullptr;
    if (trace) std::fprintf(stderr, "[hud] extra frame: own trailing 2D %u, kept HUD layer %zu, fb %08X\n", extra_2d_, ov_jobs_.size(), extra_fb_[0]);
    if (extra_2d_ >= ov_jobs_.size() || ov_jobs_.empty() || !extra_fb_seen_) return;   // it has its own HUD
    // Re-target the real frame's 2D draws to the extra frame's buffer and draw them.
    for (auto &st : ov_states_) { st.R[0x9C] = extra_fb_[0]; st.R[0x9D] = extra_fb_[1]; }
    std::swap(states_, ov_states_); std::swap(jobs_, ov_jobs_);
    flush();                                                       // draws, then clears jobs_/states_
    std::swap(states_, ov_states_);
    ov_jobs_.clear(); ov_states_.clear();
}

SoftGe::SoftGe(psprecomp::Runtime &rt) : rt_(rt) {
    g_instance = this;
    for (auto &b : bones_) { b[0] = b[4] = b[8] = 1; }
    reg_[0x42] = std::bit_cast<std::uint32_t>(240.0f) >> 8; reg_[0x43] = std::bit_cast<std::uint32_t>(-136.0f) >> 8;
    reg_[0xD5] = (271u << 10) | 479u;
}

// Commands whose effect is not implemented (counted when they would change the image).
static bool unimplemented(std::uint32_t cmd, std::uint32_t d) {
    switch (cmd) {
    case 0x05: case 0x06: return true;                          // Bezier / spline patches
    case 0x1F: case 0x28: return d & 1;                        // fog / logic op enable
    case 0xC0: return (d & 3) != 0;                             // texture coordinate generation
    case 0xC8: return (d & 3) != 0;                             // mip level selection mode
    default: return false;
    }
}

void SoftGe::ge_command(std::uint32_t pc, std::uint32_t cmd, std::uint32_t data) {
    if (!replaying_ && !state_only_) {
        if (!list_open_) interp_list_start();
        if (interp_) list_cmds_.push_back({pc, cmd, data});
    }
    if (dump_) {
        if (!dump_started_) {                                    // first command after F11: state + VRAM now
            dump_started_ = true;
            std::fwrite("GEDUMP02", 1, 8, dump_);
            std::fwrite(&dump_count_, 4, 1, dump_);
            wait_async();
            auto st = save_state();
            std::uint32_t n = std::uint32_t(st.size()); std::fwrite(&n, 4, 1, dump_); std::fwrite(st.data(), 1, n, dump_);
            dump_region(0x04000000u, 0x00200000u);
        }
        std::uint32_t rec[3] = {pc, cmd, data};
        std::fwrite(rec, 4, 3, dump_); ++dump_count_;
    }
    if (unimplemented(cmd, data)) ++stats.ignored[cmd];
    if (cmd == 0x9C || cmd == 0x9D) tex_dirty_ = true;         // render target change: textures may alias it
    reg_[cmd] = data;
    switch (cmd) {
    case 0x10: base_ = (data << 8) & 0x0F000000u; break;
    case 0x13: offset_ = data << 8; break;
    case 0x14: offset_ = pc; break;
    case 0x01: vaddr_ = addr(data); break;
    case 0x02: iaddr_ = addr(data); break;
    case 0x04: if (!state_only_) prim((data >> 16) & 7, data & 0xFFFF); break;
    case 0x2A: bone_i = int(data & 0x7F); break;
    case 0x2B: if (bone_i < 96) { bones_[bone_i / 12][bone_i % 12] = f24(data); ++bone_i; } break;
    case 0x3A: world_i = int(data & 0xF); break;
    case 0x3B: world_[world_i++ % 12] = f24(data); break;
    case 0x3C: view_i = int(data & 0xF); break;
    case 0x3D: view_[view_i++ % 12] = f24(data); break;
    case 0x3E: proj_i = int(data & 0xF); break;
    case 0x3F: proj_[proj_i++ % 16] = f24(data); break;
    case 0x40: tgen_i = int(data & 0xF); break;
    case 0x41: tgen_[tgen_i++ % 12] = f24(data); break;
    case 0xC4: {                                            // LOADCLUT
        std::uint32_t a = ((reg_[0xB1] & 0x0F0000u) << 8 | (reg_[0xB0] & 0xFFFFFF)) & 0x0FFFFFFFu;
        std::uint32_t n = std::min<std::uint32_t>((data & 0x3F) * 32, sizeof clut_);
        if (gpu_ && (a | 0x04000000u) == a && a < 0x04200000u) { flush(); gpu_->sync(rt_.memory(), a, a + n); }
        if (rt_.memory().contains(a, n)) rt_.memory().copy_out(a, std::span<std::uint8_t>(clut_, n));
        tex_dirty_ = true;
        break;
    }
    case 0xEA: if (!state_only_) transfer(); break;
    default:
        if (cmd >= 0x2C && cmd <= 0x33) morph_[cmd - 0x2C] = f24(data);
        if ((cmd >= 0xA0 && cmd <= 0xC9) || cmd == 0xCB) tex_dirty_ = true;
    }
}

// ---------------------------------------------------------------- vertices
namespace {
struct Layout { int wt, tc, col, nrm, pos, nw, nm; bool through; int ow, ot, oc, on, op, size; };
int esize(int f) { return f == 1 ? 1 : f == 2 ? 2 : f == 3 ? 4 : 0; }
Layout layout(std::uint32_t vt) {
    Layout L{int(vt >> 9) & 3, int(vt & 3), int(vt >> 2) & 7, int(vt >> 5) & 3, int(vt >> 7) & 3,
             int((vt >> 14) & 7) + 1, int((vt >> 18) & 7) + 1, ((vt >> 23) & 1) != 0, 0, 0, 0, 0, 0, 0};
    int o = 0, align = 1;
    auto place = [&](int sz, int count, int &off) {
        if (!sz) { off = -1; return; }
        o = (o + sz - 1) & ~(sz - 1); off = o; o += sz * count; align = std::max(align, sz);
    };
    place(esize(L.wt), L.nw, L.ow);
    place(esize(L.tc), 2, L.ot);
    place(L.col == 7 ? 4 : L.col >= 4 ? 2 : 0, 1, L.oc);
    place(esize(L.nrm), 3, L.on);
    place(esize(L.pos), 3, L.op);
    L.size = (o + align - 1) & ~(align - 1);
    return L;
}
}  // namespace

bool SoftGe::fetch(std::uint32_t index, Vtx &out) {
    auto &m = rt_.memory();
    const std::uint32_t vt = reg_[0x12];
    const Layout L = layout(vt);
    if (L.pos == 0) return false;
    float w8[8]{}, tc[2]{}, nrm[3]{}, pos[3]{}, col[4]{};
    bool has_col = L.col >= 4;
    for (int k = 0; k < L.nm; k++) {
        std::uint32_t base = vaddr_ + (index * L.nm + std::uint32_t(k)) * std::uint32_t(L.size);
        float mw = L.nm > 1 ? morph_[k] : 1.0f;
        auto rd = [&](int off, int f, int i, bool sgn, float norm) -> float {
            std::uint32_t a = base + std::uint32_t(off + i * esize(f));
            if (f == 1) return (sgn ? float(std::int8_t(m.load8(a))) : float(m.load8(a))) / norm;
            if (f == 2) return (sgn ? float(std::int16_t(m.load16(a))) : float(m.load16(a))) / norm;
            return std::bit_cast<float>(m.load32(a));
        };
        for (int i = 0; L.wt && i < L.nw; i++) w8[i] += mw * rd(L.ow, L.wt, i, false, L.wt == 1 ? 128.f : 32768.f);
        if (L.tc) for (int i = 0; i < 2; i++)
            tc[i] += mw * rd(L.ot, L.tc, i, false, L.through ? 1.f : (L.tc == 1 ? 128.f : 32768.f));
        if (has_col) {
            std::uint32_t a = base + std::uint32_t(L.oc);
            std::uint32_t c = L.col == 7 ? m.load32(a) : expand16(std::uint32_t(L.col - 4), m.load16(a));
            col[0] += mw * float(c & 255); col[1] += mw * float((c >> 8) & 255);
            col[2] += mw * float((c >> 16) & 255); col[3] += mw * float(c >> 24);
        }
        if (L.nrm) for (int i = 0; i < 3; i++) nrm[i] += mw * rd(L.on, L.nrm, i, true, L.nrm == 1 ? 127.f : 32767.f);
        for (int i = 0; i < 3; i++) {
            bool sgn = !(L.through && i == 2);
            float norm = L.through ? 1.f : (L.pos == 1 ? 127.f : 32767.f);
            pos[i] += mw * rd(L.op, L.pos, i, sgn, norm);
        }
    }
    if (!has_col) {
        std::uint32_t c = rgb24(reg_[0x55], reg_[0x58] & 255);
        col[0] = float(c & 255); col[1] = float((c >> 8) & 255); col[2] = float((c >> 16) & 255); col[3] = float(c >> 24);
    }
    out.r = col[0]; out.g = col[1]; out.b = col[2]; out.a = col[3];
    if (L.through) {
        int tw = 1 << (reg_[0xB8] & 0xF), th = 1 << ((reg_[0xB8] >> 8) & 0xF);
        out.x = pos[0]; out.y = pos[1]; out.z = pos[2]; out.w = 1.0f;
        out.u = tc[0] / float(tw); out.v = tc[1] / float(th);
        return true;
    }
    // skinning
    float p[3] = {pos[0], pos[1], pos[2]}, n[3] = {nrm[0], nrm[1], nrm[2]};
    if (L.wt) {
        float sp[3]{}, sn[3]{};
        for (int b = 0; b < L.nw; b++) {
            const float *B = bones_[b];
            for (int r = 0; r < 3; r++) {
                sp[r] += w8[b] * (B[r] * pos[0] + B[3 + r] * pos[1] + B[6 + r] * pos[2] + B[9 + r]);
                sn[r] += w8[b] * (B[r] * nrm[0] + B[3 + r] * nrm[1] + B[6 + r] * nrm[2]);
            }
        }
        std::memcpy(p, sp, sizeof p); std::memcpy(n, sn, sizeof n);
    }
    float wp[3], wn[3], vp[3];
    for (int r = 0; r < 3; r++) {
        wp[r] = world_[r] * p[0] + world_[3 + r] * p[1] + world_[6 + r] * p[2] + world_[9 + r];
        wn[r] = world_[r] * n[0] + world_[3 + r] * n[1] + world_[6 + r] * n[2];
    }
    if (reg_[0x51] & 1) for (float &x : wn) x = -x;           // reverse normals
    if (reg_[0x17] & 1) {
        float vc[4] = {col[0], col[1], col[2], col[3]}, lit[4];
        light(wn[0], wn[1], wn[2], wp[0], wp[1], wp[2], vc, lit);
        out.r = lit[0]; out.g = lit[1]; out.b = lit[2]; out.a = lit[3];
    }
    for (int r = 0; r < 3; r++) vp[r] = view_[r] * wp[0] + view_[3 + r] * wp[1] + view_[6 + r] * wp[2] + view_[9 + r];
    out.x = proj_[0] * vp[0] + proj_[4] * vp[1] + proj_[8] * vp[2] + proj_[12];
    out.y = proj_[1] * vp[0] + proj_[5] * vp[1] + proj_[9] * vp[2] + proj_[13];
    out.z = proj_[2] * vp[0] + proj_[6] * vp[1] + proj_[10] * vp[2] + proj_[14];
    out.w = proj_[3] * vp[0] + proj_[7] * vp[1] + proj_[11] * vp[2] + proj_[15];
    float su = reg_[0x48] ? f24(reg_[0x48]) : 1.f, sv = reg_[0x49] ? f24(reg_[0x49]) : 1.f;
    out.u = tc[0] * su + f24(reg_[0x4A]);
    out.v = tc[1] * sv + f24(reg_[0x4B]);
    return true;
}

void SoftGe::light(float nx, float ny, float nz, float px, float py, float pz, float vc[4], float out[4]) const {
    auto ch = [](std::uint32_t c, int i) { return float((c >> (8 * i)) & 255) / 255.f; };
    std::uint32_t upd = reg_[0x53];
    float len = std::sqrt(nx * nx + ny * ny + nz * nz);
    if (len > 0) { nx /= len; ny /= len; nz /= len; }
    for (int i = 0; i < 3; i++) {
        float ma = (upd & 1) ? vc[i] / 255.f : ch(reg_[0x55], i);
        float md = (upd & 2) ? vc[i] / 255.f : ch(reg_[0x56], i);
        float c = ch(reg_[0x54], i) + ch(reg_[0x5C], i) * ma;
        for (int l = 0; l < 4; l++) {
            if (!(reg_[0x18 + l] & 1)) continue;
            std::uint32_t type = (reg_[0x5F + l] >> 8) & 3;
            float lx = f24(reg_[0x63 + 3 * l]), ly = f24(reg_[0x64 + 3 * l]), lz = f24(reg_[0x65 + 3 * l]);
            float att = 1.f;
            if (type != 0) {                                  // point / spot: from vertex to light
                lx -= px; ly -= py; lz -= pz;
                float d = std::sqrt(lx * lx + ly * ly + lz * lz);
                float k = f24(reg_[0x7B + 3 * l]) + f24(reg_[0x7C + 3 * l]) * d + f24(reg_[0x7D + 3 * l]) * d * d;
                att = k > 0 ? std::min(1.f, 1.f / k) : 1.f;
            }
            float ll = std::sqrt(lx * lx + ly * ly + lz * lz);
            float dot = ll > 0 ? std::max(0.f, (nx * lx + ny * ly + nz * lz) / ll) : 0.f;
            c += att * (ch(reg_[0x8F + 3 * l], i) * ma + ch(reg_[0x90 + 3 * l], i) * md * dot);
        }
        out[i] = std::clamp(c, 0.f, 1.f) * 255.f;
    }
    // Lit alpha: material ambient alpha (vertex alpha with update bit 0) x global
    // ambient alpha (0x5D); lights contribute to RGB only. Games fade lit models
    // (e.g. dying enemies) by lowering the global ambient alpha.
    out[3] = ((upd & 1) ? vc[3] : float(reg_[0x58] & 255)) * float(reg_[0x5D] & 255) / 255.f;
}

// ---------------------------------------------------------------- primitives
void SoftGe::prim(std::uint32_t type, std::uint32_t count) {
    auto t0 = std::chrono::steady_clock::now();
    struct Timer { std::chrono::steady_clock::time_point t; double &acc;
        ~Timer() { acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } timer{t0, stats.prim_ms};
    struct InPrim { bool &f; InPrim(bool &x) : f(x) { f = true; } ~InPrim() { f = false; } } in_prim{in_prim_};
    ++stats.prims;
    ++stats.primtype[type & 7];
    if ((reg_[0x12] >> 23) & 1) ++stats.through; else ++stats.transformed;
    if (reg_[0x1E] & 1) {
        ++stats.texfmt[reg_[0xC3] & 0xF];
        std::uint32_t ta = ((((reg_[0xA8] >> 16) & 0xFF) << 24) | (reg_[0xA0] & 0xFFFFFF)) & 0x0FFFFFFFu;
        if (ta >= 0x04000000u && ta < 0x04200000u) { tex_dirty_ = true; ++stats.vram_textures; }   // VRAM: may be a render target
    }
    const Layout L = layout(reg_[0x12]);
    int idxf = int(reg_[0x12] >> 11) & 3;
    // VRAM write tracking: a draw that queued jobs wrote (part of) its target buffer.
    struct MarkTarget {
        SoftGe &g; std::uint64_t before;
        ~MarkTarget() {
            if (g.jobs_queued_ == before) return;
            const std::uint32_t fb = (((((g.reg_[0x9D] >> 16) & 0xFF) << 24) | (g.reg_[0x9C] & 0xFFFFFF)) & 0x0FFFFFFFu) | 0x04000000u;
            const std::uint32_t stride = std::max<std::uint32_t>(g.reg_[0x9D] & 0x7FF, 1);
            const std::uint32_t bpp = (g.reg_[0xD2] & 3) == 3 ? 4 : 2;
            const int sx1 = int(g.reg_[0xD4] & 0x3FF), sy1 = int((g.reg_[0xD4] >> 10) & 0x3FF);
            const int sx2 = int(g.reg_[0xD5] & 0x3FF), sy2 = int((g.reg_[0xD5] >> 10) & 0x3FF);
            // The jobs' bounding box (one pixel wider for rounding), within the scissor.
            const int x0 = std::max(sx1, int(std::floor(g.prim_box_[0])) - 1), x1 = std::min(sx2, int(std::ceil(g.prim_box_[2])) + 1);
            const int y0 = std::max(sy1, int(std::floor(g.prim_box_[1])) - 1), y1 = std::min(sy2, int(std::ceil(g.prim_box_[3])) + 1);
            g.note_vram_write(fb, stride, bpp, x0, y0, x1, y1);
        }
    } mark_target{*this, jobs_queued_};
    if (replaying_) {                                              // remember every buffer the replay draws into
        const std::uint32_t tfb = (((((reg_[0x9D] >> 16) & 0xFF) << 24) | (reg_[0x9C] & 0xFFFFFF)) & 0x0FFFFFFFu) | 0x04000000u;
        bool seen = false;
        for (const auto &t : replay_targets_) if (t.fb == tfb) { seen = true; break; }
        if (!seen) replay_targets_.push_back({tfb, reg_[0x9D] & 0x7FF, reg_[0xD2] & 3});
    }
    prim_box_[0] = prim_box_[1] = 0; prim_box_[2] = prim_box_[3] = -1;
    // Interpolation (see ge_soft.hpp): record 3D draws' transforms, blend them on replay.
    float ix_world[12], ix_view[12], ix_proj[16], ix_bones[8][12];
    bool ix_blended = false;
    if (interp_ && !((reg_[0x12] >> 23) & 1)) {
        const PoseKey k{vaddr_, iaddr_, reg_[0x12], count};
        if (!replaying_) {
            XRec r{k, {}, {}, {}, {}, L.wt != 0};
            std::memcpy(r.world, world_, sizeof r.world); std::memcpy(r.view, view_, sizeof r.view);
            std::memcpy(r.proj, proj_, sizeof r.proj);
            if (L.wt) std::memcpy(r.bones, bones_, sizeof r.bones);
            xcur_.push_back(r);
            list_has_3d_ = true;
            g_drew_3d = true;
        } else {
            ++interp_draws_;
            for (std::size_t i = xcursor_, end = std::min(xprev_.size(), xcursor_ + 256); i < end; i++) {
                const PoseKey &a = xprev_[i].key;
                if (a.vaddr != k.vaddr || a.iaddr != k.iaddr || a.vtype != k.vtype || a.count != k.count) continue;
                const XRec &p = xprev_[i];
                std::memcpy(ix_world, world_, sizeof ix_world); std::memcpy(ix_view, view_, sizeof ix_view);
                std::memcpy(ix_proj, proj_, sizeof ix_proj); std::memcpy(ix_bones, bones_, sizeof ix_bones);
                if (blendable(ix_world, p.world)) blend_mat34(world_, ix_world, p.world, false);
                if (blendable(ix_view, p.view)) blend_mat34(view_, ix_view, p.view, false);
                for (int e = 0; e < 16; e++) proj_[e] = 0.5f * (ix_proj[e] + p.proj[e]);
                if (L.wt && p.skinned)
                    for (int b = 0; b < 8; b++)
                        if (blendable(ix_bones[b], p.bones[b])) blend_mat34(bones_[b], ix_bones[b], p.bones[b], false);
                ix_blended = true;
                xcursor_ = i + 1;
                ++interp_matched_;
                break;
            }
        }
    }
    struct RestoreInterp {
        SoftGe &g; bool on; float *w; float *v; float *p; float (*b)[12];
        ~RestoreInterp() {
            if (!on) return;
            std::memcpy(g.world_, w, sizeof(float) * 12); std::memcpy(g.view_, v, sizeof(float) * 12);
            std::memcpy(g.proj_, p, sizeof(float) * 16); std::memcpy(g.bones_, b, sizeof(float) * 96);
        }
    } restore_interp{*this, ix_blended, ix_world, ix_view, ix_proj, ix_bones};
    // Pose blending (see ge_soft.hpp): record in a real frame, blend in the extra one.
    float saved_bones[8][12], saved_world[12];
    bool bones_blended = false;
    if (L.wt && role_ == 1) {
        PoseRec r{{vaddr_, iaddr_, reg_[0x12], count}, {}, {}};
        std::memcpy(r.bones, bones_, sizeof bones_);
        std::memcpy(r.world, world_, sizeof r.world);
        pose_a_.push_back(r);
        // Diagnostics: is the pose predicted for the last extra frame this real frame's pose?
        for (std::size_t i = pose_check_cursor_, end = std::min(pose_b_pre_.size(), pose_check_cursor_ + 256); i < end; i++) {
            const PoseKey &b = pose_b_pre_[i].key;
            if (b.vaddr != r.key.vaddr || b.iaddr != r.key.iaddr || b.vtype != r.key.vtype || b.count != r.key.count) continue;
            pose_check_cursor_ = i + 1;
            ++pose_checked_;
            const int nw = int(((r.key.vtype >> 14) & 7) + 1);
            float md = 0, ms = 0;
            for (int bb = 0; bb < nw; bb++) for (int e = 0; e < 12; e++) md = std::max(md, std::fabs(pose_b_pre_[i].bones[bb][e] - r.bones[bb][e]));
            if (md < 1e-3f) ++pose_predicted_ok_;
            d_error_.push_back(md);
            if (i < pose_prev_a_.size()) {
                for (int bb = 0; bb < nw; bb++) for (int e = 0; e < 12; e++) ms = std::max(ms, std::fabs(pose_prev_a_[i].bones[bb][e] - r.bones[bb][e]));
                d_step_.push_back(ms);
            }
            break;
        }
    } else if (L.wt && role_ == 2 && !pose_a_.empty()) {
        ++pose_skinned_;
        const PoseKey k{vaddr_, iaddr_, reg_[0x12], count};
        for (std::size_t i = pose_cursor_, end = std::min(pose_a_.size(), pose_cursor_ + 256); i < end; i++) {
            const PoseKey &a = pose_a_[i].key;
            if (a.vaddr != k.vaddr || a.iaddr != k.iaddr || a.vtype != k.vtype || a.count != k.count) continue;
            std::memcpy(saved_bones, bones_, sizeof bones_);
            std::memcpy(saved_world, world_, sizeof saved_world);
            {   // diagnostics: the predicted next pose, compared with the next real frame
                PoseRec pr{k, {}, {}}; std::memcpy(pr.bones, bones_, sizeof bones_); pose_b_pre_.push_back(pr);
                float md = 0;
                for (int bb = 0; bb < L.nw; bb++) for (int e = 0; e < 12; e++) md = std::max(md, std::fabs(bones_[bb][e] - pose_a_[i].bones[bb][e]));
                d_effect_.push_back(md);
            }
            if (std::memcmp(bones_, pose_a_[i].bones, sizeof bones_) != 0) ++pose_changed_;
            for (int b = 0; b < 8; b++) {
                float cur[12]; std::memcpy(cur, bones_[b], sizeof cur);
                if (blendable(cur, pose_a_[i].bones[b])) blend_mat34(bones_[b], cur, pose_a_[i].bones[b], false);
            }
            // The body's rotation (world matrix) half way too; its position stays this frame's.
            if (blendable(world_, pose_a_[i].world)) {
                float cur[12]; std::memcpy(cur, world_, sizeof cur);
                blend_mat34(world_, cur, pose_a_[i].world, true);
            }
            bones_blended = true;
            pose_cursor_ = i + 1;
            ++pose_blended_;
            break;
        }
    }
    struct RestoreBones {
        bool on; float (*dst)[12]; float (*src)[12]; float *wdst; float *wsrc;
        ~RestoreBones() { if (on) { std::memcpy(dst, src, sizeof(float) * 96); std::memcpy(wdst, wsrc, sizeof(float) * 12); } }
    } restore_bones{bones_blended, bones_, saved_bones, world_, saved_world};
    std::vector<Vtx> v(count);
    std::uint32_t maxidx = 0;
    for (std::uint32_t i = 0; i < count; i++) {
        std::uint32_t idx = i;
        if (idxf == 1) idx = rt_.memory().load8(iaddr_ + i);
        else if (idxf == 2) idx = rt_.memory().load16(iaddr_ + 2 * i);
        maxidx = std::max(maxidx, idx);
        if (!fetch(idx, v[i])) return;
    }
    if (idxf) iaddr_ += count * (idxf == 1 ? 1 : 2);
    else vaddr_ += count * std::uint32_t(L.size * L.nm);
    if (reg_[0x1E] & 1) {
        // Texture coordinates inside a primitive stay within its vertices' range,
        // so this box bounds every texel the draw can sample.
        float box[4] = {1e30f, -1e30f, 1e30f, -1e30f};
        for (auto &p : v) { box[0] = std::min(box[0], p.u); box[1] = std::max(box[1], p.u); box[2] = std::min(box[2], p.v); box[3] = std::max(box[3], p.v); }
        load_texture(box);
    }
    push_state();
    const bool clip = !L.through;
    switch (type) {
    case 0: for (auto &p : v) { Vtx q = p; if (clip) project(q); Vtx r = q; r.x += 1; r.y += 1; sprite(q, r); } break;
    case 1: for (std::uint32_t i = 1; i < count; i += 2) line(v[i - 1], v[i]); break;
    case 2: for (std::uint32_t i = 1; i < count; i++) line(v[i - 1], v[i]); break;
    case 3: for (std::uint32_t i = 2; i < count; i += 3) triangle(v[i - 2], v[i - 1], v[i], clip); break;
    case 4: for (std::uint32_t i = 2; i < count; i++)
                (i & 1) ? triangle(v[i - 1], v[i - 2], v[i], clip) : triangle(v[i - 2], v[i - 1], v[i], clip);
            break;
    case 5: for (std::uint32_t i = 2; i < count; i++) triangle(v[0], v[i - 1], v[i], clip); break;
    case 6: for (std::uint32_t i = 1; i < count; i += 2) {
                Vtx a = v[i - 1], b = v[i];
                if (clip) { project(a); project(b); }
                sprite(a, b);
            }
            break;
    default: break;                                          // 7: reserved
    }
}

void SoftGe::project(Vtx &v) const {
    float iw = std::fabs(v.w) > 1e-7f ? 1.f / v.w : 1e7f;
    float offx = float(reg_[0x4C] & 0xFFFF) / 16.f, offy = float(reg_[0x4D] & 0xFFFF) / 16.f;
    v.x = v.x * iw * f24(reg_[0x42]) + f24(reg_[0x45]) - offx;
    v.y = v.y * iw * f24(reg_[0x43]) + f24(reg_[0x46]) - offy;
    v.z = v.z * iw * f24(reg_[0x44]) + f24(reg_[0x47]);
    v.w = iw;
}

template <class F> void SoftGe::shade_span(const DrawState &S, int y, int x0, int x1, F &&attr) {
    if (x1 < x0) return;
    auto &m = rt_.memory();
    std::uint32_t fbp = ((((S.R[0x9D] >> 16) & 0xFF) << 24) | (S.R[0x9C] & 0xFFFFFF)) & 0x0FFFFFFFu;
    if (fbp < 0x04000000u) fbp |= 0x04000000u;
    std::uint32_t fbw = S.R[0x9D] & 0x7FF, fmt = S.R[0xD2] & 3, bpp = fmt == 3 ? 4 : 2;
    std::uint32_t zbp = ((((S.R[0x9F] >> 16) & 0xFF) << 24) | (S.R[0x9E] & 0xFFFFFF)) & 0x0FFFFFFFu;
    if (zbp < 0x04000000u) zbp |= 0x04000000u;
    std::uint32_t zbw = S.R[0x9F] & 0x7FF;
    if (!fbw) return;
    std::uint32_t n = std::uint32_t(x1 - x0 + 1);
    std::uint32_t row = fbp + (std::uint32_t(y) * fbw + std::uint32_t(x0)) * bpp;
    std::uint32_t zrow = zbp + (std::uint32_t(y) * zbw + std::uint32_t(x0)) * 2;
    if (!m.contains(row, n * bpp)) return;
    thread_local std::vector<std::uint8_t> row_, zrow_;          // per render thread
    std::uint64_t npix = 0;
    row_.resize(n * bpp);
    m.copy_out(row, std::span<std::uint8_t>(row_.data(), row_.size()));
    const bool clear = S.R[0xD3] & 1;
    const bool ztest = !clear && (S.R[0x23] & 1) && !kNoZTest;
    const bool zwrite = clear ? (S.R[0xD3] >> 10) & 1 : (ztest && !(S.R[0xE7] & 1));
    const bool zio = (ztest || zwrite) && zbw && m.contains(zrow, n * 2);
    if (zio) { zrow_.resize(n * 2); m.copy_out(zrow, std::span<std::uint8_t>(zrow_.data(), zrow_.size())); }
    // ---- per-draw state, decided once instead of per pixel
    // Logic op NOOP (0x28 on, 5 in 0xE6): the colour stays, depth is still written.
    const bool color_kept = (S.R[0x28] & 1) && (S.R[0xE6] & 0xF) == 5;
    const std::uint32_t keep_mask = (S.R[0xE8] & 0xFFFFFF) | ((S.R[0xE9] & 0xFF) << 24) | (color_kept ? 0xFFFFFFu : 0u);
    std::uint32_t clear_keep = 0;
    if (!((S.R[0xD3] >> 8) & 1)) clear_keep |= 0x00FFFFFFu;
    if (!((S.R[0xD3] >> 9) & 1)) clear_keep |= 0xFF000000u;
    const std::uint32_t ztf = S.R[0xDE] & 7;
    const bool tex_on = S.R[0x1E] & 1;
    const std::uint32_t tf = S.R[0xC9] & 7;
    const bool ta = (S.R[0xC9] >> 8) & 1, tdouble = (S.R[0xC9] >> 16) & 1;
    const int envr = int(S.R[0xCA] & 255), envg = int((S.R[0xCA] >> 8) & 255), envb = int((S.R[0xCA] >> 16) & 255);
    // Texture filtering setting overrides the game's choice (0 keeps it).
    const bool bilinear = g_texture_filter == 1 ? false : g_texture_filter == 2 ? true : bool((S.R[0xC6] >> 8) & 1);
    const bool clu = S.R[0xC7] & 1, clv = (S.R[0xC7] >> 8) & 1;
    const int tw = S.tw, th = S.th;
    const std::uint32_t *tp = S.texp;
    const bool atest = S.R[0x22] & 1;
    const std::uint32_t at_func = S.R[0xDB] & 7, at_mask = (S.R[0xDB] >> 16) & 255;
    const int at_ref = int(((S.R[0xDB] >> 8) & 255) & at_mask);
    // Colour test (CTE 0x27; CTST 0xD8 function, CREF 0xD9, CMSK 0xDA): Symphony of the Night's
    // PS1 emulation drops the PS1's transparent colour (black) with it.
    const bool ctest = (S.R[0x27] & 1) && (S.R[0xD8] & 3) != 1;
    const std::uint32_t ct_func = S.R[0xD8] & 3, ct_mask = S.R[0xDA] & 0xFFFFFFu, ct_ref = S.R[0xD9] & ct_mask;
    const bool blend = S.R[0x21] & 1;
    const std::uint32_t bsrc = S.R[0xDF] & 15, bdst = (S.R[0xDF] >> 4) & 15, beq = (S.R[0xDF] >> 8) & 7;
    const std::uint32_t fixa = S.R[0xE0], fixb = S.R[0xE1];
    // The two modes this game uses almost everywhere get dedicated paths.
    const int blend_kind = (bsrc == 2 && bdst == 3 && beq == 0) ? 1 : (bsrc == 2 && bdst == 10 && beq == 0) ? 2 : 0;
    const int fbr = int(fixb & 255), fbg = int((fixb >> 8) & 255), fbb = int((fixb >> 16) & 255);
    auto factor = [](std::uint32_t f, bool src, int ch, const int *sc, const int *dc, int a, int da, std::uint32_t fix) -> int {
        switch (f) {
        case 0: return src ? dc[ch] : sc[ch];
        case 1: return 255 - (src ? dc[ch] : sc[ch]);
        case 2: return a; case 3: return 255 - a; case 4: return da; case 5: return 255 - da;
        case 6: return std::min(255, 2 * a); case 7: return std::min(255, 2 * (255 - a));
        case 8: return std::min(255, 2 * da); case 9: return std::min(255, 2 * (255 - da));
        default: return int((fix >> (8 * ch)) & 255);
        }
    };
    bool dirty = false, zdirty = false;
    // Stencil: stored in the framebuffer's alpha bits (8888: 8, 4444: 4, 5551: 1;
    // 565 has none). Pipeline order: alpha test, stencil test, depth test, blend.
    const bool stest = !clear && (S.R[0x24] & 1) && fmt != 0;
    const std::uint32_t sfunc = S.R[0xDC] & 7;
    const int sref = int((S.R[0xDC] >> 8) & 255), smask = int((S.R[0xDC] >> 16) & 255);
    const int s_fail = int(S.R[0xDD] & 7), s_zfail = int((S.R[0xDD] >> 8) & 7), s_zpass = int((S.R[0xDD] >> 16) & 7);
    const int smax = fmt == 3 ? 255 : fmt == 2 ? 15 : 1;
    const std::uint32_t amask8 = S.R[0xE9] & 0xFF;              // alpha (stencil) write mask: 1 bits are kept
    auto stencil_get = [&](std::uint32_t d) { int a8 = int(d >> 24); return fmt == 3 ? a8 : fmt == 2 ? (a8 >> 4) : (a8 >> 7); };
    auto stencil_a8 = [&](int v) { return fmt == 3 ? v : fmt == 2 ? v * 17 : (v ? 255 : 0); };
    auto sop = [&](int op, int v) {
        switch (op) {
        case 0: return v;                                   // keep
        case 1: return 0;                                   // zero
        case 2: return sref & smax;                         // replace with ref
        case 3: return (~v) & smax;                         // invert
        case 4: return std::min(v + 1, smax);               // increment (saturating)
        case 5: return std::max(v - 1, 0);                  // decrement (saturating)
        default: return v;
        }
    };
    auto stencil_put = [&](std::uint8_t *cp, std::uint32_t d, int v) {   // write only the stencil bits
        std::uint32_t a8 = ((d >> 24) & amask8) | (std::uint32_t(stencil_a8(v)) & ~amask8 & 0xFFu);
        std::uint32_t nd = (d & 0x00FFFFFFu) | (a8 << 24);
        if (bpp == 4) cp[3] = std::uint8_t(a8);
        else { std::uint32_t e = encode16(fmt, nd); cp[0] = std::uint8_t(e); cp[1] = std::uint8_t(e >> 8); }
        dirty = true;
    };
    for (std::uint32_t i = 0; i < n; i++) {
        Vtx px;
        if (!attr(x0 + int(i), px)) continue;
        int z = std::clamp(int(px.z), 0, 65535);
        std::uint16_t *zp = zio ? reinterpret_cast<std::uint16_t *>(zrow_.data()) + i : nullptr;
        std::uint8_t *cp = row_.data() + i * bpp;
        std::uint32_t dst = bpp == 4 ? (cp[0] | (cp[1] << 8) | (cp[2] << 16) | (std::uint32_t(cp[3]) << 24))
                                     : expand16(fmt, std::uint32_t(cp[0] | (cp[1] << 8)));
        int r = int(px.r), g = int(px.g), b = int(px.b), a = int(px.a);
        std::uint32_t out;
        if (clear) {
            out = (dst & clear_keep) | (pack(r, g, b, a) & ~clear_keep);
        } else {
            if (!stest && ztest && zp && !cmp(ztf, z, *zp)) continue;   // early depth test (no stencil)
            if (tex_on) {
                int tr, tg, tb, tA;
                if (bilinear) {                                // 8-bit fixed-point weights
                    float fx = px.u * float(tw) - 0.5f, fy = px.v * float(th) - 0.5f;
                    int ix = int(fx), iy = int(fy);
                    ix -= float(ix) > fx; iy -= float(iy) > fy;    // exact floor
                    int wx = int((fx - float(ix)) * 256.f), wy = int((fy - float(iy)) * 256.f);
                    auto wrapx = [&](int x) { return clu ? std::clamp(x, 0, tw - 1) : (x & (tw - 1)); };
                    auto wrapy = [&](int y) { return clv ? std::clamp(y, 0, th - 1) : (y & (th - 1)); };
                    int xa = wrapx(ix), xb = wrapx(ix + 1), ya = wrapy(iy), yb = wrapy(iy + 1);
                    std::uint32_t c00 = tp[std::size_t(ya) * std::size_t(tw) + std::size_t(xa)], c10 = tp[std::size_t(ya) * std::size_t(tw) + std::size_t(xb)];
                    std::uint32_t c01 = tp[std::size_t(yb) * std::size_t(tw) + std::size_t(xa)], c11 = tp[std::size_t(yb) * std::size_t(tw) + std::size_t(xb)];
                    auto ch = [&](int sh) {
                        int t0 = int((c00 >> sh) & 255) * (256 - wx) + int((c10 >> sh) & 255) * wx;
                        int t1 = int((c01 >> sh) & 255) * (256 - wx) + int((c11 >> sh) & 255) * wx;
                        return (t0 * (256 - wy) + t1 * wy) >> 16;
                    };
                    tr = ch(0); tg = ch(8); tb = ch(16); tA = ch(24);
                } else {                                       // nearest, integer indexing
                    const float nfx = px.u * float(tw), nfy = px.v * float(th);
                    int ix = int(nfx), iy = int(nfy);
                    ix -= float(ix) > nfx; iy -= float(iy) > nfy;  // exact floor
                    ix = clu ? std::clamp(ix, 0, tw - 1) : (ix & (tw - 1));
                    iy = clv ? std::clamp(iy, 0, th - 1) : (iy & (th - 1));
                    std::uint32_t c = tp[std::size_t(iy) * std::size_t(tw) + std::size_t(ix)];
                    tr = int(c & 255); tg = int((c >> 8) & 255); tb = int((c >> 16) & 255); tA = int(c >> 24);
                }
                switch (tf) {
                case 0: r = r * tr / 255; g = g * tg / 255; b = b * tb / 255; if (ta) a = a * tA / 255; break;
                case 1: if (ta) { r = (r * (255 - tA) + tr * tA) / 255; g = (g * (255 - tA) + tg * tA) / 255; b = (b * (255 - tA) + tb * tA) / 255; }
                        else { r = tr; g = tg; b = tb; } break;
                case 2: r = (r * (255 - tr) + envr * tr) / 255; g = (g * (255 - tg) + envg * tg) / 255;
                        b = (b * (255 - tb) + envb * tb) / 255; if (ta) a = a * tA / 255; break;
                case 3: r = tr; g = tg; b = tb; if (ta) a = tA; break;
                default: r += tr; g += tg; b += tb; if (ta) a = a * tA / 255; break;
                }
                if (tdouble) { r *= 2; g *= 2; b *= 2; }
            }
            r = std::clamp(r, 0, 255); g = std::clamp(g, 0, 255); b = std::clamp(b, 0, 255); a = std::clamp(a, 0, 255);
            if (ctest) {
                const std::uint32_t rgb = (std::uint32_t(r) | (std::uint32_t(g) << 8) | (std::uint32_t(b) << 16)) & ct_mask;
                if (ct_func == 0 || (ct_func == 2) != (rgb == ct_ref)) continue;
            }
            if (atest && !cmp(at_func, int(std::uint32_t(a) & at_mask), at_ref)) continue;
            int snew = 0;
            if (stest) {
                const int sv = stencil_get(dst);
                if (!cmp(sfunc, sref & smask, sv & smask)) { stencil_put(cp, dst, sop(s_fail, sv)); continue; }
                if (ztest && zp && !cmp(ztf, z, *zp)) { stencil_put(cp, dst, sop(s_zfail, sv)); continue; }
                snew = sop(s_zpass, sv);
            }
            if (blend && blend_kind == 1) {                   // src*a + dst*(1-a)
                const int ia = 255 - a;
                r = r * a / 255 + int(dst & 255) * ia / 255;
                g = g * a / 255 + int((dst >> 8) & 255) * ia / 255;
                b = b * a / 255 + int((dst >> 16) & 255) * ia / 255;
            } else if (blend && blend_kind == 2) {            // src*a + dst*fix
                r = r * a / 255 + int(dst & 255) * fbr / 255;
                g = g * a / 255 + int((dst >> 8) & 255) * fbg / 255;
                b = b * a / 255 + int((dst >> 16) & 255) * fbb / 255;
            } else if (blend) {
                int dc[3] = {int(dst & 255), int((dst >> 8) & 255), int((dst >> 16) & 255)}, da = int(dst >> 24);
                int sc[3] = {r, g, b}, res[3];
                for (int ch = 0; ch < 3; ch++) {
                    int sv = sc[ch] * factor(bsrc, true, ch, sc, dc, a, da, fixa) / 255;
                    int dv = dc[ch] * factor(bdst, false, ch, sc, dc, a, da, fixb) / 255;
                    switch (beq) {
                    case 0: res[ch] = sv + dv; break; case 1: res[ch] = sv - dv; break; case 2: res[ch] = dv - sv; break;
                    case 3: res[ch] = std::min(sc[ch], dc[ch]); break; case 4: res[ch] = std::max(sc[ch], dc[ch]); break;
                    default: res[ch] = std::abs(sc[ch] - dc[ch]);
                    }
                }
                r = res[0]; g = res[1]; b = res[2];
            }
            // The alpha bits are the stencil buffer: with the stencil test off they are
            // left as they are (only clears and stencil operations change them).
            out = (dst & keep_mask) | (pack(r, g, b, stest ? stencil_a8(snew) : int(dst >> 24)) & ~keep_mask);
        }
        if (bpp == 4) { cp[0] = std::uint8_t(out); cp[1] = std::uint8_t(out >> 8); cp[2] = std::uint8_t(out >> 16); cp[3] = std::uint8_t(out >> 24); }
        else { std::uint32_t e = encode16(fmt, out); cp[0] = std::uint8_t(e); cp[1] = std::uint8_t(e >> 8); }
        dirty = true; ++npix;
        if (zwrite && zp) { *zp = std::uint16_t(z); zdirty = true; }
    }
    if (dirty) m.copy_in(row, std::span<const std::uint8_t>(row_.data(), row_.size()));
    if (zdirty) m.copy_in(zrow, std::span<const std::uint8_t>(zrow_.data(), zrow_.size()));
    if (npix) std::atomic_ref<std::uint64_t>(stats.pixels).fetch_add(npix, std::memory_order_relaxed);
}

void SoftGe::triangle(Vtx a, Vtx b, Vtx c, bool clip) {
    ++stats.triangles;
    if (!clip) { push_job({0, cur_state_, {a, b, c}}); return; }
    // clip against the near plane (z > -w) and w > 0
    std::vector<Vtx> poly{a, b, c}, outp;
    auto dist = [](const Vtx &v) { return std::min(v.z + v.w, v.w - 1e-5f); };
    for (std::size_t i = 0; i < poly.size(); i++) {
        const Vtx &p = poly[i], &q = poly[(i + 1) % poly.size()];
        float dp = dist(p), dq = dist(q);
        if (dp >= 0) outp.push_back(p);
        if ((dp >= 0) != (dq >= 0)) {
            float t = dp / (dp - dq);
            Vtx r;
            const float *P = &p.x, *Q = &q.x; float *R = &r.x;
            for (int k = 0; k < 10; k++) R[k] = P[k] + (Q[k] - P[k]) * t;
            outp.push_back(r);
        }
    }
    if (outp.size() < 3) return;
    for (auto &p : outp) project(p);
    for (std::size_t i = 2; i < outp.size(); i++) push_job({0, cur_state_, {outp[0], outp[i - 1], outp[i]}});
}

std::uint32_t SoftGe::read_fb(std::uint32_t) const { return 0; }

void SoftGe::raster_triangle(const DrawState &S, const Vtx &a0, const Vtx &b0, const Vtx &c0, int band, int nb) {
    Vtx a = a0, b = b0, c = c0;
    float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    if (std::fabs(area) < 1e-6f) return;
    const bool through = (S.R[0x12] >> 23) & 1, clear = S.R[0xD3] & 1;
    if (!kNoCull && !through && !clear && (S.R[0x1D] & 1)) {
        // Winding in screen space (y grows downward); CULL mode 0 culls the faces
        // with positive area here. Verified on game frames: the opposite choice
        // culled stage backdrops and showed the inside of character models.
        bool positive = area > 0;
        if (positive == ((S.R[0x9B] & 1) == 0)) return;
    }
    const bool flat = !(S.R[0x50] & 1) || clear;
    // perspective: premultiply attributes by 1/w (w holds 1/w after projection)
    auto pre = [&](Vtx &v) { v.u *= v.w; v.v *= v.w; v.r *= v.w; v.g *= v.w; v.b *= v.w; v.a *= v.w; };
    if (!through) { pre(a); pre(b); pre(c); }
    int sx1 = int(S.R[0xD4] & 0x3FF), sy1 = int((S.R[0xD4] >> 10) & 0x3FF);
    int sx2 = int(S.R[0xD5] & 0x3FF), sy2 = int((S.R[0xD5] >> 10) & 0x3FF);
    int minx = std::max(sx1, int(std::floor(std::min({a.x, b.x, c.x}))));
    int maxx = std::min(sx2, int(std::ceil(std::max({a.x, b.x, c.x}))));
    int miny = std::max(sy1, int(std::floor(std::min({a.y, b.y, c.y}))));
    int maxy = std::min(sy2, int(std::ceil(std::max({a.y, b.y, c.y}))));
    const float inv = 1.f / area;
    // Attribute planes f(x, y) = dx*x + dy*y + c, from the values at a, b, c.
    struct Plane { float dx, dy, c; };
    auto plane = [&](float fa, float fb, float fc) {
        Plane p;
        p.dx = ((fb - fa) * (c.y - a.y) - (fc - fa) * (b.y - a.y)) * inv;
        p.dy = ((fc - fa) * (b.x - a.x) - (fb - fa) * (c.x - a.x)) * inv;
        p.c = fa - p.dx * a.x - p.dy * a.y;
        return p;
    };
    const Plane W0 = plane(1, 0, 0), W1 = plane(0, 1, 0);          // barycentric weights of a and b
    const Plane PZ = plane(a.z, b.z, c.z);
    const Plane PW = plane(a.w, b.w, c.w), PU = plane(a.u, b.u, c.u), PV = plane(a.v, b.v, c.v);
    const Plane PR = plane(a.r, b.r, c.r), PG = plane(a.g, b.g, c.g), PB = plane(a.b, b.b, c.b), PA = plane(a.a, b.a, c.a);
    float fr = c.r, fg = c.g, fb = c.b, fa = c.a;                    // flat shading: last vertex
    if (flat && !through) { float f = 1.f / c.w; fr *= f; fg *= f; fb *= f; fa *= f; }
    auto row_fn = [&](int y) {
        const float py = float(y) + 0.5f;
        // Row span: each weight w_i(x) = dx*x + row_i must be >= 0.
        const float r0 = W0.dy * py + W0.c, r1 = W1.dy * py + W1.c, r2 = 1.f - r0 - r1;
        const float d2 = -W0.dx - W1.dx;
        float lo = float(minx) + 0.5f, hi = float(maxx) + 0.5f;
        bool empty = false;
        auto clip = [&](float dx, float r) {
            if (dx > 0) lo = std::max(lo, -r / dx);
            else if (dx < 0) hi = std::min(hi, -r / dx);
            else if (r < 0) empty = true;
        };
        clip(W0.dx, r0); clip(W1.dx, r1); clip(d2, r2);
        if (empty || lo > hi + 1.f) return;
        const int x0 = std::max(minx, int(std::floor(lo - 0.5f)) - 1), x1 = std::min(maxx, int(std::ceil(hi - 0.5f)) + 1);
        const float zr = PZ.dy * py + PZ.c, wr = PW.dy * py + PW.c, ur = PU.dy * py + PU.c, vr = PV.dy * py + PV.c;
        const float rr = PR.dy * py + PR.c, gr = PG.dy * py + PG.c, br = PB.dy * py + PB.c, ar = PA.dy * py + PA.c;
        shade_span(S, y, x0, x1, [&](int x, Vtx &p) {
            const float xc = float(x) + 0.5f;
            const float w0 = W0.dx * xc + r0, w1 = W1.dx * xc + r1, w2 = 1.f - w0 - w1;
            if (w0 < 0 || w1 < 0 || w2 < 0) return false;
            p.z = PZ.dx * xc + zr;
            const float k = through ? 1.f : 1.f / (PW.dx * xc + wr);
            p.u = (PU.dx * xc + ur) * k;
            p.v = (PV.dx * xc + vr) * k;
            if (flat) { p.r = fr; p.g = fg; p.b = fb; p.a = fa; }
            else {
                p.r = (PR.dx * xc + rr) * k; p.g = (PG.dx * xc + gr) * k;
                p.b = (PB.dx * xc + br) * k; p.a = (PA.dx * xc + ar) * k;
            }
            return true;
        });
    };
    for (int y = miny + (((band - miny) % nb) + nb) % nb; y <= maxy; y += nb) row_fn(y);
}

void SoftGe::sprite(const Vtx &a, const Vtx &b) {
    ++stats.sprites;
    Job j{1, cur_state_, {a, b, b}};
    push_job(j);
}

void SoftGe::raster_sprite(const DrawState &S, const Vtx &a, const Vtx &b, int band, int nb) {
    int sx1 = int(S.R[0xD4] & 0x3FF), sy1 = int((S.R[0xD4] >> 10) & 0x3FF);
    int sx2 = int(S.R[0xD5] & 0x3FF), sy2 = int((S.R[0xD5] >> 10) & 0x3FF);
    float x0 = std::min(a.x, b.x), x1 = std::max(a.x, b.x), y0 = std::min(a.y, b.y), y1 = std::max(a.y, b.y);
    float u0 = a.x <= b.x ? a.u : b.u, u1 = a.x <= b.x ? b.u : a.u;
    float v0 = a.y <= b.y ? a.v : b.v, v1 = a.y <= b.y ? b.v : a.v;
    int ix0 = std::max(sx1, int(x0)), ix1 = std::min(sx2, int(x1) - 1);
    int iy0 = std::max(sy1, int(y0)), iy1 = std::min(sy2, int(y1) - 1);
    float dx = x1 - x0 > 0 ? x1 - x0 : 1, dy = y1 - y0 > 0 ? y1 - y0 : 1;
    auto row_fn = [&](int y) {
        float fy = (float(y) + 0.5f - y0) / dy;
        shade_span(S, y, ix0, ix1, [&](int x, Vtx &p) {
            float fx = (float(x) + 0.5f - x0) / dx;
            p.u = u0 + (u1 - u0) * fx; p.v = v0 + (v1 - v0) * fy;
            p.z = b.z; p.r = b.r; p.g = b.g; p.b = b.b; p.a = b.a;
            return true;
        });
    };
    for (int y = iy0 + (((band - iy0) % nb) + nb) % nb; y <= iy1; y += nb) row_fn(y);
}

void SoftGe::line(const Vtx &a0, const Vtx &b0) {
    flush();
    const DrawState S{reg_, tex_, tex_w, tex_h};
    Vtx a = a0, b = b0;
    if (!((reg_[0x12] >> 23) & 1)) { project(a); project(b); }
    int steps = int(std::max(std::fabs(b.x - a.x), std::fabs(b.y - a.y))) + 1;
    for (int i = 0; i < steps; i++) {
        float t = steps > 1 ? float(i) / float(steps - 1) : 0.f;
        int x = int(a.x + (b.x - a.x) * t), y = int(a.y + (b.y - a.y) * t);
        shade_span(S, y, x, x, [&](int, Vtx &p) {
            p.z = a.z + (b.z - a.z) * t; p.u = a.u + (b.u - a.u) * t; p.v = a.v + (b.v - a.v) * t;
            p.r = b.r; p.g = b.g; p.b = b.b; p.a = b.a;
            return true;
        });
    }
}

// ---------------------------------------------------------------- textures
void SoftGe::load_texture(const float *uv_box) {
    if (!tex_dirty_ || !(reg_[0x1E] & 1)) return;
    tex_dirty_ = false;
    wait_async();                                               // the cache / VRAM may still be in use
    // Decoding may rewrite or evict textures queued jobs use, and VRAM textures
    // must see all earlier drawing: finish the queue first. Cache hits below
    // re-flush harmlessly (empty queue) only when a decode happened.
    auto t0 = std::chrono::steady_clock::now();
    struct Timer { std::chrono::steady_clock::time_point t; double &acc;
        const double &fl; double fl0;                            // exclusive of flushes triggered by the texture read
        ~Timer() { acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() - (fl - fl0); } } timer{t0, stats.tex_ms, stats.flush_ms, stats.flush_ms};
    auto &m = rt_.memory();
    std::uint32_t fmt = reg_[0xC3] & 0xF;
    tex_w = 1 << (reg_[0xB8] & 0xF); tex_h = 1 << ((reg_[0xB8] >> 8) & 0xF);
    std::uint32_t a = ((((reg_[0xA8] >> 16) & 0xFF) << 24) | (reg_[0xA0] & 0xFFFFFF)) & 0x0FFFFFFFu;
    std::uint32_t bufw = std::max<std::uint32_t>(reg_[0xA8] & 0xFFFF, 1);
    bool swz = reg_[0xC2] & 1;
    tex_ = tex_fallback_.data(); tex_w = tex_h = 1; tex_id_ = 1; gpu_vram_addr_ = 0;
    static const int kBpp[16] = {16, 16, 16, 32, 4, 8, 16, 32, 0, 0, 0, 0, 0, 0, 0, 0};
    int bpp = kBpp[fmt];
    if (!bpp) { ++stats.unsupported_tex; return; }             // DXT: magenta until implemented
    int w = 1 << (reg_[0xB8] & 0xF), h = 1 << ((reg_[0xB8] >> 8) & 0xF);
    std::uint32_t rowbytes = bufw * std::uint32_t(bpp) / 8;
    // VRAM colour texture (no palette, not swizzled): refresh only the sampled region.
    if (uv_box && a >= 0x04000000u && a < 0x04200000u && fmt <= 3 && !swz) {
        int x0 = int(std::floor(uv_box[0] * float(w))) - 1, x1 = int(std::ceil(uv_box[1] * float(w))) + 1;
        int y0 = int(std::floor(uv_box[2] * float(h))) - 1, y1 = int(std::ceil(uv_box[3] * float(h))) + 1;
        bool clu = reg_[0xC7] & 1, clv = (reg_[0xC7] >> 8) & 1;
        if (!clu && (x0 < 0 || x1 >= w)) { x0 = 0; x1 = w - 1; }   // repeating: may sample anywhere
        if (!clv && (y0 < 0 || y1 >= h)) { y0 = 0; y1 = h - 1; }
        x0 = std::clamp(x0, 0, w - 1); x1 = std::clamp(x1, 0, w - 1);
        y0 = std::clamp(y0, 0, h - 1); y1 = std::clamp(y1, 0, h - 1);
        // An 8888 texture inside a framebuffer the GPU holds: sampled there (a GPU-side
        // copy at the draw), no download and no wait.
        if (gpu_ && fmt == 3 && gpu_->holds(a, bufw)) {
            tex_ = tex_fallback_.data(); tex_w = w; tex_h = h; tex_id_ = 0;
            gpu_vram_addr_ = a; gpu_vram_bufw_ = bufw;
            tex_dirty_ = true;
            ++stats.tex_gpu_vram;
            return;
        }
        std::array<std::uint32_t, 5> key{a, fmt, std::uint32_t(w), std::uint32_t(h), bufw};
        const std::uint32_t tbpp = std::uint32_t(bpp) / 8;
        if (vram_valid_ && key == vram_key_ && vram_tex_.size() == std::size_t(w) * std::size_t(h) &&
            x0 >= vram_box_[0] && x1 <= vram_box_[1] && y0 >= vram_box_[2] && y1 <= vram_box_[3] &&
            !vram_written_since(a, bufw, tbpp, x0, y0, x1, y1, vram_fetch_gen_)) {
            tex_ = vram_tex_.data(); tex_w = w; tex_h = h; tex_id_ = vram_serial_;   // unchanged since the last read: reuse, no flush
            tex_dirty_ = true;
            ++stats.tex_vram_reuse;
            return;
        }
        flush();                                                // earlier drawing must reach VRAM first
        if (gpu_) gpu_->sync(m, a, a + std::uint32_t(h) * rowbytes);   // (and GPU-resident drawing)
        if (key != vram_key_ || vram_tex_.size() != std::size_t(w) * std::size_t(h)) {
            vram_key_ = key; vram_tex_.assign(std::size_t(w) * std::size_t(h), 0);
            vram_box_[0] = 0; vram_box_[1] = -1; vram_box_[2] = 0; vram_box_[3] = -1;
        }
        // Unchanged texture, but this draw samples outside what was read (e.g. the strips
        // of a full-screen distortion): read all of it once, later draws reuse it. A
        // texture that was written (feedback) is read only where this draw samples.
        if (vram_valid_ && key == vram_key_ && vram_box_[1] >= vram_box_[0] &&
            !vram_written_since(a, bufw, tbpp, vram_box_[0], vram_box_[2], vram_box_[1], vram_box_[3], vram_fetch_gen_) &&
            !vram_written_since(a, bufw, tbpp, x0, y0, x1, y1, vram_fetch_gen_)) {
            x0 = 0; x1 = w - 1; y0 = 0; y1 = h - 1;
        }
        vram_box_[0] = x0; vram_box_[1] = x1; vram_box_[2] = y0; vram_box_[3] = y1;
        vram_fetch_gen_ = vram_gen_;
        vram_valid_ = true;
        const std::uint32_t bytes = std::uint32_t(bpp) / 8;
        std::vector<std::uint8_t> row(std::size_t(x1 - x0 + 1) * bytes);
        for (int y = y0; y <= y1; y++) {
            std::uint32_t src = a + std::uint32_t(y) * rowbytes + std::uint32_t(x0) * bytes;
            if (!m.contains(src, std::uint32_t(row.size()))) continue;
            m.copy_out(src, std::span<std::uint8_t>(row.data(), row.size()));
            std::uint32_t *dst = vram_tex_.data() + std::size_t(y) * std::size_t(w) + std::size_t(x0);
            for (int x = 0; x <= x1 - x0; x++) {
                const std::uint8_t *p = row.data() + std::size_t(x) * bytes;
                dst[x] = fmt == 3 ? (p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24))
                                  : expand16(fmt, std::uint32_t(p[0] | (p[1] << 8)));
            }
        }
        vram_serial_ = ++tex_serial_;
        tex_ = vram_tex_.data(); tex_w = w; tex_h = h; tex_id_ = vram_serial_;
        tex_dirty_ = true;                                      // VRAM changes between draws: refresh every time
        ++stats.tex_partial;
        return;
    }
    std::uint32_t total = rowbytes * std::uint32_t(h);
    if (swz) total = ((rowbytes + 15) / 16) * 16 * ((std::uint32_t(h) + 7) / 8 * 8);
    if (!m.contains(a, total)) return;
    std::uint32_t cf = reg_[0xC5];
    const bool paletted = fmt >= 4;
    std::array<std::uint32_t, 7> key{a, fmt, std::uint32_t(w) | (std::uint32_t(h) << 16), bufw, swz ? 1u : 0u, paletted ? cf : 0u, total};
    if (gpu_ && a >= 0x04000000u && a < 0x04200000u) { flush(); gpu_->sync(m, a, a + total); }   // GPU-newer VRAM
    std::vector<std::uint8_t> raw(total);
    m.copy_out(a, std::span<std::uint8_t>(raw.data(), raw.size()));
    auto it = tex_cache_.find(key);
    if (it != tex_cache_.end() && it->second.raw == raw &&
        (!paletted || std::memcmp(it->second.clut.data(), clut_, sizeof clut_) == 0)) {
        it->second.used = ++tex_tick_;
        tex_ = it->second.px.data(); tex_w = w; tex_h = h; tex_id_ = it->second.serial;
        ++stats.tex_hits;
        return;
    }
    flush();                                                   // about to decode: queued jobs may use cached pixels
    if (tex_cache_.size() >= 96) {                             // evict the least recently used
        auto old = tex_cache_.begin();
        for (auto i = tex_cache_.begin(); i != tex_cache_.end(); ++i) if (i->second.used < old->second.used) old = i;
        tex_cache_.erase(old);
    }
    TexEntry &e = tex_cache_[key];
    e.raw = std::move(raw);
    e.clut.assign(clut_, clut_ + (paletted ? sizeof clut_ : 0));
    e.used = ++tex_tick_;
    e.px.assign(std::size_t(w) * std::size_t(h), pack(255, 0, 255, 255));
    ++stats.tex_decodes;
    const std::vector<std::uint8_t> &rw = e.raw;
    auto clut = [&](std::uint32_t idx) {
        idx = ((idx >> ((cf >> 2) & 31)) & ((cf >> 8) & 255)) | (((cf >> 16) & 31) << 4);
        if ((cf & 3) == 3) { idx &= 255; const std::uint8_t *p = clut_ + idx * 4; return std::uint32_t(p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24)); }
        idx &= 511; const std::uint8_t *p = clut_ + idx * 2; return expand16(cf & 3, std::uint32_t(p[0] | (p[1] << 8)));
    };
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            std::uint32_t xb = std::uint32_t(x) * std::uint32_t(bpp) / 8;
            std::uint32_t off = swz ? ((std::uint32_t(y) / 8) * (rowbytes / 16) + xb / 16) * 128 + (std::uint32_t(y) % 8) * 16 + xb % 16
                                    : std::uint32_t(y) * rowbytes + xb;
            if (off + (bpp >= 8 ? bpp / 8 : 1) > rw.size()) continue;
            const std::uint8_t *p = rw.data() + off;
            std::uint32_t c;
            switch (fmt) {
            case 0: case 1: case 2: c = expand16(fmt, std::uint32_t(p[0] | (p[1] << 8))); break;
            case 3: c = p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); break;
            case 4: c = clut((x & 1) ? (p[0] >> 4) : (p[0] & 15)); break;
            case 5: c = clut(p[0]); break;
            case 6: c = clut(std::uint32_t(p[0] | (p[1] << 8))); break;
            default: c = clut(p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24)); break;
            }
            e.px[std::size_t(y) * std::size_t(w) + std::size_t(x)] = c;
        }
    }
    e.serial = ++tex_serial_;
    tex_ = e.px.data(); tex_w = w; tex_h = h; tex_id_ = e.serial;
}

void SoftGe::sample(float u, float v, float out[4]) {
    bool clu = reg_[0xC7] & 1, clv = (reg_[0xC7] >> 8) & 1;
    auto texel = [&](int x, int y) {
        x = clu ? std::clamp(x, 0, tex_w - 1) : (x & (tex_w - 1));
        y = clv ? std::clamp(y, 0, tex_h - 1) : (y & (tex_h - 1));
        return tex_[std::size_t(y) * std::size_t(tex_w) + std::size_t(x)];
    };
    float fx = u * float(tex_w), fy = v * float(tex_h);
    if ((reg_[0xC6] >> 8) & 1) {                                // bilinear
        fx -= 0.5f; fy -= 0.5f;
        int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
        float tx = fx - float(x0), ty = fy - float(y0);
        std::uint32_t c00 = texel(x0, y0), c10 = texel(x0 + 1, y0), c01 = texel(x0, y0 + 1), c11 = texel(x0 + 1, y0 + 1);
        for (int ch = 0; ch < 4; ch++) {
            auto g = [&](std::uint32_t c) { return float((c >> (8 * ch)) & 255); };
            out[ch] = (g(c00) * (1 - tx) + g(c10) * tx) * (1 - ty) + (g(c01) * (1 - tx) + g(c11) * tx) * ty;
        }
        return;
    }
    std::uint32_t c = texel(int(std::floor(fx)), int(std::floor(fy)));
    for (int ch = 0; ch < 4; ch++) out[ch] = float((c >> (8 * ch)) & 255);
}

// ---------------------------------------------------------------- transfers / display
void SoftGe::transfer() {
    flush();                                                    // (waits for an in-flight batch too)
    ++stats.transfers;
    auto &m = rt_.memory();
    std::uint32_t src = ((((reg_[0xB3] >> 16) & 0xFF) << 24) | (reg_[0xB2] & 0xFFFFFF)) & 0x0FFFFFFFu;
    std::uint32_t dst = ((((reg_[0xB5] >> 16) & 0xFF) << 24) | (reg_[0xB4] & 0xFFFFFF)) & 0x0FFFFFFFu;
    std::uint32_t sw = reg_[0xB3] & 0x7FF, dw = reg_[0xB5] & 0x7FF;
    std::uint32_t sx = reg_[0xEB] & 0x3FF, sy = (reg_[0xEB] >> 10) & 0x3FF;
    std::uint32_t dx = reg_[0xEC] & 0x3FF, dy = (reg_[0xEC] >> 10) & 0x3FF;
    std::uint32_t w = (reg_[0xEE] & 0x3FF) + 1, h = ((reg_[0xEE] >> 10) & 0x3FF) + 1;
    std::uint32_t bpp = (reg_[0xEA] & 1) ? 4 : 2;
    note_vram_write(dst, dw, bpp, int(dx), int(dy), int(dx + w - 1), int(dy + h - 1));
    const std::uint32_t src_lo = src + (sy * sw + sx) * bpp, src_hi = src + ((sy + h) * sw) * bpp;
    const std::uint32_t dst_lo = dst + (dy * dw + dx) * bpp, dst_hi = dst + ((dy + h) * dw) * bpp;
    if (gpu_) { gpu_->sync(m, src_lo, src_hi); gpu_->invalidate(m, dst_lo, dst_hi); }
    std::vector<std::uint8_t> line(w * bpp);
    for (std::uint32_t y = 0; y < h; y++) {
        std::uint32_t s = src + ((sy + y) * sw + sx) * bpp, d = dst + ((dy + y) * dw + dx) * bpp;
        if (!m.contains(s, line.size()) || !m.contains(d, line.size())) return;
        m.copy_out(s, std::span<std::uint8_t>(line.data(), line.size()));
        m.copy_in(d, std::span<const std::uint8_t>(line.data(), line.size()));
    }
    tex_dirty_ = true;
}

void SoftGe::finish_dump(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) {
    if (!dump_ || !dump_started_) return;
    std::uint32_t tail[4] = {0xFFFFFFFFu, fb, width, fmt};
    std::fwrite(tail, 4, 4, dump_);
    dump_region(0x08000000u, 0x02000000u);
    std::fseek(dump_, 8, SEEK_SET); std::fwrite(&dump_count_, 4, 1, dump_);
    std::fclose(dump_); dump_ = nullptr;
    std::fprintf(stderr, "[ge] frame dump complete: %u commands\n", dump_count_);
}

static std::vector<std::uint32_t> g_soft_shown;   // the image shown last (a held 60 fps extra frame shows it again)
void SoftGe::present(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) {
    wait_async();                                               // the displayed buffer may still be being drawn
    flush();
    if (gpu_) gpu_->sync_all(rt_.memory());
    if (dump_ && dump_started_) {                              // frame complete: commands, then RAM as it is now
        std::uint32_t tail[4] = {0xFFFFFFFFu, fb, width, fmt};
        std::fwrite(tail, 4, 4, dump_);
        dump_region(0x08000000u, 0x02000000u);
        std::fseek(dump_, 8, SEEK_SET); std::fwrite(&dump_count_, 4, 1, dump_);
        std::fclose(dump_); dump_ = nullptr;
        std::fprintf(stderr, "[ge] frame dump complete: %u commands\n", dump_count_);
    } else if (dump_ && ++dump_wait_ > 30) {                   // nothing drawn for half a second: give up
        std::fclose(dump_); dump_ = nullptr;
        std::fprintf(stderr, "[ge] frame dump cancelled: no graphics commands\n");
    }
    tex_dirty_ = true;
    if (!on_frame || !fb || !width) return;
    // 60 fps: a held extra frame keeps the real frame on screen (as the Vulkan
    // presenter does): the image shown last is shown again. Without this the
    // software presenter showed the hidden buffer, which still had the frame from
    // before the cut: the old and the new shot took turns for a few frames.
    {
        static std::uint32_t last_fb = 0;
        const bool flipped = ((fb ^ last_fb) & 0x0FFFFFFFu) != 0;
        last_fb = fb;
        if (fps60_skip_present(flipped) && g_soft_shown.size() == 480u * 272u) { on_frame(g_soft_shown.data(), 480, 272); return; }
    }
    // Interpolation: the new frame's first vblank shows the in-between image.
    for (auto &sl : interp_slots_)
        if (sl.pending && ((fb ^ sl.fb) & 0x01FFFFFFu) == 0) {
            sl.pending = false;
            on_frame(sl.img.data(), 480, 272);
            return;
        }
    auto t0 = std::chrono::steady_clock::now();
    struct Timer { std::chrono::steady_clock::time_point t; double &acc;
        ~Timer() { acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } timer{t0, stats.present_ms};
    auto &m = rt_.memory();
    fb &= 0x0FFFFFFFu;
    std::uint32_t bpp = fmt == 3 ? 4 : 2;
    static std::vector<std::uint32_t> img(480 * 272);
    std::vector<std::uint8_t> row(480 * bpp);
    for (std::uint32_t y = 0; y < 272; y++) {
        std::uint32_t a = fb + y * width * bpp;
        if (!m.contains(a, row.size())) { std::fill_n(img.begin() + y * 480, 480, 0u); continue; }
        m.copy_out(a, std::span<std::uint8_t>(row.data(), row.size()));
        for (std::uint32_t x = 0; x < 480; x++) {
            const std::uint8_t *p = row.data() + x * bpp;
            std::uint32_t c = bpp == 4 ? (p[0] | (p[1] << 8) | (p[2] << 16)) : (expand16(fmt, std::uint32_t(p[0] | (p[1] << 8))) & 0xFFFFFF);
            img[y * 480 + x] = c | 0xFF000000u;
        }
    }
    g_soft_shown.assign(img.begin(), img.end());
    on_frame(img.data(), 480, 272);
}

}  // namespace aljibaxc

// ---------------------------------------------------------------- diagnostics / frame dumps
namespace aljibaxc {
std::string SoftGe::report() const {
    static const char *fmts[16] = {"5650", "5551", "4444", "8888", "CLUT4", "CLUT8", "CLUT16", "CLUT32", "DXT1", "DXT3", "DXT5",
                                   "?11", "?12", "?13", "?14", "?15"};
    static const char *prims[8] = {"points", "lines", "line strips", "triangles", "strips", "fans", "sprites", "?7"};
    std::string o;
    char b[800];
    std::snprintf(b, sizeof b, "[ge] profile: flushes (raster/GPU) %.1f ms, textures %.1f ms, interpolation replay %.1f ms\n[ge] GPU batches %llu (framebuffer uploads %llu, downloads %llu, texture hashing %.2f ms, VRAM textures sampled on the GPU %llu), software fallback batches %llu\n[ge] draws: %llu 2D (through), %llu 3D; render time %.0f ms (textures %.0f ms: %llu decodes, %llu cache hits, %llu partial VRAM, %llu VRAM reused), present %.0f ms\n",
                  stats.flush_ms, stats.tex_ms, stats.replay_ms,
                  (unsigned long long)stats.gpu_batches, (unsigned long long)(gpu_ ? gpu_->stats.fb_uploads : 0),
                  (unsigned long long)(gpu_ ? gpu_->stats.fb_downloads : 0), gpu_ ? gpu_->stats.hash_ms : 0.0, (unsigned long long)stats.tex_gpu_vram,
                  (unsigned long long)stats.gpu_fallback_batches,
                  (unsigned long long)stats.through, (unsigned long long)stats.transformed, stats.prim_ms, stats.tex_ms,
                  (unsigned long long)stats.tex_decodes, (unsigned long long)stats.tex_hits, (unsigned long long)stats.tex_partial,
                  (unsigned long long)stats.tex_vram_reuse, stats.present_ms);
    o += b;
    o += "[ge] primitive types:";
    for (int i = 0; i < 8; i++) if (stats.primtype[i]) { std::snprintf(b, sizeof b, " %s %llu,", prims[i], (unsigned long long)stats.primtype[i]); o += b; }
    o += "\n[ge] texture formats:";
    for (int i = 0; i < 16; i++) if (stats.texfmt[i]) { std::snprintf(b, sizeof b, " %s %llu,", fmts[i], (unsigned long long)stats.texfmt[i]); o += b; }
    std::snprintf(b, sizeof b, " (VRAM textures: %llu)\n", (unsigned long long)stats.vram_textures); o += b;
    o += "[ge] unimplemented features used:";
    bool any = false;
    for (int i = 0; i < 256; i++) if (stats.ignored[i]) { std::snprintf(b, sizeof b, " cmd 0x%02X x%llu,", i, (unsigned long long)stats.ignored[i]); o += b; any = true; }
    o += any ? "\n" : " none\n";
    return o;
}

// Dump layout (GEDUMP02): "GEDUMP02", u32 command count, u32 state size, state,
// u32 VRAM size, VRAM (at the first command), {pc, cmd, data} records,
// {0xFFFFFFFF, fb, width, fmt}, u32 RAM size, RAM (when the frame is presented).
void SoftGe::start_dump(const std::string &path) {
    dump_ = std::fopen(path.c_str(), "wb");
    if (!dump_) { std::fprintf(stderr, "[ge] cannot write %s\n", path.c_str()); return; }
    dump_count_ = 0; dump_started_ = false; dump_wait_ = 0;
    std::fprintf(stderr, "[ge] frame dump armed: %s (starts at the next graphics command)\n", path.c_str());
}

void SoftGe::dump_region(std::uint32_t base, std::uint32_t size) {
    auto &m = rt_.memory();
    while (size && !m.contains(base, size)) size >>= 1;
    std::vector<std::uint8_t> buf(size);
    if (size) m.copy_out(base, std::span<std::uint8_t>(buf.data(), size));
    std::fwrite(&size, 4, 1, dump_); std::fwrite(buf.data(), 1, size, dump_);
}

std::vector<std::uint8_t> SoftGe::save_state() const {
    std::vector<std::uint8_t> s;
    auto put = [&](const void *p, std::size_t n) { auto *b = static_cast<const std::uint8_t *>(p); s.insert(s.end(), b, b + n); };
    put(reg_.data(), sizeof(std::uint32_t) * reg_.size());
    put(&base_, 4); put(&offset_, 4); put(&vaddr_, 4); put(&iaddr_, 4);
    put(world_, sizeof world_); put(view_, sizeof view_); put(proj_, sizeof proj_); put(tgen_, sizeof tgen_);
    put(bones_, sizeof bones_); put(morph_, sizeof morph_);
    int idx[5] = {world_i, view_i, proj_i, bone_i, tgen_i}; put(idx, sizeof idx);
    put(clut_, sizeof clut_);
    return s;
}

void SoftGe::load_state(const std::vector<std::uint8_t> &s) {
    wait_async();
    std::size_t o = 0;
    auto get = [&](void *p, std::size_t n) { if (o + n <= s.size()) std::memcpy(p, s.data() + o, n); o += n; };
    get(reg_.data(), sizeof(std::uint32_t) * reg_.size());
    get(&base_, 4); get(&offset_, 4); get(&vaddr_, 4); get(&iaddr_, 4);
    get(world_, sizeof world_); get(view_, sizeof view_); get(proj_, sizeof proj_); get(tgen_, sizeof tgen_);
    get(bones_, sizeof bones_); get(morph_, sizeof morph_);
    int idx[5]{}; get(idx, sizeof idx);
    world_i = idx[0]; view_i = idx[1]; proj_i = idx[2]; bone_i = idx[3]; tgen_i = idx[4];
    get(clut_, sizeof clut_);
    tex_dirty_ = true;
}
}  // namespace aljibaxc

namespace aljibaxc {
void SoftGe::push_state() {
    states_.push_back(DrawState{reg_, tex_, tex_w, tex_h, tex_id_, gpu_vram_addr_, gpu_vram_bufw_});
    cur_state_ = std::uint32_t(states_.size() - 1);
}

void SoftGe::wait_async() {
    if (!async_busy_) return;
    auto t0 = std::chrono::steady_clock::now();
    row_pool().wait();
    async_batch_.reset();
    async_busy_ = false;
    stats.async_wait_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}

// End of a list: hand its jobs to the render threads and return (the game goes on
// while they rasterize); wait_async() before anything that depends on the result.
void SoftGe::flush_async() {
    static const bool enabled = [] { const char *e = std::getenv("ALJIBAXC_GE_ASYNC"); return !e || std::string(e) != "0"; }();
    RowPool &pool = row_pool();
    if (!enabled || pool.size() == 0 || jobs_.empty() || std::getenv("ALJIBAXC_GPU_OLD")) { flush(); return; }
    wait_async();
    if (role_ == 2) {
        for (const Job &j : jobs_) {
            const DrawState &S = states_[j.state];
            if ((S.R[0x12] >> 23) & 1) ++extra_2d_;
            else extra_2d_ = 0;
            extra_fb_[0] = S.R[0x9C]; extra_fb_[1] = S.R[0x9D]; extra_fb_seen_ = true;
        }
    }
    auto batch = std::make_shared<std::pair<std::vector<DrawState>, std::vector<Job>>>();
    batch->first.swap(states_); batch->second.swap(jobs_);
    DrawState cur = batch->first[cur_state_];
    states_.clear(); states_.push_back(cur); cur_state_ = 0;
    const int nb = int(pool.size()) + 1;
    async_batch_ = batch;
    async_busy_ = true;
    pool.start(0, nb - 1, [this, batch, nb](int band) {
        for (const Job &j : batch->second) {
            const DrawState &S = batch->first[j.state];
            if (j.kind == 0) raster_triangle(S, j.v[0], j.v[1], j.v[2], band, nb);
            else raster_sprite(S, j.v[0], j.v[1], band, nb);
        }
    });
}

bool SoftGe::flush_gpu() {
    static const bool want = std::getenv("ALJIBAXC_GPU_OLD") != nullptr;   // first GPU attempt (superseded)
    if (!want) return false;
    if (!gpu_tried_) { gpu_tried_ = true; gpu_ = std::make_unique<GpuRaster>(); if (!gpu_->ok()) gpu_.reset(); }
    // (GpuRaster prints which renderer is active; without a device everything stays on the software path)
    if (!gpu_) return false;
    static_assert(sizeof(GpuVtx) == sizeof(Vtx) && sizeof(GpuJob) == sizeof(Job), "GPU job layout must match");
    std::vector<GpuDrawState> gs;
    gs.reserve(states_.size());
    for (const DrawState &S : states_) gs.push_back({S.R.data(), S.texp, S.tw, S.th, S.tex_id, S.vram_addr, S.vram_bufw});
    for (const Job &j : jobs_)
        if (!GpuRaster::supports(gs[j.state])) {
            ++stats.gpu_fallback_batches;
            // The software rasteriser works on VRAM: bring the buffers this batch draws to
            // and samples up to date (only those), and read GPU-sampled textures back.
            auto &m = rt_.memory();
            fallback_ranges_.clear();
            for (const DrawState &S : states_) {
                const std::uint32_t fb = ((((S.R[0x9D] >> 16) & 0xFF) << 24) | (S.R[0x9C] & 0xFFFFFF)) & 0x0FFFFFFFu;
                const std::uint32_t zb = ((((S.R[0x9F] >> 16) & 0xFF) << 24) | (S.R[0x9E] & 0xFFFFFF)) & 0x0FFFFFFFu;
                fallback_ranges_.push_back({fb, fb + (S.R[0x9D] & 0x7FF) * 4u * 512u});
                fallback_ranges_.push_back({zb, zb + (S.R[0x9F] & 0x7FF) * 2u * 512u});
                if (S.vram_addr) fallback_ranges_.push_back({S.vram_addr, S.vram_addr + S.vram_bufw * 4u * std::uint32_t(S.th)});
            }
            for (const auto &r : fallback_ranges_) gpu_->sync(m, r.first, r.second);
            for (DrawState &S : states_) {
                if (!S.vram_addr) continue;
                std::vector<std::uint32_t> px(std::size_t(S.tw) * std::size_t(S.th), 0);
                for (int y = 0; y < S.th; y++) {
                    const std::uint32_t src = S.vram_addr + std::uint32_t(y) * S.vram_bufw * 4u;
                    if (m.contains(src, std::uint32_t(S.tw) * 4u))
                        m.copy_out(src, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t *>(px.data() + std::size_t(y) * std::size_t(S.tw)), std::size_t(S.tw) * 4));
                }
                resolved_tex_.push_back(std::move(px));
                S.texp = resolved_tex_.back().data(); S.vram_addr = 0;
            }
            gpu_software_wrote_ = true;
            return false;
        }
    gpu_->draw(gs, reinterpret_cast<const GpuJob *>(jobs_.data()), jobs_.size(), rt_.memory(), g_texture_filter);
    ++stats.gpu_batches;
    return true;
}

void SoftGe::flush() {
    wait_async();
    if (jobs_.empty()) { states_.clear(); return; }
    const auto tf0 = std::chrono::steady_clock::now();
    struct FlushTimer { std::chrono::steady_clock::time_point t; double &acc;
        ~FlushTimer() { acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } flush_timer{tf0, stats.flush_ms};
    if (flush_gpu()) {
        jobs_.clear();
        DrawState cur = states_[cur_state_];
        states_.clear(); states_.push_back(cur); cur_state_ = 0;
        return;
    }
    if (role_ == 1 && hud_carry_) record_overlay();
    if (role_ == 2) {
        for (const Job &j : jobs_) {
            const DrawState &S = states_[j.state];
            if ((S.R[0x12] >> 23) & 1) ++extra_2d_;
            else extra_2d_ = 0;                                    // only the 2D after the last 3D counts
            extra_fb_[0] = S.R[0x9C]; extra_fb_[1] = S.R[0x9D]; extra_fb_seen_ = true;
        }
    }
    // Rasterization is render time; flushes inside prim() are already timed there.
    auto t0 = std::chrono::steady_clock::now();
    struct Timer { std::chrono::steady_clock::time_point t; double &acc; bool on;
        ~Timer() { if (on) acc += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } timer{t0, stats.prim_ms, !in_prim_};
    RowPool &pool = row_pool();
    const int nb = int(pool.size()) + 1;
    auto run_band = [&](int band) {
        for (const Job &j : jobs_) {
            const DrawState &S = states_[j.state];
            if (j.kind == 0) raster_triangle(S, j.v[0], j.v[1], j.v[2], band, nb);
            else raster_sprite(S, j.v[0], j.v[1], band, nb);
        }
    };
    if (nb == 1) run_band(0);
    else pool.run(0, nb - 1, run_band);
    if (gpu_ && gpu_software_wrote_) {                         // the software batch changed VRAM there
        for (const auto &r : fallback_ranges_) gpu_->invalidate(rt_.memory(), r.first, r.second);
        gpu_software_wrote_ = false; resolved_tex_.clear();
    }
    jobs_.clear();
    // keep the current snapshot valid for jobs added after this flush within the same draw
    DrawState cur = states_[cur_state_];
    states_.clear(); states_.push_back(cur); cur_state_ = 0;
}
}  // namespace aljibaxc
