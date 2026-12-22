// SPDX-License-Identifier: GPL-2.0-or-later
// Debug mode, part 1: the game's objects and where they are on screen.
//
// The game keeps its objects as tasks (task_manager_update, 0x4A23C): a list from
// g_task_manager (+0x00 the first task), each task +0x00 its virtual table (+0x14
// its update function), +0x04 the next task, +0x20 a name of up to 16 characters
// (task_add copies it there: "TaskPlayer00", "TaskBoss", "TaskDemoStage", ...).
// Characters and props are actors (the ones func_00039360 updates, gathered by
// fps60.cpp), inside their task (TaskPlayer00 + 0x30; Death's in TaskBossPart):
// +0x40 the model, +0x60.. rotation rows, +0x90 position. A model's nodes (+0x18
// list, +0x2C count) hold model-space matrices at +0xF0 (translation row +0x120);
// in cutscenes the motions carry the world position there (+0x90 stays 0), so an
// object's place is the middle of its nodes, then the actor's own transform.
// Found with the Claude-side test harness (kept outside the repository).
//
// Where an object is on screen: its root node in world space, through the camera
// the real frame draws with (the first view and projection matrices, viewport and
// offset before the list's first 3D draw).
#include "debug_objects.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include "input_replay.hpp"
#include <algorithm>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kBase = 0x08804000;
constexpr BootAddr kTaskManager = kBase + 0x2EE950;

std::mutex g_mutex;
std::vector<DebugObject> g_objects;
std::vector<DebugBox> g_boxes;
std::vector<DebugDraw> g_draws;
std::atomic<bool> g_overlay{false};

std::FILE *out_file() {
    static std::FILE *f = [] { const char *e = std::getenv("ALJIBAXC_DEBUG_OBJECTS"); return e && *e ? std::fopen(e, "w") : nullptr; }();
    return f;
}

float f24(std::uint32_t d) { return std::bit_cast<float>(d << 8); }

// The camera of a display list: the view and projection matrices, viewport and
// screen offset in force at its first 3D (not through-mode) draw.
struct Camera {
    float view[12] = {}, proj[16] = {};
    // Viewport and offset: the usual full-screen values unless the list sets them
    // (the game sets them in its first list of a frame, not in every one).
    float vp_scale[2] = {240.0f, -136.0f}, vp_pos[2] = {2048.0f, 2048.0f}, offset[2] = {2048.0f - 240.0f, 2048.0f - 136.0f};
    bool have_view = false, have_proj = false;
};

bool list_camera(psprecomp::GuestMemory &m, std::uint32_t start, Camera &cam) {
    std::uint32_t pc = start, base = 0, offset = 0, stack[16];
    int depth = 0, vi = -1, pi = -1;
    float view[12] = {}, proj[16] = {};
    bool vfull = false, pfull = false;
    std::uint32_t vtype = 0;
    auto target = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFCu) | 0x08000000u; };
    for (unsigned steps = 0; steps < 2000000u; steps++) {
        if (!m.contains(pc, 4)) return false;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = target(d); break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = target(d); } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return false; break;
        case 0x0C: return false;
        case 0x12: vtype = d; break;
        case 0x3C: vi = int(d & 0xF); break;
        case 0x3D: if (vi >= 0 && vi < 12) { view[vi++] = f24(d); if (vi == 12) vfull = true; } break;
        case 0x3E: pi = int(d & 0xF); break;
        case 0x3F: if (pi >= 0 && pi < 16) { proj[pi++] = f24(d); if (pi == 16) pfull = true; } break;
        case 0x42: cam.vp_scale[0] = f24(d); break;
        case 0x43: cam.vp_scale[1] = f24(d); break;
        case 0x45: cam.vp_pos[0] = f24(d); break;
        case 0x46: cam.vp_pos[1] = f24(d); break;
        case 0x4C: cam.offset[0] = float(d & 0xFFFFu) / 16.0f; break;
        case 0x4D: cam.offset[1] = float(d & 0xFFFFu) / 16.0f; break;
        case 0x04:                                                // PRIM: the first 3D one
            if (!(vtype & 0x800000u) && vfull && pfull) {
                std::memcpy(cam.view, view, sizeof view); std::memcpy(cam.proj, proj, sizeof proj);
                cam.have_view = cam.have_proj = true;
                return true;
            }
            break;
        default: break;
        }
        pc = next;
    }
    return false;
}

bool project(const Camera &c, const float p[3], float out[2]) {
    // Row vectors (the GE's order): view 4x3, projection 4x4.
    float v[3];
    for (int j = 0; j < 3; j++) v[j] = p[0] * c.view[j] + p[1] * c.view[3 + j] + p[2] * c.view[6 + j] + c.view[9 + j];
    float clip[4];
    for (int j = 0; j < 4; j++) clip[j] = v[0] * c.proj[j] + v[1] * c.proj[4 + j] + v[2] * c.proj[8 + j] + c.proj[12 + j];
    if (!(clip[3] > 1e-4f)) return false;
    out[0] = c.vp_scale[0] * clip[0] / clip[3] + c.vp_pos[0] - c.offset[0];
    out[1] = c.vp_scale[1] * clip[1] / clip[3] + c.vp_pos[1] - c.offset[1];
    return std::isfinite(out[0]) && std::isfinite(out[1]);
}

float load_f(psprecomp::GuestMemory &m, std::uint32_t a) { return std::bit_cast<float>(m.load32(a)); }

