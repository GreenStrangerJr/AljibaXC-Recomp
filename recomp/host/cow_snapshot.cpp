// SPDX-License-Identifier: GPL-2.0-or-later
// Copy-on-write snapshot of a guest RAM range (60 fps: the extra draw's
// changes are undone afterwards).
//
// The range is made read-only; the first write to each page faults, the
// handler saves that page's contents and makes it writable, and the write is
// retried. restore() copies back only the pages that were written, so the
// cost follows what the draw touched (a few hundred KB) instead of the whole
// 24 MiB range. Falls back (begin() returns false) when the host RAM pointer
// cannot be verified or protection is unavailable.
//
// Learning (AljibaXC, Android by default; ALJIBAXC_COW_LEARN=1/0 forces it on/off): the
// pages an extra draw writes are nearly the same every frame (display lists, stack,
// effect pools). Each page written in one of the last kLearnWindow snapshots is saved
// at begin() with a plain copy and left writable, so only a page not seen before
// faults. A fault costs a signal (SIGSEGV), a page copy, an mprotect and a sigreturn;
// on a slow phone that was the largest single cost besides the lists (docs/PERFORMANCE.md).
// restore() copies back only the pre-saved pages that really changed (memcmp).
#include "cow_snapshot.hpp"
#include "release.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#else
#include <signal.h>
#include <sys/mman.h>
#include <unistd.h>
#endif

