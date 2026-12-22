// SPDX-License-Identifier: GPL-2.0-or-later
// See yakumo_video.hpp.
#include "yakumo_video.hpp"
#include "gpu/ge_state.hpp"
#include "gpu/vulkan_renderer.hpp"
#include "paths.hpp"
#include "install/user_data.hpp"
#include "ge_soft.hpp"
#include "fps60.hpp"
#include "kernel.hpp"
#include "write_watch.hpp"
#include "settings.hpp"
#include "settings/settings.hpp"
#include "perf/frame_stats.hpp"
#include <chrono>
#include <cmath>
#include <array>
#include <algorithm>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace aljibaxc {
namespace {

// ALJIBAXC_TRACE_TEX=hex[,hex...] (diagnostics): per GE list, the screen centre of the
// draws with those textures (low 24 bits of the address) and whether the list was
// the extra frame's: how smoothly a projectile moves, measured without screenshots.
struct TexTrace { double x = 0, y = 0; unsigned n = 0; bool extra = false; };
std::vector<std::uint32_t> g_trace_tex;
TexTrace g_tex_acc;
bool g_trace_tex_init = false;
void trace_tex_draw(const aljibaxc::core::gpu::DrawCall &call) {
    if (!g_trace_tex_init) {
        g_trace_tex_init = true;
        if (const char *e = std::getenv("ALJIBAXC_TRACE_TEX"))
            for (const char *p = e; *p;) { char *end; g_trace_tex.push_back(std::uint32_t(std::strtoul(p, &end, 16)) & 0xFFFFFFu); p = *end ? end + 1 : end; }
    }
    static const bool all = std::getenv("ALJIBAXC_TRACE_TEX") && std::string(std::getenv("ALJIBAXC_TRACE_TEX")) == "all";
    static unsigned lo = 0, hi = 0xFFFFFFFFu;
    static const bool range = [] { if (const char *e = std::getenv("ALJIBAXC_TRACE_TEX_RANGE")) { std::sscanf(e, "%u:%u", &lo, &hi); return true; } return false; }();
    (void)range;
    if (kernel().vcount() < lo || kernel().vcount() > hi) return;
    if ((g_trace_tex.empty() && !all) || (!call.texture.enabled && !all)) return;
    if (!all && std::find(g_trace_tex.begin(), g_trace_tex.end(), call.texture.address & 0xFFFFFFu) == g_trace_tex.end()) return;
    std::vector<std::array<float, 3>> pts;
    if (!call.vertices.empty()) for (const auto &v : call.vertices) pts.push_back({v.position[0], v.position[1], v.position[2]});
    else if (call.raw_vertices && call.raw_count && ((call.vertex_type >> 7) & 3u) == 3u) {
        const auto f = aljibaxc::core::gpu::vertex_format(call.vertex_type);
        for (std::uint32_t i = 0; i < call.raw_count; ++i) { std::array<float, 3> p; std::memcpy(p.data(), call.raw_vertices + std::size_t(i) * call.raw_stride + f.position_offset, 12); pts.push_back(p); }
    }
    if (pts.empty()) pts.push_back({0.0f, 0.0f, 0.0f});           // other vertex formats: the model's origin
    const auto mul = [](const std::array<float, 16> &m, const float *in, float *out) {
        for (int r = 0; r < 4; ++r) out[r] = m[r] * in[0] + m[4 + r] * in[1] + m[8 + r] * in[2] + m[12 + r] * in[3];
    };
    static const bool each = std::getenv("ALJIBAXC_TRACE_TEX_EACH") != nullptr;
    double dx = 0, dy = 0; unsigned dn = 0;
    if (call.through) {                                       // 2D: positions are screen pixels
        double sx = 0, sy = 0; unsigned n = 0;
        if (!call.vertices.empty()) for (const auto &v : call.vertices) { sx += v.position[0]; sy += v.position[1]; ++n; }
        else if (call.raw_vertices && call.raw_count) {                // raw 2D vertices: s16 or float positions
            const auto f = aljibaxc::core::gpu::vertex_format(call.vertex_type);
            const unsigned pt = (call.vertex_type >> 7) & 3u;
            for (std::uint32_t i = 0; i < call.raw_count; ++i) {
                const std::uint8_t *q = call.raw_vertices + std::size_t(i) * call.raw_stride + f.position_offset;
                float x = 0, y = 0;
                if (pt == 3u) { std::memcpy(&x, q, 4); std::memcpy(&y, q + 4, 4); }
                else if (pt == 2u) { std::int16_t a2[2]; std::memcpy(a2, q, 4); x = a2[0]; y = a2[1]; }
                else { x = std::int8_t(q[0]); y = std::int8_t(q[1]); }
                sx += x; sy += y; ++n;
            }
        }
        if (each && n) std::fprintf(stderr, "[texd] v%u %s %06X x %.2f y %.2f world 2d 2d\n", kernel().vcount(), fps60_drawing_extra() ? "extra" : "real ",
                                    call.texture.address & 0xFFFFFFu, sx / n, sy / n);
        return;
    }
    for (const auto &p3 : pts) {
        const float p[4] = {p3[0], p3[1], p3[2], 1.0f}; float a[4], b[4], q[4];
        mul(call.world, p, a); mul(call.view, a, b); mul(call.projection, b, q);
        if (q[3] <= 0.0001f) continue;
        const double sx = 240.0 + 240.0 * q[0] / q[3], sy = 136.0 - 136.0 * q[1] / q[3];
        g_tex_acc.x += sx; g_tex_acc.y += sy; ++g_tex_acc.n; dx += sx; dy += sy; ++dn;
    }
    double wx = 0, wy = 0; for (const auto &p3 : pts) { wx += call.world[0] * p3[0] + call.world[4] * p3[1] + call.world[8] * p3[2] + call.world[12]; wy += call.world[1] * p3[0] + call.world[5] * p3[1] + call.world[9] * p3[2] + call.world[13]; }
    if (each && dn) std::fprintf(stderr, "[texd] v%u %s %06X x %.2f y %.2f world %.1f %.1f\n", kernel().vcount(), fps60_drawing_extra() ? "extra" : "real ",
                                 call.texture.address & 0xFFFFFFu, dx / dn, dy / dn, wx / double(pts.size()), wy / double(pts.size()));
    g_tex_acc.extra = fps60_drawing_extra();
}
void trace_tex_list_done() {
    if (!g_tex_acc.n) return;
    std::fprintf(stderr, "[tex] v%u %s x %.2f y %.2f (%u points)\n", kernel().vcount(), g_tex_acc.extra ? "extra" : "real ",
                 g_tex_acc.x / g_tex_acc.n, g_tex_acc.y / g_tex_acc.n, g_tex_acc.n);
    g_tex_acc = {};
}
using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
}  // namespace

