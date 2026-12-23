// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC host kernel - our own implementation of PSP kernel semantics on PSPRecomp.
#include "kernel.hpp"
#include "iso.hpp"
#include <atomic>
#include <cstring>
#if defined(__ANDROID__) || defined(__linux__)
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <unwind.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <sstream>
#include <thread>

namespace aljibaxc {

Kernel &kernel() { static Kernel k; return k; }

static std::uint64_t host_us() {
    using namespace std::chrono;
    return duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count();
}

void Kernel::install(Runtime &rt, std::uint32_t gp, std::uint32_t heap_start, std::uint32_t heap_end, Clock clock) {
    rt_ = &rt; gp_ = gp; clock_ = clock;
    heap_lo_ = (heap_start + 0xFFu) & ~0xFFu; heap_hi_ = heap_end;
    real_origin_ = host_us();
    rt.register_function(kThreadExitPc, &Kernel::on_thread_exit, "kernel::thread_exit");
    rt.register_function(kCallbackRetPc, &Kernel::on_callback_return, "kernel::callback_return");
    // Execution-driven time: ~20k dispatches ~ 450 us of PSP CPU time.
    psprecomp::set_runtime_starvation_hook(&Kernel::on_starvation, 20000);

    auto t = std::make_unique<Thread>();
    t->uid = new_uid(); t->name = "kernel_interrupt"; t->priority = 0;
    t->stack_base = kKernelStackTop - 0x10000; t->stack_size = 0x10000; t->gp = gp_;
    t->state = Thread::Waiting; t->wait = WaitType::Sleep;
    irq_ = t.get();
    threads_[t->uid] = std::move(t);
}

// ---------------------------------------------------------------- threads
SceUID Kernel::create_thread(const std::string &name, std::uint32_t entry, int prio, std::uint32_t stack, std::uint32_t attr) {
    stack = std::max<std::uint32_t>((stack + 0xFFu) & ~0xFFu, 0x1000u);
    SceUID blk = alloc_block("stack:" + name, 1, stack, 0);
    if (blk < 0) return SceUID(err::kNoMemory);
    auto t = std::make_unique<Thread>();
    t->uid = new_uid(); t->name = name; t->entry = entry; t->priority = prio; t->attr = attr;
    t->stack_base = block_addr(blk); t->stack_size = stack; t->gp = gp_;
    SceUID id = t->uid;
    threads_[id] = std::move(t);
    return id;
}

void Kernel::make_ready(Thread &t) { t.state = Thread::Ready; t.ready_seq = ++ready_counter_; }

bool Kernel::is_waiting(const Thread &t) {
    return t.state == Thread::Waiting || (!t.frames.empty() && t.frames.front().saved_state == Thread::Waiting);
}

int Kernel::start_thread(AllegrexContext &c, SceUID uid, std::uint32_t args, std::uint32_t argp) {
    Thread *t = thread(uid);
    if (!t) return int(err::kUnknownThread);
    if (t->state != Thread::Dormant) return int(err::kNotDormant);
    auto &m = rt_->memory();
    std::uint32_t top = t->stack_base + t->stack_size;
    std::uint32_t k0 = top - 0x100;                 // per-thread kernel area ($k0)
    m.zero(k0, 0x100);
    std::uint32_t sp = k0;
    std::uint32_t argcopy = 0;
    if (args && argp) {                             // PSP copies the argument block onto the stack
        sp -= (args + 0xF) & ~0xFu;
        for (std::uint32_t i = 0; i < args; i++) m.store8(sp + i, m.load8(argp + i));
        argcopy = sp;
    }
    t->ctx = AllegrexContext{};
    t->ctx.gpr[4] = args; t->ctx.gpr[5] = argcopy;
    t->ctx.gpr[26] = k0; t->ctx.gpr[28] = t->gp; t->ctx.gpr[29] = sp - 0x40;
    t->ctx.gpr[31] = kThreadExitPc; t->ctx.pc = t->entry;
    t->frames.clear(); t->wait = WaitType::None;
    make_ready(*t);
    (void)c;
    return 0;
}

SceUID Kernel::start_main_thread(AllegrexContext &c, std::uint32_t entry, std::uint32_t args, std::uint32_t argp) {
    SceUID id = create_thread("user_loader", entry, 0x20, 0x40000, 0x80000000u);
    start_thread(c, id, args, argp);
    cur_ = nullptr;
    switch_to(c, thread(id));
    return id;
}

void Kernel::exit_current(AllegrexContext &c, int status, bool remove) {
    Thread *t = cur_;
    t->exit_status = status;
    t->frames.clear();
    for (auto &[id, o] : threads_)
        if (is_waiting(*o) && o->wait == WaitType::ThreadEnd && o->wait_obj == t->uid) wake(*o, std::uint32_t(status));
    t->state = remove ? Thread::Deleted : Thread::Dormant;
    if (remove) {
        for (auto it = blocks_.begin(); it != blocks_.end(); ++it)
            if (it->second.addr == t->stack_base) { blocks_.erase(it); break; }
    }
    schedule(c);
}

int Kernel::terminate_thread(SceUID uid) {
    Thread *t = thread(uid);
    if (!t || t == cur_) return int(err::kUnknownThread);
    for (auto &[id, s] : semas_) s.waiters.erase(std::remove(s.waiters.begin(), s.waiters.end(), uid), s.waiters.end());
    for (auto &[id, e] : evfs_) e.waiters.erase(std::remove(e.waiters.begin(), e.waiters.end(), uid), e.waiters.end());
    t->frames.clear(); t->wait = WaitType::None; t->poll_addr = 0; t->state = Thread::Dormant;
    return 0;
}

int Kernel::delete_thread(SceUID uid) {
    Thread *t = thread(uid);
    if (!t || t == cur_) return int(err::kUnknownThread);
    if (t->state != Thread::Dormant) return int(err::kNotDormant);
    t->state = Thread::Deleted;
    // Its stack goes back to the heap (ExitDeleteThread already did this).
    // Symphony of the Night starts a thread with a 64 KB stack for every
    // music track and voice clip, and ends it with ExitThread + DeleteThread:
    // the stacks leaked until thread creation ran out of memory and the music
    // and voices stopped starting (Death's dialogue waited for its voice).
    for (auto it = blocks_.begin(); it != blocks_.end(); ++it)
        if (it->second.addr == t->stack_base) { blocks_.erase(it); break; }
    return 0;
}

void Kernel::set_priority(SceUID uid, int prio) {
    Thread *t = uid == 0 ? cur_ : thread(uid);
    if (t) t->priority = prio;
}

Thread *Kernel::pick_next() const {
    Thread *best = nullptr;
    for (auto &[id, t] : threads_) {
        if (t->state != Thread::Ready) continue;
        if (!best || t->priority < best->priority ||
            (t->priority == best->priority && t->ready_seq < best->ready_seq))
            best = t.get();
    }
    return best;
}

// Diagnostics, always on: a thread that runs for long without waiting (the game
// frozen) is logged with the time its disc reads took meanwhile.
static std::atomic<std::uint64_t> g_run_start_us{0};
static std::uint64_t g_run_start_io_us = 0, g_run_start_reads = 0, g_run_logged_us = 0;
static void note_run_start() {
    g_run_start_us = host_us(); g_run_start_io_us = g_iso_read_us; g_run_start_reads = g_iso_reads; g_run_logged_us = 0;
}

#if defined(__ANDROID__) || defined(__linux__)
// Watchdog (Android/Linux): when the emulation thread has run guest code for over
// a second without a wait, it is interrupted once and its host call stack is
// written to the log (module offsets: llvm-addr2line on the unstripped library).
namespace {
pthread_t g_emu_thread{};
std::atomic<bool> g_emu_thread_set{false};
struct BtState { int n; };
_Unwind_Reason_Code bt_step(struct _Unwind_Context *ctx, void *arg) {
    auto *st = static_cast<BtState *>(arg);
    const std::uintptr_t pc = _Unwind_GetIP(ctx);
    if (!pc || st->n >= 40) return _URC_END_OF_STACK;
    Dl_info info{};
    char line[512];
    if (dladdr(reinterpret_cast<void *>(pc), &info) && info.dli_fname) {
        const char *base = std::strrchr(info.dli_fname, '/');
        std::snprintf(line, sizeof line, "[watchdog]   #%02d %s+0x%zx %s\n", st->n, base ? base + 1 : info.dli_fname,
                      std::size_t(pc - std::uintptr_t(info.dli_fbase)), info.dli_sname ? info.dli_sname : "");
    } else {
        std::snprintf(line, sizeof line, "[watchdog]   #%02d 0x%zx\n", st->n, std::size_t(pc));
    }
    std::fputs(line, stderr);
    ++st->n;
    return _URC_NO_REASON;
}
void on_watchdog_signal(int) {
    std::fputs("[watchdog] the emulation thread's host stack:\n", stderr);
    BtState st{0};
    _Unwind_Backtrace(bt_step, &st);
}
void start_watchdog() {
    if (g_emu_thread_set.exchange(true)) return;
    g_emu_thread = pthread_self();
    struct sigaction sa{};
    sa.sa_handler = on_watchdog_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGUSR2, &sa, nullptr);
    std::thread([] {
        const char *e = std::getenv("ALJIBAXC_WATCHDOG_MS");
        const std::uint64_t limit = (e ? std::strtoull(e, nullptr, 10) : 1000u) * 1000u;
        std::uint64_t dumped_for = 0;
        int dumps = 0;
        for (;;) {
            std::this_thread::sleep_for(std::chrono::microseconds(std::min<std::uint64_t>(limit / 4, 250000)));
            const std::uint64_t start = g_run_start_us.load();
            if (!start || start == dumped_for || host_us() - start < limit || dumps >= 6) continue;
            dumped_for = start; ++dumps;
            pthread_kill(g_emu_thread, SIGUSR2);
        }
    }).detach();
}
}  // namespace
#endif

