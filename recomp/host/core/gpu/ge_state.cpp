// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/ge_state.cpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "ge_state.hpp"

#include "perf/frame_stats.hpp"
#include "triangle_indices.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <iostream>
#include <map>
#include <type_traits>
#include <unordered_map>
#include <vector>

namespace aljibaxc::core::gpu {
namespace {

// Display list opcodes (command = word >> 24).
enum Command : std::uint32_t {
    kNop = 0x00,
    kVertexAddress = 0x01,
    kIndexAddress = 0x02,
    kPrimitive = 0x04,
    kBezier = 0x05,
    kSpline = 0x06,
    kBoundingBox = 0x07,
    kJump = 0x08,
    kConditionalJump = 0x09,
    kCall = 0x0A,
    kReturn = 0x0B,
    kEnd = 0x0C,
    kSignal = 0x0E,
    kFinish = 0x0F,
    kBase = 0x10,
    kVertexType = 0x12,
    kOffsetAddress = 0x13,
    kOrigin = 0x14,
    kLightingEnable = 0x17,
    kLightEnable0 = 0x18, // to 0x1B, one per light
    kCullFaceEnable = 0x1D,
    kTextureMapEnable = 0x1E,
    kFogEnable = 0x1F,
    kAlphaBlendEnable = 0x21,
    kAlphaTestEnable = 0x22,
    kDepthTestEnable = 0x23,
    kBoneMatrixNumber = 0x2A,
    kBoneMatrixData = 0x2B,
    kWorldMatrixNumber = 0x3A,
    kWorldMatrixData = 0x3B,
    kViewMatrixNumber = 0x3C,
    kViewMatrixData = 0x3D,
    kProjMatrixNumber = 0x3E,
    kProjMatrixData = 0x3F,
    kTexGenMatrixNumber = 0x40,
    kTexGenMatrixData = 0x41,
    kViewportXScale = 0x42,
    kViewportYScale = 0x43,
    kViewportZScale = 0x44,
    kViewportXCenter = 0x45,
    kViewportYCenter = 0x46,
    kViewportZCenter = 0x47,
    kTexScaleU = 0x48,
    kTexScaleV = 0x49,
    kTexOffsetU = 0x4A,
    kTexOffsetV = 0x4B,
    kOffsetX = 0x4C,
    kOffsetY = 0x4D,
    // Read off the game rather than recalled: 0x53 carries the material update
    // mask (3 and 7), 0x55 and 0x56 carry colours, 0x58 carries an alpha (0 and
    // 0xFF) and 0x5B a float. That fixes the run as update, emissive, ambient,
    // diffuse, specular, alpha — and an unlit draw takes ambient and alpha.
    kReverseNormal = 0x51,
    kMaterialUpdate = 0x53,
    kMaterialEmissive = 0x54,
    kMaterialAmbient = 0x55,
    kMaterialDiffuse = 0x56,
    kMaterialSpecular = 0x57,
    kMaterialAlpha = 0x58,
    kMaterialSpecularPower = 0x5B,
    // The light block, traced the same way: 0x5C is a colour and 0x5D an
    // alpha (0xFF); 0x5F..0x62 hold one type word per light; 0x63..0x6E three
    // floats per light, the positions, which the game fills with unit axes such
    // as (0, 0, 1), (1, 1, 1) and (-1, -1, -1) for its three directional
    // lights; then directions, attenuations, spot exponents and cutoffs; and
    // 0x8F..0x9A three colours per light — ambient 0x4C4C4C, a diffuse that
    // the game animates, and a specular of 0 — ending right before CULL.
    kAmbientColor = 0x5C,
    kAmbientAlpha = 0x5D,
    kLightMode = 0x5E,
    kLightType0 = 0x5F,
    kLightPosition0 = 0x63,
    kLightDirection0 = 0x6F,
    kLightAttenuation0 = 0x7B,
    kSpotExponent0 = 0x87,
    kSpotCutoff0 = 0x8B,
    kLightColor0 = 0x8F,
    kLightColorEnd = 0x9A,
    kCull = 0x9B,
    kFrameBufferPointer = 0x9C,
    kFrameBufferWidth = 0x9D,
    kDepthBufferPointer = 0x9E,
    kDepthBufferWidth = 0x9F,
    kTextureAddress0 = 0xA0,
    kTextureBufferWidth0 = 0xA8,
    kClutAddress = 0xB0,
    kClutAddressUpper = 0xB1,
    kTextureSize0 = 0xB8,
    kTextureMode = 0xC2,
    kTextureFormat = 0xC3,
    kLoadClut = 0xC4,
    kClutFormat = 0xC5,
    kTextureFilter = 0xC6,
    kTextureWrap = 0xC7,
    kTextureFunction = 0xC9,
    kTextureFlush = 0xCB,
    // Fog: 0xCD and 0xCE are floats (65000 and 1.0 in the menus), 0xCF a colour.
    kFogEnd = 0xCD,
    kFogScale = 0xCE,
    kFogColor = 0xCF,
    kFrameBufferPixelFormat = 0xD2,
    kClearMode = 0xD3,
    kScissor1 = 0xD4,
    kScissor2 = 0xD5,
    kMinZ = 0xD6,
    kMaxZ = 0xD7,
    kAlphaTest = 0xDB,
    kDepthTest = 0xDE,
    kBlendMode = 0xDF,
    kBlendFixedA = 0xE0,
    kBlendFixedB = 0xE1,
    kDepthWriteDisable = 0xE7,
    // Block transfer registers. A game may copy the 16-bit framebuffer at 0x04000000 (512 pixels a row) to
    // 0x093E7EF0 in main memory and then textures from there as 512x512 5650
    // with a row length of 512:
    //   0xB2 0x000000  0xB3 0x040100  source 0x04000000, row length 256
    //   0xB4 0x3E7EF0  0xB5 0x090100  destination 0x093E7EF0, row length 256
    //   0xEB 0, 0xEC 0                source and destination position (only 0
    //                                 seen so far; taken as packed like the size)
    //   0xEE 0x043CFF                 size: 255 | 271 << 10, so 256 x 272
    //   0xEA 1                        start, 4 bytes a pixel
    // As with the texture pointers, the width register carries the high byte
    // of the address. 256 four-byte pixels are the 512 two-byte pixels of a
    // framebuffer row, so the kick's bit 0 selects 4 bytes a pixel over 2.
    kTransferSourceAddress = 0xB2,
    kTransferSourceWidth = 0xB3,
    kTransferDestinationAddress = 0xB4,
    kTransferDestinationWidth = 0xB5,
    kTransferStart = 0xEA,
    kTransferSourcePosition = 0xEB,
    kTransferDestinationPosition = 0xEC,
    kTransferSize = 0xEE,
};

// GE pointers carry their high byte in the companion width register; when that
// byte is zero the address is an offset inside VRAM.
std::uint32_t resolve_ge_address(std::uint32_t address) {
    return (address & 0xFF000000u) == 0u ? (address | 0x04000000u) : address;
}

float decode_float24(std::uint32_t data) {
    const std::uint32_t bits = data << 8u;
    float value{};
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::uint32_t expand_color(std::uint32_t value, std::uint32_t format) {
    switch (format) {
    case 4u: { // 5650
        const std::uint32_t r = (value & 0x1Fu) * 255u / 31u;
        const std::uint32_t g = ((value >> 5u) & 0x3Fu) * 255u / 63u;
        const std::uint32_t b = ((value >> 11u) & 0x1Fu) * 255u / 31u;
        return 0xFF000000u | (b << 16u) | (g << 8u) | r;
    }
    case 5u: { // 5551
        const std::uint32_t r = (value & 0x1Fu) * 255u / 31u;
        const std::uint32_t g = ((value >> 5u) & 0x1Fu) * 255u / 31u;
        const std::uint32_t b = ((value >> 10u) & 0x1Fu) * 255u / 31u;
        const std::uint32_t a = ((value >> 15u) & 1u) * 255u;
        return (a << 24u) | (b << 16u) | (g << 8u) | r;
    }
    case 6u: { // 4444
        const std::uint32_t r = (value & 0xFu) * 17u;
        const std::uint32_t g = ((value >> 4u) & 0xFu) * 17u;
        const std::uint32_t b = ((value >> 8u) & 0xFu) * 17u;
        const std::uint32_t a = ((value >> 12u) & 0xFu) * 17u;
        return (a << 24u) | (b << 16u) | (g << 8u) | r;
    }
    default:
        return value; // 8888
    }
}

std::uint32_t align_up(std::uint32_t value, std::uint32_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

void identity(std::array<float, 16> &matrix) {
    matrix.fill(0.0f);
    matrix[0] = matrix[5] = matrix[10] = matrix[15] = 1.0f;
}

} // namespace

namespace {

// Where each field of a vertex lies, from decode_vertices(); kNoField when the
// vertex type has none.
constexpr std::uint32_t kNoField = 0xFFFFFFFFu;
struct VertexLayout {
    std::uint32_t texcoord_type{};
    std::uint32_t color_type{};
    std::uint32_t weight_count{};
    std::uint32_t weight_offset{kNoField};
    std::uint32_t texcoord_offset{kNoField};
    std::uint32_t color_offset{kNoField};
    std::uint32_t normal_offset{kNoField};
    std::uint32_t position_offset{kNoField};
    std::uint32_t stride{};
    bool through{};
    bool skinned{};
};

template <typename T> [[gnu::always_inline]] inline T read_raw(const std::uint8_t *at) {
    T value{};
    std::memcpy(&value, at, sizeof(value));
    return value;
}

// A component of `Type` (1: 8-bit, 2: 16-bit, 3: float), signed or unsigned,
// as decode_vertices() reads it.
template <std::uint32_t Type, bool Signed> [[gnu::always_inline]] inline float read_field(const std::uint8_t *at) {
    if constexpr (Type == 1u) {
        return Signed ? static_cast<float>(static_cast<std::int8_t>(at[0])) : static_cast<float>(at[0]);
    } else if constexpr (Type == 2u) {
        const std::uint16_t value = read_raw<std::uint16_t>(at);
        return Signed ? static_cast<float>(static_cast<std::int16_t>(value)) : static_cast<float>(value);
    } else if constexpr (Type == 3u) {
        return read_raw<float>(at);
    } else {
        return 0.0f;
    }
}

constexpr std::uint32_t kFieldSize[4] = {0u, 1u, 2u, 4u};

// decode_vertices() for a contiguous run of one morph target, with the
// weight, normal and position formats fixed at compile time. Every value is
// computed by the same expressions in the same order as the general loop, so
// the vertices are the same bit for bit (ALJIBAXC_CHECK_DECODE compares them).
template <std::uint32_t WeightType, std::uint32_t NormalType, std::uint32_t PositionType, bool Gather = false>
void decode_run(const std::uint8_t *data, std::uint32_t count, const VertexLayout &layout, Vertex *out,
    const float *bone_matrices, const std::uint16_t *indices) {
    constexpr std::uint32_t normal_size = kFieldSize[NormalType];
    constexpr std::uint32_t position_size = kFieldSize[PositionType];
    constexpr std::uint32_t weight_size = kFieldSize[WeightType];
    const std::uint32_t texcoord_type = layout.texcoord_type;
    const std::uint32_t texcoord_size = kFieldSize[texcoord_type];
    const float texcoord_scale =
        texcoord_type == 1u ? 1.0f / 128.0f : (texcoord_type == 2u && !layout.through ? 1.0f / 32768.0f : 1.0f);
    constexpr float normal_scale = NormalType == 1u ? 1.0f / 128.0f : (NormalType == 2u ? 1.0f / 32768.0f : 1.0f);
    const float position_scale =
        layout.through ? 1.0f : (PositionType == 1u ? 1.0f / 128.0f : (PositionType == 2u ? 1.0f / 32768.0f : 1.0f));
    constexpr float weight_scale = WeightType == 1u ? 1.0f / 128.0f : (WeightType == 2u ? 1.0f / 32768.0f : 1.0f);
    const std::uint32_t color_type = layout.color_type;
    const bool skinned = WeightType != 0u && layout.skinned;
    const std::uint32_t bones = std::min(layout.weight_count, 8u);
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint8_t *base = data + static_cast<std::size_t>(Gather ? indices[i] : i) * layout.stride;
        Vertex vertex{};
        if (layout.texcoord_offset != kNoField) {
            const std::uint8_t *at = base + layout.texcoord_offset;
            switch (texcoord_type) {
            case 1u:
                vertex.texcoord[0] = read_field<1u, false>(at) * texcoord_scale;
                vertex.texcoord[1] = read_field<1u, false>(at + texcoord_size) * texcoord_scale;
                break;
            case 2u:
                vertex.texcoord[0] = read_field<2u, false>(at) * texcoord_scale;
                vertex.texcoord[1] = read_field<2u, false>(at + texcoord_size) * texcoord_scale;
                break;
            default:
                vertex.texcoord[0] = read_field<3u, false>(at) * texcoord_scale;
                vertex.texcoord[1] = read_field<3u, false>(at + texcoord_size) * texcoord_scale;
                break;
            }
        }
        if (layout.color_offset != kNoField) {
            const std::uint8_t *at = base + layout.color_offset;
            const std::uint32_t raw = color_type == 7u ? read_raw<std::uint32_t>(at) : read_raw<std::uint16_t>(at);
            vertex.color = expand_color(raw, color_type);
        }
        if constexpr (NormalType != 0u) {
            const std::uint8_t *at = base + layout.normal_offset;
            for (std::uint32_t axis = 0; axis < 3u; ++axis)
                vertex.normal[axis] = read_field<NormalType, true>(at + axis * normal_size) * normal_scale;
        }
        if constexpr (PositionType != 0u) {
            const std::uint8_t *at = base + layout.position_offset;
            for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                float value = read_field<PositionType, true>(at + axis * position_size);
                if (PositionType == 2u && axis == 2u && layout.through)
                    value = static_cast<float>(read_raw<std::uint16_t>(at + axis * position_size));
                vertex.position[axis] = value * position_scale;
            }
        }
        if constexpr (WeightType != 0u) {
            if (skinned) {
                const std::uint8_t *at = base + layout.weight_offset;
                std::array<float, 3> position{};
                std::array<float, 3> normal{};
                for (std::uint32_t bone = 0; bone < bones; ++bone) {
                    const float weight = read_field<WeightType, false>(at + bone * weight_size) * weight_scale;
                    if (weight == 0.0f) continue;
                    const float *m = bone_matrices + bone * 12u;
                    for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                        position[axis] += weight *
                            (vertex.position[0] * m[axis] + vertex.position[1] * m[3u + axis] +
                                vertex.position[2] * m[6u + axis] + m[9u + axis]);
                        normal[axis] += weight *
                            (vertex.normal[0] * m[axis] + vertex.normal[1] * m[3u + axis] +
                                vertex.normal[2] * m[6u + axis]);
                    }
                }
                vertex.position[0] = position[0];
                vertex.position[1] = position[1];
                vertex.position[2] = position[2];
                vertex.normal = normal;
            }
        }
        out[i] = vertex;
    }
}

using DecodeRun = void (*)(
    const std::uint8_t *, std::uint32_t, const VertexLayout &, Vertex *, const float *, const std::uint16_t *);

template <std::uint32_t WeightType, std::uint32_t NormalType, bool Gather = false>
constexpr std::array<DecodeRun, 4> runs_for_position() {
    return {nullptr, &decode_run<WeightType, NormalType, 1u, Gather>, &decode_run<WeightType, NormalType, 2u, Gather>,
        &decode_run<WeightType, NormalType, 3u, Gather>};
}

template <std::uint32_t WeightType, bool Gather = false>
constexpr std::array<std::array<DecodeRun, 4>, 4> runs_for_normal() {
    return {runs_for_position<WeightType, 0u, Gather>(), runs_for_position<WeightType, 1u, Gather>(),
        runs_for_position<WeightType, 2u, Gather>(), runs_for_position<WeightType, 3u, Gather>()};
}

// By weight, normal and position format.
constexpr std::array<std::array<std::array<DecodeRun, 4>, 4>, 4> kDecodeRuns{
    runs_for_normal<0u>(), runs_for_normal<1u>(), runs_for_normal<2u>(), runs_for_normal<3u>()};

// ALJIBAXC_NO_FAST_DECODE decodes every vertex with the general loop, as
// before; ALJIBAXC_CHECK_DECODE decodes each run both ways and reports runs
// that differ.
bool fast_decode_enabled() {
    static const bool disabled = std::getenv("ALJIBAXC_NO_FAST_DECODE") != nullptr;
    return !disabled && !perf::alternate_off(perf::NewPath::Decode);
}

bool sparse_decode_enabled() {
    static const bool disabled = std::getenv("ALJIBAXC_NO_SPARSE_VERTEX_DECODE") != nullptr;
    return !disabled && !perf::alternate_off(perf::NewPath::Sparse) && fast_decode_enabled();
}

// Indexed strips can reference a handful of vertices spread across a
// much larger shared mesh. Decode/skinning of every intervening vertex wastes
// CPU work and also makes the renderer light, copy and replay unused vertices.
// Gather uses the exact same field reads and floating-point expressions as the
// contiguous decoder. Raw GPU decoding, morphs and mirrored/noncontiguous RAM
// retain their existing paths.
bool decode_sparse_vertices(const GuestMemory &memory, std::uint32_t address, std::uint32_t type, std::uint32_t span,
    const std::vector<std::uint16_t> &selected, std::vector<Vertex> &out, const float *bones) {
    const auto weight = (type >> 9u) & 3u;
    const auto normal = (type >> 5u) & 3u;
    const auto position = (type >> 7u) & 3u;
    if (!weight || !position || (type & (1u << 23u)) || ((type >> 18u) & 7u) || bones == nullptr) return false;
    const auto format = vertex_format(type);
    const auto *data = memory.raw_pointer(address, static_cast<std::size_t>(span) * format.stride);
    if (data == nullptr) return false;
    static constexpr std::array<std::array<DecodeRun, 4>, 4> none{};
    static constexpr std::array<std::array<std::array<DecodeRun, 4>, 4>, 4> gather{
        none, runs_for_normal<1u, true>(), runs_for_normal<2u, true>(), runs_for_normal<3u, true>()};
    VertexLayout layout{type & 3u, (type >> 2u) & 7u, ((type >> 14u) & 7u) + 1u, format.weight_offset,
        format.texcoord_offset, format.color_offset, format.normal_offset, format.position_offset, format.stride, false,
        true};
    out.resize(selected.size());
    gather[weight][normal][position](
        data, static_cast<std::uint32_t>(selected.size()), layout, out.data(), bones, selected.data());
    if (static const bool check = std::getenv("ALJIBAXC_CHECK_DECODE") != nullptr; check) {
        static std::uint64_t checked{}, differed{};
        ++checked;
        std::vector<Vertex> reference;
        decode_vertices(memory, address, type, span, reference, bones);
        for (std::size_t i = 0; i < selected.size(); ++i)
            if (selected[i] >= reference.size() || std::memcmp(&out[i], &reference[selected[i]], sizeof(Vertex))) {
                ++differed;
                std::cout << "[sparse-decode-check] referenced vertex differs" << std::endl;
                return false;
            }
        if (checked % 1000u == 0u)
            std::cout << "[sparse-decode-check] " << checked << " draws compared, " << differed << " differed"
                      << std::endl;
    }
    return true;
}

} // namespace

