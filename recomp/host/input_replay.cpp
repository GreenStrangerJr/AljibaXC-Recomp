// SPDX-License-Identifier: GPL-2.0-or-later
#include "input_replay.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <vector>
#include <chrono>
#include <string>

namespace aljibaxc {
namespace {

struct Entry { std::uint64_t read; std::uint32_t buttons; std::uint8_t lx, ly; std::uint32_t vcount, check; };
struct Mark { std::uint64_t read; std::string label; };
struct Warp { std::uint64_t read; int area; bool keep; };
struct Give { std::uint64_t read; int code; };

std::FILE *g_rec = nullptr;
bool g_replay = false, g_finished = false;
std::vector<Entry> g_entries;
std::vector<Mark> g_marks;
std::vector<Warp> g_warps;
std::size_t g_next_warp = 0;
std::string (*g_warp_request)(int, bool) = nullptr;
std::vector<Give> g_gives;
std::size_t g_next_give = 0;
std::string (*g_give)(int) = nullptr;
std::uint64_t g_end = 0, g_read = 0;
std::uint64_t g_until = 0; bool g_take_over = false;   // --replay-until: the pad read the player takes over at
void (*g_take_over_hook)() = nullptr;
std::size_t g_next = 0;
Entry g_cur{0, 0, 128, 128, 0, 0};
Entry g_last_written{~0ull, ~0u, 0, 0, 0, 0};
long g_max_drift = 0;
unsigned g_mismatches = 0;
std::uint64_t g_first_mismatch = 0;
// Slow frames: pad reads come about once per vblank (16.7 ms); a longer gap
// means the host fell behind (the game slowed down). Listed in the summary;
// ALJIBAXC_TRACE_SLOW=1 also prints each one as it happens (also without a replay).
std::chrono::steady_clock::time_point g_last_time{};
std::vector<std::pair<std::uint64_t, double>> g_slow;
double g_slow_total = 0;
void note_time(std::uint64_t read) {
    static const bool live = std::getenv("ALJIBAXC_TRACE_SLOW") != nullptr;
    const auto now = std::chrono::steady_clock::now();
    if (g_last_time.time_since_epoch().count() != 0 && (g_replay || live)) {
        const double ms = std::chrono::duration<double, std::milli>(now - g_last_time).count();
        if (ms > 25.0) {
            g_slow.emplace_back(read, ms);
            g_slow_total += ms - 16.7;
            if (live) std::fprintf(stderr, "[slow] pad read %llu came %.1f ms after the previous one\n", static_cast<unsigned long long>(read), ms);
        }
    }
    g_last_time = now;
}

}  // namespace

bool input_record_start(const std::string &path) {
    g_rec = std::fopen(path.c_str(), "w");
    if (!g_rec) { std::fprintf(stderr, "[replay] cannot write the recording %s\n", path.c_str()); return false; }
    std::fprintf(g_rec, "DXC input recording 1\n");
    std::fprintf(stderr, "[replay] recording the controller to %s\n", path.c_str());
    return true;
}

bool input_replay_start(const std::string &path) {
    std::ifstream in(path);
    std::string line;
    if (!in || !std::getline(in, line) || line.rfind("DXC input recording", 0) != 0) {
        std::fprintf(stderr, "[replay] %s is not an input recording\n", path.c_str());
        return false;
    }
    while (std::getline(in, line)) {
        std::istringstream s(line);
        std::string first;
        s >> first;
        if (first == "end") { s >> g_end; continue; }
        if (first == "warp") {
            Warp w{}; int keep = 1;
            s >> w.read >> w.area >> keep;
            w.keep = keep != 0;
            g_warps.push_back(w);
            continue;
        }
        if (first == "subweapon") {
            Give g{};
            s >> g.read >> g.code;
            g_gives.push_back(g);
            continue;
        }
        if (first == "mark") {
            Mark m{};
            s >> m.read;
            std::getline(s >> std::ws, m.label);
            g_marks.push_back(m);
            continue;
        }
        Entry e{};
        unsigned lx = 128, ly = 128;
        e.read = std::strtoull(first.c_str(), nullptr, 10);
        s >> std::hex >> e.buttons >> std::dec >> lx >> ly >> e.vcount >> std::hex >> e.check;
        e.lx = std::uint8_t(lx); e.ly = std::uint8_t(ly);
        g_entries.push_back(e);
    }
    if (g_end == 0 && !g_entries.empty()) g_end = g_entries.back().read + 1;
    g_replay = true;
    std::fprintf(stderr, "[replay] playing %s: %zu changes, %llu pad reads, %zu marks%s\n", path.c_str(), g_entries.size(),
                 static_cast<unsigned long long>(g_end), g_marks.size(),
                 g_warps.empty() ? "" : (", " + std::to_string(g_warps.size()) + " warps").c_str());
    for (const Warp &w : g_warps)
        std::fprintf(stderr, "[replay]   warp at pad read %llu: area %d%s\n", static_cast<unsigned long long>(w.read), w.area,
                     w.keep ? "" : " (save progress not kept)");
    for (std::size_t i = 0; i < g_marks.size(); i++)
        std::fprintf(stderr, "[replay]   mark m%zu at pad read %llu: %s\n", i + 1, static_cast<unsigned long long>(g_marks[i].read),
                     g_marks[i].label.c_str());
    return true;
}

bool input_replay_until(const std::string &point) {
    if (!g_replay) return false;
    std::uint64_t at = 0;
    if (point == "end") at = g_end;
    else if (!point.empty() && (point[0] == 'm' || point[0] == 'M')) {
        char *rest = nullptr;
        const unsigned long n = std::strtoul(point.c_str() + 1, &rest, 10);
        if (n == 0 || n > g_marks.size()) {
            std::fprintf(stderr, "[replay] --replay-until %s: the recording has %zu marks\n", point.c_str(), g_marks.size());
            return false;
        }
        at = g_marks[n - 1].read;
        // "m1-5s": five seconds (300 vblanks) before the mark, by the recorded vblank counts.
        if (rest && *rest == '-') {
            const double seconds = std::strtod(rest + 1, nullptr);
            std::uint32_t v_mark = 0;
            for (const Entry &e : g_entries) if (e.read <= at) v_mark = e.vcount;
            const double target = double(v_mark) - seconds * 60.0;
            std::uint64_t before = 0;
            for (const Entry &e : g_entries) if (double(e.vcount) <= target) before = e.read;
            at = before;
        }
    } else {
        char *rest = nullptr;
        at = std::strtoull(point.c_str(), &rest, 10);
        if (point.empty() || (rest && *rest)) {
            std::fprintf(stderr, "[replay] --replay-until %s: give a pad read, mN (a mark), mN-Ss (S seconds before it) or end\n", point.c_str());
            return false;
        }
    }
    if (at > g_end) at = g_end;
    g_until = at; g_take_over = true;
    std::fprintf(stderr, "[replay] the controls are handed over at pad read %llu\n", static_cast<unsigned long long>(at));
    return true;
}

void input_replay_on_take_over(void (*hook)()) { g_take_over_hook = hook; }

void input_mark(const std::string &label) {
    const std::uint64_t r = g_read;
    if (g_rec) {
        std::fprintf(g_rec, "mark %llu %s\n", static_cast<unsigned long long>(r), label.c_str());
        std::fflush(g_rec);
    }
    std::fprintf(stderr, "[mark] pad read %llu: %s%s\n", static_cast<unsigned long long>(r), label.c_str(),
                 g_rec ? " (in the recording)" : "");
}

void input_note_warp(int area, bool keep_save) {
    if (g_rec) {
        std::fprintf(g_rec, "warp %llu %d %d\n", static_cast<unsigned long long>(g_read), area, keep_save ? 1 : 0);
        std::fflush(g_rec);
    }
    std::fprintf(stderr, "[warp] before pad read %llu: area %d%s\n", static_cast<unsigned long long>(g_read), area,
                 g_rec ? " (in the recording)" : "");
}

void input_replay_on_warp(std::string (*request)(int, bool)) { g_warp_request = request; }

void input_note_subweapon(int code) {
    if (g_rec) {
        std::fprintf(g_rec, "subweapon %llu %d\n", static_cast<unsigned long long>(g_read), code);
        std::fflush(g_rec);
    }
    std::fprintf(stderr, "[subweapon] before pad read %llu: %d%s\n", static_cast<unsigned long long>(g_read), code,
                 g_rec ? " (in the recording)" : "");
}

void input_replay_on_subweapon(std::string (*give)(int)) { g_give = give; }

bool input_replay_active() { return g_replay; }
bool input_replay_finished() { return g_finished; }
std::uint64_t input_replay_reads() { return g_read; }

void input_replay_filter(std::uint32_t &buttons, std::uint8_t &lx, std::uint8_t &ly, std::uint32_t vcount, std::uint32_t check) {
    const std::uint64_t r = g_read;
    // Warps asked for before this read (g_read still r: a replay with --record writes
    // them at the same read). Recorded ones while replaying; the test one otherwise.
    if (g_replay && !(g_take_over && r >= g_until)) {
        while (g_next_warp < g_warps.size() && g_warps[g_next_warp].read <= r) {
            const Warp &w = g_warps[g_next_warp++];
            const std::string why = g_warp_request ? g_warp_request(w.area, w.keep) : std::string("no warp in this program");
            if (!why.empty())
                std::fprintf(stderr, "[replay] the recorded warp to area %d at pad read %llu was refused: %s (the replay will drift)\n",
                             w.area, static_cast<unsigned long long>(w.read), why.c_str());
        }
    } else {
        // Tests (ALJIBAXC_WARP_AT=READ:AREA): the warp the F5 pause would ask for, before
        // pad read READ, without the window (headless); recorded like a clicked one.
        static const std::pair<std::uint64_t, int> warp_at = [] {
            unsigned long long rd = 0; int area = -1;
            if (const char *e = std::getenv("ALJIBAXC_WARP_AT")) std::sscanf(e, "%llu:%d", &rd, &area);
            return std::pair<std::uint64_t, int>(rd, area);
        }();
        if (warp_at.second >= 0 && r == warp_at.first && g_warp_request) {
            const std::string why = g_warp_request(warp_at.second, true);
            if (!why.empty()) std::fprintf(stderr, "[warp] ALJIBAXC_WARP_AT: refused at pad read %llu: %s\n", static_cast<unsigned long long>(r), why.c_str());
        }
    }
    // Sub-weapons given in the F5 pause, the same way; and for tests,
    // ALJIBAXC_SUBWEAPON_AT=READ:CODE (with or without a replay).
    if (g_replay && !(g_take_over && r >= g_until))
        while (g_next_give < g_gives.size() && g_gives[g_next_give].read <= r) {
            const Give &g = g_gives[g_next_give++];
            const std::string why = g_give ? g_give(g.code) : std::string("no sub-weapons in this program");
            if (!why.empty())
                std::fprintf(stderr, "[replay] the recorded sub-weapon %d at pad read %llu was refused: %s (the replay will drift)\n",
                             g.code, static_cast<unsigned long long>(g.read), why.c_str());
        }
    {
        static const std::pair<std::uint64_t, int> give_at = [] {
            unsigned long long rd = 0; int code = -1;
            if (const char *e = std::getenv("ALJIBAXC_SUBWEAPON_AT")) std::sscanf(e, "%llu:%d", &rd, &code);
            return std::pair<std::uint64_t, int>(rd, code);
        }();
        if (give_at.second >= 0 && r == give_at.first && g_give) {
            const std::string why = g_give(give_at.second);
            if (!why.empty()) std::fprintf(stderr, "[subweapon] ALJIBAXC_SUBWEAPON_AT: refused at pad read %llu: %s\n", static_cast<unsigned long long>(r), why.c_str());
        }
    }
    g_read = r + 1;
    note_time(r);
    if (g_replay && g_take_over && r >= g_until) {
        // --replay-until: from here on the player's controller (and, recording, the player's input).
        g_replay = false;
        std::fprintf(stderr, "[replay] pad read %llu reached: the controls are yours (%u state differences on the way)\n",
                     static_cast<unsigned long long>(r), g_mismatches);
        if (g_take_over_hook) g_take_over_hook();
    }
    if (g_replay) {
        while (g_next < g_entries.size() && g_entries[g_next].read <= r) {
            const Entry &e = g_entries[g_next++];
            g_cur = e;
            const long drift = long(vcount) - long(e.vcount);
            if (std::labs(drift) > std::labs(g_max_drift)) g_max_drift = drift;
            if (e.check != check) {
                if (g_mismatches++ == 0) {
                    g_first_mismatch = r;
                    std::fprintf(stderr, "[replay] the game state differs from the recording's at pad read %llu (vblank %u, recorded at %u)\n",
                                 static_cast<unsigned long long>(r), vcount, e.vcount);
                }
            }
        }
        buttons = g_cur.buttons; lx = g_cur.lx; ly = g_cur.ly;
        if (g_rec && (buttons != g_last_written.buttons || lx != g_last_written.lx || ly != g_last_written.ly)) {
            std::fprintf(g_rec, "%llu %X %u %u %u %X\n", static_cast<unsigned long long>(r), buttons, unsigned(lx), unsigned(ly), vcount, check);
            g_last_written = Entry{r, buttons, lx, ly, vcount, check};
        }
        if (r >= g_end && !g_finished && !g_take_over) {
            g_finished = true;
            std::fprintf(stderr, "[replay] recording finished at pad read %llu (vblank %u)\n", static_cast<unsigned long long>(r), vcount);
        }
        return;
    }
    if (g_rec && (buttons != g_last_written.buttons || lx != g_last_written.lx || ly != g_last_written.ly)) {
        std::fprintf(g_rec, "%llu %X %u %u %u %X\n", static_cast<unsigned long long>(r), buttons, unsigned(lx), unsigned(ly), vcount, check);
        std::fflush(g_rec);                                   // kept if the game crashes: a replay then reaches the crash
        g_last_written = Entry{r, buttons, lx, ly, vcount, check};
    }
}

namespace {
std::pair<std::uint64_t, std::uint64_t> timeline_window() {
    static const std::pair<std::uint64_t, std::uint64_t> w = [] {
        unsigned long long lo = 0, hi = 0;
        if (const char *e = std::getenv("ALJIBAXC_TRACE_TIMELINE")) std::sscanf(e, "%llu:%llu", &lo, &hi);
        return std::pair<std::uint64_t, std::uint64_t>(lo, hi);
    }();
    return w;
}
}  // namespace

bool timeline_on() {
    const auto w = timeline_window();
    return w.second > w.first && g_read >= w.first && g_read < w.second;
}

void timeline(const char *what, std::uint32_t vcount) {
    if (!timeline_on()) return;
    static const auto t0 = std::chrono::steady_clock::now();
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "[timeline] %10.2f ms  vblank %u  read %llu  %s\n", ms, vcount, static_cast<unsigned long long>(g_read), what);
}

