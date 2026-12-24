// SPDX-License-Identifier: GPL-2.0-or-later
// sceDisplay, sceGe_user, sceCtrl, sceAudio, sceSasCore, sceAtrac3plus, sceMpeg.
#include "fast_mem.hpp"
#include "backends.hpp"
#include <cctype>
#include <cstdlib>
#include "hle.hpp"
#include "sas.hpp"
#include "atrac.hpp"
#include "mpeg.hpp"
#include <memory>
#include <map>
#include <unordered_map>
#include <cstring>
#include <span>
#include <algorithm>
#include <bit>
#include "input_replay.hpp"
#include "settings.hpp"
#include <cmath>
#include "fps60.hpp"
#include "debug_objects.hpp"
#include "frontend.hpp"
#include <string>
#include <vector>

namespace aljibaxc {
namespace {

struct NullVideo : VideoBackend {};
struct NullAudio : AudioBackend {};
struct ScriptedInput : InputBackend {
    std::uint32_t buttons(std::uint32_t frame) override {
        std::uint32_t b = 0;
        for (auto &p : config().presses) if (frame >= p.from && frame <= p.to) b |= p.buttons;
        return b;
    }
    std::uint32_t buttons2() override {                          // --press2: player 2 (local_coop.cpp)
        std::uint32_t b = 0;
        const std::uint32_t frame = kernel().vcount();
        for (auto &p : config().presses2) if (frame >= p.from && frame <= p.to) b |= p.buttons;
        joined = joined || (b & ~held2);
        held2 = b;
        return b;
    }
    void coop(bool) override { joined = false; }
    bool coop_joined() override { buttons2(); return joined; }
    void coop_leave() override { joined = false; }
    bool joined = false;
    std::uint32_t held2 = 0;
};
NullVideo g_null_video; NullAudio g_null_audio; ScriptedInput g_scripted_input;
VideoBackend *g_video = &g_null_video; AudioBackend *g_audio = &g_null_audio; InputBackend *g_input = &g_scripted_input;

// ---------------- GE
struct GeCallback { std::uint32_t signal_func, signal_arg, finish_func, finish_arg; };
struct GeList {
    std::uint32_t pc{}, stall{}, base{}, offset{}, vertex_type{};
    std::uint32_t vaddr{}, iaddr{};   // vertex and index addresses (VADDR/IADDR, moved on by each PRIM)
    std::vector<std::uint32_t> stack;
    bool done{}, finish_pending{}, extra{};
    bool extra_draw{};      // inside the extra frame's list (fps60, called from here): its bone matrices may be extrapolated
    std::size_t extra_depth{};   // the call stack's depth inside it
    std::uint32_t bone_words{};  // bone matrix words so far in this list or the extra one (the key with ALJIBAXC_FPS60_BONE_KEY=0)
    std::uint32_t bone_number{}, bone_index{};   // the next bone matrix word's place in the bone array; this block's history
    std::unordered_map<std::uint64_t, std::uint32_t> bone_seen;   // (mesh, bone matrix word) so far in this list
    std::uint32_t bone_words_since_draw{};
    std::uint32_t mesh{~0u};     // bone_mesh() of the next draw, once looked up
    BoneCentres centres;         // and where the vertices of its bones lie (mask 0: unknown)
    std::uint32_t world_key{};   // the world matrix set last (which character the next bones are of)
    bool bones_new{}, bones_drawn{true};   // the extra list: the bones uploaded since the last draw were in no real frame
    std::uint32_t tex_addr{}, tex_width{};                        // TEXADDR0 and TEXBUFWIDTH0 so far
    float world_at[3]{};                                          // the world matrix's place, as sent on
    float view_now[12]{};                                         // the view matrix, as sent on
    std::unordered_map<std::uint64_t, std::uint32_t> uv_seen;     // (texture, U or V) so far in this list
    std::uint32_t bone_out[12]{}; unsigned bone_left{}, bone_pos{};   // a bone matrix's words, judged together (fps60_bone_block)
    std::uint32_t mat_words[2]{}, mat_out[2][12]{}; unsigned mat_left[2]{}, mat_pos[2]{};   // world and view matrices the same way (fps60_matrix_block)
    std::vector<std::uint32_t> skel_out; unsigned skel_left{}, skel_pos{};   // an extra list's whole skeleton, judged together (fps60_bone_skeleton)
    std::uint32_t finish_data{};
    int cb{-1};
};
std::map<int, GeCallback> g_ge_cbs;
std::map<int, GeList> g_lists;
int g_next_list = 1, g_next_cb = 0;
std::uint64_t g_prims = 0;
std::uint32_t g_fb_addr = 0, g_fb_width = 512, g_fb_fmt = 3;

std::uint32_t phys(std::uint32_t a) { return a & 0x0FFFFFFFu; }

// Recognize the scythe's draw packet by the mesh's command layout. Follow
// calls and returns because the bone palette can live in a cached sublist.
bool scythe_mesh_follows(psprecomp::GuestMemory &m, const GeList &l, std::uint32_t first) {
    constexpr unsigned palette_bytes = (5u * 13u - 1u) * 4u;
    if (!m.contains(phys(first) - 4u, palette_bytes + 4u)) return false;
    for (unsigned b = 0; b < 5; ++b) {
        const auto at = phys(first) - 4u + b * 52u;
        if (m.load32(at) != (0x2A000000u | b * 12u) || m.load32(at + 48u) >> 24 != 0x2Bu) return false;
    }
    auto stack = l.stack;
    auto base = l.base, offset = l.offset, type = l.vertex_type;
    auto pc = first + palette_bytes;
    unsigned strips = 0;
    for (unsigned steps = 0; steps < 2048; ++steps) {
        const auto at = phys(pc);
        if ((l.stall && at == phys(l.stall)) || !m.contains(at, 4)) return false;
        const auto w = m.load32(at), cmd = w >> 24, d = w & 0xFFFFFFu;
        pc += 4;
        switch (cmd) {
        case 0x04:
            if (!(type & 0x600u) || ((type >> 14) & 7u) != 4u || (type & 0x800000u)) return false;
            if (strips == 66u) return (d & 0xFFFFu) == 36u;
            if ((d & 0xFFFFu) != 4u) return false;
            ++strips;
            break;
        case 0x08: pc = ((base | d) + offset) & ~3u; break;
        case 0x0A:
            if (stack.size() >= 32) return false;
            stack.push_back(pc);
            pc = ((base | d) + offset) & ~3u;
            break;
        case 0x0B:
            if (stack.empty()) return false;
            pc = stack.back();
            stack.pop_back();
            break;
        case 0x0C: case 0x0E: case 0x0F: case 0x2A: case 0x2B: return false;
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x12: type = d; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = at; break;
        case 0x3A: if (strips) return false; break;
        default: break;
        }
    }
    return false;
}

// The mesh a world matrix is used for (60 fps matrix pass): from `pc` (just after
// the matrix's words), the first primitive drawn before another world matrix,
// as the mean model-space position of its vertices. False if none is found (end
// of the list, not written yet, curved surfaces, skinned or 2D vertices).
bool world_mesh_centre(psprecomp::GuestMemory &m, const GeList &l, std::uint32_t pc, float c[3]) {
    auto stack = l.stack;
    auto base = l.base, offset = l.offset, type = l.vertex_type, vaddr = l.vaddr, iaddr = l.iaddr;
    for (unsigned steps = 0; steps < 1024; ++steps) {
        const auto at = phys(pc);
        if ((l.stall && at == phys(l.stall)) || !m.contains(at, 4)) return false;
        const auto w = m.load32(at), cmd = w >> 24, d = w & 0xFFFFFFu;
        const auto here = pc;
        pc += 4;
        switch (cmd) {
        case 0x01: vaddr = (base | d) + offset; break;
        case 0x02: iaddr = (base | d) + offset; break;
        case 0x04: return ge_mesh_centre(m, vaddr, type, iaddr, d & 0xFFFFu, c);
        case 0x08: pc = ((base | d) + offset) & ~3u; break;
        case 0x0A:
            if (stack.size() >= 32) return false;
            stack.push_back(pc);
            pc = ((base | d) + offset) & ~3u;
            break;
        case 0x0B:
            if (stack.empty()) return false;
            pc = stack.back();
            stack.pop_back();
            break;
        case 0x05: case 0x06: case 0x0C: case 0x0E: case 0x0F: case 0x3A: case 0x3B: return false;
        case 0x10: base = (d << 8) & 0x0F000000u; break;
        case 0x12: type = d; break;
        case 0x13: offset = d << 8; break;
        case 0x14: offset = here; break;
        default: break;
        }
    }
    return false;
}

// The centres of the vertices each bone matrix moves, over every PRIM drawn with the
// matrices uploaded at l.pc (up to the next upload): a body's parts are separate PRIMs.
// `at`: the first of them. The centres of one PRIM are kept (the vertex data stays put).
void bone_centres(psprecomp::GuestMemory &m, const GeList &l, std::uint32_t at, std::uint32_t base,
                  std::uint32_t vaddr, std::uint32_t iaddr, std::uint32_t type, std::vector<std::uint32_t> back, BoneCentres &out) {
    static std::unordered_map<std::uint64_t, BoneCentres> kept;
    if (kept.size() > 4096u) kept.clear();
    out = {};
    for (std::uint32_t k = 0; k < 1024u; ++k) {
        if (l.stall && phys(at) == phys(l.stall)) break;
        const std::uint32_t w = m.load32(phys(at)), c = w >> 24, data = w & 0xFFFFFFu;
        at += 4u;
        if (c == 0x01) vaddr = (base | data) + l.offset;
        else if (c == 0x02) iaddr = (base | data) + l.offset;
        else if (c == 0x12) type = data;
        else if (c == 0x10) base = (data << 8) & 0x0F000000u;
        else if (c == 0x08) at = ((base | data) + l.offset) & ~3u;
        else if (c == 0x0A) { if (back.size() >= 32u) break; back.push_back(at); at = ((base | data) + l.offset) & ~3u; }
        else if (c == 0x0B) { if (back.empty()) break; at = back.back(); back.pop_back(); }
        else if (c == 0x04) {
            const unsigned count = data & 0xFFFFu;
            const std::uint64_t key = (std::uint64_t(vaddr & 0x0FFFFFFFu) << 32) ^ (std::uint64_t(type) << 16) ^ count;
            auto it = kept.find(key);
            if (it == kept.end()) {
                BoneCentres one;
                ge_mesh_bone_centres(m, vaddr, type, iaddr, count, one);
                it = kept.emplace(key, one).first;
            }
            const BoneCentres &one = it->second;
            for (unsigned b = 0; b < 8u; ++b) {
                if (!(one.mask >> b & 1u)) continue;
                const float had = out.weight[b], add = one.weight[b];
                for (unsigned j = 0; j < 3u; ++j) out.c[b][j] = (out.c[b][j] * had + one.c[b][j] * add) / (had + add);
                out.weight[b] = had + add;
                out.mask |= 1u << b;
            }
            bool indexed = false;
            const std::uint32_t step = ge_prim_advance(type, count, &indexed);
            (indexed ? iaddr : vaddr) += step;
        }
        else if (c == 0x05 || c == 0x0C || c == 0x2A || c == 0x2B) {
            if ((c == 0x2A || c == 0x2B) && !out.mask) continue;   // still in this upload
            break;
        }
    }
}

// Whether a world matrix places a player's model: it sits where the player is. The
// players are never drawn as a tumbling body (BONE_BODY): Richter's flip turns as
// many of his bones as far as the ninja skeletons' leap, and held he stuttered.
bool at_player(Runtime &rt, const std::uint32_t *world) {
    static unsigned looked = ~0u; static std::uint32_t players[2];
    if (const unsigned v = kernel().vcount(); v != looked) { looked = v; players[0] = player00_object(rt); players[1] = player01_object(rt); }
    auto &m = rt.memory();
    for (const std::uint32_t pl : players) {
        if (!pl || !m.contains(pl + 0xC0, 12)) continue;
        bool there = true;
        for (unsigned k = 0; k < 3; ++k)
            there = there && std::fabs(std::bit_cast<float>(world[9 + k] << 8) - std::bit_cast<float>(m.load32(pl + 0xC0 + 4 * k))) < 2.0f;
        if (there) return true;
    }
    return false;
}

// The mesh a bone matrix is uploaded for: the vertex address of the draw that follows.
// Sub-lists called or jumped to on the way are followed: the lists are built anew each
// frame (two buffers in turn), the vertex data they name stays where it is.
std::uint32_t bone_mesh(psprecomp::GuestMemory &m, const GeList &l, BoneCentres &centres) {
    std::uint32_t at = l.pc, base = l.base, back[8], depth = 0, vaddr = l.vaddr, type = l.vertex_type, iaddr = l.iaddr;
    centres = {};
    for (std::uint32_t k = 0; k < 1024u; ++k) {
        if (l.stall && phys(at) == phys(l.stall)) break;
        const std::uint32_t w = m.load32(phys(at)), c = w >> 24, data = w & 0xFFFFFFu;
        at += 4u;
        if (c == 0x01) vaddr = (base | data) + l.offset;
        else if (c == 0x02) iaddr = (base | data) + l.offset;
        else if (c == 0x12) type = data;
        else if (c == 0x10) base = (data << 8) & 0x0F000000u;
        else if (c == 0x08) at = ((base | data) + l.offset) & ~3u;
        else if (c == 0x0A) { if (depth == 8u) break; back[depth++] = at; at = ((base | data) + l.offset) & ~3u; }
        else if (c == 0x0B) { if (!depth) break; at = back[--depth]; }
        else if (c == 0x04 || c == 0x05 || c == 0x0C) {
            if (c == 0x04) {
                std::vector<std::uint32_t> returns = l.stack;
                returns.insert(returns.end(), back, back + depth);
                bone_centres(m, l, at - 4u, base, vaddr, iaddr, type, std::move(returns), centres);
            }
            break;
        }
    }
    return vaddr & 0x0FFFFFFFu;
}

// The texture the next draw after a TEXOFFSET uses (the key of its history): the one
// set so far, or set between here and that draw.
std::uint64_t scroll_texture(psprecomp::GuestMemory &m, const GeList &l) {
    std::uint32_t at = l.pc, base = l.base, back[8], depth = 0, addr = l.tex_addr, width = l.tex_width;
    for (std::uint32_t k = 0; k < 256u; ++k) {
        if (l.stall && phys(at) == phys(l.stall)) break;
        const std::uint32_t w = m.load32(phys(at)), c = w >> 24, data = w & 0xFFFFFFu;
        at += 4u;
        if (c == 0xA0) addr = data;
        else if (c == 0xA8) width = data;
        else if (c == 0x10) base = (data << 8) & 0x0F000000u;
        else if (c == 0x08) at = ((base | data) + l.offset) & ~3u;
        else if (c == 0x0A) { if (depth == 8u) break; back[depth++] = at; at = ((base | data) + l.offset) & ~3u; }
        else if (c == 0x0B) { if (!depth) break; at = back[--depth]; }
        else if (c == 0x04 || c == 0x05 || c == 0x0C) break;
    }
    return std::uint64_t(width) << 24 | addr;
}

void ge_run(Runtime &rt, int id) {
    GeList &l = g_lists[id];
    auto &m = rt.memory();
    const FastMem fm(rt);   // the list words through a pointer: one out-of-line GuestMemory::load32 per GE command was ~3% of the slow phone's heavy-part samples
    g_video->list_resumed();
    if (timeline_on()) {
        char what[64]; std::snprintf(what, sizeof what, "GE list %08X runs%s", l.pc, fps60_in_extra_frame() ? " (extra frame)" : "");
        timeline(what, kernel().vcount());
    }
    for (int guard = 0; guard < 4'000'000 && !l.done; ++guard) {
        if (l.stall && phys(l.pc) == phys(l.stall)) return;     // wait for UpdateStallAddr
        std::uint32_t w = fm.load32(phys(l.pc));
        std::uint32_t cmd = w >> 24, data = w & 0xFFFFFFu, here = l.pc;
        l.pc += 4;
        auto target = [&] { return ((l.base | data) + l.offset) & ~3u; };
        switch (cmd) {
        case 0x10: l.base = (data << 8) & 0x0F000000u; if (drawcap_on()) drawcap_command(m, here, cmd, data, l.extra || l.extra_draw); g_video->ge_command(here, cmd, data); break;   // BASE
        case 0x13: l.offset = data << 8; if (drawcap_on()) drawcap_command(m, here, cmd, data, l.extra || l.extra_draw); g_video->ge_command(here, cmd, data); break;                   // OFFSET_ADDR
        case 0x14: l.offset = here; if (drawcap_on()) drawcap_command(m, here, cmd, data, l.extra || l.extra_draw); g_video->ge_command(here, cmd, data); break;                        // ORIGIN
        case 0x08: l.pc = target(); break;                        // JUMP
        case 0x0A: l.stack.push_back(l.pc); l.pc = target(); if (!l.extra_draw && fps60_is_extra_list_call(l.pc)) { l.extra_draw = true; l.extra_depth = l.stack.size(); l.bone_words = 0; l.bone_seen.clear(); l.uv_seen.clear(); l.bone_left = 0; l.skel_left = 0; l.mat_words[0] = l.mat_words[1] = 0; l.mat_left[0] = l.mat_left[1] = 0; } break;   // CALL
        case 0x0B:                                                // RET
            if (!l.stack.empty()) { l.pc = l.stack.back(); l.stack.pop_back(); }
            if (l.extra_draw && l.stack.size() < l.extra_depth) { l.extra_draw = false; l.bone_words = 0; l.bone_seen.clear(); l.uv_seen.clear(); l.bone_left = 0; l.skel_left = 0; l.mat_words[0] = l.mat_words[1] = 0; l.mat_left[0] = l.mat_left[1] = 0; fps60_extra_list_done(); }   // out of the extra list
            break;
        case 0x0E: {                                              // SIGNAL (+ END)
            auto it = g_ge_cbs.find(l.cb);
            if (it != g_ge_cbs.end()) {
                if (l.extra) fps60_withheld_callback();
                else kernel().raise_interrupt(it->second.signal_func, data & 0xFFFF, it->second.signal_arg);
            }
            if ((fm.load32(phys(l.pc)) >> 24) == 0x0C) l.pc += 4;
            break;
        }
        case 0x0F: l.finish_pending = true; l.finish_data = data & 0xFFFF; break;   // FINISH
        case 0x0C:                                                // END
            if (l.finish_pending) {
                l.done = true;
                g_video->list_done();
                auto it = g_ge_cbs.find(l.cb);
                if (it != g_ge_cbs.end()) {
                    if (l.extra) fps60_withheld_callback();
                    else kernel().raise_interrupt(it->second.finish_func, l.finish_data, it->second.finish_arg);
                }
            }
            break;
        default:
            if (cmd == 0x04) {                                    // PRIM
                ++g_prims;
                bool indexed = false;
                const std::uint32_t step = ge_prim_advance(l.vertex_type, data & 0xFFFFu, &indexed);
                if (indexed) l.iaddr += step; else l.vaddr += step;
            }
            else if (cmd == 0x01) l.vaddr = (l.base | data) + l.offset;   // VADDR
            else if (cmd == 0x02) l.iaddr = (l.base | data) + l.offset;   // IADDR
            else if (cmd == 0x12) l.vertex_type = data;
            else if (cmd == 0x2A) {                               // bone matrix index: a new upload
                l.bone_left = 0;
                l.bone_number = data & 0x7Fu;
                if (l.bones_drawn) { l.bones_drawn = false; l.bones_new = false; }
                if ((l.extra || l.extra_draw) && l.skel_left == 0) {
                    // The extra list: all bone words up to the draw, read ahead, judged as one body.
                    std::uint32_t in[768]; unsigned n = 0;
                    for (std::uint32_t at = l.pc; n < 768u; at += 4u) {
                        if (l.stall && phys(at) == phys(l.stall)) { n = 0; break; }   // not written yet
                        const std::uint32_t w = m.load32(phys(at)), c = w >> 24;
                        if (c == 0x2B) in[n++] = w;
                        else if (c == 0x04 || c == 0x05 || c == 0x08 || c == 0x09 || c == 0x0A || c == 0x0B || c == 0x0C || c == 0x0E || c == 0x0F) break;
                    }
                    if (n && n % 12u == 0u) {
                        l.skel_out.assign(n, 0u);
                        if (fps60_bone_skeleton(l.bone_words, in, l.skel_out.data(), n)) { l.skel_left = n; l.skel_pos = 0; }
                    }
                }
            }
            else if (cmd == 0x3A || cmd == 0x3C) l.mat_left[cmd == 0x3C] = 0;   // world / view matrix index: a new upload
            else if (cmd == 0x3B || cmd == 0x3D) {                // world / view matrix word: the 12 judged together
                const int kind = cmd == 0x3D ? 1 : 0;
                if (l.mat_left[kind] == 0) {
                    std::uint32_t in[12]; unsigned n = 1; in[0] = data;
                    for (; n < 12u; ++n) {
                        const std::uint32_t at = l.pc + 4u * (n - 1u);
                        if (l.stall && phys(at) == phys(l.stall)) break;   // not written yet
                        const std::uint32_t w = m.load32(phys(at));
                        if ((w >> 24) != cmd) break;
                        in[n] = w;
                    }
                    const bool extra_list = l.extra || l.extra_draw;
                    float centre[3];
                    const bool have_centre = extra_list && kind == 0 && n == 12u && fps60_matrix_wants_centre() &&
                                             world_mesh_centre(m, l, l.pc + 4u * (n - 1u), centre);
                    if (kind == 0 && n == 12u) {
                        l.world_key = 2166136261u;
                        for (unsigned k = 0; k < 12u; ++k) l.world_key = (l.world_key ^ (in[k] & 0xFFFFFFu)) * 16777619u;
                        if (at_player(rt, in)) l.world_key = 0;
                    }
                    if (kind == 0) fps60_set_world_texture((l.tex_addr & 0xFFFFF0u) | ((l.tex_width << 8) & 0x0F000000u));
                    fps60_matrix_block(kind, l.mat_words[kind], in, l.mat_out[kind], n, extra_list, have_centre ? centre : nullptr);
                    l.mat_left[kind] = n; l.mat_pos[kind] = 0;
                }
                data = l.mat_out[kind][l.mat_pos[kind]++]; --l.mat_left[kind]; ++l.mat_words[kind];
                if (kind == 0 && l.mat_pos[0] >= 10u) l.world_at[l.mat_pos[0] - 10u] = std::bit_cast<float>(data << 8);
                if (kind == 1 && l.mat_pos[1] >= 1u && l.mat_pos[1] <= 12u) l.view_now[l.mat_pos[1] - 1u] = std::bit_cast<float>(data << 8);
            }
            if (cmd == 0x2B && !l.skel_left && !l.bone_left) {
                std::uint32_t fragments[60];
                static const bool fragment_fix = [] {
                    const char *e = std::getenv("ALJIBAXC_FPS60_SCYTHE_FRAGMENTS");
                    return e && std::strcmp(e, "1") == 0;
                }();
                if (fragment_fix && fps60_extra_frames_active() && scythe_mesh_follows(m, l, here) &&
                    fps60_scythe_bones(rt, here, l.stall, l.extra || l.extra_draw, fragments)) {
                    l.skel_out.assign(fragments, fragments + 60);
                    l.skel_left = 60;
                    l.skel_pos = 0;
                }
            }
            if (cmd == 0x2B && l.skel_left > 0) {              // a word of a skeleton judged as a whole
                data = l.skel_out[l.skel_pos++]; --l.skel_left; ++l.bone_words; ++l.bone_number;
            }
            else if (cmd == 0xA0) l.tex_addr = data;
            else if (cmd == 0xA8) l.tex_width = data;
            else if ((cmd == 0x4A || cmd == 0x4B) && fps60_extra_frames_active()) {   // TEXOFFSET U, V
                const std::uint64_t key = scroll_texture(m, l) << 1 | (cmd & 1u);
                data = fps60_uv_offset(key << 14 | (l.uv_seen[key]++ & 0x3FFFu), data, l.extra || l.extra_draw);
            }
            else if (cmd == 0x2B) {                               // bone matrix word: up to 12 judged together
                if (l.bone_left == 0) {
                    std::uint32_t in[12]; unsigned n = 1; in[0] = data;
                    for (; n < 12u; ++n) {
                        const std::uint32_t at = l.pc + 4u * (n - 1u);
                        if (l.stall && phys(at) == phys(l.stall)) break;   // not written yet
                        const std::uint32_t w = m.load32(phys(at));
                        if ((w >> 24) != 0x2B) break;
                        in[n] = w;
                    }
                    l.bone_index = l.bone_words;
                    if (fps60_bone_keyed() && fps60_extra_frames_active()) {
                        if (l.mesh == ~0u) l.mesh = bone_mesh(m, l, l.centres);
                        const std::uint64_t key = std::uint64_t(l.mesh) << 16 | (l.bone_number & 0x7Fu);
                        l.bone_index = fps60_bone_slot(key << 16 | (l.bone_seen[key]++ & 0xFFFFu));
                    }
                    if (fps60_bone_keyed() && fps60_extra_frames_active() && (l.extra || l.extra_draw)) {
                        const bool unseen = fps60_bone_new(l.bone_index);
                        l.bones_new = l.bone_words_since_draw == 0u ? unseen : l.bones_new && unseen;
                        l.bone_words_since_draw += n;
                    }
                    const unsigned bone = l.bone_number / 12u;   // the matrix these words are
                    const float *pivot = n == 12u && l.bone_number % 12u == 0u && bone < 8u && (l.centres.mask >> bone & 1u) ? l.centres.c[bone] : nullptr;
                    fps60_bone_block(l.bone_index, in, l.bone_out, n, l.extra || l.extra_draw, pivot, l.world_key);
                    l.bone_left = n; l.bone_pos = 0;
                }
                data = l.bone_out[l.bone_pos++]; --l.bone_left; ++l.bone_words; ++l.bone_number;
            }
            if (cmd == 0x04 || cmd == 0x05) l.mesh = ~0u;
            if (cmd == 0x04) {
                l.bones_drawn = true; l.bone_words_since_draw = 0;
                // A skinned draw (the vertices carry weights) of a model no real frame had.
                if (l.bones_new && (l.extra || l.extra_draw) && (l.vertex_type & 0x600u) != 0u) {
                    // The renderer keeps its own vertex and index addresses: move them on as the draw would.
                    g_video->ge_command(here, 0x01, (l.vaddr - l.offset) & 0xFFFFFFu);
                    if (l.vertex_type & 0x1800u) g_video->ge_command(here, 0x02, (l.iaddr - l.offset) & 0xFFFFFFu);
                    static const bool trace = std::getenv("ALJIBAXC_TRACE_NEW_MODELS") != nullptr;
                    if (trace) std::fprintf(stderr, "[newmodel] vblank %u vertices up to %08X (%u)\n", kernel().vcount(), l.vaddr, data & 0xFFFFu);
                    continue;
                }
            }
            if (cmd == 0x04 || cmd == 0x05) fps60_set_drawing_extra(l.extra || l.extra_draw);   // PRIM, BEZIER
            const auto send = [&](std::uint32_t command, std::uint32_t value) {
                if (drawcap_on()) drawcap_command(m, here, command, value, l.extra || l.extra_draw);    // ALJIBAXC_DRAWCAP
                g_video->ge_command(here, command, value);
            };
            float moved[3];                                       // a draw put somewhere else (SHAFT_ORBS, BACKDROP)
            bool move = false;
            if (cmd == 0x04 && fps60_extra_frames_active()) {
                const std::uint32_t texture = (l.tex_addr & 0xFFFFF0u) | ((l.tex_width << 8) & 0x0F000000u);
                const bool extra = l.extra || l.extra_draw;
                move = fps60_shaft_orb(texture, l.world_at, extra, moved) || fps60_backdrop(texture, l.world_at, l.view_now, extra, moved);
            }
            const auto place = [&](const float *p) {
                send(0x3A, 9u);
                for (unsigned k = 0; k < 3u; ++k) send(0x3B, std::bit_cast<std::uint32_t>(p[k]) >> 8);
            };
            if (move) place(moved);
            send(cmd, data);
            if (move) place(l.world_at);
        }
    }
}

// ge_run, timed as a whole for the renderer's statistics (the call sites below).
void ge_run_timed(Runtime &rt, int id) {
    g_video->ge_run_begin();
    ge_run(rt, id);
    g_video->ge_run_end();
}

// ---------------- audio / SAS / Atrac
struct AudioCh {
    bool used{}; std::uint32_t samples{}; std::uint32_t fmt{};
    std::uint64_t busy_until{};     // kernel time (us) when the queued audio has played (no-device model)
};
AudioCh g_ch[8];
Runtime *rt_ptr = nullptr;

// Frames still to play on a channel: the device queue when there is a real-time
// device, otherwise the per-channel playback model.
long pending_frames(int ch) {
    long q = g_audio->queued_frames(ch);
    if (q >= 0) return q;
    std::uint64_t now = kernel().now_us(), until = g_ch[ch].busy_until;
    return until > now ? long((until - now) * 44100u / 1000000u) : 0;
}

void audio_out(Runtime &rt, AllegrexContext &c, int ch, int vl, int vr, std::uint32_t buf, bool block) {
    if (ch < 0 || ch >= 8 || !g_ch[ch].used) { ret(c, 0x80260002); return; }
    std::uint32_t n = g_ch[ch].samples;
    bool stereo = g_ch[ch].fmt == 0;
    // Non-blocking output on a channel that still has audio pending is refused with
    // "busy" (0x80260002), as on hardware: emulators poll it to pace their audio
    // thread to real playback instead of queueing a whole track at once.
    if (!block && buf) {
        const bool device = g_audio->queued_frames(ch) >= 0;
        const long limit = device ? std::max<long>(4096, long(n)) : long(n);
        if (pending_frames(ch) > limit) { ret(c, 0x80260002); return; }
    }
    // A NULL buffer queues nothing: a blocking NULL output only waits until the
    // channel can accept data (the movie player calls it before every buffer).
    if (buf) {
        std::vector<std::int16_t> pcm(n * (stereo ? 2 : 1));
        rt.memory().copy_out(buf, std::span<std::uint8_t>(reinterpret_cast<std::uint8_t *>(pcm.data()), pcm.size() * 2));
        g_audio->output(ch, pcm.data(), n, stereo, vl, vr);
        std::uint64_t now = kernel().now_us();
        g_ch[ch].busy_until = std::max(now, g_ch[ch].busy_until) + std::uint64_t(n) * 1000000u / 44100u;
    }
    static const bool trace = std::getenv("ALJIBAXC_TRACE_AUDIO") != nullptr;
    if (trace) std::fprintf(stderr, "[audio] t=%.1f ms ch%d %s %u samples, queued %ld\n", double(kernel().now_us()) / 1000.0, ch,
                            block ? "blocking" : "nonblocking", n, g_audio->queued_frames(ch));
    if (block) kernel().sleep_audio(c, buf ? n : 0, g_audio->queued_frames(ch));
    else ret(c, buf ? n : 0);
}

}  // namespace

VideoBackend &video() { return *g_video; }
AudioBackend &audio() { return *g_audio; }
InputBackend &input() { return *g_input; }
void set_backends(VideoBackend *v, AudioBackend *a, InputBackend *i) {
    if (v) g_video = v;
    if (a) g_audio = a;
    if (i) g_input = i;
}
std::uint64_t ge_prim_count() { return g_prims; }

std::uint32_t g_last_pad = 0;
std::uint32_t last_pad_buttons() { return g_last_pad; }

// CONTROL METHOD "ANALOG + BUTTONS" (settings control_both; the game itself is on
// DIRECTIONAL BUTTONS then): the stick also presses the directional buttons, as the
// game turns it into them in its ANALOG STICK mode (func_0021DA64: each axis past
// half way, then the nearest of eight directions).
std::uint32_t stick_as_buttons(std::uint8_t lx, std::uint8_t ly) {
    float x = (int(lx) - 128) / 128.0f, y = -(int(ly) - 128) / 128.0f;    // y up
    if (x > -0.5f && x < 0.5f) x = 0;
    if (y > -0.5f && y < 0.5f) y = 0;
    if (x == 0 && y == 0) return 0;
    static constexpr std::uint32_t kUp = 0x10, kRight = 0x20, kDown = 0x40, kLeft = 0x80;
    static constexpr std::uint32_t kDir[8] = {kRight, kRight | kUp, kUp, kUp | kLeft, kLeft, kLeft | kDown, kDown, kDown | kRight};
    const int sector = int(std::lround(std::atan2(y, x) / (3.14159265f / 4))) & 7;
    return kDir[sector];
}

void register_av(Binder &b) {
    kernel().add_vblank_hook([] { timeline("vblank", kernel().vcount()); g_video->present(g_fb_addr, g_fb_width, g_fb_fmt); });

    // ---------------- display
    b.bind("sceDisplay", "sceDisplaySetMode", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceDisplay", "sceDisplaySetFrameBuf", [](Runtime &, AllegrexContext &c) {
        const std::uint32_t before = g_fb_addr;
        g_fb_addr = arg(c, 0); g_fb_width = arg(c, 1); g_fb_fmt = arg(c, 2); ret(c, 0);
        if (g_fb_addr && g_fb_addr != before) { timeline(fps60_in_extra_frame() ? "flip (extra frame)" : "flip", kernel().vcount()); g_video->flip(g_fb_addr, g_fb_width, g_fb_fmt); }
    });
    b.bind("sceDisplay", "sceDisplayWaitVblankStart", [](Runtime &, AllegrexContext &c) {
        timeline("game waits for a vblank", kernel().vcount()); kernel().wait_vblank(c, false); });
    b.bind("sceDisplay", "sceDisplayWaitVblankStartCB", [](Runtime &, AllegrexContext &c) {
        timeline("game waits for a vblank (CB)", kernel().vcount()); kernel().wait_vblank(c, true); });
    b.bind("sceDisplay", "sceDisplayGetVcount", [](Runtime &, AllegrexContext &c) { ret(c, kernel().vcount()); });
    b.bind("sceDisplay", "sceDisplaySetHoldMode", [](Runtime &, AllegrexContext &c) { ret(c, 0); });