void Kernel::switch_to(AllegrexContext &c, Thread *next) {
#if defined(__ANDROID__) || defined(__linux__)
    start_watchdog();
#endif
    note_run_start();
    if (next == cur_) { next->state = Thread::Running; return; }
    if (cur_ && cur_->state != Thread::Deleted) cur_->ctx = c;
    c = next->ctx;
    next->state = Thread::Running;
    cur_ = next;
    psprecomp::set_runtime_thread_identity(next->uid, next->name);
    ++switch_count_;
}

void Kernel::schedule(AllegrexContext &c) {
    if (exclusive_) {
        if (cur_ == exclusive_ && cur_->state == Thread::Running) return;   // not preempted
        if (cur_ == exclusive_) {                                             // it blocked: schedule normally
            if (!exclusive_broken_ && exclusive_broken_hook_) exclusive_broken_hook_(cur_->name.c_str());
            exclusive_broken_ = true;
        }
    }
    for (;;) {
        Thread *next = pick_next();
        if (cur_ && cur_->state == Thread::Running) {
            if (!next || next->priority >= cur_->priority) return;   // keep running
            cur_->ctx = c; make_ready(*cur_);                          // preempted
        }
        if (next) { switch_to(c, next); return; }
        idle(c);
        if (rt_->stopped()) return;
    }
}