YakumoVideo::YakumoVideo(psprecomp::Runtime &rt) : rt_(rt) {
    // The renderer's own files (shader pipeline cache, texture packs) in gpu/
    // next to the executable, beside settings.ini.
    aljibaxc::core::install::set_data_directory_override(app_dir() / "gpu");
    renderer_ = std::make_unique<aljibaxc::core::gpu::VulkanRenderer>();
    std::string error;
    if (!renderer_->initialize(aljibaxc::core::gpu::RendererConfig{"AljibaXC"}, error)) {
        std::fprintf(stderr, "[gpu] Vulkan renderer unavailable (%s): using the SOFTWARE renderer\n", error.c_str());
        renderer_.reset();
        return;
    }
    ge_ = std::make_unique<aljibaxc::core::gpu::GeState>();
    ge_->set_bone_hook([this](std::uint32_t address, std::uint32_t type, float *bones, const float *world, const float *view) { smooth_pose(address, type, bones, world, view); });
    set_frame_role_listener([this](int role) { on_frame_role(role); });
    ge_->set_draw_sink([this](const aljibaxc::core::gpu::DrawCall &call) {
        trace_tex_draw(call);
        renderer_->submit(call, rt_.memory());
        if (!picks_.empty() && pick_frames_ > 0 && call.vertex_address != 0u && !call.vertices.empty()) {
            // F12 report clicks: the draw's screen rectangle (through: pixels;
            // transformed: projected like the GE) against each click.
            float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f;
            for (const auto &v : call.vertices) {
                float sx = v.position[0], sy = v.position[1];
                if (!call.through) {
                    const float p[4] = {v.position[0], v.position[1], v.position[2], 1.0f};
                    float a[4], b[4], q[4];
                    const auto mul = [](const std::array<float, 16> &m, const float *in, float *out) {
                        for (int r = 0; r < 4; ++r) out[r] = m[r] * in[0] + m[4 + r] * in[1] + m[8 + r] * in[2] + m[12 + r] * in[3];
                    };
                    mul(call.world, p, a); mul(call.view, a, b); mul(call.projection, b, q);
                    if (q[3] <= 0.0001f) continue;
                    sx = call.viewport.x_offset + call.viewport.x_scale * q[0] / q[3] - call.viewport.offset_x;
                    sy = call.viewport.y_offset + call.viewport.y_scale * q[1] / q[3] - call.viewport.offset_y;
                }
                x0 = std::min(x0, sx); x1 = std::max(x1, sx); y0 = std::min(y0, sy); y1 = std::max(y1, sy);
            }
            for (const auto &[px, py] : picks_) {
                if (px < x0 || px > x1 || py < y0 || py > y1 || x1 - x0 > 400.0f || y1 - y0 > 260.0f) continue;
                write_watch_note(call.texture.enabled ? call.texture.address : 0u, call.vertex_address,
                                 std::uint32_t(call.vertices.size()) * 24u);
                if (call.texture.enabled && (call.texture.address & 0x0F000000u) != 0x04000000u) {   // an image in RAM (VRAM: a framebuffer)
                    static const std::uint32_t kBitsPerTexel[8] = {16, 16, 16, 32, 4, 8, 16, 32};
                    const std::uint32_t bits = kBitsPerTexel[static_cast<std::uint32_t>(call.texture.format) & 7u];
                    const std::uint32_t width = call.texture.buffer_width ? call.texture.buffer_width : call.texture.width;
                    const std::uint32_t bytes = std::min<std::uint32_t>(width * call.texture.height * bits / 8u, 0x80000u);
                    write_watch_note(0x80000000u | call.texture.address, call.texture.address, bytes);
                    if (call.texture.clut_address != 0u)                                   // its palette
                        write_watch_note(0x80000000u | call.texture.clut_address, call.texture.clut_address, 1024u);
                }
                break;
            }
        }
        if (call.texture.enabled && write_watch_texture(call.texture.address))   // ALJIBAXC_TRACE_WRITE_TEX
            write_watch_note(call.texture.address, call.vertex_address, std::uint32_t(call.vertices.size()) * 24u);
        if (!call.through) note_drew_3d();     // the hybrid 60 fps mode interpolates 3D screens
        ++stats.draws;
    });
    // Block transfers: a source the GPU drew is read back first, then copied in memory.
    ge_->set_transfer_sink([this](const aljibaxc::core::gpu::BlockTransfer &t) {
        auto &m = rt_.memory();
        ++stats.transfers;
        const std::uint32_t bpp = t.bytes_per_pixel ? t.bytes_per_pixel : 4;
        const auto readback_t0 = Clock::now();
        renderer_->read_back_framebuffer(t.source, m, t.source_stride, t.source_x, t.source_y, t.width, t.height);
        stats.readback_ms += ms_since(readback_t0);
        std::vector<std::uint8_t> line(std::size_t(t.width) * bpp);
        for (std::uint32_t y = 0; y < t.height; y++) {
            const std::uint32_t s = t.source + ((t.source_y + y) * t.source_stride + t.source_x) * bpp;
            const std::uint32_t d = t.destination + ((t.destination_y + y) * t.destination_stride + t.destination_x) * bpp;
            if (!m.contains(s, std::uint32_t(line.size())) || !m.contains(d, std::uint32_t(line.size()))) return;
            m.copy_out(s, std::span<std::uint8_t>(line.data(), line.size()));
            m.copy_in(d, std::span<const std::uint8_t>(line.data(), line.size()));
        }
    });
    // Texture filtering: Yakumo filters every texture linearly whatever the game
    // asks, which leaves dark fringes on cut-out textures whose transparent
    // texels are black (foliage). ALJIBAXC_GPU_TEXTURE_FILTER=nearest: sharp for all
    // (no fringes). Following the game's own filter per draw is still to do.
    if (const char *f = std::getenv("ALJIBAXC_GPU_TEXTURE_FILTER"); f && std::string(f) == "nearest")
        std::fprintf(stderr, "[gpu] textures: nearest filtering (ALJIBAXC_GPU_TEXTURE_FILTER)\n");
    ready_ = true;
    std::fprintf(stderr, "[gpu] Vulkan renderer (ported from Yakumo) active: %s\n", renderer_->device_name().c_str());
}

