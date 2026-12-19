// SPDX-License-Identifier: GPL-2.0-or-later
// GPU rasteriser: see gpu_raster.hpp.
#include "gpu_raster.hpp"
#if ALJIBAXC_GPU_RASTER
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace aljibaxc {
namespace {
#include "shaders/ge_vert.spv.h"
#include "shaders/ge_frag.spv.h"

constexpr int kTexW = 512, kTexH = 512;                      // GPU copy of a PSP framebuffer
constexpr std::uint32_t kVram = 0x04000000u, kVramEnd = 0x04200000u;

struct Uniforms { std::int32_t a[4], b[4], c[4]; float env[4]; };

std::uint32_t fb_addr(const std::uint32_t *R) { return ((((R[0x9D] >> 16) & 0xFF) << 24) | (R[0x9C] & 0xFFFFFF)) & 0x0FFFFFFFu; }
std::uint32_t zb_addr(const std::uint32_t *R) { return ((((R[0x9F] >> 16) & 0xFF) << 24) | (R[0x9E] & 0xFFFFFF)) & 0x0FFFFFFFu; }
bool is_clear(const std::uint32_t *R) { return R[0xD3] & 1; }
bool ztest_on(const std::uint32_t *R) { return !is_clear(R) && (R[0x23] & 1); }
bool zwrite_on(const std::uint32_t *R) { return is_clear(R) ? ((R[0xD3] >> 10) & 1) : (ztest_on(R) && !(R[0xE7] & 1)); }

SDL_GPUBlendFactor blend_factor(std::uint32_t f, bool src) {
    switch (f) {
    case 0: return src ? SDL_GPU_BLENDFACTOR_DST_COLOR : SDL_GPU_BLENDFACTOR_SRC_COLOR;
    case 1: return src ? SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_COLOR : SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_COLOR;
    case 2: return SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    case 3: return SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    case 4: return SDL_GPU_BLENDFACTOR_DST_ALPHA;
    case 5: return SDL_GPU_BLENDFACTOR_ONE_MINUS_DST_ALPHA;
    default: return SDL_GPU_BLENDFACTOR_CONSTANT_COLOR;      // the fixed colour (10+)
    }
}
SDL_GPUBlendOp blend_op(std::uint32_t e) {
    switch (e) {
    case 1: return SDL_GPU_BLENDOP_SUBTRACT; case 2: return SDL_GPU_BLENDOP_REVERSE_SUBTRACT;
    case 3: return SDL_GPU_BLENDOP_MIN; case 4: return SDL_GPU_BLENDOP_MAX; default: return SDL_GPU_BLENDOP_ADD;
    }
}
SDL_GPUCompareOp compare_op(std::uint32_t f) {
    static const SDL_GPUCompareOp m[8] = {SDL_GPU_COMPAREOP_NEVER, SDL_GPU_COMPAREOP_ALWAYS, SDL_GPU_COMPAREOP_EQUAL,
        SDL_GPU_COMPAREOP_NOT_EQUAL, SDL_GPU_COMPAREOP_LESS, SDL_GPU_COMPAREOP_LESS_OR_EQUAL, SDL_GPU_COMPAREOP_GREATER,
        SDL_GPU_COMPAREOP_GREATER_OR_EQUAL};
    return m[f & 7];
}
// Bytes 0..3 of the write mask (1 bits are kept): all-0 byte = written, all-1 = kept.
int write_mask_bits(const std::uint32_t *R, bool &uniform) {
    const std::uint32_t keep = (R[0xE8] & 0xFFFFFF) | ((R[0xE9] & 0xFF) << 24);
    int bits = 0; uniform = true;
    for (int ch = 0; ch < 4; ch++) {
        const std::uint32_t byte = (keep >> (8 * ch)) & 0xFF;
        if (byte == 0) bits |= 1 << ch; else if (byte != 0xFF) uniform = false;
    }
    return bits;
}
std::uint32_t rows_in_vram(std::uint32_t addr, std::uint32_t stride, std::uint32_t bpp) {
    const std::uint32_t cols = std::min<std::uint32_t>(stride, kTexW);
    std::uint32_t rows = kTexH;
    while (rows > 0 && addr + ((rows - 1) * stride + cols) * bpp > kVramEnd) --rows;
    return rows;
}
}  // namespace

struct GpuRaster::Impl {
    SDL_GPUDevice *dev = nullptr;
    SDL_GPUShader *vs = nullptr, *fs = nullptr;
    SDL_GPUTextureFormat depth_fmt = SDL_GPU_TEXTUREFORMAT_D16_UNORM;
    // A GPU copy of a VRAM buffer: stale = VRAM is newer (upload before use);
    // rows d0..d1 = the GPU is newer (download at a sync point).
    struct Target { SDL_GPUTexture *tex = nullptr; std::uint32_t addr = 0, stride = 0, bpp = 4; bool stale = true; int d0 = 1, d1 = 0; std::uint64_t serial = 0; };
    std::uint64_t write_serial = 0;           // order of drawing into targets (overlapping copies: the latest wins)
    std::unordered_map<std::uint32_t, Target> color, depth;  // keyed by VRAM address
    std::unordered_map<std::uint64_t, SDL_GPUGraphicsPipeline *> pipelines;
    std::unordered_map<int, SDL_GPUSampler *> samplers;
    struct Tex { SDL_GPUTexture *tex = nullptr; int w = 0, h = 0; std::uint64_t hash = 0; };
    std::unordered_map<const std::uint32_t *, Tex> textures;
    SDL_GPUTexture *white = nullptr;
    std::unordered_map<std::uint64_t, SDL_GPUTexture *> scratch;   // GPU copies of framebuffer regions (by size)
    Target *find_color(std::uint32_t addr, std::uint32_t stride) {
        Target *best = nullptr;                   // the copy whose base is closest below addr
        for (auto &[a, t] : color)
            if (t.tex && t.bpp == 4 && t.stride == stride && addr >= t.addr && addr < hi_of(t) && (!best || t.addr > best->addr)) best = &t;
        return best;
    }
    static std::uint32_t hi_of(const Target &t) { return t.addr + t.stride * t.bpp * kTexH; }
    static bool overlap(const Target &a, const Target &b) { return a.tex && b.tex && a.addr < hi_of(b) && b.addr < hi_of(a); }
    // Download (oldest write first) every dirty target overlapping [lo, hi), except `skip`.
    void download_overlapping(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi, const Target *skip1, const Target *skip2,
                              bool mark_stale, std::uint64_t *count);
    // Upload a whole stale buffer (no wait); VRAM it covers is brought up to date first.
    void upload_target(psprecomp::GuestMemory &mem, Target &t) {
        if (!t.tex || !t.stale) return;
        download_overlapping(mem, t.addr, hi_of(t), &t, nullptr, false, nullptr);
        const std::uint32_t rows = rows_in_vram(t.addr, t.stride, t.bpp), cols = std::min<std::uint32_t>(t.stride, kTexW);
        if (!rows) { t.stale = false; return; }
        const std::uint32_t bytes = rows * kTexW * t.bpp;
        SDL_GPUTransferBufferCreateInfo ci{}; ci.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD; ci.size = bytes;
        SDL_GPUTransferBuffer *tb = SDL_CreateGPUTransferBuffer(dev, &ci);
        auto *dst = static_cast<std::uint8_t *>(SDL_MapGPUTransferBuffer(dev, tb, false));
        for (std::uint32_t y = 0; y < rows; y++) {
            std::memset(dst + y * kTexW * t.bpp, 0, std::size_t(kTexW) * t.bpp);
            mem.copy_out(t.addr + y * t.stride * t.bpp, std::span<std::uint8_t>(dst + y * kTexW * t.bpp, cols * t.bpp));
        }
        SDL_UnmapGPUTransferBuffer(dev, tb);
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(dev);
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
        SDL_GPUTextureTransferInfo src{}; src.transfer_buffer = tb; src.pixels_per_row = kTexW; src.rows_per_layer = rows;
        SDL_GPUTextureRegion reg{}; reg.texture = t.tex; reg.w = kTexW; reg.h = rows; reg.d = 1;
        SDL_UploadToGPUTexture(cp, &src, &reg, false);
        SDL_EndGPUCopyPass(cp);
        SDL_SubmitGPUCommandBuffer(cb);
        SDL_ReleaseGPUTransferBuffer(dev, tb);                    // released once the GPU is done with it
        t.stale = false;
    }
    SDL_GPUBuffer *vbuf = nullptr; std::uint32_t vbuf_size = 0;
    SDL_GPUTransferBuffer *up = nullptr; std::uint32_t up_size = 0;
    SDL_GPUTransferBuffer *down = nullptr; std::uint32_t down_size = 0;

    SDL_GPUTexture *make_tex(SDL_GPUTextureFormat fmt, int w, int h, SDL_GPUTextureUsageFlags usage) {
        SDL_GPUTextureCreateInfo ti{};
        ti.type = SDL_GPU_TEXTURETYPE_2D; ti.format = fmt; ti.usage = usage;
        ti.width = std::uint32_t(w); ti.height = std::uint32_t(h); ti.layer_count_or_depth = 1; ti.num_levels = 1;
        return SDL_CreateGPUTexture(dev, &ti);
    }
    SDL_GPUTransferBuffer *transfer(SDL_GPUTransferBuffer *&b, std::uint32_t &size, std::uint32_t need, bool upload) {
        if (b && size >= need) return b;
        if (b) SDL_ReleaseGPUTransferBuffer(dev, b);
        SDL_GPUTransferBufferCreateInfo ci{};
        ci.usage = upload ? SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD : SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD;
        ci.size = size = std::max(need, 4u << 20);
        return b = SDL_CreateGPUTransferBuffer(dev, &ci);
    }
    SDL_GPUSampler *sampler(bool linear, bool clamp_u, bool clamp_v) {
        const int key = (linear ? 1 : 0) | (clamp_u ? 2 : 0) | (clamp_v ? 4 : 0);
        auto it = samplers.find(key);
        if (it != samplers.end()) return it->second;
        SDL_GPUSamplerCreateInfo si{};
        si.min_filter = si.mag_filter = linear ? SDL_GPU_FILTER_LINEAR : SDL_GPU_FILTER_NEAREST;
        si.mipmap_mode = SDL_GPU_SAMPLERMIPMAPMODE_NEAREST;
        si.address_mode_u = clamp_u ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        si.address_mode_v = clamp_v ? SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE : SDL_GPU_SAMPLERADDRESSMODE_REPEAT;
        si.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
        return samplers[key] = SDL_CreateGPUSampler(dev, &si);
    }
    SDL_GPUGraphicsPipeline *pipeline(const std::uint32_t *R) {
        const bool clear = is_clear(R);
        bool uniform = true;
        int cmask = write_mask_bits(R, uniform);
        if (clear) cmask = (((R[0xD3] >> 8) & 1) ? 7 : 0) | (((R[0xD3] >> 9) & 1) ? 8 : 0);
        else cmask &= 7;          // the alpha bits are the stencil buffer: only clears (and stencil ops) write them
        const bool blend = !clear && (R[0x21] & 1);
        const std::uint32_t bsrc = R[0xDF] & 15, bdst = (R[0xDF] >> 4) & 15, beq = (R[0xDF] >> 8) & 7;
        const bool zt = ztest_on(R), zw = zwrite_on(R);
        const std::uint32_t ztf = R[0xDE] & 7;
        const std::uint64_t key = std::uint64_t(blend) | (std::uint64_t(bsrc) << 1) | (std::uint64_t(bdst) << 5) | (std::uint64_t(beq) << 9) |
                                  (std::uint64_t(zt) << 12) | (std::uint64_t(zw) << 13) | (std::uint64_t(ztf) << 14) | (std::uint64_t(cmask) << 17);
        auto it = pipelines.find(key);
        if (it != pipelines.end()) return it->second;
        SDL_GPUVertexBufferDescription vb{}; vb.slot = 0; vb.pitch = 10 * sizeof(float); vb.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;
        SDL_GPUVertexAttribute at[3] = {{0, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 0}, {1, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT4, 16},
                                        {2, 0, SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2, 32}};
        SDL_GPUColorTargetDescription ct{};
        ct.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        ct.blend_state.enable_blend = blend;
        ct.blend_state.src_color_blendfactor = blend_factor(bsrc, true);
        ct.blend_state.dst_color_blendfactor = blend_factor(bdst, false);
        ct.blend_state.color_blend_op = blend_op(beq);
        ct.blend_state.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;     // the source alpha is written
        ct.blend_state.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ZERO;
        ct.blend_state.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
        ct.blend_state.enable_color_write_mask = true;
        ct.blend_state.color_write_mask = SDL_GPUColorComponentFlags(((cmask & 1) ? SDL_GPU_COLORCOMPONENT_R : 0) |
            ((cmask & 2) ? SDL_GPU_COLORCOMPONENT_G : 0) | ((cmask & 4) ? SDL_GPU_COLORCOMPONENT_B : 0) | ((cmask & 8) ? SDL_GPU_COLORCOMPONENT_A : 0));
        SDL_GPUGraphicsPipelineCreateInfo pi{};
        pi.vertex_shader = vs; pi.fragment_shader = fs;
        pi.vertex_input_state.vertex_buffer_descriptions = &vb; pi.vertex_input_state.num_vertex_buffers = 1;
        pi.vertex_input_state.vertex_attributes = at; pi.vertex_input_state.num_vertex_attributes = 3;
        pi.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        pi.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL; pi.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
        pi.depth_stencil_state.enable_depth_test = zt || zw;
        pi.depth_stencil_state.enable_depth_write = zw;
        pi.depth_stencil_state.compare_op = zt ? compare_op(ztf) : SDL_GPU_COMPAREOP_ALWAYS;
        pi.target_info.color_target_descriptions = &ct; pi.target_info.num_color_targets = 1;
        pi.target_info.has_depth_stencil_target = true; pi.target_info.depth_stencil_format = depth_fmt;
        SDL_GPUGraphicsPipeline *p = SDL_CreateGPUGraphicsPipeline(dev, &pi);
        if (!p) std::fprintf(stderr, "[gpu] pipeline: %s\n", SDL_GetError());
        return pipelines[key] = p;
    }
};

// Download a target's GPU-newer rows into VRAM (waits for the GPU).
static void download(GpuRaster::Impl &m, psprecomp::GuestMemory &mem, GpuRaster::Impl::Target &t);

GpuRaster::GpuRaster() : p_(std::make_unique<Impl>()) {
    if (!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_InitSubSystem(SDL_INIT_VIDEO)) { std::fprintf(stderr, "[gpu] SDL video: %s\n", SDL_GetError()); return; }
    Impl &m = *p_;
    m.dev = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, false, nullptr);
    if (!m.dev) {
        std::fprintf(stderr, "[gpu] GPU renderer unavailable (%s): using the SOFTWARE renderer.\n"
                             "[gpu] It needs SDL3 with Vulkan support and a Vulkan-capable graphics driver.\n", SDL_GetError());
        return;
    }
    if (!SDL_GPUTextureSupportsFormat(m.dev, m.depth_fmt, SDL_GPU_TEXTURETYPE_2D, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET))
        m.depth_fmt = SDL_GPU_TEXTUREFORMAT_D32_FLOAT;
    SDL_GPUShaderCreateInfo si{};
    si.code = reinterpret_cast<const Uint8 *>(ge_vert_spv); si.code_size = sizeof ge_vert_spv; si.entrypoint = "main";
    si.format = SDL_GPU_SHADERFORMAT_SPIRV; si.stage = SDL_GPU_SHADERSTAGE_VERTEX;
    m.vs = SDL_CreateGPUShader(m.dev, &si);
    si.code = reinterpret_cast<const Uint8 *>(ge_frag_spv); si.code_size = sizeof ge_frag_spv; si.stage = SDL_GPU_SHADERSTAGE_FRAGMENT;
    si.num_samplers = 1; si.num_uniform_buffers = 1;
    m.fs = SDL_CreateGPUShader(m.dev, &si);
    if (!m.vs || !m.fs) { std::fprintf(stderr, "[gpu] shaders: %s\n", SDL_GetError()); SDL_DestroyGPUDevice(m.dev); m.dev = nullptr; return; }
    m.white = m.make_tex(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, 1, 1, SDL_GPU_TEXTUREUSAGE_SAMPLER);
    std::fprintf(stderr, "[gpu] GPU renderer active: %s (depth %s)\n", SDL_GetGPUDeviceDriver(m.dev),
                 m.depth_fmt == SDL_GPU_TEXTUREFORMAT_D16_UNORM ? "16-bit" : "32-bit float");
}

