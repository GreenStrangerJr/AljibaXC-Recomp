// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/ge_state.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include "psprecomp/guest_memory.hpp"

#include <array>
#include <cstdint>
#include <functional>
#include <vector>

// Graphics Engine state machine: turns a PSP display list into draw calls with
// decoded vertices, independent of any rendering backend.
namespace aljibaxc::core::gpu {

using psprecomp::GuestMemory;

enum class PrimitiveType : std::uint8_t {
    Points = 0,
    Lines = 1,
    LineStrip = 2,
    Triangles = 3,
    TriangleStrip = 4,
    TriangleFan = 5,
    Sprites = 6,
};

enum class TextureFormat : std::uint8_t {
    Rgba5650 = 0,
    Rgba5551 = 1,
    Rgba4444 = 2,
    Rgba8888 = 3,
    Clut4 = 4,
    Clut8 = 5,
    Clut16 = 6,
    Clut32 = 7,
    Dxt1 = 8,
    Dxt3 = 9,
    Dxt5 = 10,
};

// One decoded vertex in the format the backend consumes.
struct Vertex {
    std::array<float, 4> position{0.0f, 0.0f, 0.0f, 1.0f}; // object or screen space
    std::array<float, 3> normal{};
    std::array<float, 2> texcoord{};
    std::uint32_t color{0xFFFFFFFFu};
};

struct TextureState {
    bool enabled{};
    std::uint32_t address{};
    std::uint32_t buffer_width{};
    std::uint16_t width{};
    std::uint16_t height{};
    TextureFormat format{TextureFormat::Rgba5650};
    bool swizzled{};
    std::uint32_t clut_address{};
    std::uint32_t clut_format{};
    std::uint32_t clut_shift{};
    std::uint32_t clut_mask{};
    std::uint32_t clut_offset{};
    // For texture packs, which hash the palette as it was loaded: the CLUT
    // format command word as the GE received it (command byte included), the
    // bytes the last CLUT load read, and the most any load has read.
    std::uint32_t clut_format_word{0xC5000000u};
    std::uint32_t clut_load_bytes{};
    std::uint32_t clut_max_bytes{};
    std::uint32_t function{};  // TFX: modulate/decal/blend/replace/add
    bool alpha_from_texture{}; // TCC
    bool color_double{};       // AljibaXC: the fragment colour x 2 after texturing (bit 16)
    std::uint32_t min_filter{};
    std::uint32_t mag_filter{};
    std::uint32_t wrap_s{};
    std::uint32_t wrap_t{};
    // Texture coordinate scale and offset (UV transform).
    float scale_u{1.0f};
    float scale_v{1.0f};
    float offset_u{};
    float offset_v{};
};

struct RenderTarget {
    std::uint32_t color_address{};
    std::uint32_t color_stride{512u};
    std::uint32_t color_format{}; // 0:5650 1:5551 2:4444 3:8888
    std::uint32_t depth_address{};
    std::uint32_t depth_stride{512u};
};

struct BlendState {
    bool enabled{};
    std::uint32_t source_factor{};
    std::uint32_t destination_factor{};
    std::uint32_t equation{};
    std::uint32_t fixed_source{};
    std::uint32_t fixed_destination{};
};

struct DepthState {
    bool test_enabled{};
    bool write_enabled{true};
    std::uint32_t function{};
    std::uint16_t range_near{};
    std::uint16_t range_far{0xFFFFu};
};

// AljibaXC: the GE's colour test (CTE 0x27, CTST 0xD8, CREF 0xD9, CMSK 0xDA): the
// fragment's RGB, masked, compared with a reference; failing fragments are not
// drawn. Symphony of the Night's PlayStation emulation uses it for the PS1's
// transparent colour (texel 0 = black, not drawn).
struct ColorTestState {
    bool enabled{};
    std::uint32_t function{};       // 0 never, 1 always, 2 equal, 3 not equal
    std::uint32_t reference{};
    std::uint32_t mask{0xFFFFFFu};
};

struct AlphaTestState {
    bool enabled{};
    std::uint32_t function{};
    std::uint32_t reference{};
    std::uint32_t mask{0xFFu};
};

struct ViewportState {
    float x_scale{}, y_scale{}, z_scale{};
    float x_offset{}, y_offset{}, z_offset{};
    std::uint32_t scissor_x1{}, scissor_y1{}, scissor_x2{479u}, scissor_y2{271u};
    float offset_x{}, offset_y{}; // screen-space origin, 16 bits with 4 fractional
};

// One of the GE's four lights. The register layout below was read off the
// running game with ALJIBAXC_TRACE_LIGHTING, not taken from a reference table.
struct LightState {
    bool enabled{};
    std::uint32_t kind{};                               // bits 0..1: diffuse, diffuse + specular, powered diffuse
    std::uint32_t type{};                               // bits 8..9: directional, point, spot
    std::array<float, 3> position{};                    // the direction towards the light, for a directional one
    std::array<float, 3> direction{};                   // spot axis
    std::array<float, 3> attenuation{1.0f, 0.0f, 0.0f}; // constant, linear, quadratic
    float spot_exponent{};
    float spot_cutoff{};     // cosine of the cone's half angle
    std::uint32_t ambient{}; // 0x00BBGGRR, as every colour register
    std::uint32_t diffuse{};
    std::uint32_t specular{};
};

// Material and light registers a lit draw is evaluated with. The material
// ambient colour and alpha stay in DrawCall::material_color, which unlit draws
// use as well.
struct LightingState {
    std::uint32_t material_update{};    // 0x53: which terms the vertex colour replaces
    std::uint32_t material_emissive{};  // 0x54
    std::uint32_t material_diffuse{};   // 0x56
    std::uint32_t material_specular{};  // 0x57
    float specular_power{1.0f};         // 0x5B
    std::uint32_t ambient_color{};      // 0x5C: global ambient light
    std::uint32_t ambient_alpha{0xFFu}; // 0x5D
    std::uint32_t mode{};               // 0x5E: 1 keeps specular apart, added after texturing
    bool reverse_normals{};             // 0x51
    std::array<LightState, 4> lights{};
};

struct FogState {
    bool enabled{};
    float end{};   // 0xCD: fog is complete at this view distance
    float scale{}; // 0xCE: 1 / (end - start)
    std::uint32_t color{};
};

// A draw call: decoded vertices plus the state they are drawn with.
// AljibaXC: the GE's stencil test (0x24, 0xDC, 0xDD). The GE keeps the stencil in
// the colour buffer's alpha bits; the renderer keeps it in the stencil part of
// the depth-stencil image. Yakumo had no stencil (DXC draws character shadows
// with stencil shadow volumes).
struct StencilState {
    bool enabled{};
    std::uint32_t function{};   // 0 never 1 always 2 == 3 != 4 < 5 <= 6 > 7 >=, as (ref & mask) op (stencil & mask)
    std::uint32_t reference{};
    std::uint32_t mask{0xFFu};
    std::uint32_t fail{}, depth_fail{}, pass{};   // 0 keep 1 zero 2 replace 3 invert 4 incr 5 decr (saturating)
};

struct DrawCall {
    PrimitiveType primitive{};
    std::vector<Vertex> vertices;
    std::vector<std::uint16_t> indices; // empty when the draw is not indexed
    bool through{};                     // vertices are already in screen space
    TextureState texture;
    RenderTarget target;
    BlendState blend;
    DepthState depth;
    AlphaTestState alpha_test;
    ColorTestState color_test;   // AljibaXC
    StencilState stencil;   // AljibaXC
    bool color_kept{};      // AljibaXC: the logic op is NOOP, so the colour already there stays
    ViewportState viewport;
    bool culling_enabled{};
    bool cull_clockwise{};
    bool clear_mode{};           // CLEARMODE is active for this draw
    std::uint32_t clear_flags{}; // CLEARMODE bits 8..10: color, alpha/stencil, depth
    std::uint32_t vertex_type{};
    // Where the vertices and indices were read from and how many the prim
    // consumed: what recognises the same draw in the next frame.
    std::uint32_t vertex_address{};
    std::uint32_t index_address{};
    std::uint32_t primitive_count{};
    // The PRIM command's own address, and where the innermost CALL of the
    // list returns to (0 at the top level): which part of the game's list
    // made the draw.
    std::uint32_t command_address{};
    std::uint32_t call_return{};
    std::uint32_t material_color{0xFFFFFFFFu};
    bool lighting_enabled{};
    bool has_vertex_color{}; // the vertex type carries a colour
    LightingState lighting;
    FogState fog;
    // Change counters: environment_version moves whenever a register behind
    // the lights, the global ambient colour or the fog parameters is written,
    // material_version whenever one behind the material is. Equal versions
    // mean equal state, so the renderer can skip rebuilding what it derived.
    std::uint64_t environment_version{};
    std::uint64_t material_version{};
    std::array<float, 16> world{};
    std::array<float, 16> view{};
    std::array<float, 16> projection{};
    std::array<float, 16> texture_matrix{};
    // GPU vertex decode (GeState::set_raw_vertices): a transformed triangle
    // draw whose vertices were not decoded here. `vertices` is then empty, and
    // these give the guest's own bytes of the vertices the draw uses (from its
    // lowest index), valid while the draw sink runs, as are the bone matrices
    // (8 of them, 3x4 each, as uploaded) a skinned vertex type is blended by.
    const std::uint8_t *raw_vertices{};
    std::uint32_t raw_count{};
    std::uint32_t raw_stride{};
    const float *bone_matrices{};
    // AljibaXC: moves whenever GeState refreshed the state fields above (the texture, the matrices, the
    // lighting and fog, the rest): a draw with the same serial as the one before has the same state.
    std::uint64_t state_serial{};
};

// Where each field of a vertex of `vertex_type` lies in its bytes, as
// decode_vertices() reads them; kNoVertexField when the type has none.
inline constexpr std::uint32_t kNoVertexField = 0xFFFFFFFFu;
struct VertexFormat {
    std::uint32_t stride{}; // of one morph target
    std::uint32_t weight_offset{kNoVertexField};
    std::uint32_t texcoord_offset{kNoVertexField};
    std::uint32_t color_offset{kNoVertexField};
    std::uint32_t normal_offset{kNoVertexField};
    std::uint32_t position_offset{kNoVertexField};
};
[[nodiscard]] VertexFormat vertex_format(std::uint32_t vertex_type) noexcept;

// A GE block transfer: a rectangle of `width` x `height` pixels of
// `bytes_per_pixel` bytes copied from one buffer to another, each with its own
// row length in pixels. Addresses are those of the buffers' first pixel.
struct BlockTransfer {
    std::uint32_t source{};
    std::uint32_t source_stride{};
    std::uint32_t source_x{};
    std::uint32_t source_y{};
    std::uint32_t destination{};
    std::uint32_t destination_stride{};
    std::uint32_t destination_x{};
    std::uint32_t destination_y{};
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t bytes_per_pixel{};
};

// AljibaXC: geometry reuse statistics (ALJIBAXC_GE_REUSE_STATS=1, diagnostics only): how many
// draws read vertex data identical to a draw of the last two presented frames (same address,
// vertex type, count, bytes, and for skinned or morphed draws the same bones/weights), i.e.
// what a decoded-vertex cache could skip. Call once per presented frame; prints a "[reuse]"
// line to stderr about every 120 frames. Does nothing while the switch is off.
void geometry_reuse_next_frame();

// Executes display lists and reports the draw calls they produce. The backend
// installs a sink; with no sink the lists are still parsed (for callbacks).
class GeState {
public:
    using DrawSink = std::function<void(const DrawCall &)>;
    using SignalSink = std::function<void(std::uint32_t signal, std::uint32_t pc)>;
    using TransferSink = std::function<void(const BlockTransfer &)>;