void Kernel::yield_if_preempted(AllegrexContext &c) {
    if (!cur_ || cur_->state != Thread::Running) return;
    if (exclusive_ && cur_ == exclusive_) return;
    Thread *next = pick_next();
    if (next && next->priority < cur_->priority) schedule(c);
}

void Kernel::block(AllegrexContext &c, WaitType w, bool allow_cb, std::uint64_t delay_us, std::uint32_t timeout_ptr) {
    Thread &t = *cur_;
    const std::uint64_t run_start = g_run_start_us.exchange(0);
    if (const std::uint64_t ran = host_us() - run_start; run_start && ran > 200000) {
        std::fprintf(stderr, "[slow] %s ran %.0f ms without waiting (disc reads %.0f ms, %llu reads; then waits, ra=%08X)\n",
                     t.name.c_str(), double(ran) / 1000.0, double(g_iso_read_us - g_run_start_io_us) / 1000.0,
                     (unsigned long long)(g_iso_reads - g_run_start_reads), c.gpr[31]);
    }
    static const bool trace = std::getenv("ALJIBAXC_TRACE_WAITS") != nullptr;
    if (trace) {
        static const char *wt[] = {"-", "delay", "sema", "evflag", "sleep", "thread-end", "vblank", "audio"};
        std::fprintf(stderr, "[wait] t=%.1f %s %s delay=%llu obj=%d ra=%08X\n", double(now_) / 1000.0, t.name.c_str(), wt[int(w)],
                     (unsigned long long)delay_us, t.wait_obj, c.gpr[31]);
    }
    c.pc = c.gpr[31];
    c.gpr[2] = 0;
    t.wait = w; t.wait_cb = allow_cb; t.timeout_ptr = timeout_ptr;
    t.wake_at = 0;
    if (delay_us) t.wake_at = now_ + delay_us;
    else if (timeout_ptr) t.wake_at = now_ + rt_->memory().load32(timeout_ptr);
    t.state = Thread::Waiting;
    if (allow_cb && deliver_callback(t, c)) return;    // runs callbacks first, waits after
    schedule(c);
}

// Whether the nap returning to `ra` sits in a loop that does nothing else, by its instructions:
//   back: [li a0,n;] jal sceKernelDelayThread; (li a0,n | nop)   ra: b back                       for ever
//                                                                ra: lui r; lw r,x(r); bnez r,back  until *x == 0
// poll_addr: x, or 0 for the first. Anything else is not matched, and naps as asked.
bool Kernel::nap_loop(std::uint32_t ra, std::uint32_t &poll_addr) const {
    const auto &m = rt_->memory();
    poll_addr = 0;
    if ((ra & 3u) != 0u || !m.contains(ra - 12u, 28u)) return false;
    const auto li_a0 = [](std::uint32_t w) { return (w >> 16u) == 0x2404u; };        // addiu a0,zero,n
    if ((m.load32(ra - 8u) >> 26u) != 3u) return false;                              // jal
    const std::uint32_t slot = m.load32(ra - 4u);
    if (slot != 0u && !li_a0(slot)) return false;
    const auto back = [&](std::uint32_t at, std::uint32_t w) {
        const std::uint32_t to = at + 4u + (std::uint32_t(std::int32_t(std::int16_t(w & 0xFFFFu))) << 2u);
        return m.load32(at + 4u) == 0u && (to == ra - 8u || (to == ra - 12u && li_a0(m.load32(ra - 12u))));
    };
    const std::uint32_t w0 = m.load32(ra);
    if ((w0 >> 16u) == 0x1000u) return back(ra, w0);                                 // beq zero,zero
    const std::uint32_t w1 = m.load32(ra + 4u), w2 = m.load32(ra + 8u), r = (w0 >> 16u) & 31u;
    if ((w0 >> 21u) != 0x1E0u || r == 0u) return false;                              // lui r
    if ((w1 >> 16u) != ((0x23u << 10u) | (r << 5u) | r)) return false;               // lw r,x(r)
    if ((w2 >> 16u) != ((0x05u << 10u) | (r << 5u)) || !back(ra + 8u, w2)) return false;   // bne r,zero
    const std::uint32_t x = (w0 << 16u) + std::uint32_t(std::int32_t(std::int16_t(w1 & 0xFFFFu)));
    if ((x & 3u) != 0u || !m.contains(x, 4u)) return false;
    poll_addr = x;
    return true;
}