YakumoVideo::~YakumoVideo() { shutdown(); }

YakumoVideo::StateCacheCounts YakumoVideo::state_cache_counts() const {
    if (!renderer_) return {};
    const auto c = renderer_->state_cache_stats();
    return {double(c.hits), double(c.misses), double(c.ineligible), double(c.failures)};
}

std::uint64_t YakumoVideo::ge_state_copies() const { return ge_ ? ge_->state_copy_count() : 0u; }
std::uint64_t YakumoVideo::ge_state_check_failures() const { return ge_ ? ge_->state_check_failures() : 0u; }

YakumoVideo::WorkerCounts YakumoVideo::worker_counts() const {
    if (!renderer_) return {};
    const auto w = renderer_->worker_stats();
    return {double(w.queued), double(w.inline_target), double(w.inline_other), double(w.drains), double(w.full_waits),
            double(w.high_water), w.drain_ms};
}

void YakumoVideo::shutdown() {
    if (renderer_) { renderer_->shutdown(); renderer_.reset(); }
    ready_ = false;
}

SDL_Window *YakumoVideo::window() const { return renderer_ ? renderer_->window() : nullptr; }
void YakumoVideo::handle_event(const void *sdl_event) {
    if (renderer_ && sdl_event) renderer_->handle_event(*static_cast<const SDL_Event *>(sdl_event));
}