VertexFormat vertex_format(std::uint32_t vertex_type) noexcept {
    // The same placement as decode_vertices() below.
    static constexpr std::uint32_t kComponentSize[4] = {0u, 1u, 2u, 4u};
    static constexpr std::uint32_t kColorSize[8] = {0u, 0u, 0u, 0u, 2u, 2u, 2u, 4u};
    std::uint32_t offset = 0u;
    std::uint32_t biggest = 1u;
    const auto place = [&](std::uint32_t component, std::uint32_t components) {
        if (component == 0u) return kNoVertexField;
        offset = align_up(offset, component);
        biggest = std::max(biggest, component);
        const std::uint32_t at = offset;
        offset += component * components;
        return at;
    };
    VertexFormat format{};
    format.weight_offset = place(kComponentSize[(vertex_type >> 9u) & 3u], ((vertex_type >> 14u) & 7u) + 1u);
    format.texcoord_offset = place(kComponentSize[vertex_type & 3u], 2u);
    format.color_offset = place(kColorSize[(vertex_type >> 2u) & 7u], 1u);
    format.normal_offset = place(kComponentSize[(vertex_type >> 5u) & 3u], 3u);
    format.position_offset = place(kComponentSize[(vertex_type >> 7u) & 3u], 3u);
    format.stride = align_up(offset, biggest);
    return format;
}