GpuRaster::~GpuRaster() {
    Impl &m = *p_;
    if (!m.dev) return;
    if (!SDL_WasInit(SDL_INIT_VIDEO)) return;                // SDL already shut down (program exit): leave it to the OS
    SDL_WaitForGPUIdle(m.dev);
    for (auto &[k, t] : m.color) SDL_ReleaseGPUTexture(m.dev, t.tex);
    for (auto &[k, t] : m.depth) SDL_ReleaseGPUTexture(m.dev, t.tex);
    for (auto &[k, t] : m.textures) SDL_ReleaseGPUTexture(m.dev, t.tex);
    for (auto &[k, p] : m.pipelines) if (p) SDL_ReleaseGPUGraphicsPipeline(m.dev, p);
    for (auto &[k, s] : m.samplers) SDL_ReleaseGPUSampler(m.dev, s);
    if (m.white) SDL_ReleaseGPUTexture(m.dev, m.white);
    if (m.vbuf) SDL_ReleaseGPUBuffer(m.dev, m.vbuf);
    if (m.up) SDL_ReleaseGPUTransferBuffer(m.dev, m.up);
    if (m.down) SDL_ReleaseGPUTransferBuffer(m.dev, m.down);
    SDL_ReleaseGPUShader(m.dev, m.vs); SDL_ReleaseGPUShader(m.dev, m.fs);
    SDL_DestroyGPUDevice(m.dev);
}

