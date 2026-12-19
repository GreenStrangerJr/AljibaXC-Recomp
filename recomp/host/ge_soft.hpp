// SPDX-License-Identifier: GPL-2.0-or-later
// Software renderer for the PSP GE. Draws into guest VRAM like the real GPU,
// and converts the displayed framebuffer for the platform layer at vblank.
#pragma once
#include "gpu_raster.hpp"
#include <memory>
#include "backends.hpp"
#include "psprecomp/runtime.hpp"
#include <array>
#include <map>
#include <cstdint>
#include <functional>
#include <vector>
#include <cstdio>
#include <string>

namespace aljibaxc {
extern int g_texture_filter;    // settings: 0 game, 1 nearest, 2 bilinear
// 60 fps (fps60.cpp) tells the renderer which kind of frame the lists belong to:
// 0 none, 1 a real (tick-1) frame, 2 the extra (tick-2) frame. A real frame's
// trailing 2D layer (the 2D draws after its last 3D draw: the HUD) is kept; an
// extra frame whose own trailing 2D layer is smaller (the game queues its HUD
// once per frame, so the second draw can lack it) gets the kept one on top.
void set_frame_role(int role);
// Also told every role (the Vulkan renderer's pose smoothing, yakumo_video.cpp).
void set_frame_role_listener(std::function<void(int)> listener);
// Hybrid 60 fps: whether any 3D draw was recorded since the previous call (resets).
bool renderer_drew_3d_since_last_query();
void note_drew_3d();   // for other renderers (the Vulkan backend): a 3D draw happened

class SoftGe : public VideoBackend {
public:
    explicit SoftGe(psprecomp::Runtime &rt);
    void ge_command(std::uint32_t pc, std::uint32_t cmd, std::uint32_t data) override;
    void present(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt) override;

    // Called with the displayed frame as 480x272 RGBA8 (R first).
    std::function<void(const std::uint32_t *rgba, int w, int h)> on_frame;

    struct Stats {
        std::uint64_t prims{}, triangles{}, sprites{}, pixels{}, transfers{}, unsupported_tex{};
        std::uint64_t ignored[256]{};      // commands with an effect the renderer does not implement
        std::uint64_t texfmt[16]{};        // draws per texture format
        std::uint64_t primtype[8]{};       // draws per primitive type
        std::uint64_t through{}, transformed{}, vram_textures{};
        double prim_ms{}, present_ms{}, tex_ms{};
        std::uint64_t tex_decodes{}, tex_hits{}, tex_partial{}, tex_vram_reuse{};
        double async_wait_ms{};
        std::uint64_t gpu_batches{}, gpu_fallback_batches{};
        double flush_ms{}, replay_ms{};
        std::uint64_t tex_gpu_vram{};                         // VRAM textures sampled on the GPU (no download)                       // (profile) rasterising / GPU submission; interpolation replay
    } stats;
    std::string report() const;            // human-readable summary of the above

    // Frame dump: memory + renderer state now, then every command until the next present.
    // State only (the Vulkan renderer draws): registers, matrices, palettes are kept
    // so frame dumps can be written; no drawing, no transfers, no interpolation.
    void set_state_only(bool on) { state_only_ = on; }
    // Completes a frame dump without presenting (state-only mode).
    void finish_dump(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt);
    void start_dump(const std::string &path);
    bool dumping() const { return dump_ != nullptr; }
    // Replay support (tests/ge_replay.cpp)
    std::vector<std::uint8_t> save_state() const;
    void load_state(const std::vector<std::uint8_t> &s);
    void list_done() override {
        if (role_ == 2 && hud_carry_) flush(); else flush_async();   // (the HUD carry-over needs the jobs here)
        if (role_ == 2) { finish_extra_frame(); trace_pose(); role_ = 0; }
        tex_dirty_ = true; vram_valid_ = false; vram_writes_.clear();
        if (gpu_ && !replaying_) { flush(); gpu_->sync_all(rt_.memory()); }   // VRAM exact between lists
        if (list_open_ && !replaying_) interp_list_end();
    }
    void flush_async();
    void wait_async();
    void trace_pose();
    void on_role(int role);
    unsigned pose_blended_count() const { return pose_blended_; }
    std::size_t pose_records() const { return pose_a_.size(); }

private:
    struct Vtx { float x, y, z, w, u, v, r, g, b, a; };

