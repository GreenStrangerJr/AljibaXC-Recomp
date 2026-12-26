// SPDX-License-Identifier: GPL-2.0-or-later
#include "graphics_test.hpp"

#ifdef __ANDROID__
#include "platform/android_touch.hpp"
#endif

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <string>

#ifndef ALJIBAXC_GRAPHICS_TEST_BUILD
#define ALJIBAXC_GRAPHICS_TEST_BUILD 0
#endif

namespace aljibaxc::core::gpu::graphics_test {
namespace {

using Clock = std::chrono::steady_clock;
constexpr auto kLength = std::chrono::seconds(8);
constexpr auto kLogAfter = std::chrono::seconds(4); // the frame a test logs: well after the switch

struct Test {
    const char *name;
    Changes changes;
};
constexpr std::array<Test, 8> kTests{{
    {"nothing changed", {}},
    {"no lighting", {.unlit = true}},
    {"no depth test", {.no_depth = true}},
    {"no depth test, no near/far clipping", {.no_depth = true, .flat_z = true}},
    {"no alpha test", {.no_alpha = true}},
    {"plain triangles without indices, no culling", {.expanded = true, .no_cull = true}},
    {"one bright colour: no lighting, texture, alpha test or blending",
        {.unlit = true, .no_alpha = true, .flat_color = true}},
    {"all of it", {.unlit = true, .no_depth = true, .flat_z = true, .no_alpha = true, .expanded = true, .no_cull = true,
                      .flat_color = true}},
}};

// The renderer's thread only: draws and presents both run there (the render worker is off by default).
std::uint32_t g_test = 0u; // from 1
Clock::time_point g_since{};
bool g_logged = false;
bool g_collecting = false;

struct Tally {
    std::uint32_t draws{}, refused{}, vertices{}, on_screen{}, behind{}, outside_depth{}, not_finite{};
};
Tally g_characters, g_others;
std::uint32_t g_listed = 0u;

bool is_character(const DrawCall &call) {
    return !call.through && !call.clear_mode && (call.lighting_enabled || ((call.vertex_type >> 9u) & 3u) != 0u);
}

void print(const char *what, const Tally &t) {
    std::cout << "[graphics-test]   " << what << ": " << t.draws << " draws, " << t.refused << " refused by the driver, "
              << t.vertices << " vertices: " << t.on_screen << " on screen, " << t.behind << " behind the camera, "
              << t.outside_depth << " outside the depth range, " << t.not_finite << " not finite\n";
}

} // namespace

bool enabled() {
    static const bool on = [] {
        if (ALJIBAXC_GRAPHICS_TEST_BUILD != 0) return true;
        const char *text = std::getenv("ALJIBAXC_GRAPHICS_TEST");
        return text != nullptr && text[0] == '1';
    }();
    return on;
}

std::uint32_t current() { return g_test; }

Changes changes_for(const DrawCall &call) {
    if (g_test == 0u || !is_character(call)) return {};
    return kTests[g_test - 1u].changes;
}

void note_draw(const DrawCall &call, const DrawNote &note) {
    if (!g_collecting || call.through || call.clear_mode) return;
    const bool character = is_character(call);
    Tally one;
    one.draws = 1u;
    one.refused = note.pipeline ? 0u : 1u;
    const std::array<float, 16> &m = *note.transform;
    std::array<float, 3> low{1e30f, 1e30f, 1e30f}, high{-1e30f, -1e30f, -1e30f};
    for (const Vertex &vertex : call.vertices) {
        ++one.vertices;
        std::array<float, 4> clip{};
        for (std::size_t row = 0; row < 4u; ++row)
            clip[row] = m[row] * vertex.position[0] + m[4u + row] * vertex.position[1] + m[8u + row] * vertex.position[2] +
                m[12u + row];
        if (!std::all_of(clip.begin(), clip.end(), [](float v) { return std::isfinite(v); })) {
            ++one.not_finite;
            continue;
        }
        if (clip[3] <= 0.0f) {
            ++one.behind;
            continue;
        }
        const std::array<float, 3> ndc{clip[0] / clip[3], clip[1] / clip[3], clip[2] / clip[3]};
        for (std::size_t i = 0; i < 3u; ++i) {
            low[i] = std::min(low[i], ndc[i]);
            high[i] = std::max(high[i], ndc[i]);
        }
        if (std::fabs(ndc[2]) > 1.0f) ++one.outside_depth;
        else if (std::fabs(ndc[0]) <= 1.0f && std::fabs(ndc[1]) <= 1.0f) ++one.on_screen;
    }
    Tally &sum = character ? g_characters : g_others;
    sum.draws += one.draws;
    sum.refused += one.refused;
    sum.vertices += one.vertices;
    sum.on_screen += one.on_screen;
    sum.behind += one.behind;
    sum.outside_depth += one.outside_depth;
    sum.not_finite += one.not_finite;
    if (!character || g_listed >= 12u) return;
    ++g_listed;
    std::cout << "[graphics-test]   draw: type 0x" << std::hex << call.vertex_type << " target 0x" << call.target.color_address
              << " material 0x" << call.material_color << std::dec << ", " << one.vertices << " vertices (" << one.on_screen
              << " on screen), x " << low[0] << ".." << high[0] << " y " << low[1] << ".." << high[1] << " z " << low[2] << ".."
              << high[2] << "; lit " << note.lit << ", light 0..3 " << call.lighting.lights[0].enabled
              << call.lighting.lights[1].enabled << call.lighting.lights[2].enabled << call.lighting.lights[3].enabled
              << ", depth test " << note.depth_test << " function " << call.depth.function << " range " << call.depth.range_near
              << ".." << call.depth.range_far << ", cull " << note.cull << ", alpha test " << note.alpha_test << " function "
              << call.alpha_test.function << " reference " << call.alpha_test.reference << ", blend " << note.blend
              << ", texture " << call.texture.enabled << (note.pipeline ? "" : ", REFUSED") << "\n";
}

void frame() {
    if (!enabled()) return;
    const Clock::time_point now = Clock::now();
    if (g_collecting) {
        g_collecting = false;
        print("characters", g_characters);
        print("other 3D", g_others);
        std::cout << std::flush;
    }
    if (g_test == 0u || now - g_since >= kLength) {
        g_test = g_test % static_cast<std::uint32_t>(kTests.size()) + 1u;
        g_since = now;
        g_logged = false;
        std::cout << "[graphics-test] TEST " << g_test << " OF " << kTests.size() << ": " << kTests[g_test - 1u].name << "\n"
                  << std::flush;
#ifdef __ANDROID__
        android::set_test_label("TEST " + std::to_string(g_test) + " OF " + std::to_string(kTests.size()));
#endif
    } else if (!g_logged && now - g_since >= kLogAfter) {
        g_logged = true;
        g_collecting = true; // the draws up to the next present
        g_characters = g_others = {};
        g_listed = 0u;
    }
}

} // namespace aljibaxc::core::gpu::graphics_test