bool GpuRaster::ok() const { return p_->dev != nullptr; }
bool GpuRaster::holds(std::uint32_t addr, std::uint32_t stride) const {
    static const bool off = std::getenv("ALJIBAXC_GPU_NO_VRAMTEX") != nullptr;   // diagnostics: sample VRAM textures on the CPU
    return !off && p_->dev && p_->find_color((addr & 0x0FFFFFFFu) | kVram, stride) != nullptr;
}

static double g_sync_ms = 0;          // time spent waiting for GPU results (downloads)
double gpu_sync_ms() { return g_sync_ms; }
static void download(GpuRaster::Impl &m, psprecomp::GuestMemory &mem, GpuRaster::Impl::Target &t) {
    if (!t.tex || t.d1 < t.d0) return;
    const auto ts0 = std::chrono::steady_clock::now();
    struct SyncTimer { std::chrono::steady_clock::time_point t;
        ~SyncTimer() { g_sync_ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count(); } } sync_timer{ts0};
    const std::uint32_t vram_rows = rows_in_vram(t.addr, t.stride, t.bpp);
    const int y0 = std::max(t.d0, 0), y1 = std::min(t.d1, int(vram_rows) - 1);
    t.d0 = 1; t.d1 = 0;
    if (y1 < y0) return;
    const std::uint32_t rows = std::uint32_t(y1 - y0 + 1), bytes = rows * kTexW * t.bpp;
    SDL_GPUTransferBuffer *down = m.transfer(m.down, m.down_size, bytes, false);
    SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(m.dev);
    SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
    SDL_GPUTextureRegion reg{}; reg.texture = t.tex; reg.y = std::uint32_t(y0); reg.w = kTexW; reg.h = rows; reg.d = 1;
    SDL_GPUTextureTransferInfo d{}; d.transfer_buffer = down; d.pixels_per_row = kTexW; d.rows_per_layer = rows;
    SDL_DownloadFromGPUTexture(cp, &reg, &d);
    SDL_EndGPUCopyPass(cp);
    SDL_GPUFence *fence = SDL_SubmitGPUCommandBufferAndAcquireFence(cb);
    SDL_WaitForGPUFences(m.dev, true, &fence, 1);
    SDL_ReleaseGPUFence(m.dev, fence);
    const auto *src = static_cast<const std::uint8_t *>(SDL_MapGPUTransferBuffer(m.dev, down, false));
    const std::uint32_t cols = std::min<std::uint32_t>(t.stride, kTexW);
    for (std::uint32_t y = 0; y < rows; y++)
        mem.copy_in(t.addr + (std::uint32_t(y0) + y) * t.stride * t.bpp, std::span<const std::uint8_t>(src + y * kTexW * t.bpp, cols * t.bpp));
    SDL_UnmapGPUTransferBuffer(m.dev, down);
}

