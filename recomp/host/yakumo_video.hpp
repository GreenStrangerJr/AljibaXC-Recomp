// SPDX-License-Identifier: GPL-2.0-or-later
// Video backend on the renderer ported from Yakumo (core/gpu, MIT; CREDITS.md):
// GE commands from AljibaXC's list walker go to GeState, whose draw calls go to the
// Vulkan renderer; presents go through its own window and swapchain. Block
// transfers read GPU-drawn framebuffers back first; the displayed frame is
// written back to VRAM once per present, for game code that reads it.
#pragma once
#include "backends.hpp"
#include <psprecomp/runtime.hpp>
#include <chrono>
#include <functional>
#include <memory>
#include <utility>
#include <vector>
#include <array>
#include <unordered_map>

struct SDL_Window;
namespace aljibaxc::core::gpu { class VulkanRenderer; class GeState; }

namespace aljibaxc {
class SoftGe;
// Rondo of Blood (PCE.ELF) and Symphony of the Night (PS.ELF): their pixel art is
// drawn sharp, every texture sampled sharp bilinear (square pixels), instead of
// the games' bilinear filtering (blurry when stretched or rendered above x1).
// Set before the renderer is created; ALJIBAXC_PCE_SMOOTH=1 keeps the game's filtering.
void set_sharp_program(bool on);
// Symphony of the Night (PS.ELF): each frame, the framebuffers it drew (its
// PlayStation framebuffer) are written back to guest VRAM, which its CPU code
// copies from (VulkanRenderer::write_back_drawn_targets). ALJIBAXC_NO_TARGET_WRITEBACK=1
// turns it off.
void set_write_back_targets(bool on);
class YakumoVideo : public VideoBackend {
public:
    explicit YakumoVideo(psprecomp::Runtime &rt);
    ~YakumoVideo() override;
    bool ok() const { return ready_; }
    SDL_Window *window() const;
    // A window event from the host's event loop (an SDL_Event): the renderer
    // follows the window's size and display through these.
    void handle_event(const void *sdl_event);
    void ge_command(std::uint32_t pc, std::uint32_t cmd, std::uint32_t data) override;
    void list_done() override;
    void list_resumed() override;
    void ge_run_begin() override;
    void ge_run_end() override;
    void present(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) override;
    void flip(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) override;
    // Reads the last presented frame (RGBA, the renderer's internal size).
    bool read_frame(std::vector<std::uint8_t> &px, std::uint32_t &w, std::uint32_t &h);
    bool capture_small(std::vector<std::uint32_t> &out);   // F12's last seconds (VulkanRenderer::capture_small)
    std::function<void()> on_present;        // after each present (the host's per-frame work)
    SoftGe *shadow = nullptr;                 // state-only software renderer: frame dumps for bug reports
    int last_present = 0;                     // 1 new game frame, 2 in-between (interpolated), 0 repeat
    bool interpolating() const { return interpolating_; }
    // F12 reports: watch the memory of the draws under a click (PSP pixels) in
    // the next frame (see write_watch.cpp).
    void pick_at(int x, int y) { picks_.push_back({x, y}); pick_frames_ = 2; }
    // The kernel is about to wait until `wake`: present interpolated frames due
    // before it (Yakumo's present_until, which sleeps up to each).
    void idle_until(std::chrono::steady_clock::time_point wake);
    // flips: new game frames (the game flipped) seen at a present; repeats_skipped: presents of an
    // unchanged picture not made (Android, see present()).
    // For the GE-worker design (docs/RESEARCH.md, option 6): what would force the game thread to wait for a
    // worker. lists: list runs (EnQueue / UpdateStallAddr); transfers: block transfers (a GPU readback each);
    // readback_ms: time in those readbacks; writebacks / writeback_ms: the shown picture copied into guest VRAM.
    struct Stats { std::uint64_t draws = 0, presents = 0, transfers = 0, flips = 0, repeats_skipped = 0, lists = 0, writebacks = 0;
                   double list_ms = 0, present_ms = 0, readback_ms = 0, writeback_ms = 0; } stats;
    void shutdown();
    // The render worker's counters since the start (VulkanRenderer::WorkerStats; all zero while it is off).
    struct WorkerCounts { double queued = 0, inline_target = 0, inline_other = 0, drains = 0, full_waits = 0, high_water = 0, drain_ms = 0; };
    [[nodiscard]] WorkerCounts worker_counts() const;
    // GeState's refreshes of the DrawCall's state (slice B1) and check-mode failures, since the start.
    [[nodiscard]] std::uint64_t ge_state_copies() const;
    [[nodiscard]] std::uint64_t ge_state_check_failures() const;
    // The renderer's state cache (slice B2): hits, misses, ineligible draws, check-mode failures, since the start.
    struct StateCacheCounts { double hits = 0, misses = 0, ineligible = 0, failures = 0; };
    [[nodiscard]] StateCacheCounts state_cache_counts() const;
    // The settings menu: the renderer (its ImGui hooks), applying settings()
    // while the game is paused, and pausing the frame schedule.
    aljibaxc::core::gpu::VulkanRenderer *renderer() const { return renderer_.get(); }
    void apply_settings();
    void pause();
private:
    friend struct Tester;   // tests/menu_preview.cpp
    psprecomp::Runtime &rt_;
    std::unique_ptr<aljibaxc::core::gpu::VulkanRenderer> renderer_;
    std::unique_ptr<aljibaxc::core::gpu::GeState> ge_;
    bool ready_ = false, list_open_ = false;
    bool new_frame_ = false;      // lists ran since the last present
    std::chrono::steady_clock::time_point run_start_{};   // ge_run_begin (list work is timed per run)
    unsigned run_depth_ = 0;
    std::vector<std::pair<int, int>> picks_;
    int pick_frames_ = 0;          // frames the picks stay armed
    std::uint32_t last_fb_ = 0;   // display address at the last present (a change = the game flipped)
    unsigned pending_ = 0;        // vblanks a drawn frame has waited for its flip
    unsigned since_flip_ = 0;     // vblanks since the last flip
    bool flip_presented_ = false; // the flip presented its frame at sceDisplaySetFrameBuf
    unsigned flip_gap_[2] = {1, 1};  // vblanks between the last flips (1: the game runs at 60)
    struct Window { unsigned presents = 0, flips = 0, news = 0, betweens = 0, interp = 0, extra = 0; } window_;
    bool interpolating_ = false;  // Yakumo's frame interpolation is on
    int applied_res_ = -1;        // gpu_res as last applied
    int applied_tex_ = -1, applied_screen_ = -1, applied_aspect_ = -1, applied_2d_ = -1;
    // 60 fps (extra game frame): the game poses its characters only in the
    // first of its two logic ticks, so every second frame repeated a pose. The
    // tick-1 frame (role 1) is drawn with each skinned mesh's bones half way
    // between the previous frame's pose and its own (see on_frame_role).
    void on_frame_role(int role);
    void smooth_pose(std::uint32_t vertex_address, std::uint32_t vertex_type, float *bones, const float *world, const float *view);
    void even_pose(std::uint32_t vertex_address, std::uint32_t vertex_type, float *bones);
    int pose_role_ = 0;
    // Per skinned mesh: its last bones as the game drew them, which frame kind
    // they were from, the last tick-1 step, and the share of a two-frame step
    // the extra frame covers (smoothed).
    struct PoseTrack { std::array<float, 96> last{}; int last_role = -1; float step_a = 0.0f; float share = 0.0f; bool has_share = false; std::uint32_t seen = 0; };
    std::unordered_map<std::uint64_t, PoseTrack> pose_tracks_;
    std::uint32_t pose_frame_ = 0;
    std::unordered_map<std::uint32_t, std::uint32_t> pose_seen_;   // occurrences of a mesh this frame
    std::uint64_t poses_smoothed_ = 0, poses_seen_ = 0, poses_b_ = 0, poses_b_repeated_ = 0;
    // ALJIBAXC_TRACE_POSE=1: per shown frame, how much the skinned meshes' bones
    // changed since the frame before (and the frame's role), 1200 lines.
    std::unordered_map<std::uint64_t, std::array<float, 96>> trace_prev_, trace_now_;
    std::unordered_map<std::uint32_t, std::uint32_t> trace_seen_;
    double trace_sum_role_[2] = {0, 0};   // bones moved in tick-1 frames and extra frames, for the share line
    double trace_delta_ = 0, trace_rich_ = 0;
 unsigned trace_meshes_ = 0, trace_changed_ = 0, trace_lines_ = 0; int trace_role_ = -1;
    float trace_eye_[3] = {0, 0, 0}; bool trace_eye_set_ = false;   // eye-space position of the frame's first skinned mesh
    void trace_pose_frame();
};
}  // namespace aljibaxc