// AljibaXC: the morph weights of the draw being decoded (set by draw_primitive;
// GeState decodes on one thread). Yakumo decoded only the first morph target, so
// morphed geometry (DXC's swaying burning trees) froze in one pose.
std::array<float, 8> g_morph_weights{1.0f};

std::uint32_t decode_vertices(const GuestMemory &memory, std::uint32_t address, std::uint32_t vertex_type,
    std::uint32_t count, std::vector<Vertex> &out, const float *bone_matrices) {
    // Field order is weights, texcoords, color, normal, position; every field is
    // aligned to its component size and the vertex to the largest of them.
    const std::uint32_t texcoord_type = vertex_type & 3u;
    const std::uint32_t color_type = (vertex_type >> 2u) & 7u;
    const std::uint32_t normal_type = (vertex_type >> 5u) & 3u;
    const std::uint32_t position_type = (vertex_type >> 7u) & 3u;
    const std::uint32_t weight_type = (vertex_type >> 9u) & 3u;
    const std::uint32_t weight_count = ((vertex_type >> 14u) & 7u) + 1u;
    const std::uint32_t morph_count = ((vertex_type >> 18u) & 7u) + 1u;
    const bool through = (vertex_type & (1u << 23u)) != 0u;

    static constexpr std::uint32_t kComponentSize[4] = {0u, 1u, 2u, 4u};
    static constexpr std::uint32_t kColorSize[8] = {0u, 0u, 0u, 0u, 2u, 2u, 2u, 4u};

    std::uint32_t offset = 0u;
    std::uint32_t biggest = 1u;
    const auto place = [&](std::uint32_t component, std::uint32_t components) {
        if (component == 0u) return std::uint32_t{0xFFFFFFFFu};
        offset = align_up(offset, component);
        biggest = std::max(biggest, component);
        const std::uint32_t at = offset;
        offset += component * components;
        return at;
    };

    const std::uint32_t weight_offset = place(kComponentSize[weight_type], weight_count);
    const bool skinned = weight_type != 0u && bone_matrices != nullptr && !through;
    const std::uint32_t texcoord_offset = place(kComponentSize[texcoord_type], 2u);
    const std::uint32_t color_component = kColorSize[color_type];
    const std::uint32_t color_offset = place(color_component, 1u);
    const std::uint32_t normal_offset = place(kComponentSize[normal_type], 3u);
    const std::uint32_t position_offset = place(kComponentSize[position_type], 3u);
    const std::uint32_t stride = align_up(offset, biggest) * morph_count;
    if (stride == 0u) return 0u;

    // Resolve the whole vertex run once and read it directly; a run that is not
    // contiguous in host memory falls back to checked loads.
    const std::uint8_t *data =
        count != 0u ? memory.raw_pointer(address, static_cast<std::size_t>(count) * stride) : nullptr;
    static const bool check_decode = std::getenv("ALJIBAXC_CHECK_DECODE") != nullptr;
    const DecodeRun fast_run = data != nullptr && morph_count == 1u && position_type != 0u
        ? kDecodeRuns[weight_type][normal_type][position_type]
        : nullptr;
    if (fast_run != nullptr && (fast_decode_enabled() || check_decode)) {
        VertexLayout layout{};
        layout.texcoord_type = texcoord_type;
        layout.color_type = color_type;
        layout.weight_count = weight_count;
        layout.weight_offset = weight_offset;
        layout.texcoord_offset = texcoord_offset;
        layout.color_offset = color_offset;
        layout.normal_offset = normal_offset;
        layout.position_offset = position_offset;
        layout.stride = stride;
        layout.through = through;
        layout.skinned = skinned;
        out.resize(count);
        fast_run(data, count, layout, out.data(), bone_matrices, nullptr);
        if (!check_decode) return stride;
    }
    // ALJIBAXC_CHECK_DECODE: the fast run's vertices, compared below with the
    // general loop's.
    static std::vector<Vertex> fast_copy;
    const bool compare = check_decode && fast_run != nullptr;
    if (compare) fast_copy = out;
    const auto load8 = [&](std::uint32_t at) -> std::uint8_t {
        return data != nullptr ? data[at - address] : memory.load8(at);
    };
    const auto load16 = [&](std::uint32_t at) -> std::uint16_t {
        if (data == nullptr) return memory.load16(at);
        std::uint16_t value{};
        std::memcpy(&value, data + (at - address), sizeof(value));
        return value;
    };
    const auto load32 = [&](std::uint32_t at) -> std::uint32_t {
        if (data == nullptr) return memory.load32(at);
        std::uint32_t value{};
        std::memcpy(&value, data + (at - address), sizeof(value));
        return value;
    };

    const auto read_unsigned = [&](std::uint32_t at, std::uint32_t type) -> float {
        switch (type) {
        case 1u:
            return static_cast<float>(load8(at));
        case 2u:
            return static_cast<float>(load16(at));
        case 3u: {
            const std::uint32_t bits = load32(at);
            float value{};
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }
        default:
            return 0.0f;
        }
    };

    const auto read_component = [&](std::uint32_t at, std::uint32_t type) -> float {
        switch (type) {
        case 1u:
            return static_cast<float>(static_cast<std::int8_t>(load8(at)));
        case 2u:
            return static_cast<float>(static_cast<std::int16_t>(load16(at)));
        case 3u: {
            const std::uint32_t bits = load32(at);
            float value{};
            std::memcpy(&value, &bits, sizeof(value));
            return value;
        }
        default:
            return 0.0f;
        }
    };

    out.clear();
    out.reserve(count);
    // AljibaXC: one morph target's attributes (texcoords, colour, normal, position).
    const auto read_target = [&](std::uint32_t base) -> Vertex {
        Vertex vertex{};
        if (texcoord_offset != 0xFFFFFFFFu) {
            // Texture coordinates are unsigned; reading them signed wrapped the
            // upper half of every 8- and 16-bit UV range to negative values.
            const std::uint32_t component = kComponentSize[texcoord_type];
            const float scale =
                texcoord_type == 1u ? 1.0f / 128.0f : (texcoord_type == 2u && !through ? 1.0f / 32768.0f : 1.0f);
            vertex.texcoord[0] = read_unsigned(base + texcoord_offset, texcoord_type) * scale;
            vertex.texcoord[1] = read_unsigned(base + texcoord_offset + component, texcoord_type) * scale;
        }
        if (color_offset != 0xFFFFFFFFu) {
            const std::uint32_t raw = color_component == 2u ? load16(base + color_offset) : load32(base + color_offset);
            vertex.color = expand_color(raw, color_type);
        }
        if (normal_offset != 0xFFFFFFFFu) {
            const std::uint32_t component = kComponentSize[normal_type];
            const float scale = normal_type == 1u ? 1.0f / 128.0f : (normal_type == 2u ? 1.0f / 32768.0f : 1.0f);
            for (std::uint32_t axis = 0; axis < 3u; ++axis)
                vertex.normal[axis] = read_component(base + normal_offset + axis * component, normal_type) * scale;
        }
        if (position_offset != 0xFFFFFFFFu) {
            const std::uint32_t component = kComponentSize[position_type];
            // Screen-space vertices keep their integer units; transformed ones
            // are normalized by their component size (128 / 32768, not 127 /
            // 32767 — the GE divides by the magnitude of the sign bit).
            const float scale =
                through ? 1.0f : (position_type == 1u ? 1.0f / 128.0f : (position_type == 2u ? 1.0f / 32768.0f : 1.0f));
            for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                float value = read_component(base + position_offset + axis * component, position_type);
                // Through-mode Z is unsigned in the 16-bit case.
                if (through && axis == 2u && position_type == 2u)
                    value = static_cast<float>(load16(base + position_offset + axis * component));
                vertex.position[axis] = value * scale;
            }
        }
        return vertex;
    };
    const std::uint32_t target_stride = stride / morph_count;
    for (std::uint32_t i = 0; i < count; ++i) {
        const std::uint32_t base = address + i * stride;
        Vertex vertex{};
        if (morph_count == 1u) {
            vertex = read_target(base);
        } else {
            // AljibaXC: the GE blends every morph target by its weight (0x2C-0x33).
            float color[4] = {};
            vertex.texcoord = {};
            vertex.normal = {};
            vertex.position = {};
            for (std::uint32_t m = 0; m < morph_count; ++m) {
                const float w = g_morph_weights[m];
                const Vertex t = read_target(base + m * target_stride);
                for (std::uint32_t k = 0; k < 2u; ++k) vertex.texcoord[k] += w * t.texcoord[k];
                for (std::uint32_t k = 0; k < 3u; ++k) {
                    vertex.normal[k] += w * t.normal[k];
                    vertex.position[k] += w * t.position[k];
                }
                for (std::uint32_t c = 0; c < 4u; ++c) color[c] += w * static_cast<float>((t.color >> (8u * c)) & 0xFFu);
            }
            std::uint32_t packed = 0u;
            for (std::uint32_t c = 0; c < 4u; ++c) {
                const float v = std::clamp(color[c], 0.0f, 255.0f);
                packed |= static_cast<std::uint32_t>(v + 0.5f) << (8u * c);
            }
            vertex.color = packed;
        }
        if (skinned) {
            // A skinned vertex is stored in its bones' space: the GE blends it
            // by its weights through the bone matrices, and the result is what
            // the world matrix then sees. Without this the raw positions stay
            // inside the unit cube they were normalised into and the whole model
            // collapses onto a couple of pixels.
            const std::uint32_t component = kComponentSize[weight_type];
            const float weight_scale = weight_type == 1u ? 1.0f / 128.0f : (weight_type == 2u ? 1.0f / 32768.0f : 1.0f);
            std::array<float, 3> position{};
            std::array<float, 3> normal{};
            for (std::uint32_t bone = 0; bone < weight_count && bone < 8u; ++bone) {
                const float weight = read_unsigned(base + weight_offset + bone * component, weight_type) * weight_scale;
                if (weight == 0.0f) continue;
                // PSP 3x4 matrices are three basis rows plus a translation row,
                // used as a row vector: p' = p * M.
                const float *m = bone_matrices + bone * 12u;
                for (std::uint32_t axis = 0; axis < 3u; ++axis) {
                    position[axis] += weight *
                        (vertex.position[0] * m[axis] + vertex.position[1] * m[3u + axis] +
                            vertex.position[2] * m[6u + axis] + m[9u + axis]);
                    normal[axis] += weight *
                        (vertex.normal[0] * m[axis] + vertex.normal[1] * m[3u + axis] +
                            vertex.normal[2] * m[6u + axis]);
                }
            }
            vertex.position[0] = position[0];
            vertex.position[1] = position[1];
            vertex.position[2] = position[2];
            vertex.normal = normal;
        }
        out.push_back(vertex);
    }
    if (compare) {
        static std::uint64_t checked = 0u;
        static std::uint64_t differed = 0u;
        ++checked;
        if (fast_copy.size() != out.size() ||
            std::memcmp(fast_copy.data(), out.data(), out.size() * sizeof(Vertex)) != 0) {
            if (++differed <= 20u)
                std::cout << "[decode-check] vertex type 0x" << std::hex << vertex_type << std::dec << " differs over "
                          << out.size() << " vertices\n";
        }
        if (checked % 100000u == 0u)
            std::cout << "[decode-check] " << checked << " runs compared, " << differed << " differed" << std::endl;
    }
    return stride;
}


