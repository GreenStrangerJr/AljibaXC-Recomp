// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/vulkan_renderer.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include "ge_state.hpp"
#include "kept_texture.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "settings/settings.hpp"

union SDL_Event;
struct SDL_Window;
struct ImDrawData;

namespace aljibaxc::core::gpu {

struct RendererConfig {
    std::string title{"AljibaXC"};
};

// Vulkan backend for the GE. Draw calls are rendered into an offscreen target
// per guest framebuffer, which is blitted to the window once per guest frame.
// A target holds the game's 480x272 screen at a multiple of that size, or,
// under Fill, at the window's shape: then each PSP pixel is wider (or taller)
// than square, the game draws a view of that shape (camera/game_aspect.hpp),
// and the 2D interface is drawn at its own proportions.
class VulkanRenderer {
public:
    VulkanRenderer();
    ~VulkanRenderer();
    VulkanRenderer(const VulkanRenderer &) = delete;
    VulkanRenderer &operator=(const VulkanRenderer &) = delete;

    // Returns false and fills `error` when the window or device cannot be created.
    bool initialize(const RendererConfig &config, std::string &error);
    void shutdown();
    [[nodiscard]] bool available() const noexcept;

    // AljibaXC: a window event from the host's event loop (platform_sdl), which
    // owns the window's events: size, display and safe-area changes, and F3
    // for the performance overlay.
    void handle_event(const SDL_Event &event);

    void begin_frame();
    // Call before walking each display list. Guest memory cannot change while a
    // list is walked, so texture contents are hashed once per list, not per draw.
    void begin_display_list();
    // AljibaXC: guest memory may have changed (the CPU ran during a display list,
    // e.g. at a stall): render targets are checked against it again.
    void guest_memory_changed();
    // GPU vertex decode (ALJIBAXC_GPU_DECODE): whether the display list about
    // to run should hand transformed triangle draws over undecoded
    // (GeState::set_raw_vertices), and whether it should also decode them
    // for ALJIBAXC_CHECK_GPU_DECODE.
    [[nodiscard]] bool gpu_decode() const;
    [[nodiscard]] bool check_gpu_decode() const;
    // Temporal skinning needs complete current spans, including vertices used
    // only by the older frame. Query before decoding a display list.
    [[nodiscard]] bool skinning_replay() const noexcept;
    void submit(const DrawCall &call, const GuestMemory &memory);
    // Writes the framebuffer shown a frame or two ago back to guest VRAM, in
    // the guest's pixel format at 480x272, so game code that copies a frame
    // out of VRAM with the CPU or DMA finds the picture instead of stale
    // bytes. Call once per frame before present(). ALJIBAXC_NO_FB_TEXTURES turns
    // it off along with sampling render targets as textures.
    void write_back_frame(GuestMemory &memory);
    // Before a GE block transfer reads guest memory: when `source` lies in a
    // framebuffer the renderer drew, finishes the work queued so far and
    // writes that framebuffer back to guest memory, so the copy gets the
    // picture. Waits for the GPU. ALJIBAXC_NO_FB_TEXTURES turns it off.
    // AljibaXC: `stride`, the transfer's rectangle (x, y, width, height from `source`) select which
    // framebuffer when several cover it.
    void read_back_framebuffer(std::uint32_t source, GuestMemory &memory, std::uint32_t stride = 0u,
        std::uint32_t x = 0u, std::uint32_t y = 0u, std::uint32_t width = 0u, std::uint32_t height = 0u);
    // AljibaXC: writes the framebuffer at exactly `address` back to guest memory
    // (only the guest pixels inside `rect`, x0 y0 x1 y1, when it is not empty).
    // Waits for the GPU.
    void read_back_target(std::uint32_t address, GuestMemory &memory, std::array<int, 4> rect = {0, 0, 0, 0});
    // AljibaXC: every VRAM framebuffer drawn this frame other than `displayed`, back to
    // guest memory where it was drawn: copied in this frame's commands and stored at
    // the next flip, one frame later, as the shown frame is (no wait for the GPU;
    // ALJIBAXC_SYNC_TARGET_WRITEBACK=1 waits and stores at once, as before). Symphony
    // of the Night copies parts of its PlayStation framebuffer with the CPU (Dracula's
    // vortex, the final portrait): without this it copied stale bytes (noise).
    void write_back_drawn_targets(GuestMemory &memory, std::uint32_t displayed);
    // Ends the frame and shows the target the guest just flipped to. Draws go to
    // a separate offscreen target per guest framebuffer address, so only the
    // displayed one reaches the window. `moment` is the real time the flip's
    // emulated time stands for (Kernel::real_time_of). With frame
    // interpolation the frame is shown by the presents that follow, between
    // this flip and the next, which count themselves (perf::count_present);
    // returns whether the flip itself presented the frame.
    bool present(
        std::uint32_t display_address, std::optional<std::chrono::steady_clock::time_point> moment = std::nullopt);
    // Frame interpolation (Video > Frame rate; gpu/frame_pacing.hpp). The
    // kernel calls present_due() while the game's code runs, to make a
    // present that has fallen due, and present_until() while it waits for
    // real time, to make those due before `wake`, sleeping up to each.
    void present_due();
    void present_until(std::chrono::steady_clock::time_point wake);
    // AljibaXC: whether a present with nothing new (no display list ran since the last one)
    // must still be made: an overlay or menu is drawn over the picture, the window or its
    // surface changed, or the last picture went out more than 250 ms ago (so the window
    // follows its size and turn within that). The host skips the other repeats on Android
    // (YakumoVideo::present): each cost ~7 ms of the game thread on a slow phone.
    [[nodiscard]] bool repeat_present_needed() const;
    // Drops the presents scheduled, as the game pauses.
    void pause_interpolation();
    // A load running faster than real time (kernel/fast_loading.hpp) flips
    // several times per refresh of the display. While it does, a flip reaches
    // the window only if the one before it was shown at least
    // kFastForwardPresentInterval ago; the others are drawn and not shown, and
    // frame interpolation waits until it is over.
    void set_fast_forward(bool on);
    void set_frame_rate(settings::FrameRate rate);
    // On, the frame rate steps down by itself rather than slow the game.
    void set_frame_rate_auto(bool automatic);
    // The refresh rate of the window's display as SDL reports it, 0 when unknown.
    [[nodiscard]] float display_refresh() const noexcept;
    // The rate frames are presented at now: the setting's, or a slower one
    // the renderer stepped down to so that the game keeps its speed.
    [[nodiscard]] double frame_rate_now() const noexcept;
    // Shows a frame the game wrote to memory itself instead of drawing it
    // with the GE, as the movie player does: the next present of
    // `display_address` shows these `width` x `height` pixels (R, G, B, A in
    // memory order, rows `stride` pixels apart), scaled to the target. Call
    // it at most once per presented frame.
    void upload_frame(std::uint32_t display_address, const std::uint8_t *pixels, std::uint32_t width,
        std::uint32_t height, std::uint32_t stride);