void YakumoVideo::ge_command(std::uint32_t pc, std::uint32_t cmd, std::uint32_t data) {
    if (!ready_) return;
    // No clock read here: this runs for every GE command (thousands per frame). Timing it
    // per command was 3 steady_clock reads each, 62% of the game thread on a Galaxy A51
    // in Stage 0 (1.01; a system call there), and a counter read (cntvct_el0) each still
    // cost ~29% (profile, 1.02 test build). The list work is timed per run instead:
    // ge_run_begin/ge_run_end.
    if (!list_open_) {
        // Per list, as Yakumo's own host does (hle_media.cpp): the skinning replay
        // keeps skinned draws' complete vertex span while interpolation records
        // frames, so characters' poses are interpolated too (without it Richter
        // and enemies moved smoothly but changed pose only 30 times a second).
        renderer_->begin_display_list();
        ge_->set_skinning_replay(renderer_->skinning_replay());
        static const bool raw = std::getenv("ALJIBAXC_GPU_RAW") != nullptr;   // GPU vertex decoding (opt-in, untested for DXC)
        if (raw) ge_->set_raw_vertices(renderer_->gpu_decode(), renderer_->check_gpu_decode());
        list_open_ = true;
    }
    if (shadow) shadow->ge_command(pc, cmd, data);         // state only: frame dumps
    ge_->command(rt_.memory(), pc, cmd, data & 0xFFFFFFu);
}

void YakumoVideo::ge_run_begin() {
    if (run_depth_++ == 0u) { run_start_ = Clock::now(); ++stats.lists; }
}
void YakumoVideo::ge_run_end() {
    if (run_depth_ == 0u || --run_depth_ != 0u) return;
    if (!ready_) return;
    const auto spent = Clock::now() - run_start_;
    stats.list_ms += std::chrono::duration<double, std::milli>(spent).count();
    aljibaxc::core::perf::add_render_time(spent);                  // frame statistics (overlay, perf_csv)
}

void YakumoVideo::list_done() { trace_tex_list_done(); list_open_ = false; new_frame_ = true; }
void YakumoVideo::list_resumed() { if (ready_ && list_open_) renderer_->guest_memory_changed(); }

// settings() that change what the renderer draws, applied when they change
// (at each present, and from the settings menu while the game is paused).
static bool g_sharp_program = false;
void set_sharp_program(bool on) { g_sharp_program = on && !std::getenv("ALJIBAXC_PCE_SMOOTH"); }
static bool g_write_back_targets = false;
void set_write_back_targets(bool on) { g_write_back_targets = on && !std::getenv("ALJIBAXC_NO_TARGET_WRITEBACK"); }