    void set_draw_sink(DrawSink sink) { draw_sink_ = std::move(sink); }
    void set_signal_sink(SignalSink sink) { signal_sink_ = std::move(sink); }
    // Block transfers are carried out by the sink, which can write guest memory.
    void set_transfer_sink(TransferSink sink) { transfer_sink_ = std::move(sink); }
    // AljibaXC: sees the bone matrices (8 x 3x4) of each skinned draw before its
    // vertices are blended by them, and may change them (60 fps: the pose half
    // way between two of the game's poses). `vertex_address` identifies the mesh.
    using BoneHook = std::function<void(std::uint32_t vertex_address, std::uint32_t vertex_type, float *bones, const float *world, const float *view)>;
    void set_bone_hook(BoneHook hook) { bone_hook_ = std::move(hook); }
    // On, transformed triangles, strips and fans of one morph target whose
    // vertices lie contiguously in host memory reach the sink undecoded
    // (DrawCall::raw_vertices), for the renderer to decode on the GPU.
    // `also_decode` decodes them as well, for checking the GPU's decode.
    void set_raw_vertices(bool raw, bool also_decode = false) noexcept {
        raw_vertices_ = raw;
        raw_also_decoded_ = also_decode;
    }

    // A previous frame can reference vertices unused by the current primitive.
    // Retain the complete span while temporal skinning replay records frames.
    void set_skinning_replay(bool replay) noexcept { full_skinning_span_ = replay; }
    // AljibaXC: the bone matrices as uploaded (8 x 3x4), for diagnostics.
    [[nodiscard]] const std::array<float, 96> &bone_matrices() const noexcept { return bone_matrices_; }

