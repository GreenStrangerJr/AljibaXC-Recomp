// SPDX-License-Identifier: GPL-2.0-or-later
// Host emulation of VFPU instructions the PSPRecomp interpreter does not
// implement. On the first hit, the unsupported-instruction hook registers a
// host function at that PC; the runtime retries the PC, finds the function,
// and every later execution goes straight to it.
#include "hle.hpp"
#include <bit>
#include <cstdio>
#include <algorithm>
#include <map>

namespace aljibaxc {
namespace {

// VFPU random number generator state (vrnds seeds it).
std::uint32_t g_rng = 0x12345678u;
std::uint64_t g_rng_calls = 0;
std::uint32_t rng_next() {                    // xorshift32
    ++g_rng_calls;
    g_rng ^= g_rng << 13; g_rng ^= g_rng >> 17; g_rng ^= g_rng << 5;
    return g_rng;
}

std::uint32_t vlen(std::uint32_t w) { return (((w >> 7) & 1u) | (((w >> 15) & 1u) << 1)) + 1u; }

void reset_prefixes(AllegrexContext &c) { c.vfpu_ctrl[0] = 0xE4u; c.vfpu_ctrl[1] = 0xE4u; c.vfpu_ctrl[2] = 0u; }

// VFPU4 group ops are bits 16-21; the interpreter's decoder covers 0x00-0x1F.
// This file handles: 0x20-0x23 random numbers, 0x32/0x33 half floats,
// 0x38-0x3B integer widening, 0x3C-0x3F integer narrowing.
std::uint32_t op6(std::uint32_t w) { return (w >> 16) & 0x3Fu; }
bool handled(std::uint32_t w) {
    if ((w >> 26) != 0x34) return false;
    std::uint32_t op = op6(w);
    return (op >= 0x20 && op <= 0x23) || op == 0x32 || op == 0x33 || (op >= 0x38 && op <= 0x3F);
}

std::uint16_t f2h(float f) {
    std::uint32_t x = std::bit_cast<std::uint32_t>(f);
    std::uint32_t sign = (x >> 16) & 0x8000u;
    int exp = int((x >> 23) & 0xFF) - 127 + 15;
    std::uint32_t man = x & 0x7FFFFFu;
    if (((x >> 23) & 0xFF) == 0xFF) return std::uint16_t(sign | 0x7C00u | (man ? 0x200u : 0));   // inf / nan
    if (exp >= 31) return std::uint16_t(sign | 0x7C00u);
    if (exp <= 0) {
        if (exp < -10) return std::uint16_t(sign);
        man |= 0x800000u;
        return std::uint16_t(sign | (man >> (14 - exp)));
    }
    return std::uint16_t(sign | (std::uint32_t(exp) << 10) | (man >> 13));
}
float h2f(std::uint16_t h) {
    std::uint32_t sign = std::uint32_t(h & 0x8000u) << 16, exp = (h >> 10) & 0x1F, man = h & 0x3FFu;
    std::uint32_t x;
    if (exp == 0) {
        if (!man) x = sign;
        else { int e = -1; do { man <<= 1; ++e; } while (!(man & 0x400u)); x = sign | (std::uint32_t(127 - 15 - e) << 23) | ((man & 0x3FFu) << 13); }
    } else if (exp == 31) x = sign | 0x7F800000u | (man << 13);
    else x = sign | ((exp + 127 - 15) << 23) | (man << 13);
    return std::bit_cast<float>(x);
}

void convert(AllegrexContext &c, std::uint32_t op, std::uint32_t vs, std::uint32_t vd, std::uint32_t n) {
    float in[4]{}, out[4]{};
    std::uint32_t outn = n;
    auto i32 = [&](int i) { return std::bit_cast<std::int32_t>(in[i]); };
    auto u32 = [&](int i) { return std::bit_cast<std::uint32_t>(in[i]); };
    c.read_vfpu_vector(in, vs, n);
    switch (op) {
    case 0x3C: case 0x3D: {                    // vi2uc / vi2c: 4 ints -> 4 bytes in one word
        std::uint32_t word = 0;
        for (int i = 0; i < 4; i++) {
            std::uint32_t b = op == 0x3C ? (i32(i) < 0 ? 0u : std::uint32_t(i32(i)) >> 23) : (std::uint32_t(i32(i)) >> 24);
            word |= (b & 0xFFu) << (8 * i);
        }
        out[0] = std::bit_cast<float>(word); outn = 1;
        break;
    }
    case 0x3E: case 0x3F:                       // vi2us / vi2s: 2 ints -> 2 halfwords per word
        outn = n / 2;
        for (std::uint32_t k = 0; k < outn; k++) {
            auto h = [&](int i) { return op == 0x3E ? (i32(i) < 0 ? 0u : std::uint32_t(i32(i)) >> 15) : (std::uint32_t(i32(i)) >> 16); };
            out[k] = std::bit_cast<float>((h(int(2 * k)) & 0xFFFFu) | ((h(int(2 * k + 1)) & 0xFFFFu) << 16));
        }
        break;
    case 0x38: case 0x39: {                     // vuc2i / vc2i: 4 bytes of one word -> 4 ints
        std::uint32_t word = u32(0); outn = 4;
        for (int i = 0; i < 4; i++) {
            std::uint32_t b = (word >> (8 * i)) & 0xFFu;
            out[i] = std::bit_cast<float>(op == 0x38 ? ((b * 0x01010101u) >> 1) : (b << 24));
        }
        break;
    }
    case 0x3A: case 0x3B:                       // vus2i / vs2i: halfwords -> ints
        outn = std::min(4u, n * 2);
        for (std::uint32_t k = 0; k < outn; k++) {
            std::uint32_t h = (u32(int(k / 2)) >> (16 * (k & 1))) & 0xFFFFu;
            out[k] = std::bit_cast<float>(op == 0x3A ? (h << 15) : (h << 16));
        }
        break;
    case 0x32:                                  // vf2h: floats -> packed halves
        outn = n / 2;
        for (std::uint32_t k = 0; k < outn; k++)
            out[k] = std::bit_cast<float>(std::uint32_t(f2h(in[2 * k])) | (std::uint32_t(f2h(in[2 * k + 1])) << 16));
        break;
    case 0x33:                                  // vh2f: packed halves -> floats
        outn = std::min(4u, n * 2);
        for (std::uint32_t k = 0; k < outn; k++) out[k] = h2f(std::uint16_t(u32(int(k / 2)) >> (16 * (k & 1))));
        break;
    }
    c.write_vfpu_vector(out, vd, std::max(outn, 1u));
}

// Executes one handled instruction word; does not change ctx.pc.
bool exec_word(AllegrexContext &c, std::uint32_t w) {
    std::uint32_t op = op6(w), vd = w & 0x7Fu, vs = (w >> 8) & 0x7Fu, n = vlen(w);
    float out[4]{};
    if (op >= 0x32) { convert(c, op, vs, vd, n); reset_prefixes(c); return true; }
    switch (op) {
    case 0x20: {                              // vrnds.s S: seed
        float sv = c.vfpu[AllegrexContext::vfpu_scalar_index(vs)];
        g_rng = std::bit_cast<std::uint32_t>(sv);
        if (!g_rng) g_rng = 0x12345678u;
        reset_prefixes(c);
        return true;
    }
    case 0x21: for (std::uint32_t i = 0; i < n; i++) out[i] = std::bit_cast<float>(rng_next()); break;   // vrndi
    case 0x22:                                // vrndf1: [1,2)
        for (std::uint32_t i = 0; i < n; i++) out[i] = std::bit_cast<float>(0x3F800000u | (rng_next() >> 9));
        break;
    case 0x23:                                // vrndf2: [2,4)
        for (std::uint32_t i = 0; i < n; i++) out[i] = std::bit_cast<float>(0x40000000u | (rng_next() >> 9));
        break;
    default:
        return false;
    }
    c.write_vfpu_vector_with_destination_prefix(out, vd, n);
    reset_prefixes(c);
    return true;
}

// Interpreter path: a host function registered at the instruction's address.
void execute(Runtime &rt, AllegrexContext &c) {
    if (!exec_word(c, rt.memory().load32(c.pc))) { rt.stop("vfpu_ext: unexpected instruction"); return; }
    c.pc += 4;
}

// AOT path: generated code offers unlowered instructions to this hook and
// continues inline (no dispatcher round trip) when it returns true.
bool on_extension(Runtime &, AllegrexContext &c, std::uint32_t, std::uint32_t w) {
    return handled(w) && exec_word(c, w);
}

bool is_branch(std::uint32_t w) {
    std::uint32_t op = w >> 26;
    if (op == 0 && ((w & 0x3F) == 0x08 || (w & 0x3F) == 0x09)) return true;
    return op == 1 || (op >= 2 && op <= 7) || (op >= 0x14 && op <= 0x17) ||
           (op == 0x11 && ((w >> 21) & 0x1F) == 8) || (op == 0x12 && ((w >> 21) & 0x1F) == 8);
}

bool on_unsupported(Runtime &rt, AllegrexContext &, std::uint32_t pc, std::uint32_t w) {
    if (!handled(w)) return false;
    if (is_branch(rt.memory().load32(pc - 4))) {
        std::fprintf(stderr, "[vfpu_ext] %08X at %08X is in a delay slot; not supported\n", w, pc);
        return false;
    }
    if (!rt.has_function(pc)) rt.register_function(pc, &execute, "vfpu_ext");
    return true;
}

}  // namespace

void install_vfpu_ext() {
    psprecomp::set_runtime_unsupported_hook(&on_unsupported);   // interpreter
    psprecomp::set_runtime_extension_hook(&on_extension);       // generated code (framework patch 03)
}

// The generator's state lives on the host, not in guest RAM: the 60 fps extra
// draw saves and restores it with RAM, or a draw that rolls a random number
// (a flicker, a particle) changes what the game logic rolls next.
std::uint32_t vfpu_rng_state() { return g_rng; }
void vfpu_rng_set(std::uint32_t state) { g_rng = state; }
std::uint64_t vfpu_rng_calls() { return g_rng_calls; }

}  // namespace aljibaxc