// AljibaXC: see GeState::kDirtyTable in ge_state.hpp. Built from the cases of handle_command(): every command
// that case writes a state field of is listed under the group of DrawCall fields that holds a copy of it.
const std::array<std::uint8_t, 256> GeState::kDirtyTable = [] {
    std::array<std::uint8_t, 256> table{};
    const auto set = [&](std::uint32_t first, std::uint32_t last, std::uint32_t groups) {
        for (std::uint32_t c = first; c <= last; ++c) table[c] = static_cast<std::uint8_t>(table[c] | groups);
    };
    // Texture: enable, addresses, size, format, CLUT, filter, wrap, function, scale and offset.
    for (const std::uint32_t c : std::initializer_list<std::uint32_t>{kTextureMapEnable, kTextureAddress0, kTextureBufferWidth0, kTextureSize0, kTextureFormat,
             kTextureMode, kClutAddress, kClutAddressUpper, kLoadClut, kClutFormat, kTextureFilter, kTextureWrap,
             kTextureFunction, kTexScaleU, kTexScaleV, kTexOffsetU, kTexOffsetV})
        set(c, c, kDirtyTexture);
    set(kWorldMatrixNumber, kWorldMatrixData, kDirtyWorld);
    set(kViewMatrixNumber, kViewMatrixData, kDirtyView);
    set(kProjMatrixNumber, kProjMatrixData, kDirtyProjection);
    set(kTexGenMatrixNumber, kTexGenMatrixData, kDirtyTextureMatrix);
    // Lighting, material and fog: the enables, the material run (0x51..0x5E), the light type words, and every
    // per-light value up to the last light colour (0x63..0x9A).
    for (const std::uint32_t c : std::initializer_list<std::uint32_t>{kLightingEnable, kFogEnable, kFogEnd, kFogScale, kFogColor, kReverseNormal,
             kMaterialUpdate, kMaterialEmissive, kMaterialAmbient, kMaterialDiffuse, kMaterialSpecular, kMaterialAlpha,
             kMaterialSpecularPower, kAmbientColor, kAmbientAlpha, kLightMode})
        set(c, c, kDirtyLighting);
    set(kLightEnable0, kLightEnable0 + 3u, kDirtyLighting);
    set(kLightType0, kLightType0 + 3u, kDirtyLighting);
    set(kLightPosition0, kLightColorEnd, kDirtyLighting);
    // The rest of the state a DrawCall holds: culling, blend, depth, alpha, stencil, colour test, the logic op
    // (0x28 enable, 0xE6 operation: DrawCall::color_kept), viewport and scissor, targets, clear mode.
    for (const std::uint32_t c : std::initializer_list<std::uint32_t>{kCullFaceEnable, kCull, kAlphaBlendEnable, 0x24u, 0xDCu, 0xDDu, 0x27u, 0xD8u, 0xD9u,
             0xDAu, kAlphaTestEnable, kDepthTestEnable, kDepthWriteDisable, kDepthTest, kMinZ, kMaxZ, kAlphaTest,
             kBlendMode, kBlendFixedA, kBlendFixedB, kFrameBufferPointer, kFrameBufferWidth, kDepthBufferPointer,
             kDepthBufferWidth, kFrameBufferPixelFormat, kClearMode, kScissor1, kScissor2, kOffsetX, kOffsetY, 0x28u,
             0xE6u})
        set(c, c, kDirtyMisc);
    set(kViewportXScale, kViewportZCenter, kDirtyMisc);
    // Not listed, so they change no DrawCall field: vertex and index addresses, BASE, vertex type, OFFSET_ADDR,
    // ORIGIN, morph weights (0x2C..0x33), bone matrices, block transfers, NOP, texture flush, and the commands
    // handle_command() does not know.
    return table;
}();

void GeState::refresh_call_state(DrawCall &call) {
    const std::uint32_t groups = dirty_;
    dirty_ = 0u;
    if ((groups & kDirtyTexture) != 0u) call.texture = texture_;
    if ((groups & kDirtyWorld) != 0u) call.world = world_;
    if ((groups & kDirtyView) != 0u) call.view = view_;
    if ((groups & kDirtyProjection) != 0u) call.projection = projection_;
    if ((groups & kDirtyTextureMatrix) != 0u) call.texture_matrix = texture_matrix_;
    if ((groups & kDirtyLighting) != 0u) {
        call.lighting_enabled = lighting_enabled_;
        call.material_color = material_color_;
        call.lighting = lighting_;
        call.fog = fog_;
        call.environment_version = environment_version_;
        call.material_version = material_version_;
    }
    if ((groups & kDirtyMisc) != 0u) {
        call.target = target_;
        call.blend = blend_;
        call.depth = depth_;
        call.alpha_test = alpha_test_;
        call.color_test = color_test_;   // AljibaXC
        call.stencil = stencil_;   // AljibaXC
        // AljibaXC: LOGICOPENABLE (0x28) with the NOOP operation (5 in 0xE6): the draw
        // leaves the colour as it was (depth is still written). The Stage 7 bridge draws
        // a second moon like this; drawn normally it showed (report_025).
        call.color_kept = (registers_[0x28] & 1u) != 0u && (registers_[0xE6] & 0xFu) == 5u;
        call.viewport = viewport_;
        call.culling_enabled = culling_enabled_;
        call.cull_clockwise = cull_clockwise_;
        call.clear_mode = clear_mode_;
        call.clear_flags = clear_flags_;
    }
    call.state_serial = ++state_serial_;
    ++state_copies_;
}

// ALJIBAXC_CHECK_GE_STATE=1: every state field of the DrawCall against the live state, byte for byte.
void GeState::check_call_state(const DrawCall &call) {
    static std::uint32_t reported = 0u;
    const auto same = [](const auto &a, const auto &b) {
        static_assert(std::is_trivially_copyable_v<std::remove_cvref_t<decltype(a)>>);
        return std::memcmp(&a, &b, sizeof(a)) == 0;
    };
    const bool kept = (registers_[0x28] & 1u) != 0u && (registers_[0xE6] & 0xFu) == 5u;
    const struct { const char *name; bool ok; } fields[] = {
        {"texture", same(call.texture, texture_)}, {"world", same(call.world, world_)},
        {"view", same(call.view, view_)}, {"projection", same(call.projection, projection_)},
        {"texture_matrix", same(call.texture_matrix, texture_matrix_)},
        {"lighting", same(call.lighting, lighting_)}, {"fog", same(call.fog, fog_)},
        {"lighting_enabled", call.lighting_enabled == lighting_enabled_},
        {"material_color", call.material_color == material_color_},
        {"environment_version", call.environment_version == environment_version_},
        {"material_version", call.material_version == material_version_},
        {"target", same(call.target, target_)}, {"blend", same(call.blend, blend_)},
        {"depth", same(call.depth, depth_)}, {"alpha_test", same(call.alpha_test, alpha_test_)},
        {"color_test", same(call.color_test, color_test_)}, {"stencil", same(call.stencil, stencil_)},
        {"color_kept", call.color_kept == kept}, {"viewport", same(call.viewport, viewport_)},
        {"culling_enabled", call.culling_enabled == culling_enabled_},
        {"cull_clockwise", call.cull_clockwise == cull_clockwise_},
        {"clear_mode", call.clear_mode == clear_mode_}, {"clear_flags", call.clear_flags == clear_flags_},
    };
    for (const auto &field : fields) {
        if (field.ok) continue;
        ++state_check_failures_;
        if (reported++ < 20u)
            std::cout << "[ge-state-check] draw " << draw_count_ << " (command 0x" << std::hex << command_pc_ << std::dec
                      << "): DrawCall." << field.name << " differs from the live state\n";
    }
}