    void prim(std::uint32_t type, std::uint32_t count);
    bool fetch(std::uint32_t index, Vtx &out);
    void triangle(Vtx a, Vtx b, Vtx c, bool clip);
    void sprite(const Vtx &a, const Vtx &b);
    // Deferred, band-parallel rasterization: draws become jobs referencing a GE
    // state snapshot; flush() runs all jobs with every render thread handling its
    // own interleaved rows, in submission order (identical output to serial).
    struct DrawState {
        std::array<std::uint32_t, 256> R;
        const std::uint32_t *texp;
        int tw, th;
        std::uint64_t tex_id;      // content serial of texp
        std::uint32_t vram_addr, vram_bufw;   // != 0: 8888 texture sampled from a GPU-resident framebuffer
    };
    struct Job { std::uint8_t kind; std::uint32_t state; Vtx v[3]; };   // kind 0 triangle, 1 sprite
    std::vector<DrawState> states_;
    std::vector<Job> jobs_;
    std::uint32_t cur_state_{};
    bool in_prim_{};                  // prim() is timing itself (avoid double counting flushes)
    // HUD carry-over for 60 fps (see set_frame_role).
    int role_ = 0;
    // Pose blending (60 fps): a real frame's bone matrices per skinned draw; the extra
    // frame (built with the next animation pose) draws each matching skinned draw with
    // the average of both, i.e. half way between the two poses.
    struct PoseKey { std::uint32_t vaddr, iaddr, vtype, count; };
    struct PoseRec { PoseKey key; float bones[8][12]; float world[12]; };
    std::vector<PoseRec> pose_a_;
    std::size_t pose_cursor_ = 0;
    unsigned pose_blended_ = 0;
    unsigned pose_changed_ = 0, pose_skinned_ = 0;   // extra frame: skinned draws seen / with a different pose
    std::vector<PoseRec> pose_b_pre_;                 // diagnostics: predicted next poses (before blending)
    std::size_t pose_check_cursor_ = 0;
    unsigned pose_checked_ = 0, pose_predicted_ok_ = 0;
    std::vector<PoseRec> pose_prev_a_;                // diagnostics: the previous real frame's poses
    std::vector<float> d_effect_, d_step_, d_error_;  // per matched part: |A-Bpre|, |A-A'|, |Bpre-A'|
    void trace_prediction();
    bool hud_carry_ = false;          // HUD carry-over (superseded by running lists after a swap)
    // 60 fps by interpolation (settings framerate 60, fps60_mode 0): each list is
    // recorded (start state, VRAM, commands) and, when it ends, replayed with every
    // matched 3D draw's transforms (world, view, projection, bones) blended half way
    // towards the previous frame's; that image is shown on the first vblank of the
    // new frame, the real frame on the next. Real frames are unchanged.
    struct GeCmd { std::uint32_t pc, cmd, data; };
    struct XRec { PoseKey key; float world[12], view[12], proj[16], bones[8][12]; bool skinned; };
    bool interp_ = false, replaying_ = false, list_open_ = false, list_has_3d_ = false;
    std::vector<GeCmd> list_cmds_;
    std::vector<std::uint8_t> list_vram_, list_state_;
    std::vector<XRec> xprev_, xcur_;
    std::size_t xcursor_ = 0;
    // One pending in-between image per framebuffer: the next frame's list (into the
    // other buffer) runs before this buffer is displayed, so a single slot would be
    // overwritten before its vblank.
    struct InterpImage { std::uint32_t fb = 0; bool pending = false; std::vector<std::uint32_t> img; };
    InterpImage interp_slots_[6];
    unsigned interp_next_slot_ = 0;
    unsigned interp_matched_ = 0, interp_draws_ = 0;
    struct DrawTarget { std::uint32_t fb, width, fmt; };
    std::vector<DrawTarget> replay_targets_;      // buffers the replayed list drew into
    void interp_list_start();
    void interp_list_end();
    void read_fb(std::uint32_t fb, std::uint32_t width, std::uint32_t fmt, std::vector<std::uint32_t> &out);
    // VRAM write tracking: textures read from VRAM are re-read (with a flush) only when
    // the GE wrote their range since the last read. Within one list only the GE writes
    // VRAM; the CPU may write it between lists, so list_done() invalidates the copy.
    // A GE write into VRAM: a rectangle in a buffer (base, stride in pixels, bytes per pixel).
    struct VramWrite { std::uint32_t base, stride, bpp; int x0, y0, x1, y1; std::uint64_t gen; };
    std::vector<VramWrite> vram_writes_;
    std::uint64_t jobs_queued_ = 0;
    std::unique_ptr<GpuRaster> gpu_;                // ALJIBAXC_GPU=1: the GPU rasteriser
    bool gpu_tried_ = false, gpu_software_wrote_ = false;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> fallback_ranges_;   // VRAM a software batch used
    bool flush_gpu();                               // the batch on the GPU, if every state is supported
    std::shared_ptr<void> async_batch_;   // jobs the render threads are rasterizing after a list ended
    bool async_busy_ = false;      // monotonic count of queued draw jobs (flushes do not reset it)
    std::uint64_t vram_gen_ = 0, vram_fetch_gen_ = 0;
    bool vram_valid_ = false;
    int vram_box_[4] = {0, 0, -1, -1};   // x0, x1, y0, y1 of the region read
    float prim_box_[4] = {0, 0, -1, -1};   // bounding box of the jobs queued by the current draw
    void push_job(const Job &j);
    void note_vram_write(std::uint32_t base, std::uint32_t stride, std::uint32_t bpp, int x0, int y0, int x1, int y1);
    bool vram_written_since(std::uint32_t base, std::uint32_t stride, std::uint32_t bpp, int x0, int y0, int x1, int y1,
                            std::uint64_t gen) const;
    std::vector<DrawState> ov_states_;
    std::vector<Job> ov_jobs_;
    std::vector<std::vector<std::uint32_t>> ov_tex_;
    unsigned extra_2d_ = 0;           // the extra frame's trailing 2D draws so far
    std::uint32_t extra_fb_[2] = {0, 0};
    bool extra_fb_seen_ = false;     // (the buffer at VRAM offset 0 has register value 0)
    bool extra_done_ = false;
    void record_overlay();            // real frame: keep its 2D draws
    void finish_extra_frame();        // extra frame without 2D draws: draw them
    void push_state();
    void flush();
    void raster_triangle(const DrawState &S, const Vtx &a, const Vtx &b, const Vtx &c, int band, int nb);
    void raster_sprite(const DrawState &S, const Vtx &a, const Vtx &b, int band, int nb);
    void line(const Vtx &a, const Vtx &b);
    template <class F> void shade_span(const DrawState &S, int y, int x0, int x1, F &&attr);
    void project(Vtx &v) const;
    void light(float nx, float ny, float nz, float px, float py, float pz, float vc[4], float out[4]) const;
    void transfer();
    void load_texture(const float *uv_box = nullptr);   // uv_box: {umin, umax, vmin, vmax} of the draw
    void sample(float u, float v, float out[4]);
    std::uint32_t read_fb(std::uint32_t addr) const;
    std::uint32_t addr(std::uint32_t data) const { return ((base_ | data) + offset_) & 0x0FFFFFFFu; }