namespace aljibaxc {
namespace {
constexpr BootAddr kListsLo = 0x08AF3640u, kListsHi = 0x08B73840u;   // BOOT.BIN's display-list buffers (release.hpp)
std::uintptr_t g_lo = 0, g_hi = 0;            // protected range (page aligned)
std::uintptr_t g_ram_host = 0;                 // host address of guest 0x08000000
std::size_t g_page = 4096;
// Android (arm64) tags heap pointers in their top byte (the RAM pointer is
// 0xB4...), but a fault reports the address without it: ranges are compared
// untagged, pages are touched through the tagged pointer.
#if defined(__aarch64__)
constexpr std::uintptr_t kTagMask = std::uintptr_t(0xFF) << 56;
#else
constexpr std::uintptr_t kTagMask = 0;
#endif
std::uintptr_t g_tag = 0;                      // the RAM pointer's top byte
std::vector<std::uint8_t> g_pool;              // saved page contents
std::vector<std::uintptr_t> g_dirty;           // saved pages, in order
std::vector<std::uint8_t> g_saved_flag;        // per page: already saved
std::atomic<std::size_t> g_count{0};
std::atomic_flag g_lock = ATOMIC_FLAG_INIT;
std::atomic<bool> g_active{false};
bool g_installed = false;
// Learning: per page, the serial of the last snapshot that changed it (0: never); the pages
// (ascending) to save up front; the serial of the current snapshot.
constexpr std::uint32_t kLearnWindow = 8;
std::vector<std::uint32_t> g_last_dirty;
std::vector<std::uint32_t> g_expect;
std::vector<std::uint32_t> g_plan;             // g_expect with its small gaps filled (fewer mprotect calls)
constexpr std::uint32_t kGapFill = 8;          // gaps of up to this many pages are saved too: a 4 KiB copy is far cheaper than an mprotect
std::uint32_t g_serial = 0;
std::size_t g_presaved = 0;                    // pages saved up front in the active snapshot (the first g_presaved entries)
CowSnapshot::Stats g_stats;
using StatClock = std::chrono::steady_clock;
double ms_since(StatClock::time_point t) { return std::chrono::duration<double, std::milli>(StatClock::now() - t).count(); }
bool learning() {
    static const bool on = [] {
        const char *e = std::getenv("ALJIBAXC_COW_LEARN");
        if (e && *e) return *e == '1';
#if defined(__ANDROID__)
        return true;
#else
        return false;
#endif
    }();
    return on;
}

bool protect(std::uintptr_t a, std::size_t n, bool writable) {
#ifdef _WIN32
    DWORD old;
    return VirtualProtect(reinterpret_cast<void *>(a), n, writable ? PAGE_READWRITE : PAGE_READONLY, &old) != 0;
#else
    return mprotect(reinterpret_cast<void *>(a), n, writable ? (PROT_READ | PROT_WRITE) : PROT_READ) == 0;
#endif
}

// Returns true when the fault was a first write into the protected range (handled).
bool on_write_fault(std::uintptr_t addr) {
    addr &= ~kTagMask;
    if (!g_active.load(std::memory_order_acquire) || addr < (g_lo & ~kTagMask) || addr >= (g_hi & ~kTagMask)) return false;
    const std::uintptr_t page = (addr & ~(std::uintptr_t(g_page) - 1)) | g_tag;
    const std::size_t idx = (page - g_lo) / g_page;
    while (g_lock.test_and_set(std::memory_order_acquire)) {}
    if (!g_saved_flag[idx]) {
        const std::size_t k = g_count.load(std::memory_order_relaxed);
        std::memcpy(g_pool.data() + k * g_page, reinterpret_cast<const void *>(page), g_page);
        g_dirty[k] = page;
        g_saved_flag[idx] = 1;
        g_count.store(k + 1, std::memory_order_relaxed);
        protect(page, g_page, true);
    }
    g_lock.clear(std::memory_order_release);
    return true;
}

#ifdef _WIN32
LONG CALLBACK veh(EXCEPTION_POINTERS *e) {
    if (e->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && e->ExceptionRecord->NumberParameters >= 2 &&
        e->ExceptionRecord->ExceptionInformation[0] == 1 &&
        on_write_fault(std::uintptr_t(e->ExceptionRecord->ExceptionInformation[1])))
        return EXCEPTION_CONTINUE_EXECUTION;
    return EXCEPTION_CONTINUE_SEARCH;
}
#else
struct sigaction g_prev_segv{}, g_prev_bus{};
void handler(int sig, siginfo_t *si, void *uc) {
    if (on_write_fault(std::uintptr_t(si->si_addr))) return;
    struct sigaction &prev = sig == SIGSEGV ? g_prev_segv : g_prev_bus;   // not ours: previous behaviour
    if (prev.sa_flags & SA_SIGINFO) { if (prev.sa_sigaction) { prev.sa_sigaction(sig, si, uc); return; } }
    else if (prev.sa_handler != SIG_DFL && prev.sa_handler != SIG_IGN) { prev.sa_handler(sig); return; }
    signal(sig, SIG_DFL);                                            // re-raise with the default action
}
#endif

bool install() {
    if (g_installed) return true;
#ifdef _WIN32
    SYSTEM_INFO si; GetSystemInfo(&si); g_page = si.dwPageSize;
    if (!AddVectoredExceptionHandler(1, veh)) return false;
#else
    g_page = std::size_t(sysconf(_SC_PAGESIZE));
    struct sigaction sa{};
    sa.sa_sigaction = handler;
    sa.sa_flags = SA_SIGINFO | SA_NODEFER;
    sigemptyset(&sa.sa_mask);
    if (sigaction(SIGSEGV, &sa, &g_prev_segv) != 0) return false;
    sigaction(SIGBUS, &sa, &g_prev_bus);
#endif
    g_installed = true;
    return true;
}
}  // namespace

std::uint8_t *CowSnapshot::host_ram(psprecomp::Runtime &rt, std::uint32_t guest_base) {
    // The compiled code's fast-path view carries the RAM pointer as its second field;
    // verified against the memory accessors before use.
    auto view = rt.memory().aot_fast_view();
    std::uint8_t *p = nullptr;
    std::memcpy(&p, reinterpret_cast<const char *>(&view) + sizeof(void *), sizeof p);
    if (!p) return nullptr;
    auto &m = rt.memory();
    const std::uint32_t probes[] = {0x08800000u, 0x08804000u, 0x08A00010u, 0x09000020u, 0x09800030u};
    for (std::uint32_t a : probes) {
        if (!m.contains(a, 4)) return nullptr;
        const std::uint32_t was = m.load32(a);
        m.store32(a, was ^ 0x5A5AA5A5u);                         // distinct value through the accessor
        std::uint32_t seen; std::memcpy(&seen, p + (a - guest_base), 4);
        m.store32(a, was);
        if (seen != (was ^ 0x5A5AA5A5u)) return nullptr;
    }
    return p;
}

const CowSnapshot::Stats &CowSnapshot::stats() { return g_stats; }

bool CowSnapshot::begin(psprecomp::Runtime &rt, std::uint32_t guest, std::uint32_t size) {
    const StatClock::time_point t0 = StatClock::now();
    static std::uint8_t *ram = host_ram(rt, 0x08000000u);
    static bool ok = ram && install();
    if (!ok) return false;
    g_ram_host = std::uintptr_t(ram);
    g_tag = g_ram_host & kTagMask;
    const std::uintptr_t lo = std::uintptr_t(ram + (guest - 0x08000000u));
    const std::uintptr_t hi = lo + size;
    g_lo = (lo + g_page - 1) & ~(std::uintptr_t(g_page) - 1);
    g_hi = hi & ~(std::uintptr_t(g_page) - 1);
    head_.assign(reinterpret_cast<const std::uint8_t *>(lo), reinterpret_cast<const std::uint8_t *>(g_lo));
    tail_.assign(reinterpret_cast<const std::uint8_t *>(g_hi), reinterpret_cast<const std::uint8_t *>(hi));
    head_at_ = lo; tail_at_ = g_hi;
    const std::size_t pages = (g_hi - g_lo) / g_page;
    if (g_pool.size() < pages * g_page) { g_pool.resize(pages * g_page); g_dirty.resize(pages); }
    g_saved_flag.assign(pages, 0);
    g_count.store(0);
    g_presaved = 0;
    const bool learn = learning();
    if (learn && g_last_dirty.size() != pages) { g_last_dirty.assign(pages, 0); g_expect.clear(); }
    g_plan.clear();
    if (learn)
        for (std::size_t i = 0; i < g_expect.size(); i++) {
            if (i && g_expect[i] - g_expect[i - 1] - 1u <= kGapFill)
                for (std::uint32_t q = g_expect[i - 1] + 1u; q < g_expect[i]; q++) g_plan.push_back(q);
            g_plan.push_back(g_expect[i]);
        }
    if (learn) {                                                 // the pages written lately: saved now, no fault later
        for (std::uint32_t idx : g_plan) {
            const std::size_t k = g_presaved++;
            const std::uintptr_t page = g_lo + std::uintptr_t(idx) * g_page;
            std::memcpy(g_pool.data() + k * g_page, reinterpret_cast<const void *>(page), g_page);
            g_dirty[k] = page;
            g_saved_flag[idx] = 2;
        }
        g_count.store(g_presaved, std::memory_order_relaxed);
    }
    g_active.store(true, std::memory_order_release);
    bool protected_ok = protect(g_lo, g_hi - g_lo, false);
    for (std::size_t i = 0; protected_ok && i < g_plan.size() && learn;) {    // runs of pre-saved pages stay writable
        std::size_t j = i + 1;
        while (j < g_plan.size() && g_plan[j] == g_plan[j - 1] + 1u) ++j;
        protected_ok = protect(g_lo + std::uintptr_t(g_plan[i]) * g_page, (j - i) * g_page, true);
        i = j;
    }
    if (!protected_ok) {                                                // the caller falls back to a full copy
        protect(g_lo, g_hi - g_lo, true);
        g_active.store(false);
        g_count.store(0);
        return false;
    }
    active_ = true;
    g_stats.begin_ms += ms_since(t0);
    return true;
}

// Ends the snapshot: `undo` puts the saved pages back (restore), otherwise the changes stay (abandon).
// Either way the pages that changed feed the next snapshot's pre-save list.
static std::size_t finish_snapshot(bool undo, const std::vector<std::uint8_t> &head, const std::vector<std::uint8_t> &tail,
                                   std::uintptr_t head_at, std::uintptr_t tail_at, std::size_t page_size) {
    const std::size_t n = g_count.load();
    ++g_serial;
    std::size_t changed = 0;
    for (std::size_t k = 0; k < n; k++) {
        const std::uintptr_t page = g_dirty[k];
        const std::uint8_t *saved = g_pool.data() + k * page_size;
        const std::size_t idx = (page - g_lo) / page_size;
        if (g_saved_flag[idx] == 2 && std::memcmp(reinterpret_cast<const void *>(page), saved, page_size) == 0) continue;   // untouched
        ++changed;
        if (g_saved_flag[idx] == 2) ++g_stats.presaved_changed;
        if (undo) std::memcpy(reinterpret_cast<void *>(page), saved, page_size);
        if (learning() && idx < g_last_dirty.size()) g_last_dirty[idx] = g_serial;
    }
    if (undo) {
        std::memcpy(reinterpret_cast<void *>(head_at), head.data(), head.size());
        std::memcpy(reinterpret_cast<void *>(tail_at), tail.data(), tail.size());
    }
    if (learning()) {
        g_expect.clear();
        for (std::size_t idx = 0; idx < g_last_dirty.size(); idx++)
            if (g_last_dirty[idx] != 0u && g_serial - g_last_dirty[idx] < kLearnWindow) g_expect.push_back(std::uint32_t(idx));
    }
    ++g_stats.draws;
    g_stats.faulted += n - g_presaved;
    g_stats.presaved += g_presaved;
    return changed;
}

std::size_t CowSnapshot::restore() {
    if (!active_) return 0;
    const StatClock::time_point t0 = StatClock::now();
    protect(g_lo, g_hi - g_lo, true);                            // everything writable again
    g_active.store(false, std::memory_order_release);
    const std::size_t n = finish_snapshot(true, head_, tail_, head_at_, tail_at_, g_page);
    active_ = false;
    g_stats.restore_ms += ms_since(t0);
    return n;
}

void CowSnapshot::log_changes(unsigned max_lines, const char *tag) const {
    if (!active_) return;
    const std::size_t n = g_count.load();
    unsigned lines = 0, total = 0;
    for (std::size_t k = 0; k < n; k++) {
        const std::uint8_t *before = g_pool.data() + k * g_page;
        const std::uint8_t *now = reinterpret_cast<const std::uint8_t *>(g_dirty[k]);
        for (std::size_t o = 0; o + 4 <= g_page; o += 4) {
            std::uint32_t a, b;
            std::memcpy(&a, before + o, 4); std::memcpy(&b, now + o, 4);
            if (a == b) continue;
            const std::uint32_t guest = std::uint32_t(0x08000000u + (g_dirty[k] + o - g_ram_host));
            // Leave out the display-list buffers (built by every draw) and the stack.
            if ((guest >= kListsLo && guest < kListsHi) || guest >= 0x09F00000u) continue;
            ++total;
            if (lines >= max_lines) continue;
            float fa, fb; std::memcpy(&fa, &a, 4); std::memcpy(&fb, &b, 4);
            std::fprintf(stderr, "[%s] %08X: %08X -> %08X  (float %g -> %g)\n", tag, guest, a, b, double(fa), double(fb));
            ++lines;
        }
    }
    std::fprintf(stderr, "[%s] so far: %zu pages written, %u values changed outside lists/stack%s\n", tag, n, total,
                 total > lines ? " (list truncated)" : "");
    (void)0;
}

void CowSnapshot::log_pages_and_range(std::uint32_t detail_lo, std::uint32_t detail_hi, const char *tag) const {
    if (!active_) return;
    const std::size_t n = g_count.load();
    std::fprintf(stderr, "[%s] pages written so far (guest page: changed values):", tag);
    for (std::size_t k = 0; k < n; k++) {
        const std::uint8_t *before = g_pool.data() + k * g_page;
        const std::uint8_t *now = reinterpret_cast<const std::uint8_t *>(g_dirty[k]);
        unsigned changed = 0;
        for (std::size_t o = 0; o + 4 <= g_page; o += 4) changed += std::memcmp(before + o, now + o, 4) != 0;
        std::fprintf(stderr, " %08X:%u", std::uint32_t(0x08000000u + (g_dirty[k] - g_ram_host)), changed);
    }
    std::fprintf(stderr, "\n");
    for (std::size_t k = 0; k < n; k++) {
        const std::uint32_t page = std::uint32_t(0x08000000u + (g_dirty[k] - g_ram_host));
        if (page + g_page <= detail_lo || page >= detail_hi) continue;
        const std::uint8_t *before = g_pool.data() + k * g_page;
        const std::uint8_t *now = reinterpret_cast<const std::uint8_t *>(g_dirty[k]);
        for (std::size_t o = 0; o + 4 <= g_page; o += 4) {
            const std::uint32_t guest = page + std::uint32_t(o);
            if (guest < detail_lo || guest >= detail_hi) continue;
            std::uint32_t a, b; std::memcpy(&a, before + o, 4); std::memcpy(&b, now + o, 4);
            if (a == b) continue;
            float fa, fb; std::memcpy(&fa, &a, 4); std::memcpy(&fb, &b, 4);
            std::fprintf(stderr, "[%s]   %08X (+%#06x): %08X -> %08X (float %g -> %g)\n", tag, guest, guest - detail_lo, a, b, double(fa), double(fb));
        }
    }
}

void CowSnapshot::abandon() {                                    // keep the changes
    if (!active_) return;
    protect(g_lo, g_hi - g_lo, true);
    g_active.store(false, std::memory_order_release);
    finish_snapshot(false, head_, tail_, head_at_, tail_at_, g_page);
    active_ = false;
}
}  // namespace aljibaxc