    // Runs commands from `pc` until `stall` (0 = no stall) or END. Returns the
    // address execution stopped at; `finished` reports whether the list ended.
    std::uint32_t execute(const GuestMemory &memory, std::uint32_t pc, std::uint32_t stall, bool &finished);
    // AljibaXC: one command as execute() handles it, for streams whose list control
    // (jumps, calls, returns) is already resolved, such as AljibaXC's frame dumps and
    // its HLE list walker: list control is skipped, everything else is the same.
    void command(const GuestMemory &memory, std::uint32_t pc, std::uint32_t command, std::uint32_t data);
    // AljibaXC: start from a saved register state (AljibaXC's frame dumps begin mid-stream):
    // every state register is applied through handle_command(); commands that act
    // (draws, list control, matrix uploads, block transfers) are skipped.
    void load_registers(const GuestMemory &memory, const std::array<std::uint32_t, 256> &registers);

    [[nodiscard]] const RenderTarget &target() const noexcept { return target_; }
    [[nodiscard]] std::uint64_t draw_count() const noexcept { return draw_count_; }
    // The display-list address the last view matrix was uploaded from.
    [[nodiscard]] std::uint32_t view_matrix_source() const noexcept { return view_matrix_source_; }
    [[nodiscard]] std::uint64_t vertex_count() const noexcept { return vertex_count_; }
    [[nodiscard]] std::uint64_t unhandled_command_count() const noexcept { return unhandled_commands_; }
    // AljibaXC (docs/RENDER_PLAN.md, slice B1): draws that had to refresh the DrawCall's state fields, and
    // (ALJIBAXC_CHECK_GE_STATE=1) the fields found different from the live state. The rest reused it.
    [[nodiscard]] std::uint64_t state_copy_count() const noexcept { return state_copies_; }
    [[nodiscard]] std::uint64_t state_check_failures() const noexcept { return state_check_failures_; }

private:
    // Resolves a display-list address operand against BASE and OFFSET_ADDR.
    [[nodiscard]] std::uint32_t relative_address(std::uint32_t data) const noexcept {
        return (offset_address_ + (base_extended_ | (data & 0x00FFFFFFu))) & 0x0FFFFFFFu;
    }