    // ---------------- GE
    b.bind("sceGe_user", "sceGeEdramGetAddr", [](Runtime &, AllegrexContext &c) { ret(c, 0x04000000); });
    b.bind("sceGe_user", "sceGeSetCallback", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 0); auto &m = rt.memory();
        int id = g_next_cb++;
        g_ge_cbs[id] = GeCallback{m.load32(p), m.load32(p + 4), m.load32(p + 8), m.load32(p + 12)};
        ret(c, std::uint32_t(id));
    });
    b.bind("sceGe_user", "sceGeUnsetCallback", [](Runtime &, AllegrexContext &c) { g_ge_cbs.erase(sarg(c, 0)); ret(c, 0); });
    auto enqueue = [](Runtime &rt, AllegrexContext &c) {
        int id = g_next_list++;
        GeList l; l.pc = arg(c, 0); l.stall = arg(c, 1); l.cb = sarg(c, 2);
        static const bool keep_cbs = [] { const char *e = std::getenv("ALJIBAXC_FPS60_EXTRA_CALLBACKS"); return e && *e == '1'; }();
        l.extra = !keep_cbs && fps60_take_extra_list(l.pc);
        g_lists[id] = l;
        ge_run_timed(rt, id);
        ret(c, std::uint32_t(id));
        kernel().yield_if_preempted(c);          // let a finish interrupt run now
    };
    b.bind("sceGe_user", "sceGeListEnQueue", enqueue);
    b.bind("sceGe_user", "sceGeListEnQueueHead", enqueue);
    b.bind("sceGe_user", "sceGeListUpdateStallAddr", [](Runtime &rt, AllegrexContext &c) {
        auto it = g_lists.find(sarg(c, 0));
        if (it == g_lists.end()) { ret(c, 0x80000100); return; }
        it->second.stall = arg(c, 1);
        ge_run_timed(rt, it->first);
        ret(c, 0);
        kernel().yield_if_preempted(c);
    });
    b.bind("sceGe_user", "sceGeListSync", [](Runtime &, AllegrexContext &c) {
        auto it = g_lists.find(sarg(c, 0));
        ret(c, it == g_lists.end() || it->second.done ? 0 : 3);   // 0 done, 3 stall reached
    });
    b.bind("sceGe_user", "sceGeDrawSync", [](Runtime &, AllegrexContext &c) {
        for (auto it = g_lists.begin(); it != g_lists.end();) it = it->second.done ? g_lists.erase(it) : std::next(it);
        ret(c, 0);
    });
    b.bind("sceGe_user", "sceGeBreak", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceGe_user", "sceGeContinue", [](Runtime &, AllegrexContext &c) { ret(c, 0); });

    // ---------------- controller
    b.bind("sceCtrl", "sceCtrlSetSamplingCycle", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceCtrl", "sceCtrlSetSamplingMode", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    // Peek: the same as a read here (reads do not block on the sampling either).
    b.bind("sceCtrl", "sceCtrlPeekBufferPositive", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 0); int n = std::max(1, sarg(c, 1));
        std::uint8_t lx, ly; g_input->sticks(lx, ly);
        std::uint32_t buttons = g_input->buttons(kernel().vcount());
        if (settings().control_both) buttons |= stick_as_buttons(lx, ly);
        for (int i = 0; i < n; i++, p += 16) {
            rt.memory().zero(p, 16);
            put32(rt, p, std::uint32_t(kernel().now_us()));
            put32(rt, p + 4, buttons);
            rt.memory().store8(p + 8, lx); rt.memory().store8(p + 9, ly);
        }
        ret(c, std::uint32_t(n));
    });
    b.bind("sceCtrl", "sceCtrlReadBufferPositive", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 0); int n = std::max(1, sarg(c, 1));
        std::uint8_t lx, ly; g_input->sticks(lx, ly);
        std::uint32_t buttons = g_input->buttons(kernel().vcount());
        {   // Input recordings (--record / --replay): fingerprinted with Richter's position.
            std::uint32_t check = 0;
            if (const std::uint32_t pl = player00_object(rt); pl && rt.memory().contains(pl + 0x30 + 0x90, 12))
                for (std::uint32_t k = 0; k < 3; k++) check = check * 0x9E3779B1u ^ rt.memory().load32(pl + 0x30 + 0x90 + k * 4);
            input_replay_filter(buttons, lx, ly, std::uint32_t(kernel().vcount()), check);
            if (settings().control_both) buttons |= stick_as_buttons(lx, ly);
            g_last_pad = buttons;
            timeline("pad read", kernel().vcount());
            // ALJIBAXC_DUMP_RAM_AT=read,read,... (with ALJIBAXC_DUMP_DIR): the user RAM at those
            // pad reads, to compare two replays' game state (30 vs 60 fps).
            static const std::vector<std::uint64_t> dump_at = [] {
                std::vector<std::uint64_t> v;
                if (const char *e = std::getenv("ALJIBAXC_DUMP_RAM_AT"))
                    for (const char *q = e; *q;) { char *end; v.push_back(std::strtoull(q, &end, 10)); q = *end ? end + 1 : end; }
                return v;
            }();
            const std::uint64_t r = input_replay_reads() - 1;
            // ALJIBAXC_TRACE_WORDS=addr,addr,...: those words (as hex and as floats) at each pad
            // read where one changed, to find where two replays' game state parts.
            static const std::vector<std::uint32_t> words = [] {
                std::vector<std::uint32_t> v;
                if (const char *e = std::getenv("ALJIBAXC_TRACE_WORDS"))
                    for (const char *q = e; *q;) { char *end; v.push_back(std::uint32_t(std::strtoul(q, &end, 16))); q = *end ? end + 1 : end; }
                return v;
            }();
            if (!words.empty()) {
                static std::vector<std::uint32_t> last(words.size(), 0xDEADBEEFu);
                bool changed = false;
                std::string line;
                for (std::size_t k = 0; k < words.size(); k++) {
                    const std::uint32_t v = rt.memory().contains(words[k], 4) ? rt.memory().load32(words[k]) : 0u;
                    if (v != last[k]) changed = true;
                    last[k] = v;
                    float fv; std::memcpy(&fv, &v, 4);
                    char buf[48]; std::snprintf(buf, sizeof buf, " %08X=%g", words[k], double(fv));
                    line += buf;
                }
                if (changed) std::fprintf(stderr, "[words] read %llu:%s\n", static_cast<unsigned long long>(r), line.c_str());
            }
            if (std::find(dump_at.begin(), dump_at.end(), r) != dump_at.end()) {
                const char *dir = std::getenv("ALJIBAXC_DUMP_DIR");
                const std::string path = std::string(dir ? dir : ".") + "/ram_" + std::to_string(r) + ".bin";
                std::vector<std::uint8_t> ram(0x01800000);
                rt.memory().copy_out(0x08800000u, std::span<std::uint8_t>(ram.data(), ram.size()));
                if (std::FILE *f = std::fopen(path.c_str(), "wb")) { std::fwrite(ram.data(), 1, ram.size(), f); std::fclose(f); }
                std::fprintf(stderr, "[dump] user RAM at pad read %llu (vblank %u) -> %s\n", static_cast<unsigned long long>(r), kernel().vcount(), path.c_str());
            }
        }
        for (int i = 0; i < n; i++, p += 16) {
            rt.memory().zero(p, 16);
            put32(rt, p, std::uint32_t(kernel().now_us()));
            put32(rt, p + 4, buttons);
            rt.memory().store8(p + 8, lx); rt.memory().store8(p + 9, ly);
        }
        ret(c, std::uint32_t(n));
    });

    // ---------------- audio
    b.bind("sceAudio", "sceAudioChReserve", [](Runtime &, AllegrexContext &c) {
        int ch = sarg(c, 0);
        if (ch < 0) for (int i = 0; i < 8; i++) if (!g_ch[i].used) { ch = i; break; }
        if (ch < 0 || ch >= 8 || g_ch[ch].used) { ret(c, 0x80260002); return; }
        g_ch[ch] = AudioCh{true, arg(c, 1), arg(c, 2)};
        ret(c, std::uint32_t(ch));
    });
    b.bind("sceAudio", "sceAudioChRelease", [](Runtime &, AllegrexContext &c) {
        int ch = sarg(c, 0); if (ch >= 0 && ch < 8) g_ch[ch].used = false; ret(c, 0);
    });
    b.bind("sceAudio", "sceAudioOutputBlocking", [](Runtime &rt, AllegrexContext &c) {
        audio_out(rt, c, sarg(c, 0), sarg(c, 1), sarg(c, 1), arg(c, 2), true);
    });
    b.bind("sceAudio", "sceAudioOutputPannedBlocking", [](Runtime &rt, AllegrexContext &c) {
        audio_out(rt, c, sarg(c, 0), sarg(c, 1), sarg(c, 2), arg(c, 3), true);
    });
    b.bind("sceAudio", "sceAudioOutputPanned", [](Runtime &rt, AllegrexContext &c) {
        audio_out(rt, c, sarg(c, 0), sarg(c, 1), sarg(c, 2), arg(c, 3), false);
    });
    b.bind("sceAudio", "sceAudioChangeChannelConfig", [](Runtime &, AllegrexContext &c) {
        int ch = sarg(c, 0); if (ch >= 0 && ch < 8) g_ch[ch].fmt = arg(c, 1); ret(c, 0);
    });
    b.bind("sceAudio", "sceAudioSetChannelDataLen", [](Runtime &, AllegrexContext &c) {
        int ch = sarg(c, 0); if (ch >= 0 && ch < 8) g_ch[ch].samples = arg(c, 1); ret(c, 0);
    });
    b.bind("sceAudio", "sceAudioChangeChannelVolume", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceAudio", "sceAudioGetChannelRestLength", [](Runtime &, AllegrexContext &c) {
        int ch = int(arg(c, 0));
        if (ch < 0 || ch >= 8 || !g_ch[ch].used) { ret(c, 0x80260002); return; }
        ret(c, std::uint32_t(pending_frames(ch)));          // samples still to play on the channel
    });

    // ---------------- SAS mixer (sas.cpp)
    static auto read8 = [](std::uint32_t a) -> std::uint8_t { return rt_ptr->memory().load8(a); };
    b.bind("sceSasCore", "__sceSasInit", [](Runtime &rt, AllegrexContext &c) {
        rt_ptr = &rt; sas().init(arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasCore", [](Runtime &rt, AllegrexContext &c) {
        rt_ptr = &rt;
        std::vector<std::int16_t> out(sas().grain() * 2);
        sas().mix(out.data(), false, 0, 0, read8);
        rt.memory().copy_in(arg(c, 1), std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(out.data()), out.size() * 2));
        ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasCoreWithMix", [](Runtime &rt, AllegrexContext &c) {
        rt_ptr = &rt;
        std::vector<std::int16_t> io(sas().grain() * 2);
        auto bytes = std::span<std::uint8_t>(reinterpret_cast<std::uint8_t *>(io.data()), io.size() * 2);
        rt.memory().copy_out(arg(c, 1), bytes);
        sas().mix(io.data(), true, sarg(c, 2), sarg(c, 3), read8);
        rt.memory().copy_in(arg(c, 1), std::span<const std::uint8_t>(bytes.data(), bytes.size()));
        ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetVoice", [](Runtime &, AllegrexContext &c) {
        sas().set_voice(sarg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4) != 0); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetPitch", [](Runtime &, AllegrexContext &c) { sas().voice(sarg(c, 1)).pitch = arg(c, 2); ret(c, 0); });
    b.bind("sceSasCore", "__sceSasSetVolume", [](Runtime &, AllegrexContext &c) {
        auto &v = sas().voice(sarg(c, 1)); v.vol_l = sarg(c, 2); v.vol_r = sarg(c, 3); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetKeyOn", [](Runtime &, AllegrexContext &c) {
        // Diagnostics: a sound started while the host builds the extra frame came
        // from state that is thrown away afterwards (run "stage0": Richter's landing
        // sound played early, then again on time).
        if (fps60_in_extra_frame())
            std::fprintf(stderr, "[sas] voice %d started during the extra frame (vblank %u, thread %s)\n", sarg(c, 1),
                         unsigned(kernel().vcount()), psprecomp::runtime_thread_name());
        // ALJIBAXC_TRACE_SAS=1: every sound start, on the pad-read clock (the same game
        // frame at 30 and at 60 fps): two replays' lists can be compared.
        static const bool trace_sas = [] { const char *e = std::getenv("ALJIBAXC_TRACE_SAS"); return e && *e == '1'; }();
        if (trace_sas)
            std::fprintf(stderr, "[sas] start voice %d at pad read %llu (vblank %u)%s\n", sarg(c, 1),
                         static_cast<unsigned long long>(input_replay_reads()), unsigned(kernel().vcount()),
                         fps60_in_extra_frame() ? " during the extra frame" : "");
        sas().key_on(sarg(c, 1)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetKeyOff", [](Runtime &, AllegrexContext &c) { sas().key_off(sarg(c, 1)); ret(c, 0); });
    b.bind("sceSasCore", "__sceSasSetADSR", [](Runtime &, AllegrexContext &c) {
        sas().set_adsr(sarg(c, 1), arg(c, 2), sarg(c, 3), sarg(c, 4), sarg(c, 5), sarg(c, 6)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetADSRmode", [](Runtime &, AllegrexContext &c) {
        sas().set_adsr_mode(sarg(c, 1), arg(c, 2), sarg(c, 3), sarg(c, 4), sarg(c, 5), sarg(c, 6)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetSL", [](Runtime &, AllegrexContext &c) {
        sas().voice(sarg(c, 1)).sustain_level = double(arg(c, 2)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetSimpleADSR", [](Runtime &, AllegrexContext &c) {
        sas().set_simple_adsr(sarg(c, 1), arg(c, 2), arg(c, 3)); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetNoise", [](Runtime &, AllegrexContext &c) {
        auto &v = sas().voice(sarg(c, 1)); v.noise = true; v.noise_freq = arg(c, 2); ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasSetPause", [](Runtime &, AllegrexContext &c) {
        for (int i = 0; i < 32; i++) if (arg(c, 1) & (1u << i)) sas().voice(i).paused = arg(c, 2) != 0;
        ret(c, 0);
    });
    b.bind("sceSasCore", "__sceSasGetPauseFlag", [](Runtime &, AllegrexContext &c) { ret(c, sas().pause_flags()); });
    b.bind("sceSasCore", "__sceSasGetEndFlag", [](Runtime &, AllegrexContext &c) { ret(c, sas().end_flags()); });
    b.bind("sceSasCore", "__sceSasGetEnvelopeHeight", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(sas().envelope(sarg(c, 1)))); });
    b.bind("sceSasCore", "__sceSasGetGrain", [](Runtime &, AllegrexContext &c) { ret(c, sas().grain()); });
    b.bind("sceSasCore", "__sceSasSetGrain", [](Runtime &, AllegrexContext &c) { sas().set_grain(arg(c, 1)); ret(c, 0); });
    b.bind("sceSasCore", "__sceSasGetOutputmode", [](Runtime &, AllegrexContext &c) { ret(c, sas().outmode()); });
    b.bind("sceSasCore", "__sceSasSetOutputmode", [](Runtime &, AllegrexContext &c) { sas().set_outmode(arg(c, 1)); ret(c, 0); });
    // Reverb is accepted but not applied yet.
    for (const char *n : {"__sceSasRevType", "__sceSasRevParam", "__sceSasRevEVOL", "__sceSasRevVON"})
        b.bind("sceSasCore", n, [](Runtime &, AllegrexContext &c) { ret(c, 0); });

    // ---------------- Atrac3 / Atrac3plus music (atrac.cpp; FFmpeg decodes when built with it)
    static std::map<int, std::unique_ptr<AtracTrack>> tracks;
    static int next_id = 0;
    auto guest_bytes = [](Runtime &rt, std::uint32_t a, std::uint32_t n) {
        std::vector<std::uint8_t> v(n);
        if (n && rt.memory().contains(a, n)) rt.memory().copy_out(a, std::span<std::uint8_t>(v.data(), n));
        return v;
    };
    auto track = [](AllegrexContext &c) -> AtracTrack * {
        auto it = tracks.find(sarg(c, 0)); return it == tracks.end() ? nullptr : it->second.get();
    };
    constexpr std::uint32_t kBadId = 0x80630005;
    // Symphony of the Night's music is quiet next to its voices and effects, so it
    // is raised by settings sotn_music_volume (120% by default). Music and voices
    // both play through Atrac; the music files are the PS_*.at3 ones (the voices
    // have names like wats1e.at3) and effects play through SAS, so only tracks
    // loaded from a PS_*.at3 file are scaled.
    static std::map<int, bool> music;
    auto classify = [](int id, std::uint32_t addr) {
        const std::string path = io_file_read_into(addr);
        std::string name = path.substr(path.find_last_of("/\\:") + 1);
        for (auto &ch : name) ch = char(std::tolower((unsigned char)ch));
        const bool is_music = name.size() > 7 && name.rfind("ps_", 0) == 0 && name.ends_with(".at3");
        music[id] = is_music;
        if (is_music) std::fprintf(stderr, "[atrac] id %d: %s is music (volume %d%%)\n", id, name.c_str(), settings().sotn_music_volume);
    };
    b.bind("sceAtrac3plus", "sceAtracSetDataAndGetID", [guest_bytes, classify](Runtime &rt, AllegrexContext &c) {
        auto buf = guest_bytes(rt, arg(c, 0), arg(c, 1));
        auto t = std::make_unique<AtracTrack>();
        std::uint32_t r = t->set_data(buf.data(), arg(c, 1), arg(c, 0), make_atrac_decoder());
        if (r) { std::fprintf(stderr, "[atrac] unsupported data at %08X (%#x bytes)\n", arg(c, 0), arg(c, 1)); ret(c, r); return; }
        int id = next_id++;
        classify(id, arg(c, 0));
        if (config().verbose)
            std::fprintf(stderr, "[atrac] id %d: %s, %d ch, %d Hz, %d samples, loop %d..%d, %s\n", id,
                         t->info().codec == 2 ? "Atrac3plus" : "Atrac3", t->info().channels, t->info().sample_rate,
                         t->info().end_sample, t->info().loop_start, t->info().loop_end,
                         atrac_decoder_is_real() ? "FFmpeg" : "silent (built without FFmpeg)");
        tracks[id] = std::move(t);
        ret(c, std::uint32_t(id));
    });
    b.bind("sceAtrac3plus", "sceAtracSetData", [guest_bytes, track, classify](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        classify(sarg(c, 0), arg(c, 1));
        auto buf = guest_bytes(rt, arg(c, 1), arg(c, 2));
        ret(c, t->set_data(buf.data(), arg(c, 2), arg(c, 1), make_atrac_decoder()));
    });
    b.bind("sceAtrac3plus", "sceAtracDecodeData", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        std::vector<std::int16_t> pcm(4096);
        int n = 0, fin = 0, rem = 0;
        std::uint32_t r = t->decode(pcm.data(), n, fin, rem);
        if (const int vol = settings().sotn_music_volume; n > 0 && vol != 100 && music[sarg(c, 0)]) {
            // Linear gain; above 3/4 of full scale the peaks are eased into the
            // headroom left (a soft knee) instead of clipping.
            const float g = vol / 100.0f, knee = 24576.0f, top = std::max(32768.0f * g, 32768.0f);
            for (int k = 0; k < n * 2; k++) {
                float v = pcm[std::size_t(k)] * g, a = std::fabs(v);
                if (a > knee && top > 32768.0f) a = knee + (a - knee) * (32767.0f - knee) / (top - knee);
                pcm[std::size_t(k)] = std::int16_t(std::clamp(std::copysign(a, v), -32768.0f, 32767.0f));
            }
        }
        if (n > 0 && arg(c, 1))
            rt.memory().copy_in(arg(c, 1), std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(pcm.data()), std::size_t(n) * 4));
        put32(rt, arg(c, 2), std::uint32_t(n)); put32(rt, arg(c, 3), std::uint32_t(fin)); put32(rt, arg(c, 4), std::uint32_t(rem));
        ret(c, r);
    });
    b.bind("sceAtrac3plus", "sceAtracGetRemainFrame", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        put32(rt, arg(c, 1), std::uint32_t(t->remain_frames())); ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracGetStreamDataInfo", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        std::uint32_t wp, wr, ro; t->stream_info(wp, wr, ro);
        put32(rt, arg(c, 1), wp); put32(rt, arg(c, 2), wr); put32(rt, arg(c, 3), ro); ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracAddStreamData", [guest_bytes, track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        std::uint32_t wp, wr, ro; t->stream_info(wp, wr, ro);
        auto buf = guest_bytes(rt, wp, arg(c, 1));
        ret(c, t->add_stream_data(buf.data(), arg(c, 1)));
    });
    b.bind("sceAtrac3plus", "sceAtracGetSoundSample", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        put32(rt, arg(c, 1), std::uint32_t(t->info().end_sample - 1));
        put32(rt, arg(c, 2), std::uint32_t(t->info().loop_start)); put32(rt, arg(c, 3), std::uint32_t(t->info().loop_end));
        ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracSetLoopNum", [track](Runtime &, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        if (!t->has_loop()) { ret(c, 0x80630021); return; }   // no loop information in the file
        t->set_loop_num(sarg(c, 1)); ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracGetBufferInfoForResetting", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        std::uint32_t wp, wr, mw, fp; t->reset_buffer_info(sarg(c, 1), wp, wr, mw, fp);
        const std::uint32_t p = arg(c, 2);
        put32(rt, p, wp); put32(rt, p + 4, wr); put32(rt, p + 8, mw); put32(rt, p + 12, fp);
        put32(rt, p + 16, t->buffer_addr()); put32(rt, p + 20, 0); put32(rt, p + 24, 0); put32(rt, p + 28, 0);   // no second buffer
        ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracResetPlayPosition", [guest_bytes, track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        auto buf = guest_bytes(rt, t->buffer_addr(), arg(c, 2));
        ret(c, t->reset_play_position(sarg(c, 1), buf.data(), arg(c, 2)));
    });
    b.bind("sceAtrac3plus", "sceAtracGetOutputChannel", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        put32(rt, arg(c, 1), 2); ret(c, 0);                    // decoded output is always stereo here
    });
    b.bind("sceAtrac3plus", "sceAtracGetBitrate", [track](Runtime &rt, AllegrexContext &c) {
        AtracTrack *t = track(c); if (!t) { ret(c, kBadId); return; }
        put32(rt, arg(c, 1), std::uint32_t(t->info().bitrate / 1000)); ret(c, 0);
    });
    b.bind("sceAtrac3plus", "sceAtracReleaseAtracID", [](Runtime &, AllegrexContext &c) { music.erase(sarg(c, 0)); ret(c, tracks.erase(sarg(c, 0)) ? 0 : kBadId); });
    b.bind("sceAtrac3plus", "sceAtracSetSecondBuffer", [](Runtime &, AllegrexContext &c) { ret(c, 0x80630022); });
    b.bind("sceAtrac3plus", "sceAtracGetSecondBufferInfo", [](Runtime &, AllegrexContext &c) { ret(c, 0x80630022); });
    b.bind("sceAtrac3plus", "sceAtracGetInternalErrorInfo", [](Runtime &rt, AllegrexContext &c) { put32(rt, arg(c, 1), 0); ret(c, 0); });

    // ---------------- MPEG / PSMF movies (mpeg.cpp; FFmpeg decodes when built with it)
    // SceMpegRingbuffer: +0 packets, +4 read, +8 written, +12 free, +16 packetSize,
    // +20 data, +24 callback, +28 callbackArg, +32 dataUpperBound, +36 sema, +40 mpeg
    struct Movie {
        std::uint32_t rb{};
        int pixfmt{3};
        std::uint32_t frames{};          // pictures decoded (sceMpegAvcDecodeDetail)
        int last_w{480}, last_h{272};
        bool last_picture{};
        std::unique_ptr<MovieDecoder> dec = std::make_unique<MovieDecoder>();
        AccessUnit video_au, audio_au;
        // Fetched frames by timestamp: the game may fetch several access units
        // before decoding them, so decode the one its AU structure names.
        std::map<std::int64_t, AccessUnit> video_by_pts, audio_by_pts;
    };
    static std::map<std::uint32_t, Movie> movies;
    // --verbose: trace the first calls of each movie function
    static std::map<std::string, int> trace_count;
    static auto trace = [](const char *fn, const char *fmt, auto... args) {
        if (!config().verbose || trace_count[fn]++ >= 40) return;
        std::fprintf(stderr, "[mpeg] %s ", fn);
        std::fprintf(stderr, fmt, args...);
        std::fprintf(stderr, "\n");
    };
    constexpr std::uint32_t kNoData = 0x80618001;
    auto movie = [](std::uint32_t h) -> Movie * { auto it = movies.find(h); return it == movies.end() ? nullptr : &it->second; };
    auto by_rb = [](std::uint32_t rb) -> Movie * {
        for (auto &[h, m] : movies) if (m.rb == rb) return &m;
        return nullptr;
    };
    auto update_free = [](Runtime &rt, Movie *mv, std::uint32_t rb) {
        auto &m = rt.memory();
        std::uint32_t packets = m.load32(rb);
        std::uint32_t pending = mv ? std::uint32_t((mv->dec->occupancy() + 2047) / 2048) : 0;
        std::uint32_t free = packets - std::min(packets, pending);
        m.store32(rb + 12, free);
        return free;
    };
    auto put_au = [](Runtime &rt, std::uint32_t au, const AccessUnit &a) {
        if (!au) return;
        std::uint64_t pts = std::uint64_t(std::max<std::int64_t>(a.pts, 0));
        put32(rt, au, std::uint32_t(pts >> 32)); put32(rt, au + 4, std::uint32_t(pts));
        put32(rt, au + 8, std::uint32_t(pts >> 32)); put32(rt, au + 12, std::uint32_t(pts));
        put32(rt, au + 20, std::uint32_t(a.data.size()));
    };

    b.bind("sceMpeg", "sceMpegQueryMemSize", [](Runtime &, AllegrexContext &c) { ret(c, 0x10000); });
    b.bind("sceMpeg", "sceMpegRingbufferQueryMemSize", [](Runtime &, AllegrexContext &c) { ret(c, arg(c, 0) * 2048 + 0x100); });
    b.bind("sceMpeg", "sceMpegRingbufferConstruct", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t rb = arg(c, 0), packets = arg(c, 1), data = arg(c, 2);
        rt.memory().zero(rb, 44);
        put32(rt, rb, packets); put32(rt, rb + 12, packets); put32(rt, rb + 16, 2048);
        put32(rt, rb + 20, data); put32(rt, rb + 24, arg(c, 4)); put32(rt, rb + 28, arg(c, 5));
        put32(rt, rb + 32, data + packets * 2048);
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegRingbufferDestruct", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceMpeg", "sceMpegCreate", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t handle = arg(c, 1), rb = arg(c, 3);
        put32(rt, arg(c, 0), handle);
        Movie mv; mv.rb = rb;
        movies[handle] = std::move(mv);
        if (rb) put32(rt, rb + 40, handle);
        if (config().verbose) std::fprintf(stderr, "[mpeg] create %08X, ring %08X, %s\n", handle, rb,
                                           movies[handle].dec->ok() ? "FFmpeg" : "no decoder (movie skipped)");
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegDelete", [movie](Runtime &rt, AllegrexContext &c) {
        std::uint32_t h = rt.memory().load32(arg(c, 0));
        if (Movie *mv = movie(h); mv && config().verbose)
            std::fprintf(stderr, "[mpeg] delete: %llu pictures, %llu audio frames\n",
                         (unsigned long long)mv->dec->stats.pictures, (unsigned long long)mv->dec->stats.audio_frames);
        movies.erase(h);
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegRingbufferAvailableSize", [by_rb, update_free](Runtime &rt, AllegrexContext &c) {
        ret(c, update_free(rt, by_rb(arg(c, 0)), arg(c, 0)));
    });
    // Fill the ring through the game's read callback, wrapping at the end of the ring.
    b.bind("sceMpeg", "sceMpegRingbufferPut", [by_rb, update_free](Runtime &rt, AllegrexContext &c) {
        std::uint32_t rb = arg(c, 0);
        Movie *mv = by_rb(rb);
        int want = std::min(sarg(c, 1), sarg(c, 2));
        int room = int(update_free(rt, mv, rb));
        int n = std::min(want, room);
        trace("RingbufferPut", "want=%d avail=%d room=%d eof=%d occupancy=%llu", sarg(c, 1), sarg(c, 2), room,
              mv ? int(mv->dec->eof()) : -1, mv ? (unsigned long long)mv->dec->occupancy() : 0ULL);
        if (!mv || n <= 0 || mv->dec->eof()) { ret(c, 0); return; }
        struct Fill { std::uint32_t rb; int left; int total = 0; std::function<void(AllegrexContext &)> step; };
        auto st = std::make_shared<Fill>();
        st->rb = rb; st->left = n;
        Runtime *R = &rt;
        st->step = [st, R, update_free](AllegrexContext &ctx) {
            auto &m = R->memory();
            std::uint32_t packets = m.load32(st->rb), written = m.load32(st->rb + 8);
            std::uint32_t data = m.load32(st->rb + 20), cb = m.load32(st->rb + 24), cbarg = m.load32(st->rb + 28);
            std::uint32_t start = packets ? written % packets : 0;
            int chunk = std::min(st->left, int(packets - start));
            kernel().call_guest(ctx, cb, {data + start * 2048, std::uint32_t(chunk), cbarg, 0},
                                [st, R, update_free, start, data, chunk](AllegrexContext &cx, std::uint32_t v) {
                auto &mm = R->memory();
                Movie *mv2 = nullptr;
                for (auto &[h, mo] : movies) if (mo.rb == st->rb) mv2 = &mo;
                int got = int(v);
                trace("RingbufferPut.cb", "asked=%d got=%d", chunk, got);
                if (got > 0 && mv2) {
                    std::vector<std::uint8_t> buf(std::size_t(got) * 2048);
                    mm.copy_out(data + start * 2048, std::span<std::uint8_t>(buf.data(), buf.size()));
                    mv2->dec->feed(buf.data(), buf.size());
                    mm.store32(st->rb + 8, mm.load32(st->rb + 8) + std::uint32_t(got));
                    st->total += got; st->left -= got;
                }
                if (got <= 0 && mv2) mv2->dec->set_eof();
                update_free(*R, mv2, st->rb);
                if (got == chunk && st->left > 0) { st->step(cx); return; }      // wrapped: read the rest
                Kernel::finish(cx, st->total > 0 ? std::uint32_t(st->total) : v);
            });
        };
        st->step(c);
    });
    b.bind("sceMpeg", "sceMpegQueryStreamOffset", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 1); auto &m = rt.memory();
        if (m.load32(p) != 0x464D5350u) { ret(c, 0x806101FE); return; }       // "PSMF"
        std::uint32_t v = (m.load8(p + 8) << 24) | (m.load8(p + 9) << 16) | (m.load8(p + 10) << 8) | m.load8(p + 11);
        put32(rt, arg(c, 2), v); ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegQueryStreamSize", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 0); auto &m = rt.memory();
        std::uint32_t v = (m.load8(p + 12) << 24) | (m.load8(p + 13) << 16) | (m.load8(p + 14) << 8) | m.load8(p + 15);
        put32(rt, arg(c, 1), v); ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegRegistStream", [movie](Runtime &rt, AllegrexContext &c) {
        std::uint32_t type = arg(c, 1), num = arg(c, 2);
        if (Movie *mv = movie(rt.memory().load32(arg(c, 0))); mv && type == 0) mv->dec->select_video(int(num));
        ret(c, 0x34340000u | (type << 8) | num);
    });
    b.bind("sceMpeg", "sceMpegAvcDecodeMode", [movie](Runtime &rt, AllegrexContext &c) {
        if (Movie *mv = movie(rt.memory().load32(arg(c, 0))); mv && arg(c, 1)) {
            std::int32_t f = std::int32_t(rt.memory().load32(arg(c, 1) + 4));
            if (f >= 0 && f <= 3) mv->pixfmt = f;
        }
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegGetAvcAu", [movie, put_au](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        bool got = mv && mv->dec->ok() && mv->dec->pop_video(mv->video_au);
        trace("GetAvcAu", "stream=%08X got=%d size=%zu pts=%lld queued=%zu pending=%zu eof=%d", arg(c, 1), int(got),
              got ? mv->video_au.data.size() : 0, got ? (long long)mv->video_au.pts : -1LL, mv ? mv->dec->video_queued() : 0,
              mv ? mv->dec->pending_bytes() : 0, mv ? int(mv->dec->eof()) : -1);
        static const bool trace_g = std::getenv("ALJIBAXC_TRACE_AUDIO") != nullptr;
        if (trace_g && !got && mv) {
            std::fprintf(stderr, "[avcau] t=%.1f ms NO DATA (queued %zu, occupancy %llu, eof %d, fed %llu, demuxed %llu, pending %zu:",
                         double(kernel().now_us()) / 1000.0, mv->dec->video_queued(), (unsigned long long)mv->dec->occupancy(), int(mv->dec->eof()),
                         (unsigned long long)mv->dec->fed(), (unsigned long long)mv->dec->demuxed(), mv->dec->pending_bytes());
            for (std::size_t k = 0; k < std::min<std::size_t>(16, mv->dec->pending_bytes()); k++) std::fprintf(stderr, " %02x", mv->dec->pending_data()[k]);
            std::fprintf(stderr, ")\n");
        }
        if (!got) { ret(c, kNoData); return; }
        put_au(rt, arg(c, 2), mv->video_au);
        mv->video_by_pts[mv->video_au.pts] = mv->video_au;
        while (mv->video_by_pts.size() > 16) mv->video_by_pts.erase(mv->video_by_pts.begin());
        put32(rt, arg(c, 3), 1);
        ret(c, 0);
    });
    auto write_picture = [](Runtime &rt, Movie *mv, const AccessUnit *au, std::uint32_t width, std::uint32_t bufpp) {
        std::vector<std::uint8_t> px; int w = 0, h = 0;
        if (!mv->dec->decode_video(au, px, int(width), mv->pixfmt, w, h)) return false;
        mv->frames++;
        if (w > 0 && h > 0) { mv->last_w = w; mv->last_h = h; }
        std::uint32_t dst = bufpp ? rt.memory().load32(bufpp) : 0;
        if (dst && rt.memory().contains(dst, px.size())) rt.memory().copy_in(dst, std::span<const std::uint8_t>(px.data(), px.size()));
        return true;
    };
    b.bind("sceMpeg", "sceMpegAvcDecode", [movie, write_picture](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        if (!mv) { ret(c, kNoData); return; }
        const AccessUnit *vau = &mv->video_au;
        if (arg(c, 1)) {                                         // the AU the game passes, by its timestamp
            std::int64_t pts = std::int64_t((std::uint64_t(rt.memory().load32(arg(c, 1))) << 32) | rt.memory().load32(arg(c, 1) + 4));
            auto it = mv->video_by_pts.find(pts);
            if (it != mv->video_by_pts.end()) vau = &it->second;
        }
        bool pic = write_picture(rt, mv, vau, arg(c, 2), arg(c, 3));
        mv->last_picture = pic;
        static const bool trace_v = std::getenv("ALJIBAXC_TRACE_AUDIO") != nullptr;
        if (trace_v) std::fprintf(stderr, "[avcdec] t=%.1f ms pts=%lld picture=%d queued=%zu pending=%llu eof=%d\n", double(kernel().now_us()) / 1000.0,
                                  (long long)vau->pts, int(pic), mv->dec->video_queued(), (unsigned long long)mv->dec->occupancy(), int(mv->dec->eof()));
        trace("AvcDecode", "width=%u buf=%08X picture=%d", arg(c, 2), arg(c, 3) ? rt.memory().load32(arg(c, 3)) : 0, int(pic));
        put32(rt, arg(c, 4), pic ? 1 : 0);
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegAvcDecodeStop", [movie, write_picture](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        bool pic = mv && write_picture(rt, mv, nullptr, arg(c, 1), arg(c, 2));
        put32(rt, arg(c, 3), pic ? 1 : 0);
        ret(c, 0);
    });
    // SceMpegAvcDecodeDetail: +0 decode result, +4 frames decoded, +8 width, +12
    // height, +16..+28 crop left/right/top/bottom, +32 frame status. Symphony of
    // the Night sizes the movie picture from it (the width and height used to be
    // at the crop offsets: the picture came out as one stretched colour).
    b.bind("sceMpeg", "sceMpegAvcDecodeDetail", [movie](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        const std::uint32_t d = arg(c, 1);
        if (!mv) { ret(c, 0xFFFFFFFFu); return; }
        if (!d || !rt.memory().contains(d, 36)) { ret(c, 0xFFFFFFFFu); return; }
        rt.memory().zero(d, 36);
        put32(rt, d + 4, mv->frames);
        put32(rt, d + 8, std::uint32_t(mv->last_w));
        put32(rt, d + 12, std::uint32_t(mv->last_h));
        put32(rt, d + 32, mv->last_picture ? 1u : 0u);
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegAvcDecodeFlush", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceMpeg", "sceMpegGetAtracAu", [movie, put_au](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        bool got = mv && mv->dec->pop_audio(mv->audio_au);
        trace("GetAtracAu", "stream=%08X got=%d size=%zu pts=%lld queued=%zu", arg(c, 1), int(got),
              got ? mv->audio_au.data.size() : 0, got ? (long long)mv->audio_au.pts : -1LL, mv ? mv->dec->audio_queued() : 0);
        if (!got) { ret(c, kNoData); return; }
        put_au(rt, arg(c, 2), mv->audio_au);
        mv->audio_by_pts[mv->audio_au.pts] = mv->audio_au;
        while (mv->audio_by_pts.size() > 16) mv->audio_by_pts.erase(mv->audio_by_pts.begin());
        put32(rt, arg(c, 3), 1);
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegAtracDecode", [movie](Runtime &rt, AllegrexContext &c) {
        Movie *mv = movie(rt.memory().load32(arg(c, 0)));
        std::vector<std::int16_t> pcm(4096, 0);
        const AccessUnit *au = mv ? &mv->audio_au : nullptr;
        if (mv && arg(c, 1)) {                                   // the AU the game passes, by its timestamp
            std::int64_t pts = std::int64_t((std::uint64_t(rt.memory().load32(arg(c, 1))) << 32) | rt.memory().load32(arg(c, 1) + 4));
            auto it = mv->audio_by_pts.find(pts);
            if (it != mv->audio_by_pts.end()) { au = &it->second; }
        }
        int got = au ? mv->dec->decode_audio(*au, pcm.data()) : 0;
        static const bool trace_audio = std::getenv("ALJIBAXC_TRACE_AUDIO") != nullptr;
        if (trace_audio && mv)
            std::fprintf(stderr, "[atracdec] t=%.1f ms au_ptr=%08X game_pts=%lld decoded_pts=%lld found=%d samples=%d buf=%08X\n",
                         double(kernel().now_us()) / 1000.0, arg(c, 1),
                         arg(c, 1) ? (long long)((std::uint64_t(rt.memory().load32(arg(c, 1))) << 32) | rt.memory().load32(arg(c, 1) + 4)) : -1LL,
                         (long long)(au ? au->pts : -1), au != &mv->audio_au, got, arg(c, 2));
        if (mv && au != &mv->audio_au) mv->audio_by_pts.erase(std::int64_t((std::uint64_t(rt.memory().load32(arg(c, 1))) << 32) | rt.memory().load32(arg(c, 1) + 4)));
        trace("AtracDecode", "samples=%d", got);
        if (arg(c, 2)) rt.memory().copy_in(arg(c, 2), std::span<const std::uint8_t>(reinterpret_cast<const std::uint8_t *>(pcm.data()), pcm.size() * 2));
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegFlushAllStream", [movie](Runtime &rt, AllegrexContext &c) {
        if (Movie *mv = movie(rt.memory().load32(arg(c, 0)))) mv->dec->flush_all();
        ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegInitAu", [](Runtime &rt, AllegrexContext &c) {
        rt.memory().zero(arg(c, 2), 24); put32(rt, arg(c, 2) + 16, arg(c, 1)); ret(c, 0);
    });
    b.bind("sceMpeg", "sceMpegMallocAvcEsBuf", [](Runtime &, AllegrexContext &c) { ret(c, 1); });
    b.bind("sceMpeg", "sceMpegQueryAtracEsSize", [](Runtime &rt, AllegrexContext &c) { put32(rt, arg(c, 1), 2112); put32(rt, arg(c, 2), 8192); ret(c, 0); });
    for (const char *n : {"sceMpegInit", "sceMpegFinish", "sceMpegUnRegistStream", "sceMpegFreeAvcEsBuf", "sceMpegNextAvcRpAu"})
        b.bind("sceMpeg", n, [](Runtime &, AllegrexContext &c) { ret(c, 0); });
}

}  // namespace aljibaxc