// Symphony of the Night waits for each frame with sceKernelDelayThread(1) in a loop, until its vblank
// interrupt clears a word, and keeps a thread that only naps 100 us for ever. Taken literally that
// was ~16,000 waits a vblank (the main game: ~6), and on the real-time clock, where waits this short are
// spun, one core busy all the time. The PSP never woke a thread that fast (PPSSPP: 210 us at least).
// ALJIBAXC_NAPS=0: every nap as asked, as before.
void Kernel::nap(AllegrexContext &c, bool allow_cb, std::uint32_t us) {
    static const bool off = [] { const char *e = std::getenv("ALJIBAXC_NAPS"); return e && *e == '0'; }();
    std::uint64_t delay = std::max<std::uint32_t>(us, 1u);
    std::uint32_t poll = 0;
    if (merge_naps_ && !off && delay < 200u && next_vblank_ > now_ + delay && nap_loop(c.gpr[31], poll) &&
        (poll == 0u || rt_->memory().load32(poll) != 0u)) {
        delay = next_vblank_ - now_;
        cur_->poll_addr = poll;
    }
    block(c, WaitType::Delay, allow_cb, delay);
}

void Kernel::wake(Thread &t, std::uint32_t result) {
    if (!is_waiting(t)) return;
    if (t.timeout_ptr && t.wake_at) {
        std::uint64_t left = t.wake_at > now_ ? t.wake_at - now_ : 0;
        rt_->memory().store32(t.timeout_ptr, std::uint32_t(left));
    }
    t.wait = WaitType::None; t.wake_at = 0; t.wait_obj = -1; t.poll_addr = 0;
    if (!t.frames.empty() && t.frames.front().saved_state == Thread::Waiting) {
        t.frames.front().saved.gpr[2] = result;          // woke while running a callback
        t.frames.front().saved_state = Thread::Ready;
        return;
    }
    t.ctx.gpr[2] = result;
    make_ready(t);
}

// ---------------------------------------------------------------- callbacks / interrupts
void Kernel::call_guest(AllegrexContext &c, std::uint32_t func, std::array<std::uint32_t, 4> a,
                        std::function<void(AllegrexContext &, std::uint32_t)> cont) {
    Thread &t = *cur_;
    Thread::Frame f{c, Thread::Running, -2, std::move(cont)};
    t.frames.push_back(std::move(f));
    c.gpr[4] = a[0]; c.gpr[5] = a[1]; c.gpr[6] = a[2]; c.gpr[7] = a[3];
    c.gpr[28] = gp_; c.gpr[29] = (c.gpr[29] - 0x200) & ~0xFu; c.gpr[31] = kCallbackRetPc; c.pc = func;
}

void Kernel::begin_frame(Thread &t, AllegrexContext &live, std::uint32_t pc, std::array<std::uint32_t, 3> a, SceUID cb) {
    Thread::Frame f{live, t.state, cb, {}};
    t.frames.push_back(f);
    std::uint32_t sp = (live.gpr[29] - 0x200) & ~0xFu;
    if (&t == irq_ && t.frames.size() == 1) sp = kKernelStackTop - 0x40;
    live.gpr[4] = a[0]; live.gpr[5] = a[1]; live.gpr[6] = a[2];
    live.gpr[28] = gp_; live.gpr[29] = sp; live.gpr[31] = kCallbackRetPc; live.pc = pc;
    if (&t != cur_) make_ready(t); else t.state = Thread::Running;
}

bool Kernel::deliver_callback(Thread &t, AllegrexContext &live) {
    if (&t == irq_) {
        if (t.pending_calls.empty()) return false;
        auto [pc, a] = t.pending_calls.front(); t.pending_calls.pop_front();
        begin_frame(t, live, pc, a, -1);
        return true;
    }
    for (auto &[id, cb] : callbacks_) {
        if (cb.owner != t.uid || cb.notify_count == 0) continue;
        std::uint32_t count = cb.notify_count; cb.notify_count = 0;
        begin_frame(t, live, cb.func, {count, cb.notify_arg, cb.arg}, id);
        return true;
    }
    return false;
}

bool Kernel::run_callbacks(AllegrexContext &c) { return cur_ && deliver_callback(*cur_, c); }

void Kernel::on_callback_return(Runtime &, AllegrexContext &c) {
    Kernel &k = kernel();
    Thread &t = *k.cur_;
    if (t.frames.empty()) { k.rt_->stop("callback return without frame"); return; }
    Thread::Frame f = t.frames.back(); t.frames.pop_back();
    std::uint32_t ret = c.gpr[2];
    if (f.cont) {                                            // call_guest: resume the HLE call
        c = f.saved;
        t.state = Thread::Running;
        f.cont(c, ret);
        return;
    }
    if (f.cb >= 0 && ret != 0) k.callbacks_.erase(f.cb);   // nonzero return deletes the callback
    c = f.saved;
    if (f.saved_state == Thread::Waiting) {
        t.state = Thread::Waiting;
        if (k.deliver_callback(t, c)) return;                // more pending: keep running callbacks
        k.schedule(c);
    } else {
        t.state = Thread::Running;
        if (f.saved_state == Thread::Ready) k.yield_if_preempted(c);
    }
}