void GeState::handle_command(const GuestMemory &memory, std::uint32_t command, std::uint32_t data) {
    registers_[command] = data;
    dirty_ |= kDirtyTable[command & 0xFFu];   // AljibaXC: which of the DrawCall's state fields to refresh
    // Which of 0x53..0x5C actually carries the colour the guest sets is worth
    // reading off the game rather than recalling: ALJIBAXC_TRACE_MATERIAL reports
    // every distinct value each of them is given.
    if (static const bool trace = std::getenv("ALJIBAXC_TRACE_MATERIAL") != nullptr;
        trace && command >= 0x53u && command <= 0x5Cu) {
        static std::map<std::uint32_t, std::map<std::uint32_t, std::uint64_t>> seen;
        auto &values = seen[command];
        if (++values[data] == 1u && values.size() <= 24u)
            std::cout << "[material] cmd=0x" << std::hex << command << " value=0x" << data << std::dec << "\n";
    }
    // ALJIBAXC_TRACE_LIGHTING does the same for the registers around that run
    // that lighting and fog may live in: the enables after 0x17, 0x50..0x52,
    // 0x5D..0x9A and 0xC8..0xD0. Each value is also shown as a 24-bit float,
    // since several of them carry one.
    if (static const bool trace = std::getenv("ALJIBAXC_TRACE_LIGHTING") != nullptr; trace &&
        ((command >= 0x18u && command <= 0x20u) || (command >= 0x50u && command <= 0x52u) ||
            (command >= 0x5Du && command <= 0x9Au) || (command >= 0xC8u && command <= 0xD0u))) {
        static std::map<std::uint32_t, std::map<std::uint32_t, std::uint64_t>> seen;
        auto &values = seen[command];
        if (++values[data] == 1u && values.size() <= 16u)
            std::cout << "[lighting] cmd=0x" << std::hex << command << " value=0x" << data << std::dec
                      << " float=" << decode_float24(data) << "\n";
    }
    switch (command) {
    // Addresses in a display list are relative: BASE supplies four high bits and
    // OFFSET_ADDR is added on top of them. Conflating the two — and letting
    // OFFSET_ADDR overwrite BASE — produced pointers into nowhere.
    case kVertexAddress:
        vertex_address_ = relative_address(data);
        break;
    case kIndexAddress:
        index_address_ = relative_address(data);
        break;
    case kBase:
        base_extended_ = (data & 0x000F0000u) << 8u;
        break;
    case kVertexType:
        vertex_type_ = data;
        break;
    case kOffsetAddress:
        offset_address_ = data << 8u;
        break;
    case kOrigin:
        break; // handled in execute(), where the list pc is known

    case kCullFaceEnable:
        culling_enabled_ = (data & 1u) != 0u;
        break;
    case kCull:
        cull_clockwise_ = (data & 1u) != 0u;
        break;
    case kTextureMapEnable:
        texture_.enabled = (data & 1u) != 0u;
        break;
    case kLightingEnable:
        lighting_enabled_ = (data & 1u) != 0u;
        break;
    case kAlphaBlendEnable:
        blend_.enabled = (data & 1u) != 0u;
        break;
    case 0x2Cu: case 0x2Du: case 0x2Eu: case 0x2Fu:    // AljibaXC: morph weights
    case 0x30u: case 0x31u: case 0x32u: case 0x33u:
        morph_weights_[command - 0x2Cu] = decode_float24(data);
        break;
    case 0x24u:                                     // AljibaXC: stencil test enable
        stencil_.enabled = (data & 1u) != 0u;
        break;
    case 0xDCu:                                     // AljibaXC: stencil function, reference, mask
        stencil_.function = data & 7u;
        stencil_.reference = (data >> 8u) & 0xFFu;
        stencil_.mask = (data >> 16u) & 0xFFu;
        break;
    case 0x27u:                                     // AljibaXC: colour test enable
        color_test_.enabled = (data & 1u) != 0u;
        break;
    case 0xD8u:                                     // AljibaXC: colour test function
        color_test_.function = data & 3u;
        break;
    case 0xD9u:                                     // AljibaXC: colour test reference
        color_test_.reference = data & 0xFFFFFFu;
        break;
    case 0xDAu:                                     // AljibaXC: colour test mask
        color_test_.mask = data & 0xFFFFFFu;
        break;
    case 0xDDu:                                     // AljibaXC: stencil operations
        stencil_.fail = data & 7u;
        stencil_.depth_fail = (data >> 8u) & 7u;
        stencil_.pass = (data >> 16u) & 7u;
        break;
    case kAlphaTestEnable:
        alpha_test_.enabled = (data & 1u) != 0u;
        break;
    case kDepthTestEnable:
        depth_.test_enabled = (data & 1u) != 0u;
        break;
    case kDepthWriteDisable:
        depth_.write_enabled = (data & 1u) == 0u;
        break;
    case kDepthTest:
        depth_.function = data & 7u;
        break;
    case kMinZ:
        depth_.range_near = static_cast<std::uint16_t>(data);
        break;
    case kMaxZ:
        depth_.range_far = static_cast<std::uint16_t>(data);
        break;

    case kAlphaTest:
        alpha_test_.function = data & 7u;
        alpha_test_.reference = (data >> 8u) & 0xFFu;
        alpha_test_.mask = (data >> 16u) & 0xFFu;
        break;
    case kBlendMode:
        blend_.source_factor = data & 0xFu;
        blend_.destination_factor = (data >> 4u) & 0xFu;
        blend_.equation = (data >> 8u) & 0xFu;
        break;
    case kBlendFixedA:
        blend_.fixed_source = data;
        break;
    case kBlendFixedB:
        blend_.fixed_destination = data;
        break;

    case kFrameBufferPointer:
        target_.color_address = resolve_ge_address((target_.color_address & 0xFF000000u) | data);
        break;
    case kFrameBufferWidth:
        target_.color_stride = data & 0xFFFFu;
        target_.color_address =
            resolve_ge_address((target_.color_address & 0x00FFFFFFu) | ((data << 8u) & 0xFF000000u));
        break;
    case kDepthBufferPointer:
        target_.depth_address = resolve_ge_address((target_.depth_address & 0xFF000000u) | data);
        break;
    case kDepthBufferWidth:
        target_.depth_stride = data & 0xFFFFu;
        target_.depth_address =
            resolve_ge_address((target_.depth_address & 0x00FFFFFFu) | ((data << 8u) & 0xFF000000u));
        break;
    case kFrameBufferPixelFormat:
        target_.color_format = data & 3u;
        break;

    case kTextureAddress0:
        texture_.address = resolve_ge_address((texture_.address & 0xFF000000u) | data);
        break;
    case kTextureBufferWidth0:
        texture_.buffer_width = data & 0xFFFFu;
        texture_.address = resolve_ge_address((texture_.address & 0x00FFFFFFu) | ((data << 8u) & 0xFF000000u));
        break;
    case kTextureSize0:
        texture_.width = static_cast<std::uint16_t>(1u << (data & 0xFu));
        texture_.height = static_cast<std::uint16_t>(1u << ((data >> 8u) & 0xFu));
        break;
    case kTextureFormat:
        texture_.format = static_cast<TextureFormat>(data & 0xFu);
        break;
    case kTextureMode:
        texture_.swizzled = (data & 1u) != 0u;
        break;
    case kClutAddress:
        texture_.clut_address = resolve_ge_address((texture_.clut_address & 0xFF000000u) | data);
        break;
    case kClutAddressUpper:
        texture_.clut_address =
            resolve_ge_address((texture_.clut_address & 0x00FFFFFFu) | ((data << 8u) & 0xFF000000u));
        break;
    case kClutFormat:
        texture_.clut_format_word = (command << 24u) | data;
        texture_.clut_format = data & 3u;
        texture_.clut_shift = (data >> 2u) & 0x1Fu;
        texture_.clut_mask = (data >> 8u) & 0xFFu;
        texture_.clut_offset = (data >> 16u) & 0x1Fu;
        break;
    case kTextureFilter:
        texture_.min_filter = data & 7u;
        texture_.mag_filter = (data >> 8u) & 1u;
        break;
    case kTextureWrap:
        texture_.wrap_s = data & 1u;
        texture_.wrap_t = (data >> 8u) & 1u;
        break;
    case kTextureFunction:
        texture_.function = data & 7u;
        texture_.alpha_from_texture = ((data >> 8u) & 1u) != 0u;
        texture_.color_double = ((data >> 16u) & 1u) != 0u;
        break;
    case kTexScaleU:
        texture_.scale_u = decode_float24(data);
        break;
    case kTexScaleV:
        texture_.scale_v = decode_float24(data);
        break;
    case kTexOffsetU:
        texture_.offset_u = decode_float24(data);
        break;
    case kTexOffsetV:
        texture_.offset_v = decode_float24(data);
        break;

    case kViewportXScale:
        viewport_.x_scale = decode_float24(data);
        break;
    case kViewportYScale:
        viewport_.y_scale = decode_float24(data);
        break;
    case kViewportZScale:
        viewport_.z_scale = decode_float24(data);
        break;
    case kViewportXCenter:
        viewport_.x_offset = decode_float24(data);
        break;
    case kViewportYCenter:
        viewport_.y_offset = decode_float24(data);
        break;
    case kViewportZCenter:
        viewport_.z_offset = decode_float24(data);
        break;
    case kScissor1:
        viewport_.scissor_x1 = data & 0x3FFu;
        viewport_.scissor_y1 = (data >> 10u) & 0x3FFu;
        break;
    case kScissor2:
        viewport_.scissor_x2 = data & 0x3FFu;
        viewport_.scissor_y2 = (data >> 10u) & 0x3FFu;
        break;
    // The offset is an unsigned 16-bit value with 4 fractional bits; the bits
    // above it are not part of it.
    case kOffsetX:
        viewport_.offset_x = static_cast<float>(data & 0xFFFFu) / 16.0f;
        break;
    case kOffsetY:
        viewport_.offset_y = static_cast<float>(data & 0xFFFFu) / 16.0f;
        break;

    // The material registers; each write moves material_version_.
    case kMaterialAmbient:
        material_color_ = (material_color_ & 0xFF000000u) | (data & 0x00FFFFFFu);
        ++material_version_;
        break;
    case kMaterialAlpha:
        material_color_ = (material_color_ & 0x00FFFFFFu) | ((data & 0xFFu) << 24u);
        ++material_version_;
        break;
    case kReverseNormal:
        lighting_.reverse_normals = (data & 1u) != 0u;
        ++material_version_;
        break;
    case kMaterialUpdate:
        lighting_.material_update = data & 7u;
        ++material_version_;
        break;
    case kMaterialEmissive:
        lighting_.material_emissive = data & 0x00FFFFFFu;
        ++material_version_;
        break;
    case kMaterialDiffuse:
        lighting_.material_diffuse = data & 0x00FFFFFFu;
        ++material_version_;
        break;
    case kMaterialSpecular:
        lighting_.material_specular = data & 0x00FFFFFFu;
        ++material_version_;
        break;
    case kMaterialSpecularPower:
        lighting_.specular_power = decode_float24(data);
        ++material_version_;
        break;
    case kLightMode:
        lighting_.mode = data & 1u;
        ++material_version_;
        break;

    // The lighting environment: global ambient, lights and fog parameters;
    // each write moves environment_version_.
    case kAmbientColor:
        lighting_.ambient_color = data & 0x00FFFFFFu;
        ++environment_version_;
        break;
    case kAmbientAlpha:
        lighting_.ambient_alpha = data & 0xFFu;
        ++environment_version_;
        break;
    case kLightEnable0:
    case kLightEnable0 + 1:
    case kLightEnable0 + 2:
    case kLightEnable0 + 3:
        lighting_.lights[command - kLightEnable0].enabled = (data & 1u) != 0u;
        ++environment_version_;
        break;

    case kFogEnable:
        fog_.enabled = (data & 1u) != 0u;
        break;
    case kFogEnd:
        fog_.end = decode_float24(data);
        ++environment_version_;
        break;
    case kFogScale:
        fog_.scale = decode_float24(data);
        ++environment_version_;
        break;
    case kFogColor:
        fog_.color = data & 0x00FFFFFFu;
        ++environment_version_;
        break;

    case kWorldMatrixNumber:
        world_write_index_ = data & 0xFu;
        break;
    case kViewMatrixNumber:
        view_write_index_ = data & 0xFu;
        break;
    case kProjMatrixNumber:
        projection_write_index_ = data & 0xFu;
        break;
    case kTexGenMatrixNumber:
        texture_write_index_ = data & 0xFu;
        break;
    case kBoneMatrixNumber:
        bone_write_index_ = data & 0x7Fu;
        break;

    case kWorldMatrixData:
    case kViewMatrixData:
    case kTexGenMatrixData:
    case kProjMatrixData:
    case kBoneMatrixData: {
        // 3x4 matrices arrive as 12 values, three basis rows then a translation
        // row; the projection matrix has all 16. Expand the 3x4 forms into the
        // column-major 4x4 the shader multiplies as M * v.
        const float value = decode_float24(data);
        const auto store_3x4 = [&](std::array<float, 16> &matrix, std::uint32_t &index) {
            if (index < 12u) {
                matrix[(index / 3u) * 4u + (index % 3u)] = value;
                matrix[3] = matrix[7] = matrix[11] = 0.0f;
                matrix[15] = 1.0f;
            }
            ++index;
        };
        if (command == kProjMatrixData) {
            if (projection_write_index_ < 16u) projection_[projection_write_index_] = value;
            ++projection_write_index_;
        } else if (command == kWorldMatrixData) {
            store_3x4(world_, world_write_index_);
        } else if (command == kViewMatrixData) {
            store_3x4(view_, view_write_index_);
        } else if (command == kTexGenMatrixData) {
            store_3x4(texture_matrix_, texture_write_index_);
        } else {
            if (bone_write_index_ < bone_matrices_.size()) bone_matrices_[bone_write_index_] = value;
            ++bone_write_index_;
        }
        break;
    }

    case kLightType0:
    case kLightType0 + 1:
    case kLightType0 + 2:
    case kLightType0 + 3: {
        LightState &light = lighting_.lights[command - kLightType0];
        light.kind = data & 3u;
        light.type = (data >> 8u) & 3u;
        ++environment_version_;
        break;
    }

    case kClearMode:
        // Bit 0 enables clear mode; bits 8..10 select which buffers it writes
        // (color, alpha/stencil, depth).
        clear_mode_ = (data & 1u) != 0u;
        clear_flags_ = (data >> 8u) & 7u;
        break;

    case kTransferSourceAddress:
    case kTransferSourceWidth:
    case kTransferDestinationAddress:
    case kTransferDestinationWidth:
    case kTransferSourcePosition:
    case kTransferDestinationPosition:
    case kTransferSize:
        break; // read from registers_ when the transfer starts
    case kTransferStart: {
        BlockTransfer transfer{};
        const auto address = [&](std::uint32_t low, std::uint32_t width) {
            return resolve_ge_address(((registers_[width] << 8u) & 0xFF000000u) | (registers_[low] & 0x00FFFFFFu));
        };
        transfer.source = address(kTransferSourceAddress, kTransferSourceWidth);
        transfer.source_stride = registers_[kTransferSourceWidth] & 0xFFFFu;
        transfer.destination = address(kTransferDestinationAddress, kTransferDestinationWidth);
        transfer.destination_stride = registers_[kTransferDestinationWidth] & 0xFFFFu;
        transfer.source_x = registers_[kTransferSourcePosition] & 0x3FFu;
        transfer.source_y = (registers_[kTransferSourcePosition] >> 10u) & 0x3FFu;
        transfer.destination_x = registers_[kTransferDestinationPosition] & 0x3FFu;
        transfer.destination_y = (registers_[kTransferDestinationPosition] >> 10u) & 0x3FFu;
        transfer.width = (registers_[kTransferSize] & 0x3FFu) + 1u;
        transfer.height = ((registers_[kTransferSize] >> 10u) & 0x3FFu) + 1u;
        transfer.bytes_per_pixel = (data & 1u) != 0u ? 4u : 2u;
        static const bool trace = std::getenv("ALJIBAXC_TRACE_FB_TEXTURES") != nullptr;
        if (trace)
            std::cout << "[fbtex] block transfer 0x" << std::hex << transfer.source << std::dec << " ("
                      << transfer.source_x << "," << transfer.source_y << " row " << transfer.source_stride << ") -> 0x"
                      << std::hex << transfer.destination << std::dec << " (" << transfer.destination_x << ","
                      << transfer.destination_y << " row " << transfer.destination_stride << ") " << transfer.width
                      << "x" << transfer.height << " x" << transfer.bytes_per_pixel << " bytes\n";
        if (transfer_sink_) transfer_sink_(transfer);
        break;
    }

    case kLoadClut: {
        // Blocks of 32 bytes. The PSP reads at most 0x3F of them; a count of
        // exactly 0x40 still loads, which some games rely on.
        const std::uint32_t blocks = (data & 0x7Fu) == 0x40u ? 0x40u : (data & 0x3Fu);
        if (blocks != 0u) {
            texture_.clut_load_bytes = blocks * 32u;
            texture_.clut_max_bytes = std::max(texture_.clut_max_bytes, texture_.clut_load_bytes);
        }
        break;
    }

    case kNop:
    case kTextureFlush:
        break;

    default:
        // The per-light runs: three floats per light for positions, directions
        // and attenuations, one float for the spot exponent and cutoff, and
        // three colours per light.
        if (command >= kLightPosition0 && command < kLightDirection0) {
            const std::uint32_t at = command - kLightPosition0;
            lighting_.lights[at / 3u].position[at % 3u] = decode_float24(data);
        } else if (command >= kLightDirection0 && command < kLightAttenuation0) {
            const std::uint32_t at = command - kLightDirection0;
            lighting_.lights[at / 3u].direction[at % 3u] = decode_float24(data);
        } else if (command >= kLightAttenuation0 && command < kSpotExponent0) {
            const std::uint32_t at = command - kLightAttenuation0;
            lighting_.lights[at / 3u].attenuation[at % 3u] = decode_float24(data);
        } else if (command >= kSpotExponent0 && command < kSpotCutoff0) {
            lighting_.lights[command - kSpotExponent0].spot_exponent = decode_float24(data);
        } else if (command >= kSpotCutoff0 && command < kLightColor0) {
            lighting_.lights[command - kSpotCutoff0].spot_cutoff = decode_float24(data);
        } else if (command >= kLightColor0 && command <= kLightColorEnd) {
            const std::uint32_t at = command - kLightColor0;
            LightState &light = lighting_.lights[at / 3u];
            std::uint32_t &color = at % 3u == 0u ? light.ambient : at % 3u == 1u ? light.diffuse : light.specular;
            color = data & 0x00FFFFFFu;
        } else {
            ++unhandled_commands_;
            trace_unhandled(command, data);
            break;
        }
        ++environment_version_;
        break;
    }
}