void GpuRaster::Impl::download_overlapping(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi, const Target *skip1,
                                           const Target *skip2, bool mark_stale, std::uint64_t *count) {
    std::vector<Target *> hit;
    for (auto *map : {&color, &depth})
        for (auto &[a, t] : *map) {
            if (&t == skip1 || &t == skip2 || !t.tex) continue;
            if (hi_of(t) <= lo || t.addr >= hi) continue;
            hit.push_back(&t);
        }
    std::sort(hit.begin(), hit.end(), [](const Target *x, const Target *y) { return x->serial < y->serial; });
    for (Target *t : hit) {
        if (t->d1 >= t->d0) { download(*this, mem, *t); if (count) ++*count; }
        if (mark_stale) t->stale = true;
    }
}

void GpuRaster::sync(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi) {
    Impl &m = *p_;
    if (!m.dev) return;
    lo = (lo & 0x0FFFFFFFu) | kVram; hi = std::max(lo, (hi & 0x0FFFFFFFu) | kVram);
    m.download_overlapping(mem, lo, hi, nullptr, nullptr, false, &stats.fb_downloads);
}

void GpuRaster::sync_all(psprecomp::GuestMemory &mem) { sync(mem, kVram, kVramEnd); }

void GpuRaster::invalidate(psprecomp::GuestMemory &mem, std::uint32_t lo, std::uint32_t hi) {
    Impl &m = *p_;
    if (!m.dev) return;
    lo = (lo & 0x0FFFFFFFu) | kVram; hi = std::max(lo, (hi & 0x0FFFFFFFu) | kVram);
    m.download_overlapping(mem, lo, hi, nullptr, nullptr, true, &stats.fb_downloads);
}

void GpuRaster::invalidate_all(psprecomp::GuestMemory &mem) { invalidate(mem, kVram, kVramEnd); }