SceUID Kernel::create_callback(const std::string &n, std::uint32_t func, std::uint32_t arg) {
    SceUID id = new_uid();
    callbacks_[id] = Callback{n, cur_ ? cur_->uid : 0, func, arg, 0, 0};
    return id;
}

std::uint32_t Kernel::delete_callback(SceUID id) { return callbacks_.erase(id) ? 0 : err::kUnknownCb; }

void Kernel::notify_callback(SceUID id, std::uint32_t arg) {
    auto it = callbacks_.find(id);
    if (it == callbacks_.end()) return;
    it->second.notify_count++; it->second.notify_arg = arg;
    Thread *t = thread(it->second.owner);
    if (t && t != cur_ && t->state == Thread::Waiting && t->wait_cb && t->frames.empty())
        deliver_callback(*t, t->ctx);
}

void Kernel::raise_interrupt(std::uint32_t func, std::uint32_t a0, std::uint32_t a1, std::uint32_t a2) {
    if (!func) return;
    irq_->pending_calls.push_back({func, {a0, a1, a2}});
    if (irq_->state == Thread::Waiting && irq_->frames.empty()) deliver_callback(*irq_, irq_->ctx);
}

// ---------------------------------------------------------------- time
#if defined(__ANDROID__)
// Android's performance hint (ADPF, API 33+): each vblank the emulation thread
// reports how long it worked in that frame (time minus idle) against the
// 16.7 ms target. Without it the scheduler kept the thread on the prime cores
// at high clocks for its short bursts (about 5 ms of work a frame): a fast
// handheld's prime cores reached ~60 C and the device kept warming where PPSSPP
// stayed cool. With it the system picks the clock (and cores) that just meet
// the target. Resolved at run time: the APK still loads on Android 10-12.
// ALJIBAXC_NO_PERF_HINT=1 turns it off.
// AljibaXC (docs/OPTIMIZATION_PLAN.md, L1): the work is reported per new picture, summed over the
// vblanks it took and divided by the vblanks a picture should take (1 at 60 fps, 2 at 30). Measured
// per vblank, a picture that needs three vblanks was reported as three on-time frames, and the slow phone's
// big cores stayed ~10% below their top clock in Stage 0's heavy part (hint off: ~5% faster per draw).
// With no new picture for 4 vblanks (loading, a held picture, the software renderer) the average per
// vblank is reported, as before. ALJIBAXC_PERF_HINT_PER_VBLANK=1: the old report, for comparison.
namespace perf_hint {
struct Manager; struct Session;
using GetManager = Manager *(*)();
using CreateSession = Session *(*)(Manager *, const std::int32_t *, std::size_t, std::int64_t);
using ReportActual = int (*)(Session *, std::int64_t);
Session *g_session = nullptr;
ReportActual g_report = nullptr;
bool g_tried = false;
std::uint64_t g_last_us = 0, g_last_idle_us = 0;
std::uint64_t g_work_us = 0;      // work since the last new picture
unsigned g_vblanks = 0;           // vblanks it covers
bool g_per_vblank = false;
void frame(std::uint64_t now_us, std::uint64_t idle_us, bool flipped, unsigned vblanks_per_picture) {
    if (!g_tried) {
        g_tried = true;
        if (std::getenv("ALJIBAXC_NO_PERF_HINT")) return;
        void *lib = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        auto get = lib ? reinterpret_cast<GetManager>(dlsym(lib, "APerformanceHint_getManager")) : nullptr;
        auto create = lib ? reinterpret_cast<CreateSession>(dlsym(lib, "APerformanceHint_createSession")) : nullptr;
        g_report = lib ? reinterpret_cast<ReportActual>(dlsym(lib, "APerformanceHint_reportActualWorkDuration")) : nullptr;
        Manager *m = get ? get() : nullptr;
        const std::int32_t tid = std::int32_t(gettid());
        g_session = (m && create && g_report) ? create(m, &tid, 1, 16683000) : nullptr;
        g_per_vblank = std::getenv("ALJIBAXC_PERF_HINT_PER_VBLANK") != nullptr;
        std::fprintf(stderr, "[kernel] Android performance hint: %s%s\n",
                     g_session ? "on (16.7 ms frames, the emulation thread)" : "not available",
                     g_session ? (g_per_vblank ? ", work per vblank" : ", work per new picture") : "");
        g_last_us = now_us; g_last_idle_us = idle_us;
        return;
    }
    if (!g_session) return;
    const std::uint64_t elapsed = now_us - g_last_us, idle = idle_us - g_last_idle_us;
    g_last_us = now_us; g_last_idle_us = idle_us;
    if (elapsed == 0 || elapsed > 1000000) return;                  // a pause (app in the background)
    const std::uint64_t work = elapsed > idle ? elapsed - idle : 1;
    if (g_per_vblank) { g_report(g_session, std::int64_t(work) * 1000); return; }
    // The picture flipped at the previous vblank: its work is what was gathered up to there.
    if (flipped && g_vblanks != 0) {
        const std::uint64_t per = vblanks_per_picture != 0 ? vblanks_per_picture : 1;
        g_report(g_session, std::int64_t(std::max<std::uint64_t>(1, g_work_us / per)) * 1000);
        g_work_us = 0; g_vblanks = 0;
    }
    g_work_us += work; ++g_vblanks;
    if (g_vblanks >= 4) {
        g_report(g_session, std::int64_t(std::max<std::uint64_t>(1, g_work_us / g_vblanks)) * 1000);
        g_work_us = 0; g_vblanks = 0;
    }
}
}  // namespace perf_hint
#endif