// The GE's vertex layout (vtype): each part's offset and the vertex size.
struct VertexLayout { int pos_fmt = 0, pos_off = 0, size = 0; bool through = false, weights = false; int index_fmt = 0, w_fmt = 0, w_count = 0; bool tc = false; };
VertexLayout layout_of(std::uint32_t vt) {
    static const int tc_size[4] = {0, 1, 2, 4}, col_size[8] = {0, 0, 0, 0, 2, 2, 2, 4}, nrm_size[4] = {0, 1, 2, 4};
    static const int pos_size[4] = {0, 1, 2, 4}, w_size[4] = {0, 1, 2, 4};
    const int tc = int(vt & 3), col = int((vt >> 2) & 7), nrm = int((vt >> 5) & 3), pos = int((vt >> 7) & 3);
    const int wt = int((vt >> 9) & 3), wc = int((vt >> 14) & 7) + 1;
    VertexLayout l;
    int off = 0, align = 1;
    auto add = [&](int bytes, int count) {
        if (!bytes) return;
        off = (off + bytes - 1) / bytes * bytes;
        align = std::max(align, bytes);
        off += bytes * count;
    };
    if (wt) { add(w_size[wt], wc); l.weights = true; l.w_fmt = wt; l.w_count = wc; }
    l.tc = tc != 0;
    add(tc_size[tc], 2);
    if (col) add(col_size[col], 1);
    add(nrm_size[nrm], 3);
    if (pos_size[pos]) { off = (off + pos_size[pos] - 1) / pos_size[pos] * pos_size[pos]; l.pos_off = off; add(pos_size[pos], 3); }
    l.size = (off + align - 1) / align * align;
    l.pos_fmt = pos;
    l.through = (vt & 0x800000u) != 0;
    l.index_fmt = int((vt >> 11) & 3);
    return l;
}
bool read_pos(psprecomp::GuestMemory &m, std::uint32_t a, const VertexLayout &l, float p[3]) {
    const std::uint32_t at = a + std::uint32_t(l.pos_off);
    if (!m.contains(at, 12)) return false;
    for (int j = 0; j < 3; j++) {
        switch (l.pos_fmt) {
        case 1: { const float v = float(std::int8_t(m.load8(at + std::uint32_t(j)))); p[j] = l.through ? v : v / 128.0f; break; }
        case 2: { const float v = float(std::int16_t(m.load16(at + std::uint32_t(j) * 2))); p[j] = l.through ? v : v / 32768.0f; break; }
        case 3: p[j] = load_f(m, at + std::uint32_t(j) * 4); break;
        default: return false;
        }
    }
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

// Every draw of a display list, grouped (DebugDraw). `cam` gives 3D draws their place.
std::vector<DebugDraw> list_draws(psprecomp::GuestMemory &m, std::uint32_t start, const Camera &cam_in) {
    std::vector<DebugDraw> out;
    std::uint32_t pc = start, base = 0, offset = 0, stack[16], vaddr = 0, iaddr = 0, vtype = 0, tex = 0, tex_hi = 0;
    int depth = 0, wi = -1, worlds = -1, vi = -1, pi = -1;
    float world[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, view[12] = {}, proj[16] = {}, bones[8][12] = {};
    int bi = -1;
    Camera cam = cam_in;
    std::memcpy(view, cam.view, sizeof view); std::memcpy(proj, cam.proj, sizeof proj);
    auto addr = [&](std::uint32_t d) { return (((base | d) + offset) & 0x0FFFFFFFu) | 0x08000000u; };
    int last_world_group = -2; std::uint32_t last_tex = ~0u; bool last_2d = false;
    int id2 = 0, id3 = 0;
    for (unsigned steps = 0; steps < 2000000u && out.size() < 2000u; steps++) {
        if (!m.contains(pc, 4)) break;
        const std::uint32_t w = m.load32(pc), cmd = w >> 24, d = w & 0xFFFFFFu;
        std::uint32_t next = pc + 4;
        switch (cmd) {
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = pc & 0x0FFFFFFFu; break;
        case 0x08: next = addr(d) & ~3u; break;
        case 0x0A: if (depth < 16) { stack[depth++] = pc + 4; next = addr(d) & ~3u; } break;
        case 0x0B: if (depth > 0) next = stack[--depth]; else return out; break;
        case 0x0C: return out;
        case 0x01: vaddr = addr(d); break;
        case 0x02: iaddr = addr(d); break;
        case 0x12: vtype = d; break;
        case 0x2A: bi = int(d & 0x7F); break;
        case 0x2B: if (bi >= 0 && bi < 96) { bones[bi / 12][bi % 12] = f24(d); ++bi; } break;
        case 0xA0: tex = d; break;
        case 0xA8: tex_hi = (d >> 16) & 0xFu; break;
        case 0x3A: wi = int(d & 0xF); break;
        case 0x3B: if (wi >= 0 && wi < 12) { world[wi++] = f24(d); if (wi == 12) ++worlds; } break;
        case 0x3C: vi = int(d & 0xF); break;
        case 0x3D: if (vi >= 0 && vi < 12) view[vi++] = f24(d); break;
        case 0x3E: pi = int(d & 0xF); break;
        case 0x3F: if (pi >= 0 && pi < 16) proj[pi++] = f24(d); break;
        case 0x04: {
            const unsigned count = d & 0xFFFFu;
            const VertexLayout l = layout_of(vtype);
            if (!count || l.size <= 0) break;
            // (texture mapping may have been switched on by an earlier list: a vertex
            // with texture coordinates is taken as textured)
            const std::uint32_t texture = l.tc ? (0x08000000u | (tex_hi << 24) | tex) : 0u;
            // A new group unless the same texture (and world matrix) as the last draw.
            const bool two_d = l.through;
            if (out.empty() || texture != last_tex || two_d != last_2d || (!two_d && worlds != last_world_group)) {
                DebugDraw g;
                g.two_d = two_d; g.texture = texture; g.world = two_d ? -1 : worlds;
                g.id = two_d ? id2++ : id3++;
                g.x0 = 1e9f; g.y0 = 1e9f; g.x1 = -1e9f; g.y1 = -1e9f;
                out.push_back(g);
                last_tex = texture; last_2d = two_d; last_world_group = worlds;
            }
            DebugDraw &g = out.back();
            ++g.prims; g.vertices += count;
            static std::FILE *pf = [] { const char *e = std::getenv("ALJIBAXC_DEBUG_PRIMS"); return e ? std::fopen(e, "w") : nullptr; }();
            if (pf) {
                float p0[3] = {}; std::uint32_t i0 = 0;
                if (l.index_fmt == 1) i0 = m.load8(iaddr); else if (l.index_fmt == 2) i0 = m.load16(iaddr);
                const bool okp = read_pos(m, vaddr + i0 * std::uint32_t(l.size), l, p0);
                std::fprintf(pf, "v%u pc %08X prim %u n %u vt %06X size %d posoff %d tme %d tex %08X worlds %d pos %d %.3f %.3f %.3f w %.2f %.2f %.2f\n", kernel().vcount(), pc, (d >> 16) & 7u, count, vtype, l.size, l.pos_off, l.tc ? 1 : 0, tex,
                             worlds, okp ? 1 : 0, double(p0[0]), double(p0[1]), double(p0[2]), double(world[9]), double(world[10]), double(world[11]));
            }
            std::memcpy(cam.view, view, sizeof view); std::memcpy(cam.proj, proj, sizeof proj);
            const unsigned step = std::max(1u, count / 64u);     // up to 64 vertices a draw
            for (unsigned k = 0; k < count; k += step) {
                std::uint32_t index = k;
                if (l.index_fmt == 1) index = m.load8(iaddr + k);
                else if (l.index_fmt == 2) index = m.load16(iaddr + k * 2);
                else if (l.index_fmt == 3) index = m.load32(iaddr + k * 4);
                float p[3], s[2];
                if (!read_pos(m, vaddr + index * std::uint32_t(l.size), l, p)) continue;
                if (two_d) { s[0] = p[0]; s[1] = p[1]; }
                else {

                    if (l.weights) {                           // skinned: the bones' blend
                        const std::uint32_t va = vaddr + index * std::uint32_t(l.size);
                        float q[3] = {0, 0, 0};
                        for (int b = 0; b < l.w_count && b < 8; b++) {
                            float wgt = 0;
                            if (l.w_fmt == 1) wgt = float(m.load8(va + std::uint32_t(b))) / 128.0f;
                            else if (l.w_fmt == 2) wgt = float(m.load16(va + std::uint32_t(b) * 2)) / 32768.0f;
                            else wgt = load_f(m, va + std::uint32_t(b) * 4);
                            for (int j = 0; j < 3; j++) q[j] += wgt * (p[0] * bones[b][j] + p[1] * bones[b][3 + j] + p[2] * bones[b][6 + j] + bones[b][9 + j]);
                        }
                        std::memcpy(p, q, sizeof q);
                    }
                    float wp[3];
                    for (int j = 0; j < 3; j++)
                        wp[j] = p[0] * world[j] + p[1] * world[3 + j] + p[2] * world[6 + j] + world[9 + j];
                    if (!project(cam, wp, s)) continue;
                }
                g.x0 = std::min(g.x0, s[0]); g.y0 = std::min(g.y0, s[1]);
                g.x1 = std::max(g.x1, s[0]); g.y1 = std::max(g.y1, s[1]);
            }
            // The pointers move on past what was drawn.
            if (l.index_fmt) iaddr += count * std::uint32_t(l.index_fmt == 1 ? 1 : l.index_fmt == 2 ? 2 : 4);
            else vaddr += count * std::uint32_t(l.size);
            break;
        }
        default: break;
        }
        pc = next;
    }
    return out;
}

// ---- Draw capture (ALJIBAXC_DRAWCAP, 2026-12-08) ----
// Every picture the GE draws, as drawn: the list walker hands over each command
// with its final data (bone, world and view words after the 60 fps passes), so
// the capture mirrors the GE's state (addresses, vertex type, texture, matrices,
// viewport) across lists. A picture is the run of primitives drawn at one vblank
// by real lists or by the extra frame's list (E). Per draw group (as DebugDraw:
// consecutive primitives with the same texture and, in 3D, the same world matrix):
//   D <pic> S|M<id> tex <tex> world <n> prims <p> verts <v> rect x0 y0 x1 y1
//     c cx cy wc wx wy wz
// c: the mean of the sampled vertices on screen (unclipped); wc (3D): their mean
// in world space (to find the actor that drew them). A picture starts with
// "P <pic> v<vblank> R|E <groups> r<pad reads so far>".
std::FILE *cap_file() {
    static std::FILE *f = [] { const char *e = std::getenv("ALJIBAXC_DRAWCAP"); return e && *e ? std::fopen(e, "w") : nullptr; }();
    return f;
}
// Optional hex texture address. Record submitted transforms for its skinned
// primitives without changing the D rows consumed by the comparison harness.
std::uint32_t cap_transform_texture() {
    static const std::uint32_t texture = [] {
        const char *e = std::getenv("ALJIBAXC_DRAWCAP_TRANSFORMS");
        if (!e || !*e) return 0u;
        char *end = nullptr;
        const unsigned long value = std::strtoul(e, &end, 16);
        return *end == '\0' && value <= 0x0FFFFFFFul ? static_cast<std::uint32_t>(value) : 0u;
    }();
    return texture;
}
struct CapGroup { DebugDraw d; double s[2] = {0, 0}; unsigned sn = 0; double w[3] = {0, 0, 0}; unsigned wn = 0; std::vector<float> pts; };
// Vertices per draw written out (the same ones in every frame); ALJIBAXC_DRAWCAP_SAMPLES=n: more, for
// a model whose first pieces do not speak for the rest.
const unsigned kCapSamples = [] { const char *e = std::getenv("ALJIBAXC_DRAWCAP_SAMPLES"); return e ? std::clamp(unsigned(std::atoi(e)), 1u, 4096u) : 16u; }();
// A vertex counts as on screen when it lands within a screen's width or height of
// the screen (vertices near the camera's plane would otherwise dominate).
bool cap_visible(const float s[2]) { return s[0] > -480.0f && s[0] < 960.0f && s[1] > -272.0f && s[1] < 544.0f; }
bool cap_in_range(unsigned v) {
    static const std::pair<unsigned, unsigned> r = [] {
        const char *e = std::getenv("ALJIBAXC_DRAWCAP_RANGE");     // first:last vblank
        unsigned a = 0, b = ~0u;
        if (e) std::sscanf(e, "%u:%u", &a, &b);
        return std::make_pair(a, b);
    }();
    return v >= r.first && v <= r.second;
}
struct CapState {
    std::uint32_t base = 0, offset = 0, vaddr = 0, iaddr = 0, vtype = 0, tex = 0, tex_hi = 0;
    int wi = -1, vi = -1, pi = -1, bi = -1, worlds = -1;
    float world[12] = {1, 0, 0, 0, 1, 0, 0, 0, 1, 0, 0, 0}, bones[8][12] = {};
    std::uint32_t bone_pc[8]{};
    Camera cam;
    // the open picture
    bool open = false, extra = false;
    unsigned v = 0, pic = 0;
    int id2 = 0, id3 = 0, last_world = -2;
    std::uint32_t last_tex = ~0u; bool last_2d = false;
    std::vector<CapGroup> groups;
};
CapState g_cap;
void cap_close() {
    CapState &c = g_cap;
    if (!c.open) return;
    c.open = false;
    std::FILE *f = cap_file();
    std::fprintf(f, "P %u v%u %c %zu r%llu\n", c.pic, c.v, c.extra ? 'E' : 'R', c.groups.size(),   // r: pad reads so far (replays: marks)
                 static_cast<unsigned long long>(input_replay_reads()));
    for (const CapGroup &g : c.groups) {
        const DebugDraw &d = g.d;
        if (g.sn == 0) continue;                                   // nothing placed
        std::fprintf(f, "D %u %c%d tex %08X world %d prims %u verts %u rect %.1f %.1f %.1f %.1f c %.2f %.2f", c.pic, d.two_d ? 'S' : 'M', d.id, d.texture,
                     d.world, d.prims, d.vertices, double(d.x0), double(d.y0), double(d.x1), double(d.y1), g.s[0] / g.sn, g.s[1] / g.sn);
        if (g.wn) std::fprintf(f, " wc %.2f %.2f %.2f", g.w[0] / g.wn, g.w[1] / g.wn, g.w[2] / g.wn);
        std::fputs(" s", f);                                       // the sampled vertices on screen (- : not)
        for (std::size_t k = 0; k + 1 < g.pts.size(); k += 2)
            if (std::isfinite(g.pts[k])) std::fprintf(f, " %.2f,%.2f", g.pts[k], g.pts[k + 1]);
            else std::fputs(" -", f);
        std::fputc('\n', f);
    }
    c.groups.clear();
}
void cap_prim(psprecomp::GuestMemory &m, std::uint32_t data, bool extra) {
    CapState &c = g_cap;
    const unsigned now = kernel().vcount();
    if (c.open && (extra != c.extra || now != c.v)) cap_close();
    if (!cap_in_range(now)) {                                       // outside ALJIBAXC_DRAWCAP_RANGE: only follow the pointers
        const VertexLayout l = layout_of(c.vtype);
        const unsigned count = data & 0xFFFFu;
        if (l.index_fmt) c.iaddr += count * std::uint32_t(l.index_fmt == 1 ? 1 : l.index_fmt == 2 ? 2 : 4);
        else if (l.size > 0) c.vaddr += count * std::uint32_t(l.size);
        return;
    }
    if (!c.open) {
        c.open = true; c.extra = extra; c.v = now; ++c.pic;
        c.id2 = c.id3 = 0; c.last_tex = ~0u; c.last_world = -2;
    }
    const unsigned count = data & 0xFFFFu;
    const VertexLayout l = layout_of(c.vtype);
    if (!count || l.size <= 0) return;
    const std::uint32_t texture = l.tc ? (0x08000000u | (c.tex_hi << 24) | c.tex) : 0u;
    const bool two_d = l.through;
    if (c.groups.empty() || texture != c.last_tex || two_d != c.last_2d || (!two_d && c.worlds != c.last_world)) {
        CapGroup g;
        g.d.two_d = two_d; g.d.texture = texture; g.d.world = two_d ? -1 : c.worlds;
        g.d.id = two_d ? c.id2++ : c.id3++;
        g.d.x0 = 1e9f; g.d.y0 = 1e9f; g.d.x1 = -1e9f; g.d.y1 = -1e9f;
        c.groups.push_back(g);
        c.last_tex = texture; c.last_2d = two_d; c.last_world = c.worlds;
    }
    CapGroup &g = c.groups.back();
    ++g.d.prims; g.d.vertices += count;
    if (!two_d && l.weights && texture == cap_transform_texture() && texture != 0u) {
        std::FILE *f = cap_file();
        std::fprintf(f, "X v%u %c M%d tex %08X prim %u verts %u vaddr %08X\n",
                     now, extra ? 'E' : 'R', g.d.id, texture, g.d.prims, count, c.vaddr);
        const auto matrix = [f](char kind, int index, const float *values) {
            std::fprintf(f, "X %c %d", kind, index);
            for (int i = 0; i < 12; ++i) std::fprintf(f, " %08X", std::bit_cast<std::uint32_t>(values[i]));
            std::fputc('\n', f);
        };
        matrix('W', c.worlds, c.world);
        matrix('V', 0, c.cam.view);
        for (int b = 0; b < l.w_count && b < 8; ++b) matrix('B', b, c.bones[b]);
        std::fprintf(f, "X U");
        for (int b = 0; b < l.w_count && b < 8; ++b) std::fprintf(f, " %08X", c.bone_pc[b]);
        std::fputc('\n', f);
    }
    // The draw group's samples, the same vertices every frame while the draw is the
    // same: up to kCapSamples spread over its first primitive, then the middle
    // vertex of each further primitive (up to 2 * kCapSamples in all).
    const unsigned step = std::max(1u, count / 64u);
    std::vector<unsigned> ks;
    for (unsigned k = 0; k < count; k += step) ks.push_back(k);
    std::vector<std::pair<unsigned, std::size_t>> wanted;           // vertex, its place in pts
    if (g.d.prims == 1u) {
        const unsigned n = std::min(kCapSamples, count);
        for (unsigned i = 0; i < n; i++) wanted.push_back({unsigned(std::uint64_t(i) * count / n), g.pts.size() + 2 * i});
        g.pts.resize(g.pts.size() + 2 * n, std::numeric_limits<float>::quiet_NaN());
    } else if (g.pts.size() < 4 * kCapSamples) {
        wanted.push_back({count / 2, g.pts.size()});
        g.pts.resize(g.pts.size() + 2, std::numeric_limits<float>::quiet_NaN());
    }
    for (const auto &w : wanted) ks.push_back(w.first);
    std::sort(ks.begin(), ks.end());
    ks.erase(std::unique(ks.begin(), ks.end()), ks.end());
    for (const unsigned k : ks) {
        std::uint32_t index = k;
        if (l.index_fmt == 1) index = m.load8(c.iaddr + k);
        else if (l.index_fmt == 2) index = m.load16(c.iaddr + k * 2);
        else if (l.index_fmt == 3) index = m.load32(c.iaddr + k * 4);
        float p[3], s[2];
        if (!read_pos(m, c.vaddr + index * std::uint32_t(l.size), l, p)) continue;
        if (two_d) { s[0] = p[0]; s[1] = p[1]; }
        else {
            if (l.weights) {
                const std::uint32_t va = c.vaddr + index * std::uint32_t(l.size);
                float q[3] = {0, 0, 0};
                for (int b = 0; b < l.w_count && b < 8; b++) {
                    float wgt = 0;
                    if (l.w_fmt == 1) wgt = float(m.load8(va + std::uint32_t(b))) / 128.0f;
                    else if (l.w_fmt == 2) wgt = float(m.load16(va + std::uint32_t(b) * 2)) / 32768.0f;
                    else wgt = load_f(m, va + std::uint32_t(b) * 4);
                    for (int j = 0; j < 3; j++) q[j] += wgt * (p[0] * c.bones[b][j] + p[1] * c.bones[b][3 + j] + p[2] * c.bones[b][6 + j] + c.bones[b][9 + j]);
                }
                std::memcpy(p, q, sizeof q);
            }
            float wp[3];
            for (int j = 0; j < 3; j++) wp[j] = p[0] * c.world[j] + p[1] * c.world[3 + j] + p[2] * c.world[6 + j] + c.world[9 + j];
            if (!std::isfinite(wp[0]) || !std::isfinite(wp[1]) || !std::isfinite(wp[2])) continue;
            for (int j = 0; j < 3; j++) g.w[j] += wp[j];
            ++g.wn;
            if (!project(c.cam, wp, s)) continue;
        }
        if (!cap_visible(s)) continue;
        for (const auto &w : wanted)
            if (w.first == k) { g.pts[w.second] = s[0]; g.pts[w.second + 1] = s[1]; }
        g.s[0] += s[0]; g.s[1] += s[1]; ++g.sn;
        g.d.x0 = std::min(g.d.x0, s[0]); g.d.y0 = std::min(g.d.y0, s[1]);
        g.d.x1 = std::max(g.d.x1, s[0]); g.d.y1 = std::max(g.d.y1, s[1]);
    }
    if (l.index_fmt) c.iaddr += count * std::uint32_t(l.index_fmt == 1 ? 1 : l.index_fmt == 2 ? 2 : 4);
    else c.vaddr += count * std::uint32_t(l.size);
}

}  // namespace

std::uint32_t ge_prim_advance(std::uint32_t vtype, unsigned count, bool *indexed) {
    const VertexLayout l = layout_of(vtype);
    *indexed = l.index_fmt != 0;
    return l.index_fmt ? count * std::uint32_t(l.index_fmt == 1 ? 1 : l.index_fmt == 2 ? 2 : 4) : count * std::uint32_t(l.size);
}

bool ge_mesh_centre(psprecomp::GuestMemory &m, std::uint32_t vaddr, std::uint32_t vtype, std::uint32_t iaddr, unsigned count, float c[3]) {
    const VertexLayout l = layout_of(vtype);
    if (l.through || l.weights || l.pos_fmt == 0 || l.size == 0 || count == 0) return false;
    const unsigned n = std::min(count, 16u);
    double s[3] = {0, 0, 0};
    unsigned got = 0;
    for (unsigned i = 0; i < n; ++i) {
        const unsigned k = unsigned(std::uint64_t(i) * count / n);
        std::uint32_t index = k;
        if (l.index_fmt == 1) index = m.contains(iaddr + k, 1) ? m.load8(iaddr + k) : 0u;
        else if (l.index_fmt == 2) index = m.contains(iaddr + k * 2, 2) ? m.load16(iaddr + k * 2) : 0u;
        else if (l.index_fmt == 3) index = m.contains(iaddr + k * 4, 4) ? m.load32(iaddr + k * 4) : 0u;
        float p[3];
        if (!read_pos(m, vaddr + index * std::uint32_t(l.size), l, p)) continue;
        for (int j = 0; j < 3; ++j) s[j] += p[j];
        ++got;
    }
    if (!got) return false;
    for (int j = 0; j < 3; ++j) c[j] = float(s[j] / got);
    return std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]);
}