namespace {

struct VramCopy {
    std::uint32_t destination{};
    std::uint32_t source{};
    std::uint32_t size{};
};
std::vector<VramCopy> &vram_copies() {
    static std::vector<VramCopy> copies;
    return copies;
}

// AljibaXC: with depth clipping off, the GE does not draw a triangle at all when
// one of its vertices is behind the camera (w <= 0) or lands outside its drawing
// space: x, y in 0..4096 before the screen offset, z in 0..65535 (PPSSPP,
// GPU/Software/TransformUnit.cpp and Clipper.cpp). Removes those triangles,
// turning the primitive into a plain triangle list when it has any. False:
// none is left to draw.
bool drop_triangles_outside(DrawCall &call) {
    // projection * view * world, column-major.
    const auto times = [](const std::array<float, 16> &a, const std::array<float, 16> &b) {
        std::array<float, 16> r{};
        for (std::size_t c = 0; c < 4u; ++c)
            for (std::size_t row = 0; row < 4u; ++row)
                for (std::size_t k = 0; k < 4u; ++k) r[c * 4u + row] += a[k * 4u + row] * b[c * 4u + k];
        return r;
    };
    const std::array<float, 16> m = times(call.projection, times(call.view, call.world));
    const ViewportState &view = call.viewport;
    constexpr float kBound = 4095.0f + 15.5f / 16.0f;
    static thread_local std::vector<std::uint8_t> outside;
    outside.assign(call.vertices.size(), 0u);
    bool any = false;
    for (std::size_t i = 0; i < call.vertices.size(); ++i) {
        const auto &p = call.vertices[i].position;
        float clip[4];
        for (std::size_t row = 0; row < 4u; ++row)
            clip[row] = m[row] * p[0] + m[4u + row] * p[1] + m[8u + row] * p[2] + m[12u + row];
        const float w = clip[3];
        bool in = w > 0.0f;
        if (in) {
            // Screen coordinates times w, to spare the division.
            const float x = clip[0] * view.x_scale + view.x_offset * w;
            const float y = clip[1] * view.y_scale + view.y_offset * w;
            const float z = clip[2] * view.z_scale + view.z_offset * w;
            in = x >= 0.0f && x <= kBound * w && y >= 0.0f && y < kBound * w && z >= 0.0f && z < 65536.0f * w;
        }
        outside[i] = in ? 0u : 1u;
        any = any || !in;
    }
    if (!any) return true;
    static thread_local std::vector<std::uint16_t> list;
    const std::size_t count = call.indices.empty() ? call.vertices.size() : call.indices.size();
    if (!triangle_indices(call.primitive, count, call.indices, call.vertices.size(), list)) return true;
    std::size_t kept = 0;
    for (std::size_t i = 0; i + 2u < list.size(); i += 3u) {
        if (outside[list[i]] || outside[list[i + 1u]] || outside[list[i + 2u]]) continue;
        for (std::size_t k = 0; k < 3u; ++k) list[kept++] = list[i + k];
    }
    list.resize(kept);
    call.indices.assign(list.begin(), list.end());
    call.primitive = PrimitiveType::Triangles;
    return kept != 0u;
}

} // namespace

void note_vram_copy(std::uint32_t destination, std::uint32_t source, std::uint32_t size) {
    std::vector<VramCopy> &copies = vram_copies();
    copies.erase(std::remove_if(copies.begin(), copies.end(),
                     [&](const VramCopy &copy) { return copy.destination == destination; }),
        copies.end());
    if (copies.size() >= 64u) copies.erase(copies.begin());
    copies.push_back({destination & 0x1FFFFFFFu, source & 0x1FFFFFFFu, size});
}

