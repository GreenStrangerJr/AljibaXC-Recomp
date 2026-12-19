// SPDX-License-Identifier: GPL-2.0-or-later
// Minimal ISO 9660 reader for PSP UMD images.
#include "iso.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstring>
#if !defined(_WIN32)
#include <sys/mman.h>
#endif

namespace aljibaxc {

IsoImage &iso() { static IsoImage i; return i; }
std::uint64_t g_iso_read_us = 0, g_iso_reads = 0;

namespace {
std::uint32_t le32(const std::uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
bool ieq(const std::string &a, const std::string &b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
        [](char x, char y) { return std::tolower((unsigned char)x) == std::tolower((unsigned char)y); });
}
}  // namespace

IsoImage::~IsoImage() { close(); }

void IsoImage::close() {
#if !defined(_WIN32)
    if (map_) munmap(const_cast<std::uint8_t *>(map_), map_size_);
#endif
    if (f_) std::fclose(f_);
    f_ = nullptr; map_ = nullptr; map_size_ = 0; sectors_ = 0; root_ = Entry{};
}

// Another image may be opened after one (Android: Choose .iso after an unusable one).
bool IsoImage::open(const std::string &path) {
    close();
    f_ = std::fopen(path.c_str(), "rb");
    if (!f_) return false;
    std::uint8_t pvd[kSector];
    if (read(16ull * kSector, pvd, kSector) != kSector || pvd[0] != 1 || std::memcmp(pvd + 1, "CD001", 5) != 0) {
        std::fclose(f_); f_ = nullptr; return false;
    }
    sectors_ = le32(pvd + 80);                    // volume space size
#if !defined(_WIN32)
    // Mapped: the game reads 2 KB at a time, each a seek and a read. On Android
    // the app's folder on the shared storage goes through FUSE, where every such
    // call is slow: loading a few MB took seconds (the Konami logo froze). The
    // mapping lets the system read ahead in large blocks.
    if (fseeko(f_, 0, SEEK_END) == 0) {
        const off_t size = ftello(f_);
        void *m = size > 0 ? mmap(nullptr, std::size_t(size), PROT_READ, MAP_SHARED, fileno(f_), 0) : MAP_FAILED;
        if (m != MAP_FAILED) {
            map_ = static_cast<const std::uint8_t *>(m); map_size_ = std::uint64_t(size);
            madvise(m, map_size_, MADV_SEQUENTIAL);
        }
    }
#endif
    const std::uint8_t *r = pvd + 156;            // root directory record
    root_ = Entry{"", le32(r + 2), le32(r + 10), true};
    return true;
}

std::size_t IsoImage::read(std::uint64_t offset, void *dst, std::size_t n) const {
    if (!f_) return 0;
    const auto t0 = std::chrono::steady_clock::now();
    struct Count {
        std::chrono::steady_clock::time_point t0;
        ~Count() {
            g_iso_read_us += std::uint64_t(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count());
            ++g_iso_reads;
        }
    } count{t0};
    if (map_) {
        if (offset >= map_size_) return 0;
        const std::size_t k = std::size_t(std::min<std::uint64_t>(n, map_size_ - offset));
        std::memcpy(dst, map_ + offset, k);
        return k;
    }
#if defined(_WIN32)
    _fseeki64(f_, std::int64_t(offset), SEEK_SET);
#else
    fseeko(f_, off_t(offset), SEEK_SET);
#endif
    return std::fread(dst, 1, n, f_);
}

std::vector<IsoImage::Entry> IsoImage::list(const Entry &dir) const {
    std::vector<Entry> out;
    std::vector<std::uint8_t> buf(dir.size);
    read(std::uint64_t(dir.lba) * kSector, buf.data(), buf.size());
    for (std::size_t p = 0; p < buf.size();) {
        std::uint8_t len = buf[p];
        if (len == 0) { p = (p / kSector + 1) * kSector; continue; }   // records never span sectors
        if (p + len > buf.size() || len < 34) break;
        const std::uint8_t *r = &buf[p];
        std::uint8_t nlen = r[32];
        std::string name(reinterpret_cast<const char *>(r + 33), nlen);
        if (!(nlen == 1 && (r[33] == 0 || r[33] == 1))) {             // skip "." and ".."
            if (auto semi = name.find(';'); semi != std::string::npos) name.resize(semi);
            if (!name.empty() && name.back() == '.') name.pop_back();
            out.push_back(Entry{name, le32(r + 2), le32(r + 10), (r[25] & 2) != 0});
        }
        p += len;
    }
    return out;
}

std::optional<IsoImage::Entry> IsoImage::lookup(const std::string &path) const {
    Entry cur = root_;
    std::size_t p = 0;
    while (p <= path.size()) {
        std::size_t q = path.find_first_of("/\\", p);
        std::string part = path.substr(p, q == std::string::npos ? std::string::npos : q - p);
        p = q == std::string::npos ? path.size() + 1 : q + 1;
        if (part.empty() || part == ".") continue;
        if (!cur.dir) return std::nullopt;
        bool found = false;
        for (const auto &e : list(cur)) if (ieq(e.name, part)) { cur = e; found = true; break; }
        if (!found) return std::nullopt;
    }
    return cur;
}

}  // namespace aljibaxc