void Kernel::process_timers() {
    // Far behind (the host was held up, e.g. a present that blocked): the missed
    // vblanks are counted but not run one by one. Each runs the vblank hooks (a
    // present among them), and when those take longer than a vblank the loop
    // never caught up again.
    if (now_ >= next_vblank_ + 4u * 16683u) {
        const std::uint64_t missed = (now_ - next_vblank_) / 16683u;      // all but the latest
        next_vblank_ += missed * 16683u; vcount_ += std::uint32_t(missed);
        static unsigned logged = 0;
        if (++logged <= 20) std::fprintf(stderr, "[kernel] %llu vblanks behind: skipped to the current one\n", (unsigned long long)missed);
    }
    while (now_ >= next_vblank_) {
        next_vblank_ += 16683; ++vcount_;
#if defined(__ANDROID__)
        if (clock_ == Clock::RealTime) perf_hint::frame(host_us(), idle_us_, flip_pending_, flip_vblanks_);
#endif
        flip_pending_ = false;
        for (auto &[id, t] : threads_)
            if (is_waiting(*t) && t->wait == WaitType::Vblank) wake(*t, 0);
        for (auto &f : vblank_hooks_) f();
    }
    for (auto &[id, t] : threads_) {
        if (!is_waiting(*t) || !t->wake_at) continue;
        if (now_ < t->wake_at && (t->poll_addr == 0u || rt_->memory().load32(t->poll_addr) != 0u)) continue;   // nap
        if (t->wait == WaitType::Delay || t->wait == WaitType::Audio) { t->timeout_ptr = 0; wake(*t, 0); continue; }
        for (auto &[sid, s] : semas_) s.waiters.erase(std::remove(s.waiters.begin(), s.waiters.end(), id), s.waiters.end());
        for (auto &[eid, e] : evfs_) e.waiters.erase(std::remove(e.waiters.begin(), e.waiters.end(), id), e.waiters.end());
        if (t->timeout_ptr) rt_->memory().store32(t->timeout_ptr, 0);
        t->timeout_ptr = 0;
        wake(*t, err::kWaitTimeout);
    }
}

void Kernel::use_real_time() {
    if (clock_ == Clock::RealTime) return;
    clock_ = Clock::RealTime;
    real_origin_ = host_us() - now_;
}

void Kernel::advance(std::uint64_t us) {
    if (clock_ == Clock::RealTime) now_ = std::max(now_, host_us() - real_origin_);
    else now_ += us;
    process_timers();
}

void Kernel::idle(AllegrexContext &) {
    std::uint64_t next = next_vblank_;
    for (auto &[id, t] : threads_)
        if (is_waiting(*t) && t->wake_at) next = std::min(next, t->wake_at);
    // Paced game time: wait as on the real-time clock, but never skip or catch up. A host
    // that falls behind just runs slower (the origin moves with it).
    const bool paced = paced_ && clock_ == Clock::Virtual;
    if (paced && host_us() > next + real_origin_ + 100000u) real_origin_ = host_us() - next;
    if (clock_ == Clock::RealTime || paced) {
        // Precise wait: OS sleeps overshoot (on Windows by up to a timer tick), and
        // a late wake-up makes the game miss a vblank, i.e. a whole frame at 30 fps.
        // Sleep until shortly before the target, then yield until it is reached.
        const std::uint64_t target = next + real_origin_, start = host_us();
        if (idle_hook_ && target > start)                   // interpolated frames due before the wake-up
            idle_hook_(std::chrono::steady_clock::time_point(std::chrono::microseconds(target)));
        // The yield is a spin at full power: on Windows sleeps overshoot by up to a
        // timer tick and need the 1.5 ms margin; Linux and Android sleep to within
        // ~0.1 ms, so the spin there is kept short (a few wake-ups a frame used to
        // spin up to 1.5 ms each: battery and heat on handhelds).
#if defined(_WIN32)
        constexpr std::uint64_t kSleepAbove = 2000, kMargin = 1500;
#else
        constexpr std::uint64_t kSleepAbove = 250, kMargin = 150;
#endif
        for (;;) {
            const std::uint64_t now = host_us();
            if (now >= target) break;
            const std::uint64_t left = target - now;
            if (left > kSleepAbove) std::this_thread::sleep_for(std::chrono::microseconds(left - kMargin));
            else std::this_thread::yield();
        }
        idle_us_ += host_us() - start;
    }
    std::uint64_t before = ready_counter_;
    now_ = std::max(now_, next);
    process_timers();
    if (ready_counter_ == before && ++idle_vblanks_ > 600) {      // ~10 s with nothing runnable
        rt_->stop("deadlock: no thread can run\n" + describe());
    } else if (ready_counter_ != before) {
        idle_vblanks_ = 0;
    }
}