bool ge_mesh_bone_centres(psprecomp::GuestMemory &m, std::uint32_t vaddr, std::uint32_t vtype, std::uint32_t iaddr, unsigned count, BoneCentres &out) {
    const VertexLayout l = layout_of(vtype);
    if (l.through || !l.weights || l.pos_fmt == 0 || l.size == 0 || count == 0) return false;
    const unsigned n = std::min(count, 512u);
    double s[8][3] = {}, total[8] = {};
    for (unsigned i = 0; i < n; ++i) {
        const unsigned k = unsigned(std::uint64_t(i) * count / n);
        std::uint32_t index = k;
        if (l.index_fmt == 1) index = m.contains(iaddr + k, 1) ? m.load8(iaddr + k) : 0u;
        else if (l.index_fmt == 2) index = m.contains(iaddr + k * 2, 2) ? m.load16(iaddr + k * 2) : 0u;
        else if (l.index_fmt == 3) index = m.contains(iaddr + k * 4, 4) ? m.load32(iaddr + k * 4) : 0u;
        const std::uint32_t at = vaddr + index * std::uint32_t(l.size);   // the weights lead the vertex
        float p[3];
        if (!read_pos(m, at, l, p)) continue;
        for (int b = 0; b < l.w_count && b < 8; ++b) {
            float w = 0;
            if (l.w_fmt == 1) w = m.contains(at + b, 1) ? m.load8(at + b) / 128.0f : 0.0f;
            else if (l.w_fmt == 2) w = m.contains(at + b * 2, 2) ? m.load16(at + b * 2) / 32768.0f : 0.0f;
            else w = m.contains(at + b * 4, 4) ? load_f(m, at + b * 4) : 0.0f;
            if (!(w > 0.0f && w < 4.0f)) continue;
            for (int j = 0; j < 3; ++j) s[b][j] += double(w) * p[j];
            total[b] += w;
        }
    }
    bool any = false;
    for (int b = 0; b < 8; ++b) {
        if (total[b] <= 0.0) continue;
        const double had = out.weight[b];
        for (int j = 0; j < 3; ++j) out.c[b][j] = float((out.c[b][j] * had + s[b][j]) / (had + total[b]));
        out.weight[b] = float(had + total[b]);
        out.mask |= 1u << b;
        any = true;
    }
    return any;
}