void YakumoVideo::apply_settings() {
    if (!ready_) return;
    const Settings &st = settings();
    // Rondo of Blood and Symphony of the Night (g_sharp_program) draw at the window's own
    // size whatever RESOLUTION says, with sharp textures (sharp_all): the PSP stretches
    // their original picture (RoB: about 256 pixels wide) about 1.4 times to fit, which at
    // 480x272 cannot keep whole pixels (soft or uneven); at the window's size every
    // original pixel comes out as sharp as the screen allows (user, 2026-12-02).
    const int want_res = g_sharp_program ? 0 : st.gpu_res;
    if (want_res != applied_res_) {                       // render resolution (gpu_res)
        applied_res_ = want_res;
        renderer_->set_internal_scale(static_cast<std::uint32_t>(applied_res_));
        if (applied_res_ == 0) std::fprintf(stderr, "[gpu] render resolution: the window's size\n");
        else std::fprintf(stderr, "[gpu] render resolution: %dx%d\n", 480 * applied_res_, 272 * applied_res_);
    }
    // Texture filtering: 1 nearest for every texture; otherwise bilinear.
    // ALJIBAXC_GPU_TEXTURE_FILTER=nearest keeps nearest whatever the setting.
    static const bool env_nearest = [] { const char *f = std::getenv("ALJIBAXC_GPU_TEXTURE_FILTER"); return f && std::string(f) == "nearest"; }();
    const int tex = env_nearest ? 1 : st.texture_filter;
    if (tex != applied_tex_) { applied_tex_ = tex; renderer_->set_sharp_textures(tex == 1); }
    if (st.screen_filter != applied_screen_) { applied_screen_ = st.screen_filter; renderer_->set_sharp_screen(st.screen_filter == 0); }
    if (st.aspect != applied_aspect_) {
        applied_aspect_ = st.aspect;
        renderer_->set_aspect(st.aspect == 1 ? aljibaxc::core::settings::Aspect::Stretch : aljibaxc::core::settings::Aspect::Original);
    }
    aljibaxc::core::settings::current().sharp_3d = st.sharp_3d != 0;   // read per draw by the renderer
    aljibaxc::core::settings::current().sharp_all = g_sharp_program;
    // 2D TEXTURES SHARP is MMPX, made for DXC's 2D interface. Rondo of Blood's
    // picture is the PC Engine's pixel art (sharp_all): MMPX rounded it into a
    // smoothed, painted look, so it is left out there.
    const int want_2d = g_sharp_program ? 0 : st.upscale_2d;
    if (want_2d != applied_2d_) {                         // read per draw by the renderer
        applied_2d_ = want_2d;
        aljibaxc::core::settings::current().ui_textures = want_2d ? aljibaxc::core::settings::UiTextures::Mmpx : aljibaxc::core::settings::UiTextures::Off;
    }
}

// The extra game frame (fps60_mode 1) shows: ..., B(n-1), A(n) drawn after
// tick 1, B(n) drawn after tick 2. The game's poses do not advance evenly
// between them: measured (ALJIBAXC_TRACE_POSE, Stage 1, Richter and enemies) the
// extra frame B covers about a third of each two-frame step and A the other
// two thirds, whatever the animation clocks read - steps of 1/3 and 2/3 in
// turn, which shakes. Positions are in the world matrix (the bones are the
// model's own), so the poses can be evened out alone: A(n) is drawn with each
// mesh's bones at B(n-1) + y (A(n) - B(n-1)), y = 0.5 / (1 - share), so that
// both steps are half of the two-frame step (share 1/3: y = 3/4; a pose that
// repeats, share 0: y = 1/2; already even, share 1/2: y = 1, unchanged).
// share is measured per mesh from the frames before. Meshes are matched by
// vertex address and order of drawing. ALJIBAXC_FPS60_POSE_EVEN=0: off.
void YakumoVideo::on_frame_role(int role) {
    if (role == pose_role_) return;
    pose_seen_.clear();
    pose_role_ = role;
    if (role == 1 && ++pose_frame_ % 600u == 0u)                     // forget meshes not drawn for a while
        for (auto it = pose_tracks_.begin(); it != pose_tracks_.end();)
            it = pose_frame_ - it->second.seen > 600u ? pose_tracks_.erase(it) : std::next(it);
}

void YakumoVideo::smooth_pose(std::uint32_t address, std::uint32_t type, float *bones, const float *world, const float *view) {
    even_pose(address, type, bones);
    // ALJIBAXC_TRACE_POSE: the bones as drawn (after even_pose), and where the
    // frame's first skinned mesh is in eye space (view * world origin).
    static const bool trace = std::getenv("ALJIBAXC_TRACE_POSE") != nullptr;
    if (trace) {
        const std::uint32_t n = (((type >> 14u) & 7u) + 1u) * 12u;
        const std::uint64_t k = (std::uint64_t(address) << 16) | (trace_seen_[address]++ & 0xFFFFu);
        auto &now = trace_now_[k];
        std::copy(bones, bones + 96, now.begin());
        ++trace_meshes_;
        trace_role_ = pose_role_;
        if (const auto it = trace_prev_.find(k); it != trace_prev_.end()) {
            double d = 0;
            for (std::uint32_t i = 0; i < n; ++i) d += std::fabs(it->second[i] - bones[i]);
            if (d > 0) ++trace_changed_;
            trace_delta_ += d;
            trace_rich_ = std::max(trace_rich_, d);
        }
    }
    if (trace && !trace_eye_set_) {
        for (int r = 0; r < 3; ++r) {
            const float wx = world[12], wy = world[13], wz = world[14];
            trace_eye_[r] = view[r] * wx + view[4 + r] * wy + view[8 + r] * wz + view[12 + r];
        }
        trace_eye_set_ = true;
    }
}

