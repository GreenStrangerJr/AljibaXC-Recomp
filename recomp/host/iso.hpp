// SPDX-License-Identifier: GPL-2.0-or-later
// Minimal ISO 9660 reader for PSP UMD images (2048-byte sectors).
#pragma once
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace aljibaxc {

class IsoImage {
public:
    static constexpr std::uint32_t kSector = 2048;
    struct Entry {
        std::string name;        // without the ";1" version suffix
        std::uint32_t lba{};     // first sector
        std::uint32_t size{};    // bytes
        bool dir{};
    };

    bool open(const std::string &path);
    void close();
    bool is_open() const { return f_ != nullptr; }
    std::uint32_t sectors() const { return sectors_; }

    // Path relative to the disc root ("PSP_GAME/USRDIR/x.res"), case-insensitive.
    std::optional<Entry> lookup(const std::string &path) const;
    std::vector<Entry> list(const Entry &dir) const;
    const Entry &root() const { return root_; }

    // Read `n` bytes at absolute byte offset; returns bytes read.
    std::size_t read(std::uint64_t offset, void *dst, std::size_t n) const;

    ~IsoImage();

private:
    std::FILE *f_{};
    const std::uint8_t *map_{};                    // the whole image mapped (POSIX), or null
    std::uint64_t map_size_{};
    Entry root_{};
    std::uint32_t sectors_{};
};

IsoImage &iso();

// Diagnostics: time spent in IsoImage::read and the number of reads.
extern std::uint64_t g_iso_read_us, g_iso_reads;

}  // namespace aljibaxc