    psprecomp::Runtime &rt_;
    std::array<std::uint32_t, 256> reg_{};
    std::uint32_t base_{}, offset_{}, vaddr_{}, iaddr_{};
    float world_[12]{1,0,0, 0,1,0, 0,0,1, 0,0,0}, view_[12]{1,0,0, 0,1,0, 0,0,1, 0,0,0};
    float proj_[16]{1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1}, tgen_[12]{};
    float bones_[8][12]{};
    float morph_[8]{1};
    int world_i{}, view_i{}, proj_i{}, bone_i{}, tgen_i{};
    std::uint8_t clut_[1024]{};
    // decoded level-0 textures, cached by parameters + raw bytes + palette
    struct TexEntry { std::vector<std::uint8_t> raw, clut; std::vector<std::uint32_t> px; std::uint64_t used{}, serial{}; };
    // Content serial of the current texture (changes whenever its pixels are produced
    // again): the GPU rasteriser re-uploads by serial instead of hashing.
    std::uint64_t tex_id_ = 1, tex_serial_ = 1, vram_serial_ = 0;
    std::uint32_t gpu_vram_addr_ = 0, gpu_vram_bufw_ = 0;   // current texture sampled on the GPU from a framebuffer
    std::vector<std::vector<std::uint32_t>> resolved_tex_;     // GPU-sampled textures read back for a software batch
    std::map<std::array<std::uint32_t, 7>, TexEntry> tex_cache_;
    std::uint64_t tex_tick_{};
    std::vector<std::uint32_t> tex_fallback_{0xFFFF00FFu};
    const std::uint32_t *tex_{tex_fallback_.data()};
    // VRAM colour textures (render targets, often the framebuffer being drawn):
    // only the region a draw samples is refreshed, from current VRAM.
    std::vector<std::uint32_t> vram_tex_;
    std::array<std::uint32_t, 5> vram_key_{};
    int tex_w{1}, tex_h{1};
    bool tex_dirty_{true};
    std::FILE *dump_{};
    std::uint32_t dump_count_{};
    bool dump_started_{};           // first command seen: state + VRAM written
    unsigned dump_wait_{};          // presents waited without any command
    void dump_region(std::uint32_t base, std::uint32_t size);
    bool state_only_ = false;
};

}  // namespace aljibaxc