    // Writes the last rendered frame as a BMP; returns false if it could not be
    // read back. Used for screenshots without touching the window system.
    bool capture_frame(const std::filesystem::path &path);
    // The last frame the game flipped to (or the photo mode drew again), as
    // the game's render target holds it: `width` x `height` pixels at the
    // size the game is drawn at, R G B A, top row first, with nothing the
    // port draws over the window. Waits for the GPU. False if there is none.
    bool read_frame(std::vector<std::uint8_t> &pixels, std::uint32_t &width, std::uint32_t &height);
    // AljibaXC: queues a 480x272 copy of the frame just shown and gives an earlier
    // one (three frames back) when it is ready: R G B A as 0xAABBGGRR words, alpha
    // set. Never waits for the GPU in the normal case. For F12's last seconds.
    bool capture_small(std::vector<std::uint32_t> &out);
    // Writes the next presented window image, with the interface over it, as
    // a BMP once it has been drawn.
    void capture_window(const std::filesystem::path &path);

    // Display settings, applied at once. The initial values come from
    // settings::current() in initialize(). A scale of 0 follows the window's
    // size in pixels, including every later change of it.
    void set_internal_scale(std::uint32_t scale);
    void set_window_scale(std::uint32_t scale);
    void set_fullscreen(bool fullscreen);
    void set_present_mode(settings::PresentMode mode);
    [[nodiscard]] bool supports_present_mode(settings::PresentMode mode) const;
    void set_aspect(settings::Aspect aspect);
    void set_sharp_screen(bool sharp);
    void set_sharp_textures(bool sharp);
    // Draws an installed HD texture pack's images instead of the game's own
    // textures (texture_pack.hpp). Takes effect from the next frame; off
    // draws exactly what no pack would.
    void set_texture_pack(bool enabled);
    // AljibaXC: while the pack is on, the compatibility pack's rules win over
    // it (embedded_pack.hpp). Takes effect from the next frame.
    void set_texture_compat(bool enabled);
    // AljibaXC: a texture the menus write words into (kept_texture.hpp): drawn as
    // the game has it, never from the pack, while COMPATIBILITY is on.
    void set_kept_texture(KeptTexture kept);
    // For the menu: "Off", "Not installed", or how many textures the pack has
    // and how many of them are on the GPU.
    [[nodiscard]] std::string texture_pack_status() const;
    // Opens the pack again from the next frame, e.g. after an import.
    void reload_texture_pack();
    // While held, no pack is open, so an import can move its folder; true
    // from texture_pack_held() once the pack has been closed.
    void hold_texture_pack(bool hold);
    [[nodiscard]] bool texture_pack_held() const;
    // The folder the pack is read from (texture_pack_import.hpp): the
    // installed one (AljibaXC: textures/<disc id> beside the program, else
    // textures/<disc id> in the data directory), or the one the player uses in
    // place or ALJIBAXC_TEXTURE_PACK names.
    [[nodiscard]] std::string texture_pack_folder() const;
    // textures/ in the data directory.
    [[nodiscard]] static std::filesystem::path textures_root();
    void set_perf_overlay(bool visible);

