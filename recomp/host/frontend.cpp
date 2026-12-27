// SPDX-License-Identifier: GPL-2.0-or-later
#include "frontend.hpp"
#include "release.hpp"
#include <cstring>
#include <vector>
namespace aljibaxc {
namespace {
constexpr std::uint32_t kHeapLo = 0x08A00000u, kHeapHi = 0x0A000000u;
// A task found by its vtable pointer (cached; the heap is rescanned at most twice a second).
struct TaskRef { BootAddr vtbl; std::uint32_t obj = 0; unsigned since_scan = 1000; };
TaskRef g_opening{0x08804000u + 0x002EC510u}, g_title{0x08804000u + 0x002EC7A8u}, g_player00{0x08804000u + 0x002ECB38u}, g_player01{0x08804000u + 0x002ECB8Cu};

int task_state(psprecomp::Runtime &rt, TaskRef &t) {
    auto &m = rt.memory();
    const std::uint32_t kVtbl = t.vtbl;
    std::uint32_t &g_obj = t.obj;
    if (g_obj && m.contains(g_obj, 0x34) && m.load32(g_obj) == kVtbl) return int(m.load32(g_obj + 0x30));
    g_obj = 0;
    // The game's task list (task manager 0x2EE950: first task, then +4 the next) has
    // every task: looked up there (a few microseconds), instead of scanning the heap
    // for the virtual table (22 MB, every 30th call: twice a second for the second
    // player's task, which is never there). Test harness profile, 2026-12-04.
    {
        constexpr std::uint32_t kTaskManager = 0x08804000u + 0x002EE950u;
        const std::uint32_t mgr = BootAddr(kTaskManager);
        std::uint32_t task = m.contains(mgr, 4) ? m.load32(mgr) : 0u;
        for (unsigned i = 0; i < 4096 && task && m.contains(task, 0x34); i++, task = m.load32(task + 4u))
            if (m.load32(task) == kVtbl) { g_obj = task; return int(m.load32(task + 0x30)); }
        if (task == 0u) return -1;          // the whole list read: not there
    }
    if (++t.since_scan < 30) return -1;     // the list could not be read: the old way
    t.since_scan = 0;
    // Read in place (it used to copy the 22 MB heap out first, in 1 MB pieces: a
    // second player's task, which is never there, was looked for this way twice a
    // second, every time; Test harness profile, 2026-12-04).
    if (const std::uint8_t *heap = m.raw_pointer(kHeapLo, kHeapHi - kHeapLo)) {
        for (std::size_t i = 0; i + 4 <= kHeapHi - kHeapLo; i += 4) {
            std::uint32_t v;
            std::memcpy(&v, heap + i, 4);
            if (v == kVtbl) { g_obj = kHeapLo + std::uint32_t(i); return int(m.load32(g_obj + 0x30)); }
        }
        return -1;
    }
    std::vector<std::uint8_t> buf(0x100000);
    for (std::uint32_t a = kHeapLo; a < kHeapHi; a += std::uint32_t(buf.size())) {
        if (!m.contains(a, std::uint32_t(buf.size()))) continue;
        m.copy_out(a, std::span<std::uint8_t>(buf.data(), buf.size()));
        for (std::size_t i = 0; i + 4 <= buf.size(); i += 4) {
            std::uint32_t v = buf[i] | (buf[i + 1] << 8) | (buf[i + 2] << 16) | (std::uint32_t(buf[i + 3]) << 24);
            if (v == kVtbl) { g_obj = a + std::uint32_t(i); return int(m.load32(g_obj + 0x30)); }
        }
    }
    return -1;
}
}  // namespace
int opening_state(psprecomp::Runtime &rt) { return task_state(rt, g_opening); }
int title_state(psprecomp::Runtime &rt) { return task_state(rt, g_title); }
std::uint32_t player01_object(psprecomp::Runtime &rt) { return task_state(rt, g_player01) == -1 && !g_player01.obj ? 0 : g_player01.obj; }
std::uint32_t player00_object(psprecomp::Runtime &rt) { return task_state(rt, g_player00) == -1 && !g_player00.obj ? 0 : g_player00.obj; }
}  // namespace aljibaxc