bool GpuRaster::supports(const GpuDrawState &s) {
    const std::uint32_t *R = s.R;
    // Diagnostics: ALJIBAXC_GPU_SKIP=alpha,blend,depth,tex,clear,through,3d sends draws using that feature to software.
    static const std::string skip = [] { const char *e = std::getenv("ALJIBAXC_GPU_SKIP"); return std::string(e ? e : ""); }();
    if (!skip.empty()) {
        const bool through = (R[0x12] >> 23) & 1;
        if ((skip.find("alpha") != std::string::npos && (R[0x22] & 1)) || (skip.find("blend") != std::string::npos && (R[0x21] & 1)) ||
            (skip.find("depth") != std::string::npos && ((R[0x23] & 1) || zwrite_on(R))) || (skip.find("tex") != std::string::npos && (R[0x1E] & 1)) ||
            (skip.find("clear") != std::string::npos && is_clear(R)) || (skip.find("through") != std::string::npos && through) ||
            (skip.find("3d") != std::string::npos && !through))
            return false;
    }
    if ((R[0xD2] & 3) != 3) return false;                       // 8888 targets only (for now)
    if (is_clear(R)) return true;
    if (R[0x24] & 1) return false;                              // stencil test
    if ((R[0x27] & 1) || (R[0x1F] & 1)) return false;           // colour test, fog
    if ((R[0x28] & 1) && (R[0xE6] & 15) != 3) return false;     // logic op other than COPY (COPY = no logic op)
    bool uniform = true; write_mask_bits(R, uniform);
    if (!uniform) return false;
    if (R[0x21] & 1) {                                          // blending
        const std::uint32_t bsrc = R[0xDF] & 15, bdst = (R[0xDF] >> 4) & 15, beq = (R[0xDF] >> 8) & 7;
        if ((bsrc >= 6 && bsrc <= 9) || (bdst >= 6 && bdst <= 9) || beq > 4) return false;   // doubled factors, abs
        if (bsrc >= 10 && bdst >= 10 && (R[0xE0] & 0xFFFFFF) != (R[0xE1] & 0xFFFFFF)) return false;   // two constants
    }
    if ((R[0x1E] & 1) && !s.vram_addr && (!s.texp || s.tw <= 0 || s.th <= 0 || s.tw > 1024 || s.th > 1024)) return false;
    if (s.vram_addr && (s.tw <= 0 || s.th <= 0 || s.tw > 512 || s.th > 512)) return false;
    return true;
}