void Kernel::on_starvation(Runtime &, AllegrexContext &c) {
    Kernel &k = kernel();
    if (const std::uint64_t start = g_run_start_us.load(); start) {
        const std::uint64_t now = host_us();
        if (now - start > 1000000 && now - g_run_logged_us > 1000000) {
            g_run_logged_us = now;
            std::fprintf(stderr, "[slow] %s still running after %.0f ms: pc=%08X ra=%08X v0=%08X a0=%08X a1=%08X sp=%08X\n",
                         k.cur_ ? k.cur_->name.c_str() : "?", double(now - start) / 1000.0, c.pc, c.gpr[31], c.gpr[2],
                         c.gpr[4], c.gpr[5], c.gpr[29]);
        }
    }
    k.advance(450);
    k.yield_if_preempted(c);
}

void Kernel::wait_vblank(AllegrexContext &c, bool cb) { block(c, WaitType::Vblank, cb); }

void Kernel::sleep_audio(AllegrexContext &c, std::uint32_t samples, long queued_frames) {
    // On hardware a blocking output returns when the channel has room again. With a
    // real audio device, wait only until the channel's queue drains back to a small
    // target: production then follows playback exactly (no drift, no underruns from
    // accumulated timing error) and the buffer absorbs scheduling jitter.
    constexpr long kTargetFrames = 4096;                       // ~93 ms
    if (clock_ == Clock::RealTime && queued_frames >= 0) {
        long excess = queued_frames - kTargetFrames;
        if (excess <= 0) { finish(c, 0); return; }            // room: return at once (same result as a woken wait)
        block(c, WaitType::Audio, false, std::uint64_t(excess) * 1000000u / 44100u);
        return;
    }
    if (!samples) { finish(c, 0); return; }                   // nothing queued (NULL buffer): no playback time
    block(c, WaitType::Audio, false, std::uint64_t(samples) * 1000000u / 44100u);
}

// ---------------------------------------------------------------- semaphores
SceUID Kernel::create_sema(const std::string &n, std::uint32_t attr, int init, int max) {
    SceUID id = new_uid(); semas_[id] = Sema{n, attr, init, max, {}}; return id;
}

std::uint32_t Kernel::signal_sema(AllegrexContext &, SceUID id, int n) {
    auto it = semas_.find(id);
    if (it == semas_.end()) return err::kUnknownSema;
    Sema &s = it->second;
    if (s.count + n > s.max) return err::kSemaOverflow;
    s.count += n;
    while (!s.waiters.empty()) {
        Thread *t = thread(s.waiters.front());
        if (!t) { s.waiters.pop_front(); continue; }
        if (t->wait_count > s.count) break;
        s.count -= t->wait_count;
        s.waiters.pop_front();
        wake(*t, 0);
    }
    return 0;
}

void Kernel::wait_sema(AllegrexContext &c, SceUID id, int n, std::uint32_t timeout_ptr, bool cb) {
    auto it = semas_.find(id);
    if (it == semas_.end()) { finish(c, err::kUnknownSema); return; }
    Sema &s = it->second;
    if (s.waiters.empty() && s.count >= n) {
        s.count -= n;
        finish(c, 0);
        if (cb) run_callbacks(c);
        return;
    }
    cur_->wait_obj = id; cur_->wait_count = n;
    s.waiters.push_back(cur_->uid);
    block(c, WaitType::Sema, cb, 0, timeout_ptr);
}

std::uint32_t Kernel::poll_sema(SceUID id, int n) {
    auto it = semas_.find(id);
    if (it == semas_.end()) return err::kUnknownSema;
    if (it->second.count < n) return err::kSemaZero;
    it->second.count -= n;
    return 0;
}

std::uint32_t Kernel::delete_sema(SceUID id) {
    auto it = semas_.find(id);
    if (it == semas_.end()) return err::kUnknownSema;
    for (SceUID w : it->second.waiters) if (Thread *t = thread(w)) wake(*t, err::kWaitDelete);
    semas_.erase(it);
    return 0;
}

// ---------------------------------------------------------------- event flags
SceUID Kernel::create_evf(const std::string &n, std::uint32_t attr, std::uint32_t bits) {
    SceUID id = new_uid(); evfs_[id] = EventFlag{n, attr, bits, {}}; return id;
}

bool Kernel::evf_match(EventFlag &e, Thread &t) {
    bool ok = (t.wait_mode & 1) ? (e.bits & t.wait_bits) != 0 : (e.bits & t.wait_bits) == t.wait_bits;
    if (!ok) return false;
    if (t.wait_out) rt_->memory().store32(t.wait_out, e.bits);
    if (t.wait_mode & 0x10) e.bits = 0;
    else if (t.wait_mode & 0x20) e.bits &= ~t.wait_bits;
    return true;
}

std::uint32_t Kernel::set_evf(AllegrexContext &, SceUID id, std::uint32_t bits) {
    auto it = evfs_.find(id);
    if (it == evfs_.end()) return err::kUnknownEvf;
    EventFlag &e = it->second;
    e.bits |= bits;
    for (auto w = e.waiters.begin(); w != e.waiters.end();) {
        Thread *t = thread(*w);
        if (t && evf_match(e, *t)) { wake(*t, 0); w = e.waiters.erase(w); }
        else ++w;
    }
    return 0;
}

