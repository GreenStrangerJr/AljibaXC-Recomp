// SPDX-License-Identifier: GPL-2.0-or-later
#include "postfx.hpp"
#include <algorithm>
#include <cstdlib>
namespace aljibaxc {
namespace {
inline int luma(std::uint32_t c) { return int((c & 255) * 77 + ((c >> 8) & 255) * 150 + ((c >> 16) & 255) * 29) >> 8; }
inline std::uint32_t mix3(std::uint32_t c, std::uint32_t a, std::uint32_t b) {   // (3c + a + b) / 5 per channel
    std::uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) {
        unsigned v = (3 * ((c >> s) & 255) + ((a >> s) & 255) + ((b >> s) & 255)) / 5;
        r |= (v & 255) << s;
    }
    return r;
}
}  // namespace
void smooth_edges(const std::uint32_t *px, int w, int h, std::vector<std::uint32_t> &out) {
    out.assign(px, px + std::size_t(w) * std::size_t(h));
    for (int y = 1; y + 1 < h; y++) {
        const std::uint32_t *row = px + std::size_t(y) * std::size_t(w);
        for (int x = 1; x + 1 < w; x++) {
            const std::uint32_t c = row[x], n = row[x - w], s = row[x + w], e = row[x + 1], wv = row[x - 1];
            const int lc = luma(c), ln = luma(n), ls = luma(s), le = luma(e), lw = luma(wv);
            const int mx = std::max({lc, ln, ls, le, lw}), mn = std::min({lc, ln, ls, le, lw});
            if (mx - mn < std::max(64, mx / 3)) continue;          // only strong edges, not texture detail
            const int horiz = std::abs(ln + ls - 2 * lc), vert = std::abs(le + lw - 2 * lc);
            // A clear edge runs one way: across-contrast well above along-contrast (noise and corners are left alone).
            if (horiz >= 2 * vert) out[std::size_t(y) * std::size_t(w) + std::size_t(x)] = mix3(c, n, s);
            else if (vert >= 2 * horiz) out[std::size_t(y) * std::size_t(w) + std::size_t(x)] = mix3(c, e, wv);
        }
    }
}
}  // namespace aljibaxc