void GpuRaster::draw(const std::vector<GpuDrawState> &states, const GpuJob *jobs, std::size_t n, psprecomp::GuestMemory &mem,
                     int texture_filter) {
    Impl &m = *p_;
    if (!m.dev || n == 0) return;
    const auto t0 = std::chrono::steady_clock::now();
    ++stats.batches;
    std::size_t i = 0;
    while (i < n) {
        // A group of consecutive jobs drawing into the same colour and depth buffer.
        const std::uint32_t *R0 = states[jobs[i].state].R;
        const std::uint32_t fb = fb_addr(R0) | kVram, zb = zb_addr(R0) | kVram;
        const std::uint32_t fbw = std::max<std::uint32_t>(R0[0x9D] & 0x7FF, 1), zbw = std::max<std::uint32_t>(R0[0x9F] & 0x7FF, 1);
        std::size_t j = i;
        int y0 = kTexH, y1 = -1;
        bool uses_depth = false;
        while (j < n) {
            const GpuDrawState &S = states[jobs[j].state];
            if ((fb_addr(S.R) | kVram) != fb || (zb_addr(S.R) | kVram) != zb) break;
            const int cnt = jobs[j].kind == 1 ? 2 : 3;
            for (int k = 0; k < cnt; k++) { y0 = std::min(y0, int(jobs[j].v[k].y) - 1); y1 = std::max(y1, int(jobs[j].v[k].y) + 1); }
            uses_depth |= (ztest_on(S.R) || zwrite_on(S.R)) && m.depth_fmt == SDL_GPU_TEXTUREFORMAT_D16_UNORM;
            ++j;
        }
        y0 = std::clamp(y0, 0, kTexH - 1); y1 = std::clamp(y1, 0, kTexH - 1);
        Impl::Target &ct = m.color[fb];
        if (!ct.tex) ct.tex = m.make_tex(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, kTexW, kTexH, SDL_GPU_TEXTUREUSAGE_COLOR_TARGET | SDL_GPU_TEXTUREUSAGE_SAMPLER);
        Impl::Target &dt = m.depth[zb];
        if (!dt.tex) dt.tex = m.make_tex(m.depth_fmt, kTexW, kTexH, SDL_GPU_TEXTUREUSAGE_DEPTH_STENCIL_TARGET);
        // A buffer used with another stride: bring VRAM up to date, then re-upload.
        if (ct.tex && ct.stride && ct.stride != fbw) { download(m, mem, ct); ct.stale = true; }
        if (dt.tex && dt.stride && dt.stride != zbw) { download(m, mem, dt); dt.stale = true; }
        ct.addr = fb; ct.stride = fbw; ct.bpp = 4;
        dt.addr = zb; dt.stride = zbw; dt.bpp = 2;
        // Copies overlapping these buffers in VRAM (e.g. a 512-row copy reaching into
        // the next framebuffer) would go out of date: bring their newer rows to VRAM and
        // mark them stale; then this group's own upload (if stale) reads current VRAM.
        m.download_overlapping(mem, ct.addr, Impl::hi_of(ct), &ct, &dt, true, &stats.fb_downloads);
        if (uses_depth) m.download_overlapping(mem, dt.addr, Impl::hi_of(dt), &ct, &dt, true, &stats.fb_downloads);

        // Vertices (clip space) and draws for the group.
        std::vector<float> vtx;
        struct Draw { std::uint32_t first, count, state; };
        std::vector<Draw> draws;
        auto push = [&](const GpuVtx &v, float W, float r, float g, float b, float a, float u, float vv) {
            const float x = v.x / (kTexW * 0.5f) - 1.0f, y = 1.0f - v.y / (kTexH * 0.5f), z = std::clamp(v.z / 65535.0f, 0.0f, 1.0f);
            const float e[10] = {x * W, y * W, z * W, W, r / 255.0f, g / 255.0f, b / 255.0f, a / 255.0f, u, vv};
            vtx.insert(vtx.end(), e, e + 10);
        };
        bool writes_depth = false;
        for (std::size_t k = i; k < j; k++) {
            const GpuJob &jb = jobs[k];
            const std::uint32_t *R = states[jb.state].R;
            const bool through = (R[0x12] >> 23) & 1, clear = is_clear(R);
            writes_depth |= zwrite_on(R);
            const std::uint32_t first = std::uint32_t(vtx.size() / 10);
            if (jb.kind == 0) {
                const GpuVtx &a = jb.v[0], &b = jb.v[1], &c = jb.v[2];
                const float area = (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
                if (std::fabs(area) < 1e-6f) continue;
                if (!through && !clear && (R[0x1D] & 1) && ((area > 0) == ((R[0x9B] & 1) == 0))) continue;   // as raster_triangle
                const bool flat = !(R[0x50] & 1) || clear;
                for (const GpuVtx *v : {&a, &b, &c}) {
                    const GpuVtx &col = flat ? c : *v;
                    push(*v, through ? 1.0f : 1.0f / v->w, col.r, col.g, col.b, col.a, v->u, v->v);
                }
            } else {                                              // sprite: corners a (start) and b (end); colour and z of b
                const GpuVtx &a = jb.v[0], &b = jb.v[1];
                GpuVtx p00 = b, p10 = b, p01 = b, p11 = b;
                p00.x = a.x; p00.y = a.y; p10.x = b.x; p10.y = a.y; p01.x = a.x; p01.y = b.y; p11.x = b.x; p11.y = b.y;
                push(p00, 1, b.r, b.g, b.b, b.a, a.u, a.v); push(p10, 1, b.r, b.g, b.b, b.a, b.u, a.v); push(p01, 1, b.r, b.g, b.b, b.a, a.u, b.v);
                push(p10, 1, b.r, b.g, b.b, b.a, b.u, a.v); push(p11, 1, b.r, b.g, b.b, b.a, b.u, b.v); push(p01, 1, b.r, b.g, b.b, b.a, a.u, b.v);
            }
            const std::uint32_t count = std::uint32_t(vtx.size() / 10) - first;
            if (!draws.empty() && draws.back().state == jb.state && draws.back().first + draws.back().count == first) draws.back().count += count;
            else draws.push_back({first, count, jb.state});
        }
        if (draws.empty()) { i = j; continue; }
        stats.draws += draws.size();

        // Textures used by the group: upload when new or changed.
        std::vector<std::pair<const std::uint32_t *, Impl::Tex *>> used;
        for (const Draw &d : draws) {
            const GpuDrawState &S = states[d.state];
            if (!(S.R[0x1E] & 1) || is_clear(S.R) || S.vram_addr) continue;
            bool seen = false;
            for (auto &u : used) if (u.first == S.texp) { seen = true; break; }
            if (seen) continue;
            Impl::Tex &t = m.textures[S.texp];
            const std::uint64_t h = S.tex_id;                   // content serial (no hashing)
            if (!t.tex || t.w != S.tw || t.h != S.th || t.hash != h) {
                if (t.tex && (t.w != S.tw || t.h != S.th)) { SDL_ReleaseGPUTexture(m.dev, t.tex); t.tex = nullptr; }
                if (!t.tex) t.tex = m.make_tex(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, S.tw, S.th, SDL_GPU_TEXTUREUSAGE_SAMPLER);
                t.w = S.tw; t.h = S.th; t.hash = h;
                used.push_back({S.texp, &t});
                ++stats.uploads;
            }
        }

        for (const Draw &d : draws) {                            // sources of GPU-sampled textures
            const GpuDrawState &S = states[d.state];
            if (!S.vram_addr || !(S.R[0x1E] & 1) || is_clear(S.R)) continue;
            if (Impl::Target *src = m.find_color((S.vram_addr & 0x0FFFFFFFu) | kVram, S.vram_bufw); src && src != &ct) m.upload_target(mem, *src);
        }
        // Upload: stale buffers (whole), changed textures, vertices.
        const bool up_color = ct.stale, up_depth = uses_depth && dt.stale;
        const std::uint32_t color_rows = up_color ? rows_in_vram(fb, fbw, 4) : 0, depth_rows = up_depth ? rows_in_vram(zb, zbw, 2) : 0;
        const std::uint32_t color_bytes = color_rows * kTexW * 4, depth_bytes = depth_rows * kTexW * 2;
        std::uint32_t tex_bytes = 0;
        for (auto &u : used) tex_bytes += std::uint32_t(u.second->w * u.second->h * 4);
        const std::uint32_t vtx_bytes = std::uint32_t(vtx.size() * sizeof(float));
        SDL_GPUTransferBuffer *up = m.transfer(m.up, m.up_size, color_bytes + depth_bytes + tex_bytes + vtx_bytes, true);
        auto *dst = static_cast<std::uint8_t *>(SDL_MapGPUTransferBuffer(m.dev, up, true));
        std::uint32_t off = 0;
        const std::uint32_t off_color = off;
        if (up_color) {
            const std::uint32_t cols = std::min<std::uint32_t>(fbw, kTexW);
            for (std::uint32_t y = 0; y < color_rows; y++) {
                std::memset(dst + off + y * kTexW * 4, 0, std::size_t(kTexW) * 4);
                mem.copy_out(fb + y * fbw * 4, std::span<std::uint8_t>(dst + off + y * kTexW * 4, cols * 4));
            }
            off += color_bytes;
        }
        const std::uint32_t off_depth = off;
        if (up_depth) {
            const std::uint32_t zcols = std::min<std::uint32_t>(zbw, kTexW);
            for (std::uint32_t y = 0; y < depth_rows; y++) {
                std::memset(dst + off + y * kTexW * 2, 0, std::size_t(kTexW) * 2);
                mem.copy_out(zb + y * zbw * 2, std::span<std::uint8_t>(dst + off + y * kTexW * 2, zcols * 2));
            }
            off += depth_bytes;
        }
        std::vector<std::uint32_t> off_tex;
        for (auto &u : used) {
            off_tex.push_back(off);
            std::memcpy(dst + off, u.first, std::size_t(u.second->w) * std::size_t(u.second->h) * 4);
            off += std::uint32_t(u.second->w * u.second->h * 4);
        }
        const std::uint32_t off_vtx = off;
        std::memcpy(dst + off, vtx.data(), vtx_bytes);
        SDL_UnmapGPUTransferBuffer(m.dev, up);
        if (!m.vbuf || m.vbuf_size < vtx_bytes) {
            if (m.vbuf) SDL_ReleaseGPUBuffer(m.dev, m.vbuf);
            SDL_GPUBufferCreateInfo bi{}; bi.usage = SDL_GPU_BUFFERUSAGE_VERTEX; bi.size = m.vbuf_size = std::max(vtx_bytes, 1u << 20);
            m.vbuf = SDL_CreateGPUBuffer(m.dev, &bi);
        }
        SDL_GPUCommandBuffer *cb = SDL_AcquireGPUCommandBuffer(m.dev);
        SDL_GPUCopyPass *cp = SDL_BeginGPUCopyPass(cb);
        if (up_color && color_rows) {
            SDL_GPUTextureTransferInfo src{}; src.transfer_buffer = up; src.offset = off_color; src.pixels_per_row = kTexW; src.rows_per_layer = color_rows;
            SDL_GPUTextureRegion reg{}; reg.texture = ct.tex; reg.w = kTexW; reg.h = color_rows; reg.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &reg, false);
            ++stats.fb_uploads;
        }
        if (up_depth && depth_rows) {
            SDL_GPUTextureTransferInfo src{}; src.transfer_buffer = up; src.offset = off_depth; src.pixels_per_row = kTexW; src.rows_per_layer = depth_rows;
            SDL_GPUTextureRegion reg{}; reg.texture = dt.tex; reg.w = kTexW; reg.h = depth_rows; reg.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &reg, false);
        }
        if (up_color) ct.stale = false;
        if (up_depth) dt.stale = false;
        for (std::size_t k = 0; k < used.size(); k++) {
            SDL_GPUTextureTransferInfo src{}; src.transfer_buffer = up; src.offset = off_tex[k];
            src.pixels_per_row = std::uint32_t(used[k].second->w); src.rows_per_layer = std::uint32_t(used[k].second->h);
            SDL_GPUTextureRegion reg{}; reg.texture = used[k].second->tex;
            reg.w = std::uint32_t(used[k].second->w); reg.h = std::uint32_t(used[k].second->h); reg.d = 1;
            SDL_UploadToGPUTexture(cp, &src, &reg, false);
        }
        {
            SDL_GPUTransferBufferLocation src{}; src.transfer_buffer = up; src.offset = off_vtx;
            SDL_GPUBufferRegion reg{}; reg.buffer = m.vbuf; reg.size = vtx_bytes;
            SDL_UploadToGPUBuffer(cp, &src, &reg, true);
        }
        SDL_EndGPUCopyPass(cp);

        // Draw.
        SDL_GPUColorTargetInfo cti{}; cti.texture = ct.tex; cti.load_op = SDL_GPU_LOADOP_LOAD; cti.store_op = SDL_GPU_STOREOP_STORE;
        SDL_GPUDepthStencilTargetInfo dti{}; dti.texture = dt.tex; dti.load_op = SDL_GPU_LOADOP_LOAD; dti.store_op = SDL_GPU_STOREOP_STORE;
        dti.stencil_load_op = SDL_GPU_LOADOP_DONT_CARE; dti.stencil_store_op = SDL_GPU_STOREOP_DONT_CARE;
        SDL_GPURenderPass *rp = SDL_BeginGPURenderPass(cb, &cti, 1, &dti);
        SDL_GPUViewport vp{0, 0, float(kTexW), float(kTexH), 0.0f, 1.0f};
        SDL_SetGPUViewport(rp, &vp);
        SDL_GPUBufferBinding vbb{m.vbuf, 0};
        SDL_BindGPUVertexBuffers(rp, 0, &vbb, 1);
        for (const Draw &d : draws) {
            const GpuDrawState &S = states[d.state];
            const std::uint32_t *R = S.R;
            SDL_GPUGraphicsPipeline *pl = m.pipeline(R);
            if (!pl) continue;
            SDL_BindGPUGraphicsPipeline(rp, pl);
            const int sx1 = int(R[0xD4] & 0x3FF), sy1 = int((R[0xD4] >> 10) & 0x3FF), sx2 = int(R[0xD5] & 0x3FF), sy2 = int((R[0xD5] >> 10) & 0x3FF);
            SDL_Rect sc{std::min(sx1, kTexW), std::min(sy1, kTexH), std::max(0, std::min(sx2, kTexW - 1) - sx1 + 1), std::max(0, std::min(sy2, kTexH - 1) - sy1 + 1)};
            SDL_SetGPUScissor(rp, &sc);
            const std::uint32_t fix = (R[0xDF] & 15) >= 10 ? R[0xE0] : R[0xE1];
            SDL_FColor bc{float(fix & 255) / 255.0f, float((fix >> 8) & 255) / 255.0f, float((fix >> 16) & 255) / 255.0f, 1.0f};
            SDL_SetGPUBlendConstants(rp, bc);
            const bool tex_on = (R[0x1E] & 1) && !is_clear(R);
            SDL_GPUTexture *tex = m.white;
            if (tex_on && S.vram_addr) {
                // Copy the framebuffer region as it is now (everything drawn before this
                // draw) into a scratch texture: end the pass, copy, resume.
                Impl::Target *src = m.find_color((S.vram_addr & 0x0FFFFFFFu) | kVram, S.vram_bufw);
                SDL_GPUTexture *&scr = m.scratch[(std::uint64_t(S.tw) << 32) | std::uint32_t(S.th)];
                if (!scr) scr = m.make_tex(SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM, S.tw, S.th, SDL_GPU_TEXTUREUSAGE_SAMPLER);
                if (src) {
                    const std::uint32_t off = ((S.vram_addr & 0x0FFFFFFFu) | kVram) - src->addr;
                    const std::uint32_t row0 = off / (src->stride * 4), col0 = (off % (src->stride * 4)) / 4;
                    const std::uint32_t cw = std::min<std::uint32_t>(std::uint32_t(S.tw), col0 < kTexW ? kTexW - col0 : 0);
                    const std::uint32_t ch = std::min<std::uint32_t>(std::uint32_t(S.th), row0 < kTexH ? kTexH - row0 : 0);
                    if (cw && ch) {
                        SDL_EndGPURenderPass(rp);
                        SDL_GPUCopyPass *cpy = SDL_BeginGPUCopyPass(cb);
                        SDL_GPUTextureLocation from{}; from.texture = src->tex; from.x = col0; from.y = row0;
                        SDL_GPUTextureLocation to{}; to.texture = scr;
                        SDL_CopyGPUTextureToTexture(cpy, &from, &to, cw, ch, 1, true);
                        SDL_EndGPUCopyPass(cpy);
                        rp = SDL_BeginGPURenderPass(cb, &cti, 1, &dti);
                        SDL_SetGPUViewport(rp, &vp);
                        SDL_BindGPUVertexBuffers(rp, 0, &vbb, 1);
                        SDL_BindGPUGraphicsPipeline(rp, pl);
                        SDL_SetGPUScissor(rp, &sc);
                        SDL_SetGPUBlendConstants(rp, bc);
                        ++stats.gpu_copies;
                    }
                }
                tex = scr;
            } else if (tex_on) { auto it = m.textures.find(S.texp); if (it != m.textures.end()) tex = it->second.tex; }
            const bool linear = texture_filter == 1 ? false : texture_filter == 2 ? true : bool((R[0xC6] >> 8) & 1);
            SDL_GPUTextureSamplerBinding tsb{tex, m.sampler(linear, R[0xC7] & 1, (R[0xC7] >> 8) & 1)};
            SDL_BindGPUFragmentSamplers(rp, 0, &tsb, 1);
            Uniforms u{};
            u.a[0] = tex_on; u.a[1] = int(R[0xC9] & 7); u.a[2] = int((R[0xC9] >> 8) & 1); u.a[3] = int((R[0xC9] >> 16) & 1);
            const std::uint32_t at_mask = (R[0xDB] >> 16) & 255;
            u.b[0] = !is_clear(R) && (R[0x22] & 1); u.b[1] = int(R[0xDB] & 7); u.b[2] = int(((R[0xDB] >> 8) & 255) & at_mask); u.b[3] = int(at_mask);
            u.c[0] = is_clear(R);
            u.env[0] = float(R[0xCA] & 255); u.env[1] = float((R[0xCA] >> 8) & 255); u.env[2] = float((R[0xCA] >> 16) & 255);
            SDL_PushGPUFragmentUniformData(cb, 0, &u, sizeof u);
            SDL_DrawGPUPrimitives(rp, d.count, 1, d.first, 0);
        }
        SDL_EndGPURenderPass(rp);
        SDL_SubmitGPUCommandBuffer(cb);                         // no wait: VRAM is updated at the next sync point
        ct.d0 = ct.d1 >= ct.d0 ? std::min(ct.d0, y0) : y0; ct.d1 = std::max(ct.d1, y1);
        ct.serial = ++m.write_serial;
        if (writes_depth && uses_depth) dt.serial = ++m.write_serial;
        if (writes_depth && uses_depth) { dt.d0 = dt.d1 >= dt.d0 ? std::min(dt.d0, y0) : y0; dt.d1 = std::max(dt.d1, y1); }
        i = j;
    }
    stats.ms += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
}
}  // namespace aljibaxc
#else
// Built without SDL: no GPU rasteriser (the renderer stays on the software path).
namespace aljibaxc {
struct GpuRaster::Impl {};
GpuRaster::GpuRaster() : p_(std::make_unique<Impl>()) {}
GpuRaster::~GpuRaster() = default;
bool GpuRaster::ok() const { return false; }
bool GpuRaster::supports(const GpuDrawState &) { return false; }
bool GpuRaster::holds(std::uint32_t, std::uint32_t) const { return false; }
void GpuRaster::draw(const std::vector<GpuDrawState> &, const GpuJob *, std::size_t, psprecomp::GuestMemory &, int) {}
void GpuRaster::sync(psprecomp::GuestMemory &, std::uint32_t, std::uint32_t) {}
void GpuRaster::sync_all(psprecomp::GuestMemory &) {}
void GpuRaster::invalidate(psprecomp::GuestMemory &, std::uint32_t, std::uint32_t) {}
void GpuRaster::invalidate_all(psprecomp::GuestMemory &) {}
double gpu_sync_ms() { return 0; }
}  // namespace aljibaxc
#endif
