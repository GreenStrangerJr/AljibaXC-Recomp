// SPDX-License-Identifier: GPL-2.0-or-later
// Copy-on-write snapshot of a guest RAM range: only the pages written while it
// is active are saved (page protection), restore() puts them back. See the .cpp.
#pragma once
#include <psprecomp/runtime.hpp>
#include <cstdint>
#include <vector>
namespace aljibaxc {
class CowSnapshot {
public:
    bool begin(psprecomp::Runtime &rt, std::uint32_t guest, std::uint32_t size);   // false: not available
    std::size_t restore();          // undo the writes; returns the number of pages restored
    void abandon();                 // keep the writes
    bool active() const { return active_; }
    static std::uint8_t *host_ram(psprecomp::Runtime &rt, std::uint32_t guest_base);
    // Totals since start: snapshots, pages saved by a write fault, pages saved up front (learned from
    // earlier snapshots; of them presaved_changed really changed), and time in begin()/restore().
    struct Stats { std::uint64_t draws = 0, faulted = 0, presaved = 0, presaved_changed = 0; double begin_ms = 0, restore_ms = 0; };
    static const Stats &stats();
    // Diagnostics: log the 32-bit values changed since begin() (guest address,
    // old and new value, also as floats), at most max_lines lines. Call before restore().
    void log_changes(unsigned max_lines, const char *tag = "dirty") const;
    // Diagnostics: one line per written page (guest address, changed values), then
    // every changed value inside [detail_lo, detail_hi).
    void log_pages_and_range(std::uint32_t detail_lo, std::uint32_t detail_hi, const char *tag) const;
private:
    bool active_ = false;
    std::vector<std::uint8_t> head_, tail_;
    std::uintptr_t head_at_ = 0, tail_at_ = 0;
};
}
