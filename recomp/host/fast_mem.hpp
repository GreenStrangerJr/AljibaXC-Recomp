// SPDX-License-Identifier: GPL-2.0-or-later
// Host-side reads of guest RAM for code that walks a lot of it every frame (the
// 60 fps list and heap scans): the same answers as GuestMemory's contains() and
// load*(), with main RAM read straight through a pointer instead of an
// out-of-line call that resolves the region each time. Anything outside main RAM
// (EDRAM, the scratchpad, invalid addresses) goes to GuestMemory as before.
// A Claude-side profile (2026-12-04, Stage 1 replay) had GuestMemory::load32 at a
// third of the host's time outside the renderer.
#pragma once
#include <psprecomp/runtime.hpp>
#include <bit>
#include <cstdint>
#include <cstring>

namespace aljibaxc {

static_assert(std::endian::native == std::endian::little, "FastMem reads guest words as host words");

class FastMem {
public:
    explicit FastMem(psprecomp::Runtime &rt) : m_(rt.memory()), size_(m_.size()) {
        ram_ = m_.raw_pointer(kRam, size_);
    }
    explicit FastMem(psprecomp::GuestMemory &m) : m_(m), size_(m.size()) { ram_ = m_.raw_pointer(kRam, size_); }

    bool contains(std::uint32_t a, std::size_t n = 1) const {
        if (const std::uint8_t *p = at(a, n)) return (void)p, true;
        return m_.contains(a, n);
    }
    std::uint32_t load32(std::uint32_t a) const {
        if (const std::uint8_t *p = at(a, 4)) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
        return m_.load32(a);
    }
    std::uint16_t load16(std::uint32_t a) const {
        if (const std::uint8_t *p = at(a, 2)) { std::uint16_t v; std::memcpy(&v, p, 2); return v; }
        return m_.load16(a);
    }
    std::uint8_t load8(std::uint32_t a) const {
        if (const std::uint8_t *p = at(a, 1)) return *p;
        return m_.load8(a);
    }
    float loadf(std::uint32_t a) const { return std::bit_cast<float>(load32(a)); }
    psprecomp::GuestMemory &memory() const { return m_; }

private:
    static constexpr std::uint32_t kRam = 0x08000000u;
    // Main RAM through the pointer (the same canonical address GuestMemory uses), or null.
    const std::uint8_t *at(std::uint32_t a, std::size_t n) const {
        const std::uint32_t c = a & 0x1FFFFFFFu;
        if (!ram_ || c < kRam || std::size_t(c - kRam) + n > size_) return nullptr;
        return ram_ + (c - kRam);
    }
    psprecomp::GuestMemory &m_;
    std::size_t size_;
    const std::uint8_t *ram_ = nullptr;
};

}  // namespace aljibaxc
