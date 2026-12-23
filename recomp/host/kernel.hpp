// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC host kernel for PSPRecomp: threads, scheduling, time, sync objects,
// callbacks and interrupts. Our own implementation of PSP kernel semantics.
#pragma once
#include <chrono>
#include "psprecomp/runtime.hpp"
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <array>

namespace aljibaxc {
using psprecomp::AllegrexContext;
using psprecomp::Runtime;
using SceUID = std::int32_t;

namespace err {
constexpr std::uint32_t kUnknownThread  = 0x80020198;
constexpr std::uint32_t kUnknownSema    = 0x80020199;
constexpr std::uint32_t kUnknownEvf     = 0x8002019A;
constexpr std::uint32_t kUnknownCb      = 0x8002019B;
constexpr std::uint32_t kSemaZero       = 0x800201A4;
constexpr std::uint32_t kSemaOverflow   = 0x800201A5;
constexpr std::uint32_t kEvfCond        = 0x800201AF;
constexpr std::uint32_t kWaitTimeout    = 0x800201A8;
constexpr std::uint32_t kWaitDelete     = 0x800201B5;
constexpr std::uint32_t kNotDormant     = 0x800201A4;
constexpr std::uint32_t kNoMemory       = 0x80020190;
}

// Addresses in the kernel area used as return sentinels (never real code).
constexpr std::uint32_t kThreadExitPc   = 0x08000100;
constexpr std::uint32_t kCallbackRetPc  = 0x08000110;
constexpr std::uint32_t kKernelStackTop = 0x08400000;   // interrupt thread stack

enum class WaitType { None, Delay, Sema, EventFlag, Sleep, ThreadEnd, Vblank, Audio };

struct Thread {
    SceUID uid{};
    std::string name;
    std::uint32_t entry{}, attr{}, stack_base{}, stack_size{}, gp{};
    int priority{};
    enum State { Dormant, Ready, Running, Waiting, Deleted } state{Dormant};
    AllegrexContext ctx{};
    // wait state
    WaitType wait{WaitType::None};
    bool wait_cb{};                 // callbacks may run during this wait
    std::uint64_t wake_at{};        // deadline (0 = none)
    std::uint32_t timeout_ptr{};    // guest u32* timeout, written on wake
    std::uint32_t poll_addr{};      // a nap in a loop until this word is 0 (Kernel::nap): woken once it is
    SceUID wait_obj{-1};
    std::uint32_t wait_bits{}, wait_mode{}, wait_out{};
    int wait_count{};
    int exit_status{};
    std::uint64_t ready_seq{};
    // callback frames
    struct Frame {
        AllegrexContext saved; State saved_state; SceUID cb;
        std::function<void(AllegrexContext &, std::uint32_t)> cont;   // set for call_guest frames
    };
    std::vector<Frame> frames;
    std::deque<std::pair<std::uint32_t, std::array<std::uint32_t, 3>>> pending_calls; // pc, a0..a2
};

struct Sema { std::string name; std::uint32_t attr{}; int count{}, max{}; std::deque<SceUID> waiters; };
struct EventFlag { std::string name; std::uint32_t attr{}, bits{}; std::deque<SceUID> waiters; };
struct Callback { std::string name; SceUID owner{}; std::uint32_t func{}, arg{}; int notify_count{}; std::uint32_t notify_arg{}; };

class Kernel {
public:
    enum class Clock { Virtual, RealTime };

    void install(Runtime &rt, std::uint32_t gp, std::uint32_t heap_start, std::uint32_t heap_end, Clock clock);
    Runtime &rt() { return *rt_; }

    // ---- results / control flow for HLE handlers ----
    static void finish(AllegrexContext &c, std::uint32_t v) { c.gpr[2] = v; c.pc = c.gpr[31]; }
    static void finish64(AllegrexContext &c, std::uint64_t v) {
        c.gpr[2] = std::uint32_t(v); c.gpr[3] = std::uint32_t(v >> 32); c.pc = c.gpr[31];
    }

