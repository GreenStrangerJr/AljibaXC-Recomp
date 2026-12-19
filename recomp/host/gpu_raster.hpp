// SPDX-License-Identifier: GPL-2.0-or-later
// GPU rasteriser (SDL3 GPU API: Vulkan, later D3D12). It replaces the software
// rasteriser for a batch of the renderer's jobs: the renderer still decodes,
// transforms, lights and clips vertices and decodes textures; the GPU rasterises,
// textures and blends the screen-space triangles and sprites into a GPU copy of
// each target framebuffer. First version: the rows a batch touches are uploaded
// from emulated VRAM before and downloaded after it, so VRAM stays exact and the
// rest of the host is unchanged. Batches using a feature not handled here yet
// (stencil, logic op, colour test, fog, doubled blend factors, ...) are left to
// the software rasteriser.
#pragma once
#include <psprecomp/runtime.hpp>
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace aljibaxc {
struct GpuDrawState {             // the parts of the renderer's DrawState the GPU path needs
    const std::uint32_t *R;       // GE registers (256)
    const std::uint32_t *texp; int tw, th;
    std::uint64_t tex_id;         // content serial: changes whenever texp's pixels are produced again
    std::uint32_t vram_addr = 0, vram_bufw = 0;   // != 0: 8888 texture sampled from a GPU-resident framebuffer
};
struct GpuVtx { float x, y, z, w, u, v, r, g, b, a; };   // the renderer's Vtx layout
struct GpuJob { std::uint8_t kind; std::uint32_t state; GpuVtx v[3]; };

class GpuRaster {
public:
    GpuRaster();
    ~GpuRaster();
    bool ok() const;                                      // device created
    static bool supports(const GpuDrawState &s);          // can this state be drawn on the GPU?
    bool holds(std::uint32_t addr, std::uint32_t stride) const;   // an 8888 framebuffer copy covers addr (same stride)
    // Draw the jobs (in order) into the framebuffers they target; emulated VRAM is
    // read before and written after, for the rows touched.
    void draw(const std::vector<GpuDrawState> &states, const GpuJob *jobs, std::size_t n, psprecomp::GuestMemory &mem,
              int texture_filter);
    // Residency: the GPU copies are authoritative between sync points.
    void sync(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi);   // download GPU-newer rows overlapping [lo, hi)
    void sync_all(psprecomp::GuestMemory &mem);
    // VRAM in [lo, hi) may have changed outside the GPU: GPU-newer rows of the
    // overlapping buffers are downloaded first, then they are re-uploaded on next use.
    void invalidate(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi);
    void invalidate_all(psprecomp::GuestMemory &mem);
    struct Stats { std::uint64_t batches = 0, draws = 0, uploads = 0, fb_uploads = 0, fb_downloads = 0, hashed_words = 0, gpu_copies = 0; double ms = 0, hash_ms = 0, sync_ms = 0; } stats;
    struct Impl;                                          // (opaque implementation)
private:
    std::unique_ptr<Impl> p_;
};
double gpu_sync_ms();         // (profile) total time spent waiting for GPU results
}  // namespace aljibaxc