void YakumoVideo::even_pose(std::uint32_t address, std::uint32_t type, float *bones) {

    // Off unless ALJIBAXC_FPS60_POSE_EVEN=1: in the user's test (run8) it made no
    // visible difference and the drawn poses came out less even (26%), so the
    // matching of meshes between frames is in doubt (instances of one model).
    static const bool enabled = [] { const char *e = std::getenv("ALJIBAXC_FPS60_POSE_EVEN"); return e && std::string(e) == "1"; }();
    if (!enabled || (pose_role_ != 0 && pose_role_ != 1)) return;
    const std::uint32_t used = (((type >> 14u) & 7u) + 1u) * 12u;          // floats of the bones the mesh uses
    const std::uint64_t key = (std::uint64_t(address) << 16) | (pose_seen_[address]++ & 0xFFFFu);
    PoseTrack &track = pose_tracks_[key];
    ++poses_seen_;
    float step = 0.0f;
    bool cut = track.last_role < 0;
    for (std::uint32_t i = 0; i < used; ++i) step += std::fabs(bones[i] - track.last[i]);
    for (std::uint32_t b = 0; b < used && !cut; b += 12u)            // a new animation far off, or another mesh
        for (std::uint32_t k = 9u; k < 12u; ++k)
            if (std::fabs(track.last[b + k] - bones[b + k]) > 48.0f) cut = true;
    const bool consecutive = !cut && track.seen + 1u >= pose_frame_ && track.last_role != pose_role_;
    if (pose_role_ == 0) {                                             // B: how much of the step it covered
        if (consecutive && track.last_role == 1 && track.step_a + step > 0.0f) {
            const float share = step / (track.step_a + step);
            track.share = track.has_share ? track.share * 0.7f + share * 0.3f : share;
            track.has_share = true;
        }
        std::copy(bones, bones + 96, track.last.begin());
        track.last_role = 0;
        track.seen = pose_frame_;
        ++poses_b_;
        return;
    }
    // A: evened out from the B before it.
    std::array<float, 96> raw{};
    std::copy(bones, bones + 96, raw.begin());
    track.step_a = consecutive ? step : 0.0f;
    if (consecutive && track.has_share && track.share < 0.49f) {
        const float y = std::clamp(0.5f / (1.0f - track.share), 0.5f, 1.0f);
        for (std::uint32_t i = 0; i < used; ++i) bones[i] = track.last[i] + y * (raw[i] - track.last[i]);
        ++poses_smoothed_;
        if (track.share < 0.02f) ++poses_b_repeated_;
    }
    track.last = raw;
    track.last_role = 1;
    track.seen = pose_frame_;
}

void YakumoVideo::trace_pose_frame() {
    if (trace_meshes_ != 0u && trace_lines_ < 1200u) {
        ++trace_lines_;
        if (trace_role_ == 0 || trace_role_ == 1) trace_sum_role_[trace_role_] += trace_delta_;
        if (trace_lines_ % 60u == 0u && trace_sum_role_[0] + trace_sum_role_[1] > 0) {
            std::fprintf(stderr, "[pose] last 60 frames: the extra frames moved %.0f%% of the poses' motion (50%% = even)\n",
                         100.0 * trace_sum_role_[0] / (trace_sum_role_[0] + trace_sum_role_[1]));
            trace_sum_role_[0] = trace_sum_role_[1] = 0;
        }
        std::fprintf(stderr, "[pose] frame %llu role %d: %u skinned meshes, %u changed, bones moved %.2f (most in one mesh %.2f); first mesh at eye (%.2f %.2f %.2f)\n",
                     (unsigned long long)stats.presents, trace_role_, trace_meshes_, trace_changed_, trace_delta_, trace_rich_,
                     trace_eye_[0], trace_eye_[1], trace_eye_[2]);
    }
    trace_prev_.swap(trace_now_);
    trace_now_.clear(); trace_seen_.clear();
    trace_delta_ = trace_rich_ = 0; trace_meshes_ = trace_changed_ = 0; trace_role_ = -1; trace_eye_set_ = false;
}

