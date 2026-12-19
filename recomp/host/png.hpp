// SPDX-License-Identifier: GPL-2.0-or-later
// Minimal PNG writer (uncompressed deflate) for screenshots and tests.
#pragma once
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace aljibaxc {
inline bool write_png(const std::string &path, const std::uint32_t *rgba, int w, int h) {
    auto crc = [](const std::uint8_t *d, std::size_t n, std::uint32_t c = 0xFFFFFFFFu) {
        for (std::size_t i = 0; i < n; i++) { c ^= d[i]; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
        return c;
    };
    std::vector<std::uint8_t> raw;
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        for (int x = 0; x < w; x++) { std::uint32_t c = rgba[y * w + x]; for (int k = 0; k < 4; k++) raw.push_back(std::uint8_t(c >> (8 * k))); }
    }
    std::vector<std::uint8_t> z{0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::size_t p = 0; p < raw.size();) {
        std::size_t n = std::min<std::size_t>(65535, raw.size() - p);
        z.push_back(p + n == raw.size()); z.push_back(std::uint8_t(n)); z.push_back(std::uint8_t(n >> 8));
        z.push_back(std::uint8_t(~n)); z.push_back(std::uint8_t(~n >> 8));
        for (std::size_t i = 0; i < n; i++) { z.push_back(raw[p + i]); a = (a + raw[p + i]) % 65521; b = (b + a) % 65521; }
        p += n;
    }
    std::uint32_t ad = (b << 16) | a;
    for (int k = 3; k >= 0; k--) z.push_back(std::uint8_t(ad >> (8 * k)));
    std::ofstream f(path, std::ios::binary);
    auto be32 = [&](std::uint32_t v) { for (int k = 3; k >= 0; k--) f.put(char(v >> (8 * k))); };
    auto chunk = [&](const char *t, const std::vector<std::uint8_t> &d) {
        be32(std::uint32_t(d.size()));
        std::vector<std::uint8_t> td(t, t + 4); td.insert(td.end(), d.begin(), d.end());
        f.write(reinterpret_cast<const char *>(td.data()), std::streamsize(td.size()));
        be32(~crc(td.data(), td.size()));
    };
    f.write("\x89PNG\r\n\x1a\n", 8);
    std::vector<std::uint8_t> ih(13);
    for (int k = 0; k < 4; k++) { ih[k] = std::uint8_t(w >> (24 - 8 * k)); ih[4 + k] = std::uint8_t(h >> (24 - 8 * k)); }
    ih[8] = 8; ih[9] = 6;
    chunk("IHDR", ih); chunk("IDAT", z); chunk("IEND", {});
    return bool(f);
}
}  // namespace aljibaxc