    // The shape the game's 3D view should have, width over height: the
    // target's under Fill, the PSP's 480/272 otherwise.
    [[nodiscard]] float game_aspect() const noexcept;
    // Where the game's picture is in the window: left, top, width and
    // height, each a fraction of the window's.
    [[nodiscard]] std::array<float, 4> game_picture() const noexcept;
    // The size the game is drawn at, in pixels.
    [[nodiscard]] std::array<std::uint32_t, 2> target_size() const noexcept;

    [[nodiscard]] SDL_Window *window() const noexcept;
    [[nodiscard]] std::string device_name() const;
    // The GPU and its driver as far as initialize() got before it failed
    // ("Mali-G57 MC2, driver r32p1, Vulkan 1.1.177"), for an error a player
    // can report from a screenshot; empty when no GPU was chosen yet.
    [[nodiscard]] std::string device_summary() const;
    // Why the game's picture may be missing or wrong (a failed start-up
    // self-test, pipelines the driver refused), for the interface to show
    // over the game; empty while nothing is known to be wrong.
    [[nodiscard]] std::string gpu_problem() const;
    // Whether GPU compatibility mode is on this run, and why, for the menu:
    // "On (reason)" or "Off".
    [[nodiscard]] std::string gpu_compat_status() const;
    // Consumed once after compatibility actually turns on, at startup or in play.
    // Auto that remains off, and a plain-shader retry with Off, produce no event.
    [[nodiscard]] std::optional<settings::GpuCompat> take_gpu_compat_activation();
    // Sets up Dear ImGui's Vulkan backend on this window; the caller has
    // created the ImGui context and its SDL3 backend.
    bool initialize_ui(std::string &error);
    void shutdown_ui();
    // ImGui_ImplVulkan_NewFrame, before ImGui::NewFrame.
    void begin_ui_frame();
    // Draw data from ImGui::Render, drawn over the next presented image.
    void set_ui_draw_data(ImDrawData *draw_data);
    // Presents a frame outside the game's own flips: the last game frame when
    // there is one and `show_game` is set, a plain background otherwise, with
    // the interface over it. Used while the game is paused or not started.
    void present_ui(bool show_game);
    // Where the game's picture is in the window (pixels): for drawing over it.
    bool game_rect(int &x, int &y, int &width, int &height) const;

    [[nodiscard]] std::uint64_t frames_presented() const noexcept;
    [[nodiscard]] std::uint64_t draws_submitted() const noexcept;

    // AljibaXC: the render worker (ALJIBAXC_RENDER_THREAD=1), counted since the
    // start: draws handed to it, draws it could not take (they drain it and record on the game thread),
    // times the game thread waited for it to finish and for how long, times the ring was full, and the most
    // draws it was ever behind by. All zero while it is off.
    struct WorkerStats {
        std::uint64_t queued{};
        std::uint64_t inline_target{};   // sampled a render target
        std::uint64_t inline_other{};    // raw vertices, replay, no async uploads, a texture pack ...
        std::uint64_t drains{};
        std::uint64_t full_waits{};
        std::uint64_t high_water{};
        double drain_ms{};
    };
    [[nodiscard]] WorkerStats worker_stats() const noexcept;

    // AljibaXC: draws that reused the state cached from the draw before (hits), had to
    // compute it (misses), could not use the cache (ineligible), and check-mode differences (ALJIBAXC_CHECK_STATE_CACHE=1).
    struct StateCacheStats {
        std::uint64_t hits{};
        std::uint64_t misses{};
        std::uint64_t ineligible{};
        std::uint64_t failures{};
    };
    [[nodiscard]] StateCacheStats state_cache_stats() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace aljibaxc::core::gpu