    void handle_command(const GuestMemory &memory, std::uint32_t command, std::uint32_t data);
    void trace_unhandled(std::uint32_t command, std::uint32_t data);
    void draw_primitive(const GuestMemory &memory, std::uint32_t data);
    void draw_bezier_or_spline(std::uint32_t command);

    // AljibaXC: which groups of the DrawCall's state fields a command may have changed. draw_primitive()
    // copies only the groups whose bit is set (the whole state used to be copied for every PRIM, ~1 KB);
    // a command no group lists changes none. ALJIBAXC_CHECK_GE_STATE=1 compares the DrawCall against the
    // live state at every draw; ALJIBAXC_GE_STATE_COPY_ALL=1 copies everything as before.
    static constexpr std::uint32_t kDirtyTexture = 1u;
    static constexpr std::uint32_t kDirtyWorld = 2u;
    static constexpr std::uint32_t kDirtyView = 4u;
    static constexpr std::uint32_t kDirtyProjection = 8u;
    static constexpr std::uint32_t kDirtyTextureMatrix = 16u;
    static constexpr std::uint32_t kDirtyLighting = 32u;   // lights, material, fog and their versions
    static constexpr std::uint32_t kDirtyMisc = 64u;       // target, blend, depth, tests, viewport, culling, clear
    static constexpr std::uint32_t kDirtyAll = 127u;
    static const std::array<std::uint8_t, 256> kDirtyTable;
    void refresh_call_state(DrawCall &call);
    void check_call_state(const DrawCall &call);