std::uint32_t Kernel::clear_evf(SceUID id, std::uint32_t bits) {
    auto it = evfs_.find(id);
    if (it == evfs_.end()) return err::kUnknownEvf;
    it->second.bits &= bits;
    return 0;
}

void Kernel::wait_evf(AllegrexContext &c, SceUID id, std::uint32_t bits, std::uint32_t mode, std::uint32_t out,
                      std::uint32_t timeout_ptr, bool cb) {
    auto it = evfs_.find(id);
    if (it == evfs_.end()) { finish(c, err::kUnknownEvf); return; }
    Thread &t = *cur_;
    t.wait_bits = bits; t.wait_mode = mode; t.wait_out = out; t.wait_obj = id;
    if (evf_match(it->second, t)) { finish(c, 0); if (cb) run_callbacks(c); return; }
    it->second.waiters.push_back(t.uid);
    block(c, WaitType::EventFlag, cb, 0, timeout_ptr);
}

std::uint32_t Kernel::poll_evf(SceUID id, std::uint32_t bits, std::uint32_t mode, std::uint32_t out) {
    auto it = evfs_.find(id);
    if (it == evfs_.end()) return err::kUnknownEvf;
    if (!bits) return 0x80020193u;                                  // SCE_KERNEL_ERROR_EVF_ILPAT
    Thread probe;
    probe.wait_bits = bits; probe.wait_mode = mode; probe.wait_out = out;
    if (evf_match(it->second, probe)) return 0;
    if (out) rt_->memory().store32(out, it->second.bits);
    return 0x800201AFu;                                             // SCE_KERNEL_ERROR_EVF_COND
}

std::uint32_t Kernel::delete_evf(SceUID id) {
    auto it = evfs_.find(id);
    if (it == evfs_.end()) return err::kUnknownEvf;
    for (SceUID w : it->second.waiters) if (Thread *t = thread(w)) wake(*t, err::kWaitDelete);
    evfs_.erase(it);
    return 0;
}

// ---------------------------------------------------------------- memory blocks
SceUID Kernel::alloc_block(const std::string &name, std::uint32_t type, std::uint32_t size, std::uint32_t addr) {
    size = (size + 0xFFu) & ~0xFFu;
    std::vector<std::pair<std::uint32_t, std::uint32_t>> used;
    for (auto &[id, b] : blocks_) used.push_back({b.addr, b.addr + b.size});
    std::sort(used.begin(), used.end());
    std::vector<std::pair<std::uint32_t, std::uint32_t>> gaps;
    std::uint32_t p = heap_lo_;
    for (auto &[a, e] : used) { if (a > p) gaps.push_back({p, a}); p = std::max(p, e); }
    if (heap_hi_ > p) gaps.push_back({p, heap_hi_});
    std::uint32_t at = 0;
    if (type == 2) {
        for (auto &[a, e] : gaps) if (addr >= a && addr + size <= e) at = addr;
    } else if (type == 1) {
        for (auto g = gaps.rbegin(); g != gaps.rend(); ++g) if (g->second - g->first >= size) { at = g->second - size; break; }
    } else {
        for (auto &[a, e] : gaps) if (e - a >= size) { at = a; break; }
    }
    if (!at) return SceUID(err::kNoMemory);
    SceUID id = new_uid();
    blocks_[id] = Block{name, at, size};
    return id;
}

std::uint32_t Kernel::block_addr(SceUID id) const { auto it = blocks_.find(id); return it == blocks_.end() ? 0 : it->second.addr; }
std::uint32_t Kernel::free_block(SceUID id) { return blocks_.erase(id) ? 0 : 0x800200CB; }
std::uint32_t Kernel::free_total() const {
    std::uint32_t used = 0; for (auto &[id, b] : blocks_) used += b.size;
    return heap_hi_ - heap_lo_ - used;
}

std::string Kernel::describe() const {
    static const char *st[] = {"dormant", "ready", "running", "waiting", "deleted"};
    static const char *wt[] = {"-", "delay", "sema", "evflag", "sleep", "thread-end", "vblank", "audio"};
    std::ostringstream o;
    o << "t=" << now_ / 1000 << "ms vcount=" << vcount_ << " switches=" << switch_count_ << " free memory=0x" << std::hex
      << free_total() << std::dec << " (" << blocks_.size() << " blocks)\n";
    for (auto &[id, t] : threads_) {
        if (t->state == Thread::Deleted) continue;
        o << "  [" << std::hex << id << std::dec << "] " << t->name << " prio=" << t->priority << " " << st[t->state];
        if (is_waiting(*t)) o << " on " << wt[int(t->wait)] << (t->wait_obj >= 0 ? " obj " + std::to_string(t->wait_obj) : "");
        if (!t->frames.empty()) o << " (in callback)";
        o << " pc=" << std::hex << (t.get() == cur_ ? 0u : t->ctx.pc) << std::dec << "\n";
    }
    return o.str();
}

void Kernel::on_thread_exit(Runtime &, AllegrexContext &c) { kernel().exit_current(c, int(c.gpr[2]), false); }

}  // namespace aljibaxc