bool debug_objects_enabled() { return out_file() != nullptr || g_overlay.load() || drawcap_on(); }
void debug_objects_set_overlay(bool on) { g_overlay = on; }

void debug_objects_capture(psprecomp::Runtime &rt, std::uint32_t real_list, const std::vector<std::uint32_t> &actors) {
    if (!debug_objects_enabled()) return;
    auto &m = rt.memory();
    Camera cam;
    const bool have_cam = list_camera(m, real_list, cam);
    std::vector<DebugObject> objs;
    std::uint32_t t = m.contains(kTaskManager, 4) ? m.load32(kTaskManager) : 0u;
    for (unsigned i = 0; i < 1024 && t && m.contains(t, 0x40u); i++) {
        DebugObject o;
        o.task = t;
        const std::uint32_t vt = m.load32(t);
        o.vtable = vt - kBase;
        if (m.contains(vt + 0x14u, 4)) o.update = m.load32(vt + 0x14u) - kBase;
        for (int k = 0; k < 16; k++) {
            const char c = char(m.load8(t + 0x20u + std::uint32_t(k)));
            if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_')) break;
            o.name += c;
        }
        objs.push_back(std::move(o));
        t = m.load32(t + 4u);
    }
    // The actors, each with the task it lies in (the nearest task below it).
    std::vector<DebugObject> with_actors;
    for (const std::uint32_t a : actors) {
        if (!m.contains(a, 0x140u)) continue;
        const DebugObject *owner = nullptr;
        for (const DebugObject &o : objs)
            if (o.task <= a && a - o.task < 0x2000u && (!owner || o.task > owner->task)) owner = &o;
        DebugObject o = owner ? *owner : DebugObject{};
        if (!owner) o.name = "(actor)";
        {
            const std::uint32_t model = m.load32(a + 0x40u);
            if (model && m.contains(model, 0x60u)) {
                const std::uint32_t list = m.load32(model + 0x18u), n = m.load32(model + 0x2Cu);
                if (list && n >= 1u && n <= 512u && m.contains(list, 4u)) {
                    float np[3] = {0, 0, 0}, pos[3], rot[9];
                    unsigned got = 0;
                    for (std::uint32_t k = 0; k < n && m.contains(list + k * 4u, 4u); k++) {
                        const std::uint32_t node = m.load32(list + k * 4u);
                        if (!node || !m.contains(node + 0x120u, 12u)) continue;
                        for (int j = 0; j < 3; j++) np[j] += load_f(m, node + 0x120u + std::uint32_t(j) * 4);
                        ++got;
                    }
                    if (got) {
                        for (float &x : np) x /= float(got);
                        o.actor = a; o.model = model;
                        for (int k = 0; k < 3; k++) pos[k] = load_f(m, a + 0x90u + std::uint32_t(k) * 4);
                        for (int r = 0; r < 3; r++) for (int c = 0; c < 3; c++) rot[r * 3 + c] = load_f(m, a + 0x60u + std::uint32_t(r * 16 + c * 4));
                        bool rot_ok = true;                         // a rotation (rows about 1 long), not unset (0)
                        for (float x : rot) if (!std::isfinite(x)) rot_ok = false;
                        for (int r = 0; r < 3 && rot_ok; r++) {
                            const float l = rot[r * 3] * rot[r * 3] + rot[r * 3 + 1] * rot[r * 3 + 1] + rot[r * 3 + 2] * rot[r * 3 + 2];
                            if (l < 0.01f || l > 100.0f) rot_ok = false;
                        }
                        for (int j = 0; j < 3; j++)
                            o.world[j] = pos[j] + (rot_ok ? np[0] * rot[j] + np[1] * rot[3 + j] + np[2] * rot[6 + j] : np[j]);
                        if (have_cam) {
                            o.on_screen = project(cam, o.world, o.screen) && o.screen[0] >= 0 && o.screen[0] < 480 && o.screen[1] >= 0 && o.screen[1] < 272;
                        }
                    }
                }
            }
        }
        with_actors.push_back(std::move(o));
    }
    for (DebugObject &o : objs)
        if (std::none_of(with_actors.begin(), with_actors.end(), [&](const DebugObject &w) { return w.task == o.task; })) with_actors.push_back(o);
    objs = std::move(with_actors);
    if (std::FILE *f = out_file()) {
        const unsigned v = kernel().vcount();
        for (const DebugObject &o : objs)
            std::fprintf(f, "v%u task %08X %-16s vt %06X upd %06X actor %08X model %08X world %.1f %.1f %.1f screen %.1f %.1f %s\n", v, o.task,
                         o.name.empty() ? "-" : o.name.c_str(), o.vtable, o.update, o.actor, o.model, double(o.world[0]), double(o.world[1]), double(o.world[2]),
                         double(o.screen[0]), double(o.screen[1]), o.on_screen ? "on" : "off");
        std::fflush(f);
    }
    if (std::FILE *f = cap_file(); f && cap_in_range(kernel().vcount())) {   // the actors, for the draw capture
        const unsigned v = kernel().vcount();
        for (const DebugObject &o : objs)
            if (o.actor)
                std::fprintf(f, "O v%u actor %08X model %08X task %08X upd %06X %s world %.2f %.2f %.2f screen %.1f %.1f %s\n", v, o.actor, o.model, o.task, o.update,
                             o.name.empty() ? "-" : o.name.c_str(), double(o.world[0]), double(o.world[1]), double(o.world[2]),
                             double(o.screen[0]), double(o.screen[1]), o.on_screen ? "on" : "off");
        // Raw fields read by the EU TaskBossShell update thunk. Their values are
        // evidence for identifying its destruction branch, not interpreted states.
        if (cap_transform_texture() != 0u) {
            for (const DebugObject &o : objs) {
                if (o.update != 0x08FA74u || o.name != "TaskBossShell" || !o.task || !m.contains(o.task, 0x324u)) continue;
                const std::uint32_t vt = m.load32(o.task);
                if (!vt || !m.contains(vt, 0x20u)) continue;
                std::fprintf(f, "X v%u T task %08X actor %08X dispatch %08X f1c %08X f32 %02X f118 %08X f320 %08X\n",
                             v, o.task, o.actor, m.load32(vt + 0x1Cu), m.load32(o.task + 0x1Cu),
                             unsigned(m.load8(o.task + 0x32u)), m.load32(o.task + 0x118u), m.load32(o.task + 0x320u));
            }
        }
    }
    std::vector<DebugDraw> draws;
    {
        for (DebugDraw &g : list_draws(m, real_list, cam)) {
            if (g.x1 < g.x0) continue;                                   // nothing placed
            g.x0 = std::clamp(g.x0, 0.0f, 480.0f); g.x1 = std::clamp(g.x1, 0.0f, 480.0f);
            g.y0 = std::clamp(g.y0, 0.0f, 272.0f); g.y1 = std::clamp(g.y1, 0.0f, 272.0f);
            if (g.x1 <= g.x0 && g.y1 <= g.y0) continue;                  // off the screen
            draws.push_back(g);
        }
    }
    if (std::FILE *f = out_file()) {
        const unsigned v = kernel().vcount();
        for (const DebugDraw &g : draws)
            std::fprintf(f, "v%u draw %c%d tex %08X world %d prims %u verts %u rect %.0f %.0f %.0f %.0f\n", v, g.two_d ? 'S' : 'M', g.id, g.texture,
                         g.world, g.prims, g.vertices, double(g.x0), double(g.y0), double(g.x1), double(g.y1));
        std::fflush(f);
    }
    // The game's hit boxes: the pool filled last (g_hitboxes, decomp/combat.c): lists of
    // {vtable, first, last, 0, count} at +0x2580, +0x14 apart; +0x25D0 the pool in use; nodes
    // 0x50 bytes, allocated in a row; rect x0 y0 x1 y1 at +0x10 (world units), owner +0x20,
    // attrA +0x28 (bit 0: attack), attrB +0x2C (bits 0-3 team, 16-22 damage).
    std::vector<DebugBox> boxes;
    if (have_cam) {
        const std::uint32_t mgr = kBase + 0x480B10u;
        if (m.contains(mgr + 0x25D0u, 4)) {
            const std::uint32_t rec = mgr + 0x2580u + (m.load32(mgr + 0x25D0u) & 1u) * 0x14u;
            // The nodes are a ring of 120 at the start of the manager: the list's `count` nodes
            // from `first` on, wrapping at +0x2580 (`last` may be below `first`).
            const std::uint32_t first = m.load32(rec + 4u), count = m.load32(rec + 16u);
            if (first >= mgr && first < mgr + 0x2580u && (first - mgr) % 0x50u == 0u && count <= 120u && m.contains(mgr, 0x2580u))
                for (std::uint32_t k = 0, n = first; k < count; k++, n = n + 0x50u >= mgr + 0x2580u ? mgr : n + 0x50u) {
                    const float x0 = load_f(m, n + 0x10), y0 = load_f(m, n + 0x14), x1 = load_f(m, n + 0x18), y1 = load_f(m, n + 0x1C);
                    const std::uint32_t attrA = m.load32(n + 0x28), attrB = m.load32(n + 0x2C);
                    if ((attrA & 0x1Fu) == 0u || !(x1 > x0) || !(y1 > y0)) continue;
                    DebugBox bx;
                    const float pts[4][2] = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
                    bool ok = true;
                    for (int k = 0; k < 4 && ok; k++) { const float w[3] = {pts[k][0], pts[k][1], 0.0f}; ok = project(cam, w, bx.corner[k]); }
                    if (!ok) continue;
                    bx.attack = (attrA & 1u) != 0u; bx.team = attrB & 0xFu; bx.damage = (attrB >> 16) & 0x7Fu; bx.owner = m.load32(n + 0x20);
                    boxes.push_back(bx);
                }
        }
    }
    if (std::FILE *f = out_file()) {
        const unsigned v = kernel().vcount();
        for (const DebugBox &bx : boxes)
            std::fprintf(f, "v%u box %s owner %08X team %u dmg %u screen %.0f,%.0f %.0f,%.0f %.0f,%.0f %.0f,%.0f\n", v, bx.attack ? "attack" : "hurt", bx.owner, bx.team, bx.damage,
                         double(bx.corner[0][0]), double(bx.corner[0][1]), double(bx.corner[1][0]), double(bx.corner[1][1]), double(bx.corner[2][0]), double(bx.corner[2][1]), double(bx.corner[3][0]), double(bx.corner[3][1]));
        std::fflush(f);
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    g_boxes = std::move(boxes);
    g_objects = std::move(objs);
    g_draws = std::move(draws);
}

bool drawcap_on() { return cap_file() != nullptr; }
void drawcap_command(psprecomp::GuestMemory &m, std::uint32_t pc, std::uint32_t cmd, std::uint32_t d, bool extra) {
    if (!cap_file()) return;
    CapState &c = g_cap;
    auto addr = [&](std::uint32_t x) { return (((c.base | x) + c.offset) & 0x0FFFFFFFu) | 0x08000000u; };
    switch (cmd) {
    case 0x10: c.base = (d << 8) & 0x0F000000u; break;
    case 0x13: c.offset = d << 8; break;
    case 0x14: c.offset = pc & 0x0FFFFFFFu; break;
    case 0x01: c.vaddr = addr(d); break;
    case 0x02: c.iaddr = addr(d); break;
    case 0x12: c.vtype = d; break;
    case 0x2A: c.bi = int(d & 0x7F); break;
    case 0x2B:
        if (c.bi >= 0 && c.bi < 96) {
            if (c.bi % 12 == 0) c.bone_pc[c.bi / 12] = pc;
            c.bones[c.bi / 12][c.bi % 12] = f24(d);
            ++c.bi;
        }
        break;
    case 0xA0: c.tex = d; break;
    case 0xA8: c.tex_hi = (d >> 16) & 0xFu; break;
    case 0x3A: c.wi = int(d & 0xF); break;
    case 0x3B: if (c.wi >= 0 && c.wi < 12) { c.world[c.wi++] = f24(d); if (c.wi == 12) ++c.worlds; } break;
    case 0x3C: c.vi = int(d & 0xF); break;
    case 0x3D: if (c.vi >= 0 && c.vi < 12) c.cam.view[c.vi++] = f24(d); break;
    case 0x3E: c.pi = int(d & 0xF); break;
    case 0x3F: if (c.pi >= 0 && c.pi < 16) c.cam.proj[c.pi++] = f24(d); break;
    case 0x42: c.cam.vp_scale[0] = f24(d); break;
    case 0x43: c.cam.vp_scale[1] = f24(d); break;
    case 0x45: c.cam.vp_pos[0] = f24(d); break;
    case 0x46: c.cam.vp_pos[1] = f24(d); break;
    case 0x4C: c.cam.offset[0] = float(d & 0xFFFFu) / 16.0f; break;
    case 0x4D: c.cam.offset[1] = float(d & 0xFFFFu) / 16.0f; break;
    case 0x04: cap_prim(m, d, extra); break;
    default: break;
    }
}

std::vector<DebugDraw> debug_draws_snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_draws;
}

std::vector<DebugBox> debug_boxes_snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_boxes;
}

std::vector<DebugObject> debug_objects_snapshot() {
    std::lock_guard<std::mutex> lock(g_mutex);
    return g_objects;
}

}  // namespace aljibaxc