void YakumoVideo::pause() {
    if (ready_) renderer_->pause_interpolation();
}

void YakumoVideo::present(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) {
    if (!ready_ || !fb) return;
    const auto t0 = Clock::now();
    apply_settings();
    // Hybrid 60 fps (framerate 60, fps60_mode 0): 3D screens run the game at 30 and
    // Yakumo's interpolation shows the frames in between (recorded draws replayed
    // with blended matrices on the GPU); 2D screens still get the extra game frame.
    // Only while the game itself runs at 30, judged from what is seen: it flips
    // every second vblank (or slower). With the extra game frame (2D screens) it
    // flips every vblank, and interpolating those held frames back. (This used to
    // follow the hybrid mode's own 3D detection, which left interpolation off in
    // play while the renderer interpolated with frames recorded before the flip.)
    const bool flip_now = fb != last_fb_;
    ++since_flip_;
    if (flip_now) { flip_gap_[1] = flip_gap_[0]; flip_gap_[0] = since_flip_; since_flip_ = 0; }
    const bool game_at_30 = (flip_gap_[0] >= 2u && flip_gap_[1] >= 2u) || since_flip_ >= 2u;
    const bool want = settings().framerate == 60 && settings().fps60_mode == 0 && game_at_30;
    if (want != interpolating_) {
        renderer_->set_frame_rate(want ? aljibaxc::core::settings::FrameRate::Fps60 : aljibaxc::core::settings::FrameRate::Fps30);
        interpolating_ = want;
        static unsigned toggles = 0;
        if (++toggles <= 200) std::fprintf(stderr, "[gpu] frame interpolation %s (present %llu)\n", want ? "on" : "off", (unsigned long long)stats.presents);
    }
    // A new frame is shown when the game flips (the display address changes), as
    // Yakumo's host presents at sceDisplaySetFrameBuf: DXC draws into the hidden
    // buffer and flips afterwards, so presenting when its lists ended recorded the
    // frame against the buffer still on display, whose draws went elsewhere -
    // nothing to interpolate. Without interpolation the old rule stays; a frame
    // that waits more than two vblanks for a flip (a game drawing in place) is
    // shown anyway.
    const bool flipped = fb != last_fb_;
    last_fb_ = fb;
    // 60 fps extra frames: a held extra frame keeps the real frame on screen.
    const bool hold = !interpolating_ && fps60_skip_present(flipped);
    if (new_frame_) ++pending_;
    const bool show_new = interpolating_ ? (flipped || pending_ > 2u) : new_frame_;
    // Interpolating: the flip itself presented the frame (YakumoVideo::flip).
    const bool already = interpolating_ && flipped && flip_presented_;
    flip_presented_ = false;
    if (already) { new_frame_ = false; pending_ = 0; }
    if (show_new && !already && shadow && shadow->dumping()) shadow->finish_dump(fb, width, fmt);
    last_present = show_new ? 1 : interpolating_ ? 2 : 0;
    if (show_new) { new_frame_ = false; pending_ = 0; }
    static const bool trace_pose = std::getenv("ALJIBAXC_TRACE_POSE") != nullptr;
    if (trace_pose && show_new) trace_pose_frame();
    if (show_new && pick_frames_ > 0 && --pick_frames_ == 0) picks_.clear();   // picks cover one whole frame
    // Status every 120 vblanks (2 s): what the game and the renderer did.
    ++window_.presents; window_.flips += flipped ? 1u : 0u; window_.news += show_new ? 1u : 0u;
    if (flipped) ++stats.flips;
    // AljibaXC: the Android performance hint reports work per new picture (kernel.cpp perf_hint).
    if (flipped) kernel().note_flip(fps60_extra_frames_active() ? 1u : 2u);
    window_.betweens += (!show_new && interpolating_) ? 1u : 0u; window_.interp += interpolating_ ? 1u : 0u;
    window_.extra += fps60_extra_frames_active() ? 1u : 0u;
    if (window_.presents >= 120u) {
        std::fprintf(stderr, "[gpu] status: %u vblanks: %u flips (gap %u/%u vblanks), %u new frames shown, %u in-between presents; "
                             "interpolation on %u, hybrid extra frame %u; framerate %d, fps60_mode %d; poses evened %llu of %llu (repeating %llu; extra-frame poses %llu)\n",
                     window_.presents, window_.flips, flip_gap_[0], flip_gap_[1], window_.news, window_.betweens,
                     window_.interp, window_.extra, settings().framerate, settings().fps60_mode,
                     (unsigned long long)poses_smoothed_, (unsigned long long)poses_seen_,
                     (unsigned long long)poses_b_repeated_, (unsigned long long)poses_b_);
        poses_smoothed_ = poses_seen_ = poses_b_ = poses_b_repeated_ = 0;
        window_ = {};
    }
    if (hold) {
        last_present = 0;                                   // the picture on screen stays
    } else if (already) {
        // shown at the flip; nothing more at this vblank
    } else if (show_new) {                                  // the game flipped: a new frame
        const auto writeback_t0 = Clock::now();
        renderer_->write_back_frame(rt_.memory());          // the shown picture in VRAM, for game code reading it
        if (g_write_back_targets) renderer_->write_back_drawn_targets(rt_.memory(), psprecomp::GuestMemory::canonical(fb));
        ++stats.writebacks; stats.writeback_ms += ms_since(writeback_t0);
        // The flip's time drives Yakumo's interpolation schedule; without
        // interpolation the frame is shown at once (a time there held frames
        // back at 60 game frames a second: menus broken, the title white).
        if (interpolating_) renderer_->present(psprecomp::GuestMemory::canonical(fb), Clock::now());
        else renderer_->present(psprecomp::GuestMemory::canonical(fb));
    } else if (interpolating_) {
        renderer_->present_due();                           // an in-between frame, when one is due
    } else {
        // A vblank with nothing new: no list ran and the game did not flip. Making this present
        // again drew and submitted the same picture; on a Galaxy A51 that was ~7 ms each, most of the
        // vblanks while Stage 0 ran at ~15 new frames a second (1.01). Android skips it unless the
        // renderer needs it (an overlay, a window change, 250 ms without one).
        // ALJIBAXC_REPEAT_PRESENT=1 keeps every present, =0 skips them on any platform.
        static const bool keep_repeats = [] {
            const char *e = std::getenv("ALJIBAXC_REPEAT_PRESENT");
            if (e && *e) return *e == '1';
#if defined(__ANDROID__)
            return false;
#else
            return true;
#endif
        }();
        // Never when the game just flipped (the display address changed): that shows another buffer.
        if (keep_repeats || flipped || renderer_->repeat_present_needed()) renderer_->present(psprecomp::GuestMemory::canonical(fb));
        else ++stats.repeats_skipped;
    }
    stats.present_ms += ms_since(t0);
    aljibaxc::core::perf::add_render_time(Clock::now() - t0);      // its GPU waits are counted apart (wait_ms)
    ++stats.presents;
    if (on_present) on_present();
}