bool find_vram_copy(std::uint32_t address, std::uint32_t &source, std::uint32_t &destination) {
    address &= 0x1FFFFFFFu;
    const std::vector<VramCopy> &copies = vram_copies();
    for (auto it = copies.rbegin(); it != copies.rend(); ++it) {
        if (address >= it->destination && address - it->destination < it->size) {
            source = it->source;
            destination = it->destination;
            return true;
        }
    }
    return false;
}

// ALJIBAXC_TRACE_FB_TEXTURES also lists the commands the GE state ignores, with
// the first few values of each, so copies the renderer never sees (block
// transfers, for example) show up next to the textures that read their result.
void GeState::trace_unhandled(std::uint32_t command, std::uint32_t data) {
    static const bool trace = std::getenv("ALJIBAXC_TRACE_FB_TEXTURES") != nullptr;
    if (!trace) return;
    static std::map<std::uint32_t, std::uint32_t> seen;
    std::uint32_t &count = seen[command];
    if (count >= 4u) return;
    ++count;
    std::cout << "[fbtex] unhandled GE command 0x" << std::hex << command << " data=0x" << data << std::dec << "\n";
}

// AljibaXC: geometry reuse statistics (ALJIBAXC_GE_REUSE_STATS=1; see ge_state.hpp). A draw's
// key is everything its decoded vertices depend on: address, vertex type, count, the vertex
// bytes, and the bones (skinned) or morph weights (morphed) it is decoded with.
namespace {
bool reuse_stats_on() {
    static const bool on = std::getenv("ALJIBAXC_GE_REUSE_STATS") != nullptr;
    return on;
}
struct ReuseStats {
    std::unordered_map<std::uint64_t, std::uint32_t> seen;   // key -> the last frame it was drawn in
    std::uint32_t frame = 1;
    unsigned frames = 0;
    std::uint64_t draws = 0, hit_draws = 0, verts = 0, hit_verts = 0;
    std::uint64_t cpu_verts = 0, cpu_hit_verts = 0;          // decoded on the CPU (not the raw-vertex path)
    std::uint64_t skinned_verts = 0, skinned_hit_verts = 0;
    std::uint64_t same_frame_verts = 0;                      // repeats inside the same frame
};
ReuseStats &reuse_stats() {
    static ReuseStats s;
    return s;
}
std::uint64_t reuse_mix(std::uint64_t h, std::uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xBF58476D1CE4E5B9ull;
    return h ^ (h >> 31);
}
std::uint64_t reuse_hash(std::uint64_t h, const void *data, std::size_t n) {
    const auto *p = static_cast<const std::uint8_t *>(data);
    std::size_t i = 0;
    for (; i + 8u <= n; i += 8u) {
        std::uint64_t v;
        std::memcpy(&v, p + i, 8u);
        h = reuse_mix(h, v);
    }
    std::uint64_t tail = 0;
    std::memcpy(&tail, p + i, n - i);
    return reuse_mix(h, tail ^ n);
}
void note_geometry(const GuestMemory &memory, std::uint32_t address, std::uint32_t vertex_type, std::uint32_t stride,
                   std::uint32_t count, const float *bones, const std::array<float, 8> &morph, bool cpu_decoded) {
    if (count == 0u || stride == 0u) return;
    const std::uint8_t *bytes = memory.raw_pointer(address, static_cast<std::size_t>(stride) * count);
    if (bytes == nullptr) return;
    std::uint64_t key = reuse_mix(reuse_mix(reuse_mix(0x5EEDull, address), vertex_type), count);
    key = reuse_hash(key, bytes, static_cast<std::size_t>(stride) * count);
    const bool skinned = ((vertex_type >> 9u) & 3u) != 0u;
    if (skinned) key = reuse_hash(key, bones, sizeof(float) * 12u * (((vertex_type >> 14u) & 7u) + 1u));
    if (((vertex_type >> 18u) & 7u) != 0u) key = reuse_hash(key, morph.data(), sizeof(float) * morph.size());
    ReuseStats &s = reuse_stats();
    auto [it, fresh] = s.seen.try_emplace(key, s.frame);
    const bool hit = !fresh && s.frame - it->second <= 2u;
    if (!fresh && it->second == s.frame) s.same_frame_verts += count;
    it->second = s.frame;
    ++s.draws;
    s.verts += count;
    if (cpu_decoded) s.cpu_verts += count;
    if (skinned) s.skinned_verts += count;
    if (hit) {
        ++s.hit_draws;
        s.hit_verts += count;
        if (cpu_decoded) s.cpu_hit_verts += count;
        if (skinned) s.skinned_hit_verts += count;
    }
}
}  // namespace

void geometry_reuse_next_frame() {
    if (!reuse_stats_on()) return;
    ReuseStats &s = reuse_stats();
    if (s.frame == 1u) std::fputs("[reuse] counter on\n", stderr);
    ++s.frame;
    if (++s.frames < 120u) return;
    const double f = double(s.frames);
    auto pct = [](std::uint64_t a, std::uint64_t b) { return b ? 100.0 * double(a) / double(b) : 0.0; };
    std::fprintf(stderr,
                 "[reuse] %u frames: %.0f draws, %.0f vertices per frame | same geometry as in the last 2 frames: "
                 "%.1f%% of draws, %.1f%% of vertices | CPU-decoded %.0f vertices/frame, %.1f%% reusable | skinned %.0f "
                 "vertices/frame, %.1f%% reusable | repeats within a frame %.1f%% of vertices\n",
                 s.frames, double(s.draws) / f, double(s.verts) / f, pct(s.hit_draws, s.draws), pct(s.hit_verts, s.verts),
                 double(s.cpu_verts) / f, pct(s.cpu_hit_verts, s.cpu_verts), double(s.skinned_verts) / f,
                 pct(s.skinned_hit_verts, s.skinned_verts), pct(s.same_frame_verts, s.verts));
    const std::uint32_t now = s.frame;
    std::erase_if(s.seen, [now](const auto &entry) { return now - entry.second > 2u; });
    s.frames = 0;
    s.draws = s.hit_draws = s.verts = s.hit_verts = s.cpu_verts = s.cpu_hit_verts = 0;
    s.skinned_verts = s.skinned_hit_verts = s.same_frame_verts = 0;
}