    std::array<std::uint32_t, 256> registers_{};
    RenderTarget target_{};
    TextureState texture_{};
    BlendState blend_{};
    DepthState depth_{};
    AlphaTestState alpha_test_{};
    ColorTestState color_test_{};   // AljibaXC
    StencilState stencil_{};   // AljibaXC
    std::array<float, 8> morph_weights_{1.0f};   // AljibaXC: GE morph weights 0x2C-0x33
    ViewportState viewport_{};
    bool culling_enabled_{};
    bool cull_clockwise_{};
    bool clear_mode_{};
    std::uint32_t clear_flags_{};
    std::uint32_t material_color_{0xFFFFFFFFu};
    bool lighting_enabled_{};
    LightingState lighting_{};
    FogState fog_{};
    std::uint64_t environment_version_{1u};
    std::uint64_t material_version_{1u};
    std::uint32_t vertex_type_{};
    std::uint32_t vertex_address_{};
    std::uint32_t index_address_{};
    std::uint32_t base_extended_{};  // BASE: bits 16..19 become address bits 24..27
    std::uint32_t offset_address_{}; // OFFSET_ADDR: added to every relative address
    std::array<float, 16> world_{};
    std::array<float, 16> view_{};
    std::array<float, 16> projection_{};
    std::array<float, 16> texture_matrix_{};
    std::array<float, 96> bone_matrices_{};
    std::array<float, 96> bone_scratch_{};   // AljibaXC: bone_hook_'s copy
    BoneHook bone_hook_;
    // The GE keeps one auto-incrementing write index per matrix; sharing a
    // single counter lets interleaved uploads scribble over each other.
    std::uint32_t world_write_index_{};
    std::uint32_t view_write_index_{};
    std::uint32_t view_matrix_source_{};
    std::uint32_t projection_write_index_{};
    std::uint32_t texture_write_index_{};
    std::uint32_t bone_write_index_{};

    std::vector<std::uint32_t> call_stack_;
    std::uint32_t command_pc_{};
    DrawCall call_;                             // reused by draw_primitive for every draw
    std::vector<std::uint16_t> decode_indices_; // reused sorted source selection for sparse skinned draws
    DrawSink draw_sink_;
    SignalSink signal_sink_;
    TransferSink transfer_sink_;
    std::uint64_t draw_count_{};
    std::uint64_t vertex_count_{};
    std::uint64_t unhandled_commands_{};
    bool raw_vertices_{};
    bool raw_also_decoded_{};
    bool full_skinning_span_{};
    std::uint32_t dirty_{kDirtyAll};   // groups of call_'s state fields out of date
    std::uint64_t state_serial_{};
    std::uint64_t state_copies_{};
    std::uint64_t state_check_failures_{};
};

// Copies the game makes out of VRAM with the DMA controller, remembered for
// ALJIBAXC_TRACE_FB_TEXTURES so a texture read from a copy can be traced back to
// the framebuffer it came from.
void note_vram_copy(std::uint32_t destination, std::uint32_t source, std::uint32_t size);
// The most recent such copy whose destination holds `address`: its source and
// destination, or false.
bool find_vram_copy(std::uint32_t address, std::uint32_t &source, std::uint32_t &destination);

// Decodes `count` vertices of the given vertex type starting at `address`.
// Returns the number of bytes each vertex occupies.
// `bone_matrices`, when given, points at 8 consecutive 3x4 matrices (96 floats)
// and skinned vertices are blended into their bones' space by their weights.
std::uint32_t decode_vertices(const GuestMemory &memory, std::uint32_t address, std::uint32_t vertex_type,
    std::uint32_t count, std::vector<Vertex> &out, const float *bone_matrices = nullptr);

} // namespace aljibaxc::core::gpu