void YakumoVideo::idle_until(std::chrono::steady_clock::time_point wake) {
    // Yakumo's renderer expects present_due() while the game runs and
    // present_until() while it waits; with only one present_due() per vblank the
    // in-between frames rarely fell due in time and were skipped (30 fps look).
    if (ready_ && interpolating_) renderer_->present_until(wake);
}

// The game flipped (sceDisplaySetFrameBuf). While interpolating, the frame is
// presented here, at the moment of the flip, as Yakumo's own host does: the
// renderer's record then holds exactly the frame flipped to. At the next vblank
// the game has already drawn into the other buffer, so presenting there matched
// every frame against the wrong buffer ("nothing to blend").
void YakumoVideo::flip(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) {
    if (!ready_ || !interpolating_ || !fb) return;
    if (shadow && shadow->dumping()) shadow->finish_dump(fb, width, fmt);
    const auto writeback_t0 = Clock::now();
    renderer_->write_back_frame(rt_.memory());
    if (g_write_back_targets) renderer_->write_back_drawn_targets(rt_.memory(), psprecomp::GuestMemory::canonical(fb));
    ++stats.writebacks; stats.writeback_ms += ms_since(writeback_t0);
    renderer_->present(psprecomp::GuestMemory::canonical(fb), Clock::now());
    flip_presented_ = true;
    last_present = 1;
}

bool YakumoVideo::read_frame(std::vector<std::uint8_t> &px, std::uint32_t &w, std::uint32_t &h) {
    return ready_ && renderer_->read_frame(px, w, h);
}

bool YakumoVideo::capture_small(std::vector<std::uint32_t> &out) {
    return ready_ && renderer_->capture_small(out);
}
}  // namespace aljibaxc