    // ---- threads ----
    SceUID create_thread(const std::string &name, std::uint32_t entry, int prio, std::uint32_t stack, std::uint32_t attr);
    int start_thread(AllegrexContext &c, SceUID uid, std::uint32_t args, std::uint32_t argp);
    void exit_current(AllegrexContext &c, int status, bool remove);
    int delete_thread(SceUID uid);
    int terminate_thread(SceUID uid);
    Thread *current() { return cur_; }
    Thread *thread(SceUID uid) { auto it = threads_.find(uid); return it == threads_.end() ? nullptr : it->second.get(); }
    void set_priority(SceUID uid, int prio);
    SceUID start_main_thread(AllegrexContext &c, std::uint32_t entry, std::uint32_t args, std::uint32_t argp);

    // Block the calling thread. The HLE call returns `result` when woken.
    void block(AllegrexContext &c, WaitType w, bool allow_cb, std::uint64_t delay_us = 0, std::uint32_t timeout_ptr = 0);
    // sceKernelDelayThread(CB). With set_merge_naps, a short nap repeated in a loop that only waits
    // for a word to become 0, or for nothing, is one wait until that happens or the next vblank.
    void nap(AllegrexContext &c, bool allow_cb, std::uint32_t us);
    void set_merge_naps(bool on) { merge_naps_ = on; }
    void wake(Thread &t, std::uint32_t result);
    void yield_if_preempted(AllegrexContext &c);

    // ---- sync objects ----
    SceUID create_sema(const std::string &n, std::uint32_t attr, int init, int max);
    std::uint32_t signal_sema(AllegrexContext &c, SceUID id, int n);
    void wait_sema(AllegrexContext &c, SceUID id, int n, std::uint32_t timeout_ptr, bool cb);
    std::uint32_t poll_sema(SceUID id, int n);
    std::uint32_t delete_sema(SceUID id);
    SceUID create_evf(const std::string &n, std::uint32_t attr, std::uint32_t bits);
    std::uint32_t set_evf(AllegrexContext &c, SceUID id, std::uint32_t bits);
    std::uint32_t clear_evf(SceUID id, std::uint32_t bits);
    void wait_evf(AllegrexContext &c, SceUID id, std::uint32_t bits, std::uint32_t mode, std::uint32_t out, std::uint32_t timeout_ptr, bool cb);
    std::uint32_t delete_evf(SceUID id);
    // sceKernelPollEventFlag: 0 when the bits match (clearing as the mode says), else 0x800201AF.
    std::uint32_t poll_evf(SceUID id, std::uint32_t bits, std::uint32_t mode, std::uint32_t out);

    // ---- callbacks and interrupts ----
    SceUID create_callback(const std::string &n, std::uint32_t func, std::uint32_t arg);
    std::uint32_t delete_callback(SceUID id);
    void notify_callback(SceUID id, std::uint32_t arg);
    // Run pending callbacks of the current thread now (for *CB calls).
    bool run_callbacks(AllegrexContext &c);
    // Call a guest function from an HLE handler; `cont(ctx, v0)` runs when it
    // returns and must finish the HLE call (ret/finish) or chain another call.
    void call_guest(AllegrexContext &c, std::uint32_t func, std::array<std::uint32_t, 4> a,
                    std::function<void(AllegrexContext &, std::uint32_t)> cont);
    // Queue a guest function to run on the interrupt thread (GE finish/signal...).
    void raise_interrupt(std::uint32_t func, std::uint32_t a0, std::uint32_t a1, std::uint32_t a2 = 0);

    // ---- time ----
    std::uint64_t now_us() const { return now_; }
    // The game stood still for `us` of real time (the settings menu): the
    // real-time clock skips it, so the game does not run to catch up.
    void skip_real_time(std::uint64_t us) { real_origin_ += us; }
    // From game time (--fast) to real time, going on from the current game time.
    void use_real_time();
    // Recording (--record): game time, as a replay runs it, but no faster than real time.
    // On the real-time clock a load ends after so many real microseconds, so the game gets
    // to read the pad more or fewer times than in the replay, and the recording drifts.
    void pace_to_real_time() { paced_ = true; }
    // Pulls the real-time vblank clock into step with the display (kernel.cpp).
    std::uint32_t vcount() const { return vcount_; }
    void add_vblank_hook(std::function<void()> f) { vblank_hooks_.push_back(std::move(f)); }
    // Called when the kernel is about to wait for real time, with the moment it
    // wakes (steady_clock): the Vulkan renderer presents interpolated frames that
    // fall due before it (Yakumo's present_until), sleeping up to each.
    void set_idle_hook(std::function<void(std::chrono::steady_clock::time_point)> f) { idle_hook_ = std::move(f); }
    void wait_vblank(AllegrexContext &c, bool cb);
    // Blocking audio output: paced by the device's queue when it has one
    // (queued_frames >= 0), otherwise by the clock.
    void sleep_audio(AllegrexContext &c, std::uint32_t samples, long queued_frames = -1);