void input_replay_close() {
    if (!g_slow.empty()) {
        std::fprintf(stderr, "[slow] %zu pad reads came late (> 25 ms after the previous; about %.0f ms lost in all):",
                     g_slow.size(), g_slow_total);
        for (std::size_t i = 0; i < g_slow.size() && i < 200; i++)
            std::fprintf(stderr, " %llu:%.0f", static_cast<unsigned long long>(g_slow[i].first), g_slow[i].second);
        std::fprintf(stderr, "\n");
    }
    if (g_rec) {
        std::fprintf(g_rec, "end %llu\n", static_cast<unsigned long long>(g_read));
        std::fclose(g_rec);
        g_rec = nullptr;
        std::fprintf(stderr, "[replay] recording saved: %llu pad reads\n", static_cast<unsigned long long>(g_read));
    }
    if (g_take_over)
        std::fprintf(stderr, "[replay] summary: replayed to pad read %llu, then played to %llu; %s\n",
                     static_cast<unsigned long long>(g_until), static_cast<unsigned long long>(g_read),
                     g_mismatches ? "the game state differed from the recording on the way: the replay drifted"
                                  : "the game state matched the recording on the way");
    else if (g_replay)
        std::fprintf(stderr, "[replay] summary: %llu of %llu pad reads played, timing drift up to %ld vblanks, %s\n",
                     static_cast<unsigned long long>(g_read), static_cast<unsigned long long>(g_end), g_max_drift,
                     g_mismatches ? ("game state differed at " + std::to_string(g_mismatches) + " points (first at read " +
                                     std::to_string(g_first_mismatch) + "): the replay drifted").c_str()
                                  : "game state matched the recording at every change");
}

}  // namespace aljibaxc