void GeState::draw_primitive(const GuestMemory &memory, std::uint32_t data) {
    g_morph_weights = morph_weights_;   // AljibaXC: for decode_vertices
    const std::uint32_t count = data & 0xFFFFu;
    const auto primitive = static_cast<PrimitiveType>((data >> 16u) & 7u);
    if (count == 0u || vertex_address_ == 0u) return;

    const std::uint32_t index_type = (vertex_type_ >> 11u) & 3u;
    // One DrawCall is reused for every draw, so its vertex and index vectors
    // keep their capacity instead of being allocated and freed per draw.
    DrawCall &call = call_;
    call.vertices.clear();
    call.indices.clear();
    call.primitive = primitive;
    call.through = (vertex_type_ & (1u << 23u)) != 0u;
    // AljibaXC: the state fields of the DrawCall are refreshed only for the groups a command changed since
    // the last draw (refresh_call_state); the rest of call_ still holds them from then.
    static const bool copy_all = std::getenv("ALJIBAXC_GE_STATE_COPY_ALL") != nullptr;
    static const bool check_state = std::getenv("ALJIBAXC_CHECK_GE_STATE") != nullptr;
    if (copy_all) dirty_ = kDirtyAll;
    if (dirty_ != 0u) refresh_call_state(call);
    if (check_state) check_call_state(call);
    call.vertex_type = vertex_type_;
    call.vertex_address = vertex_address_;
    call.index_address = index_type != 0u ? index_address_ : 0u;
    call.primitive_count = count;
    call.command_address = command_pc_;
    call.call_return = call_stack_.empty() ? 0u : call_stack_.back();
    call.has_vertex_color = ((vertex_type_ >> 2u) & 7u) != 0u;

    // ALJIBAXC_TRACE_RENDER: from here to the decoded vertices is "decode".
    const bool split = perf::split_enabled();
    const std::uint64_t split_start = split ? perf::split_ticks() : 0u;
    std::uint32_t vertex_count = count;
    std::uint32_t first_vertex = 0u;
    if (index_type != 0u && index_address_ != 0u) {
        // A list that points its indices outside RAM is malformed; skip the draw
        // rather than faulting the whole runtime on it.
        if (!memory.contains(index_address_, count * (index_type == 1u ? 1u : index_type == 2u ? 2u : 4u))) return;
        const std::uint32_t index_size = index_type == 1u ? 1u : index_type == 2u ? 2u : 4u;
        // Resolve the index run once; a run that is not contiguous in host
        // memory falls back to checked loads.
        const std::uint8_t *raw = memory.raw_pointer(index_address_, static_cast<std::size_t>(count) * index_size);
        call.indices.resize(count);
        std::uint32_t lowest = 0xFFFFFFFFu;
        std::uint32_t highest = 0u;
        for (std::uint32_t i = 0; i < count; ++i) {
            std::uint32_t index = 0u;
            if (raw != nullptr) {
                if (index_type == 1u) {
                    index = raw[i];
                } else if (index_type == 2u) {
                    std::uint16_t value{};
                    std::memcpy(&value, raw + i * 2u, sizeof(value));
                    index = value;
                } else {
                    std::memcpy(&index, raw + i * 4u, sizeof(index));
                }
            } else if (index_type == 1u) {
                index = memory.load8(index_address_ + i);
            } else if (index_type == 2u) {
                index = memory.load16(index_address_ + i * 2u);
            } else {
                index = memory.load32(index_address_ + i * 4u);
            }
            lowest = std::min(lowest, index);
            highest = std::max(highest, index);
            call.indices[i] = static_cast<std::uint16_t>(index);
        }
        // Games draw a mesh as many indexed prims into one shared vertex
        // buffer. Decode only the vertices this prim references, not the
        // whole buffer from vertex 0, and rebase its indices onto them.
        if (count != 0u) {
            first_vertex = lowest;
            for (std::uint16_t &index : call.indices) index = static_cast<std::uint16_t>(index - lowest);
        }
        vertex_count = count != 0u ? highest - lowest + 1u : 0u;
    }

    const std::uint32_t probe = decode_vertices(memory, vertex_address_, vertex_type_, 0u, call.vertices);
    if (probe == 0u) return;
    // AljibaXC: the bones this draw is blended by (bone_hook_ may change a copy).
    const float *bones = bone_matrices_.data();
    if (bone_hook_ && ((vertex_type_ >> 9u) & 3u) != 0u) {
        bone_scratch_ = bone_matrices_;
        bone_hook_(vertex_address_, vertex_type_, bone_scratch_.data(), world_.data(), view_.data());
        bones = bone_scratch_.data();
    }
    const std::uint32_t first_address = vertex_address_ + first_vertex * probe;
    if (!memory.contains(first_address, static_cast<std::size_t>(probe) * vertex_count)) return;
    call.raw_vertices = nullptr;
    call.raw_count = 0u;
    call.raw_stride = 0u;
    call.bone_matrices = nullptr;
    std::uint32_t stride = 0u;
    const bool triangles = primitive == PrimitiveType::Triangles || primitive == PrimitiveType::TriangleStrip ||
        primitive == PrimitiveType::TriangleFan;
    const bool one_morph = ((vertex_type_ >> 18u) & 7u) == 0u;
    const bool positioned = ((vertex_type_ >> 7u) & 3u) != 0u;
    if (raw_vertices_ && !call.through && triangles && one_morph && positioned && vertex_count != 0u) {
        call.raw_vertices = memory.raw_pointer(first_address, static_cast<std::size_t>(probe) * vertex_count);
        if (call.raw_vertices != nullptr) {
            call.raw_count = vertex_count;
            call.raw_stride = probe;
            call.bone_matrices = bones;
            stride = probe;
        }
    }
    if (reuse_stats_on())
        note_geometry(memory, first_address, vertex_type_, probe, vertex_count, bones, morph_weights_,
                      call.raw_vertices == nullptr || raw_also_decoded_);
    if (call.raw_vertices == nullptr || raw_also_decoded_) {
        bool gathered = false;
        if (call.raw_vertices == nullptr && index_type != 0u && vertex_count > count * 2u && vertex_count <= 65536u &&
            !call.through && !full_skinning_span_ && one_morph && positioned && ((vertex_type_ >> 9u) & 3u) != 0u &&
            sparse_decode_enabled()) {
            decode_indices_.assign(call.indices.begin(), call.indices.end());
            std::sort(decode_indices_.begin(), decode_indices_.end());
            decode_indices_.erase(std::unique(decode_indices_.begin(), decode_indices_.end()), decode_indices_.end());
            gathered = decode_sparse_vertices(memory, first_address, vertex_type_, vertex_count, decode_indices_,
                call.vertices, bones);
            if (gathered) {
                for (auto &index : call.indices)
                    index = static_cast<std::uint16_t>(
                        std::lower_bound(decode_indices_.begin(), decode_indices_.end(), index) -
                        decode_indices_.begin());
                stride = probe;
            }
        }
        if (!gathered)
            stride = decode_vertices(
                memory, first_address, vertex_type_, vertex_count, call.vertices, bones);
    }
    if (split) perf::add_split(perf::Split::Decode, perf::split_ticks() - split_start);
    if (stride == 0u || (call.vertices.empty() && call.raw_vertices == nullptr)) return;
    // A prim leaves VADDR/IADDR alone but advances the pointer it consumed, so
    // a run of prims can share one setup. An indexed prim consumes indices, not
    // vertices: advancing the vertex pointer instead walked it off the mesh and
    // every prim after the first read its vertices from the wrong place.
    if (index_type != 0u && index_address_ != 0u)
        index_address_ += count * (index_type == 1u ? 1u : index_type == 2u ? 2u : 4u);
    else
        vertex_address_ += stride * count;

    // Which register values a lit draw is actually made with: one line per
    // distinct combination of vertex type, enables and material registers,
    // printed with every non-zero register lighting may read. Light positions
    // and colours are left out of the key because the game animates them.
    if (static const bool trace = std::getenv("ALJIBAXC_TRACE_LIGHTING") != nullptr;
        trace && lighting_enabled_ && !call.vertices.empty()) {
        static std::map<std::vector<std::uint32_t>, std::uint64_t> seen;
        std::vector<std::uint32_t> key{vertex_type_};
        for (std::uint32_t command = 0x18u; command <= 0x1Fu; ++command) key.push_back(registers_[command]);
        for (std::uint32_t command = 0x50u; command <= 0x5Eu; ++command) key.push_back(registers_[command]);
        if (++seen[key] == 1u && seen.size() <= 256u) {
            std::cout << "[lit-draw] vtype=0x" << std::hex << vertex_type_ << " verts=" << std::dec
                      << call.vertices.size() << " n0=(" << call.vertices[0].normal[0] << ","
                      << call.vertices[0].normal[1] << "," << call.vertices[0].normal[2] << ") c0=0x" << std::hex
                      << call.vertices[0].color << " regs";
            for (std::uint32_t command = 0x18u; command <= 0x1Fu; ++command)
                std::cout << " " << command << ":" << registers_[command];
            for (std::uint32_t command = 0x50u; command <= 0x9Au; ++command)
                if (registers_[command] != 0u) std::cout << " " << command << ":" << registers_[command];
            std::cout << std::dec << "\n";
        }
    }

    // AljibaXC: with depth clipping off (0x1C) the GE does not clip: a triangle
    // with a vertex behind the camera or far off screen is not drawn at all
    // (drop_triangles_outside). Vulkan clips it and draws the rest, which put a
    // wall tile beside the camera over most of the Minotaur cinematic's first
    // shot (report_005, and report_008 while the corner was still just in front).
    // ALJIBAXC_GE_BEHIND=1: clipped, as before.
    static const bool keep_behind = std::getenv("ALJIBAXC_GE_BEHIND") != nullptr;
    if (!keep_behind && !call.through && triangles && (registers_[0x1C] & 1u) == 0u && !call.vertices.empty() &&
        call.raw_vertices == nullptr && !drop_triangles_outside(call))
        return;

    ++draw_count_;
    vertex_count_ += call.raw_vertices != nullptr ? call.raw_count : call.vertices.size();
    if (draw_sink_) draw_sink_(call);
}

std::uint32_t GeState::execute(const GuestMemory &memory, std::uint32_t pc, std::uint32_t stall, bool &finished) {
    finished = false;
    if (world_[15] == 0.0f) {
        identity(world_);
        identity(view_);
        identity(projection_);
        identity(texture_matrix_);
        dirty_ = kDirtyAll;
    }

    for (std::uint32_t steps = 0; steps < 2'000'000u; ++steps) {
        if (stall != 0u && pc == stall) return pc;
        if (!memory.contains(pc, 4u)) return pc;
        const std::uint32_t word = memory.load32(pc);
        const std::uint32_t command = word >> 24u;
        const std::uint32_t data = word & 0x00FFFFFFu;
        // Where the camera came from: the display list the game built holds the
        // view matrix as commands, and that address is the one thing about the
        // camera the host can always point at.
        if (command == kViewMatrixNumber) view_matrix_source_ = pc;
        pc += 4u;

        switch (command) {
        case kJump:
            pc = relative_address(data) & 0x0FFFFFFCu;
            continue;
        case kOrigin:
            // ORIGIN makes later relative addresses count from this command.
            offset_address_ = pc - 4u;
            continue;
        case kConditionalJump:
            // The bounding-box test is not evaluated; taking the jump would skip
            // geometry, so fall through to the next command instead.
            continue;
        case kCall:
            call_stack_.push_back(pc);
            pc = relative_address(data) & 0x0FFFFFFCu;
            continue;
        case kReturn:
            if (!call_stack_.empty()) {
                pc = call_stack_.back();
                call_stack_.pop_back();
            }
            continue;
        case kEnd:
            finished = true;
            return pc;
        case kFinish:
            if (signal_sink_) signal_sink_(0x10000u | (data & 0xFFFFu), pc);
            continue;
        case kSignal:
            if (signal_sink_) signal_sink_(data & 0xFFFFu, pc);
            continue;
        case kPrimitive:
            command_pc_ = pc - 4u;
            draw_primitive(memory, data);
            continue;
        case kBezier:
        case kSpline:
            // Curved surfaces are not tessellated yet.
            ++unhandled_commands_;
            trace_unhandled(command, data);
            continue;
        default:
            handle_command(memory, command, data);
            continue;
        }
    }
    return pc;
}

// AljibaXC: see ge_state.hpp.
void GeState::load_registers(const GuestMemory &memory, const std::array<std::uint32_t, 256> &registers) {
    // Base (0x10) and offset (0x13) first: addresses such as VADDR/IADDR are
    // resolved against them when applied.
    handle_command(memory, 0x10u, registers[0x10u] & 0xFFFFFFu);
    handle_command(memory, 0x13u, registers[0x13u] & 0xFFFFFFu);
    for (std::uint32_t c = 0; c < 256u; ++c) {
        if (c == 0x10u || c == 0x13u || c == 0x14u) continue;
        // Matrix uploads (bone 0x2A/0x2B, world/view/projection/texgen 0x3A-0x41) are
        // sequences, not state; 0x42-0x47 are the viewport scale and offset.
        const bool acts = c == kPrimitive || c == kBezier || c == kSpline || (c >= 0x08u && c <= 0x0Fu) ||
                          c == 0x2Au || c == 0x2Bu || (c >= 0x3Au && c <= 0x41u) || c == 0xC4u || c == 0xEAu || c == 0x00u;
        if (acts) continue;
        handle_command(memory, c, registers[c] & 0xFFFFFFu);
    }
}

// AljibaXC: see ge_state.hpp.
void GeState::command(const GuestMemory &memory, std::uint32_t pc, std::uint32_t command, std::uint32_t data) {
    if (world_[15] == 0.0f) {
        identity(world_);
        identity(view_);
        identity(projection_);
        identity(texture_matrix_);
        dirty_ = kDirtyAll;
    }
    if (command == kViewMatrixNumber) view_matrix_source_ = pc;
    switch (command) {
    case kJump: case kConditionalJump: case kCall: case kReturn: case kEnd:
        return;                                   // already resolved by the caller
    case kOrigin:
        offset_address_ = pc;
        return;
    case kFinish:
        if (signal_sink_) signal_sink_(0x10000u | (data & 0xFFFFu), pc + 4u);
        return;
    case kSignal:
        if (signal_sink_) signal_sink_(data & 0xFFFFu, pc + 4u);
        return;
    case kPrimitive:
        command_pc_ = pc;
        draw_primitive(memory, data);
        return;
    case kBezier:
    case kSpline:
        ++unhandled_commands_;
        trace_unhandled(command, data);
        return;
    default:
        handle_command(memory, command, data);
        return;
    }
}

} // namespace aljibaxc::core::gpu