    // ---- memory partitions ----
    SceUID alloc_block(const std::string &name, std::uint32_t type, std::uint32_t size, std::uint32_t addr);
    std::uint32_t block_addr(SceUID id) const;
    std::uint32_t free_block(SceUID id);
    std::uint32_t free_total() const;

    std::string describe() const;
    std::uint64_t switches() const { return switch_count_; }
    std::uint64_t idle_us() const { return idle_us_; }      // real time spent waiting (real-time clock)
    // AljibaXC: the presenter reports each new picture (the game flipped at this vblank) and how many
    // vblanks a picture should take (1 at 60 fps, 2 at 30). The Android performance hint reports the
    // work per picture with it, so a late picture asks for more clock (docs/OPTIMIZATION_PLAN.md, L1).
    void note_flip(unsigned vblanks_per_picture) { flip_pending_ = true; flip_vblanks_ = vblanks_per_picture; }
    // Exclusive section: the current thread is not preempted (other ready threads,
    // interrupts included, wait until it ends). If that thread blocks anyway,
    // scheduling goes on normally and the section is marked broken.
    void begin_exclusive() { exclusive_ = cur_; exclusive_broken_ = false; }
    bool end_exclusive() { bool ok = !exclusive_broken_; exclusive_ = nullptr; return ok; }
    // Called when the exclusive thread blocks and others run (60 fps diagnostics).
    void set_exclusive_broken_hook(void (*hook)(const char *thread)) { exclusive_broken_hook_ = hook; }

private:
    void schedule(AllegrexContext &c);           // switch away from current if needed
    void switch_to(AllegrexContext &c, Thread *next);
    Thread *pick_next() const;
    void advance(std::uint64_t us);              // move virtual time, fire timers
    void process_timers();
    void idle(AllegrexContext &c);               // nothing ready: advance to next event
    void begin_frame(Thread &t, AllegrexContext &live, std::uint32_t pc, std::array<std::uint32_t, 3> a, SceUID cb);
    bool deliver_callback(Thread &t, AllegrexContext &live);
    void make_ready(Thread &t);
    static bool is_waiting(const Thread &t);
    static void on_thread_exit(Runtime &rt, AllegrexContext &c);
    static void on_callback_return(Runtime &rt, AllegrexContext &c);
    static void on_starvation(Runtime &rt, AllegrexContext &c);
    bool evf_match(EventFlag &e, Thread &t);
    bool nap_loop(std::uint32_t ra, std::uint32_t &poll_addr) const;
    SceUID new_uid() { return next_uid_++; }

    Runtime *rt_{};
    Clock clock_{Clock::Virtual};
    bool paced_{};                               // see pace_to_real_time
    bool merge_naps_{};                          // see nap
    std::uint32_t gp_{};
    std::map<SceUID, std::unique_ptr<Thread>> threads_;
    std::map<SceUID, Sema> semas_;
    std::map<SceUID, EventFlag> evfs_;
    std::map<SceUID, Callback> callbacks_;
    Thread *cur_{};
    Thread *irq_{};
    SceUID next_uid_{0x100};
    std::uint64_t now_{}, next_vblank_{16683}, real_origin_{};
    std::uint32_t vcount_{};
    std::vector<std::function<void()>> vblank_hooks_;
    std::function<void(std::chrono::steady_clock::time_point)> idle_hook_;
    std::uint64_t switch_count_{}, ready_counter_{};
    unsigned idle_vblanks_{};
    std::uint64_t idle_us_{};
    bool flip_pending_ = false;
    unsigned flip_vblanks_ = 1;
    Thread *exclusive_{};
    bool exclusive_broken_{};
    void (*exclusive_broken_hook_)(const char *thread) = nullptr;
    struct Block { std::string name; std::uint32_t addr, size; };
    std::map<SceUID, Block> blocks_;
    std::uint32_t heap_lo_{}, heap_hi_{};
};

Kernel &kernel();
}  // namespace aljibaxc
