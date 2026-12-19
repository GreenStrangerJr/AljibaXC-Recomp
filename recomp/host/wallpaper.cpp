// SPDX-License-Identifier: GPL-2.0-or-later
// WALLPAPER TYPE 7: plain black at the sides of Rondo of Blood (PCE.ELF) and
// Peke (PEKE.ELF). The game knows types 1-6 only (index 0-5, BOOT.BIN byte
// 0x370130; its OPTIONS screen offers 7 through native_menu.cpp). The program
// started for the extras takes the index from BOOT.BIN's sceKernelLoadExec
// arguments and loads WALLPAPER/32/wp0<index+1>.tm2 from a table of six paths,
// so it never sees 6: the index it gets is 0, and that program's wallpaper files
// are served black (their pixels' colours, alpha kept).
#include "wallpaper.hpp"
#include "release.hpp"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

namespace aljibaxc {
namespace {
constexpr std::uint32_t kBootBase = 0x08804000u;
constexpr BootAddr kBootIndex = kBootBase + 0x370130u;     // BOOT.BIN: the wallpaper (0-5; 6 = ours)
constexpr BootAddr kBootFormat = kBootBase + 0x2BFC5Cu;    // BOOT.BIN: "wp0%d" (tells BOOT.BIN is running)
constexpr int kBlackIndex = 6;
bool g_black = false;
std::uint32_t g_index_addr = 0;                                 // the started program's index byte (found once)
bool g_index_searched = false;

std::uint32_t rd32(const std::vector<std::uint8_t> &m, std::size_t o) {
    return std::uint32_t(m[o]) | std::uint32_t(m[o + 1]) << 8 | std::uint32_t(m[o + 2]) << 16 | std::uint32_t(m[o + 3]) << 24;
}
}  // namespace

bool &wallpaper_black() { return g_black; }

bool wallpaper_exec_args(psprecomp::Runtime &rt, std::vector<std::uint8_t> &args) {
    auto &m = rt.memory();
    static const char kFormat[] = "wp0%d";
    for (std::size_t i = 0; i < sizeof kFormat; i++)
        if (m.load8(kBootFormat + std::uint32_t(i)) != std::uint8_t(kFormat[i])) return false;   // not BOOT.BIN
    if (m.load8(kBootIndex) != kBlackIndex) return false;
    // The arguments hold the game's settings as they are around the index: find that
    // stretch (the longest window that occurs once) and put 0 at the index.
    for (int half = 20; half >= 4; half -= 4) {
        std::vector<std::uint8_t> want;
        for (int k = -half; k < half; k++) want.push_back(m.load8(kBootIndex + std::uint32_t(k)));
        int found = -1, count = 0;
        for (std::size_t o = 0; o + want.size() <= args.size(); o++)
            if (std::equal(want.begin(), want.end(), args.begin() + std::ptrdiff_t(o))) { found = int(o); count++; }
        if (count == 1) {
            args[std::size_t(found + half)] = 0;
            std::fprintf(stderr, "[wallpaper] TYPE 7: black sides (index at argument byte %d)\n", found + half);
            return true;
        }
    }
    std::fprintf(stderr, "[wallpaper] TYPE 7: black sides (index not found in the arguments; fixed when the program starts)\n");
    return true;
}

void wallpaper_fix_index(psprecomp::Runtime &rt) {
    if (!g_black) return;
    auto &mem = rt.memory();
    if (!g_index_searched) {
        g_index_searched = true;
        // The six paths, the table of pointers to them, the code that indexes the table
        // and, just before it, the call that reads the index (lui v0, hi; jr ra; lbu v0, lo(v0)).
        const std::vector<std::uint8_t> &m = mem.bytes();
        const std::uint32_t base = psprecomp::GuestMemory::kPhysicalBase;
        std::uint32_t str[6] = {};
        for (int i = 0; i < 6; i++) {
            char name[32]; std::snprintf(name, sizeof name, "WALLPAPER/32/wp0%d.tm2", i + 1);
            const auto it = std::search(m.begin(), m.end(), name, name + std::strlen(name) + 1);
            if (it == m.end()) return;
            str[i] = base + std::uint32_t(it - m.begin());
        }
        std::uint32_t table = 0;
        for (std::size_t o = 0; o + 24 <= m.size() && !table; o += 4) {
            bool all = true;
            for (int i = 0; i < 6 && all; i++) all = rd32(m, o + 4 * std::size_t(i)) == str[i];
            if (all) table = base + std::uint32_t(o);
        }
        if (!table) return;
        for (std::size_t o = 64; o + 4 <= m.size() && !g_index_addr; o += 4) {
            const std::uint32_t ins = rd32(m, o);
            if ((ins >> 26) != 0x09 || (ins & 0xFFFF) != (table & 0xFFFF)) continue;   // addiu rt, rs, lo(table)
            for (int k = 1; k < 16; k++) {
                const std::uint32_t j = rd32(m, o - 4 * std::size_t(k));
                if ((j >> 26) != 0x03) continue;                                          // jal getter
                const std::uint32_t g = ((j & 0x3FFFFFF) << 2) | ((base + std::uint32_t(o)) & 0xF0000000u);
                if (g < base || g - base + 12 > m.size()) break;
                const std::uint32_t g0 = rd32(m, g - base), g2 = rd32(m, g - base + 8);
                if ((g0 >> 26) == 0x0F && (g2 >> 26) == 0x24)                             // lui; jr ra; lbu
                    g_index_addr = ((g0 & 0xFFFF) << 16) + std::uint32_t(std::int32_t(std::int16_t(g2 & 0xFFFF)));
                break;
            }
        }
        if (g_index_addr) std::fprintf(stderr, "[wallpaper] the program's index at %08X\n", g_index_addr);
    }
    if (g_index_addr && mem.load8(g_index_addr) >= kBlackIndex) mem.store8(g_index_addr, 0);
}

bool is_wallpaper_file(const std::string &path) {
    std::string l = path;
    for (auto &c : l) c = char(std::tolower(static_cast<unsigned char>(c)));
    return l.find("wallpaper/") != std::string::npos && l.size() > 4 && l.compare(l.size() - 4, 4, ".tm2") == 0;
}

// TIM2: every picture's colours (its palette, or its pixels when it has none) made black, alpha kept.
void blacken_tim2(std::vector<std::uint8_t> &d) {
    if (d.size() < 16 || std::memcmp(d.data(), "TIM2", 4) != 0) {
        std::fprintf(stderr, "[wallpaper] not a TIM2 file: left as it is\n");
        return;
    }
    const int pictures = d[6] | d[7] << 8;
    std::size_t p = d[5] == 1 ? 0x80 : 0x10;
    const auto black = [&](std::size_t at, std::size_t size, int type) {
        if (at + size > d.size()) return;
        const int step = type == 1 ? 2 : type == 2 ? 3 : type == 3 ? 4 : 0;
        if (!step) return;
        for (std::size_t i = at; i + std::size_t(step) <= at + size; i += std::size_t(step)) {
            if (step == 2) { d[i] = 0; d[i + 1] &= 0x80; }            // 5551: alpha bit kept
            else { d[i] = d[i + 1] = d[i + 2] = 0; }                  // RGB(A)
        }
    };
    for (int n = 0; n < pictures && p + 48 <= d.size(); n++) {
        const std::uint32_t total = rd32(d, p), clut = rd32(d, p + 4), image = rd32(d, p + 8);
        const std::size_t header = std::size_t(d[p + 12] | d[p + 13] << 8);
        const int clut_type = d[p + 18] & 0x3F, image_type = d[p + 19];
        if (clut) black(p + header + image, clut, clut_type);
        else black(p + header, image, image_type);
        if (!total) break;
        p += total;
    }
}
}  // namespace aljibaxc
