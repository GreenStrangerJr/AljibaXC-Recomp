// SPDX-License-Identifier: GPL-2.0-or-later
// ThreadMan, SysMem, Utils, LoadExec, ModuleMgr, Kernel_Library, Suspend.
#include "hle.hpp"
#include <map>
#include "fps60.hpp"
#include "sotn_overlays.hpp"
#include <cstdlib>
#include <chrono>
#include <ctime>

namespace aljibaxc {

HostConfig &config() { static HostConfig c; return c; }
std::uint32_t g_compiled_sdk_version = 0;   // sceKernelSetCompiledSdkVersion
ExitRequest &exit_request() { static ExitRequest r; return r; }

Binder::Binder(Runtime &rt) : rt_(rt) {
    struct NidName { const char *lib; std::uint32_t nid; const char *name; };
    static const NidName kNames[] = {
#include "aljibaxc_nids.inc"
    };
    for (const auto &n : kNames) {
        rt.nids().add(n.lib, n.nid, n.name);
        by_name_[std::string(n.lib) + "::" + n.name] = {n.lib, n.nid};
    }
}

void Binder::bind(const char *lib, const char *name, Runtime::HleFunction f) {
    auto it = by_name_.find(std::string(lib) + "::" + name);
    if (it == by_name_.end()) { ++missing_; return; }    // not imported by this module
    // ALJIBAXC_TRACE_HLE=<lib substrings, comma separated> (or 1 for all): log calls, in
    // interpreter and AOT builds alike: time, thread, function, first arguments, result.
    static const char *trace = std::getenv("ALJIBAXC_TRACE_HLE");
    if (trace) {
        std::string spec = trace, full = std::string(lib) + "::" + name;
        bool on = spec == "1";
        for (std::size_t a = 0; !on && a <= spec.size();) {
            std::size_t b = spec.find(',', a); if (b == std::string::npos) b = spec.size();
            if (b > a && full.find(spec.substr(a, b - a)) != std::string::npos) on = true;
            a = b + 1;
        }
        if (on) {
            f = [inner = std::move(f), full](Runtime &rt, AllegrexContext &c) {
                const std::uint32_t a0 = c.gpr[4], a1 = c.gpr[5], a2 = c.gpr[6], a3 = c.gpr[7], t0 = c.gpr[8], ra = c.gpr[31];
                const double t = double(kernel().now_us()) / 1000.0;
                const std::string th = kernel().current() ? kernel().current()->name : "?";
                inner(rt, c);
                // Output pointers' first word after the call (a1-a3, t0 when they are guest addresses).
                std::string outs;
                // Calls that take a path: the path itself.
                if ((full.find("sceIoOpen") != std::string::npos || full.find("sceIoGetstat") != std::string::npos ||
                     full.find("sceIoDopen") != std::string::npos) && rt.memory().contains(a0, 1u)) {
                    std::string path;
                    for (std::uint32_t q = a0; path.size() < 120 && rt.memory().contains(q, 1u); ++q) {
                        const char ch = char(rt.memory().load8(q));
                        if (!ch) break;
                        path += ch;
                    }
                    outs += " \"" + path + "\"";
                }
                for (const std::uint32_t p : {a1, a2, a3, t0})
                    if ((p & 0x0F000000u) == 0x08000000u && (p & 3u) == 0u && rt.memory().contains(p, 4u)) {
                        char w[24]; std::snprintf(w, sizeof w, " [%08X]=%08X", p, rt.memory().load32(p)); outs += w;
                    }
                std::fprintf(stderr, "[hle] t=%.1f v=%u %s ra=%08X %s(%08X, %08X, %08X, %08X) -> %08X%s\n", t,
                             unsigned(kernel().vcount()), th.c_str(), ra, full.c_str(), a0, a1, a2, a3, c.gpr[2], outs.c_str());
            };
        }
    }
    // ALJIBAXC_TRACE_EXTRA_HLE=1: system calls made while the host builds the 60 fps
    // extra frame. That frame runs on a RAM snapshot that is thrown away, but a
    // system call's effects (a semaphore, a message box, a sound) outlive it: run
    // "stage0", Richter's landing sound played early, then again on time.
    static const bool trace_extra = [] { const char *e = std::getenv("ALJIBAXC_TRACE_EXTRA_HLE"); return e && *e == '1'; }();
    static const bool frame_trace = [] { const char *e = std::getenv("ALJIBAXC_TRACE_FRAMES"); return e && *e; }();
    if (trace_extra || frame_trace) {
        f = [inner = std::move(f), full = std::string(lib) + "::" + name](Runtime &rt, AllegrexContext &c) {
            if (fps60_in_extra_frame() && frame_trace) fps60_note_extra_hle(full);
            if (fps60_in_extra_frame() && trace_extra) {
                static std::map<std::string, unsigned> seen;
                const unsigned n = ++seen[full];
                if (n <= 3 || n == 100 || n == 1000)
                    std::fprintf(stderr, "[extra-hle] %s (call %u) by %s at vblank %u, a0 %08X a1 %08X\n", full.c_str(), n,
                                 kernel().current() ? kernel().current()->name.c_str() : "?", unsigned(kernel().vcount()), c.gpr[4], c.gpr[5]);
            }
            inner(rt, c);
        };
    }
    rt_.register_hle(it->second.first, it->second.second, std::move(f));
    bound_.insert(it->second);
}

static Kernel &K() { return kernel(); }

void register_kernel(Binder &b) {
    // ---------------- threads
    b.bind("ThreadManForUser", "sceKernelCreateThread", [](Runtime &rt, AllegrexContext &c) {
        const std::string name = guest_str(rt, arg(c, 0), 32);
        const SceUID id = K().create_thread(name, arg(c, 1), sarg(c, 2), arg(c, 3), arg(c, 4));
        if (id < 0)
            std::fprintf(stderr, "[kernel] sceKernelCreateThread '%s' (stack %#x) FAILED %08X (free memory %#x)\n", name.c_str(),
                         arg(c, 3), std::uint32_t(id), K().free_total());
        ret(c, std::uint32_t(id));
    });
    b.bind("ThreadManForUser", "sceKernelStartThread", [](Runtime &, AllegrexContext &c) {
        int r = K().start_thread(c, sarg(c, 0), arg(c, 1), arg(c, 2));
        ret(c, std::uint32_t(r));
        K().yield_if_preempted(c);
    });
    b.bind("ThreadManForUser", "sceKernelExitThread", [](Runtime &, AllegrexContext &c) { K().exit_current(c, sarg(c, 0), false); });
    b.bind("ThreadManForUser", "sceKernelDeleteThread", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(K().delete_thread(sarg(c, 0)))); });
    b.bind("ThreadManForUser", "sceKernelTerminateDeleteThread", [](Runtime &, AllegrexContext &c) {
        int r = K().terminate_thread(sarg(c, 0));
        if (r == 0) r = K().delete_thread(sarg(c, 0));
        ret(c, std::uint32_t(r));
    });
    b.bind("ThreadManForUser", "sceKernelWaitThreadEnd", [](Runtime &, AllegrexContext &c) {
        Thread *t = K().thread(sarg(c, 0));
        if (!t) { ret(c, err::kUnknownThread); return; }
        if (t->state == Thread::Dormant || t->state == Thread::Deleted) { ret(c, std::uint32_t(t->exit_status)); return; }
        K().current()->wait_obj = t->uid;
        K().block(c, WaitType::ThreadEnd, false, 0, arg(c, 1));
    });
    b.bind("ThreadManForUser", "sceKernelDelayThread", [](Runtime &, AllegrexContext &c) {
        static const bool trace = std::getenv("ALJIBAXC_TRACE_AUDIO") != nullptr;
        if (trace) std::fprintf(stderr, "[delay] t=%.1f ms %s %u us\n", double(K().now_us()) / 1000.0, K().current()->name.c_str(), arg(c, 0));
        K().block(c, WaitType::Delay, false, std::max<std::uint32_t>(arg(c, 0), 1));
    });
    b.bind("ThreadManForUser", "sceKernelDelayThreadCB", [](Runtime &, AllegrexContext &c) {
        K().block(c, WaitType::Delay, true, std::max<std::uint32_t>(arg(c, 0), 1));
    });
    b.bind("ThreadManForUser", "sceKernelGetThreadId", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(K().current()->uid)); });
    b.bind("ThreadManForUser", "sceKernelChangeThreadPriority", [](Runtime &, AllegrexContext &c) {
        K().set_priority(sarg(c, 0), sarg(c, 1)); ret(c, 0); K().yield_if_preempted(c);
    });
    b.bind("ThreadManForUser", "sceKernelChangeCurrentThreadAttr", [](Runtime &, AllegrexContext &c) {
        Thread *t = K().current(); t->attr = (t->attr & ~arg(c, 0)) | arg(c, 1); ret(c, 0);
    });
    // ---------------- semaphores
    b.bind("ThreadManForUser", "sceKernelCreateSema", [](Runtime &rt, AllegrexContext &c) {
        ret(c, std::uint32_t(K().create_sema(guest_str(rt, arg(c, 0), 32), arg(c, 1), sarg(c, 2), sarg(c, 3))));
    });
    b.bind("ThreadManForUser", "sceKernelDeleteSema", [](Runtime &, AllegrexContext &c) { ret(c, K().delete_sema(sarg(c, 0))); });
    b.bind("ThreadManForUser", "sceKernelSignalSema", [](Runtime &, AllegrexContext &c) {
        ret(c, K().signal_sema(c, sarg(c, 0), sarg(c, 1))); K().yield_if_preempted(c);
    });
    b.bind("ThreadManForUser", "sceKernelWaitSema", [](Runtime &, AllegrexContext &c) { K().wait_sema(c, sarg(c, 0), sarg(c, 1), arg(c, 2), false); });
    b.bind("ThreadManForUser", "sceKernelWaitSemaCB", [](Runtime &, AllegrexContext &c) { K().wait_sema(c, sarg(c, 0), sarg(c, 1), arg(c, 2), true); });
    b.bind("ThreadManForUser", "sceKernelPollSema", [](Runtime &, AllegrexContext &c) { ret(c, K().poll_sema(sarg(c, 0), sarg(c, 1))); });
    // ---------------- event flags
    b.bind("ThreadManForUser", "sceKernelCreateEventFlag", [](Runtime &rt, AllegrexContext &c) {
        ret(c, std::uint32_t(K().create_evf(guest_str(rt, arg(c, 0), 32), arg(c, 1), arg(c, 2))));
    });
    b.bind("ThreadManForUser", "sceKernelDeleteEventFlag", [](Runtime &, AllegrexContext &c) { ret(c, K().delete_evf(sarg(c, 0))); });
    b.bind("ThreadManForUser", "sceKernelSetEventFlag", [](Runtime &, AllegrexContext &c) {
        ret(c, K().set_evf(c, sarg(c, 0), arg(c, 1))); K().yield_if_preempted(c);
    });
    b.bind("ThreadManForUser", "sceKernelClearEventFlag", [](Runtime &, AllegrexContext &c) { ret(c, K().clear_evf(sarg(c, 0), arg(c, 1))); });
    b.bind("ThreadManForUser", "sceKernelWaitEventFlag", [](Runtime &, AllegrexContext &c) {
        K().wait_evf(c, sarg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3), arg(c, 4), false);
    });
    b.bind("ThreadManForUser", "sceKernelPollEventFlag", [](Runtime &, AllegrexContext &c) {
        ret(c, K().poll_evf(sarg(c, 0), arg(c, 1), arg(c, 2), arg(c, 3)));
    });
    b.bind("ThreadManForUser", "sceKernelExitDeleteThread", [](Runtime &, AllegrexContext &c) { K().exit_current(c, sarg(c, 0), true); });
    // No sceKernelWakeupThread is implemented: a sleeping thread sleeps for good.
    b.bind("ThreadManForUser", "sceKernelSleepThread", [](Runtime &, AllegrexContext &c) { K().block(c, WaitType::Sleep, false); });
    // ---------------- callbacks
    b.bind("ThreadManForUser", "sceKernelCreateCallback", [](Runtime &rt, AllegrexContext &c) {
        ret(c, std::uint32_t(K().create_callback(guest_str(rt, arg(c, 0), 32), arg(c, 1), arg(c, 2))));
    });
    b.bind("ThreadManForUser", "sceKernelDeleteCallback", [](Runtime &, AllegrexContext &c) { ret(c, K().delete_callback(sarg(c, 0))); });
    // ---------------- time
    b.bind("ThreadManForUser", "sceKernelGetSystemTimeLow", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(K().now_us())); });
    b.bind("UtilsForUser", "sceKernelLibcClock", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(K().now_us())); });
    b.bind("UtilsForUser", "sceKernelLibcTime", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t t = std::uint32_t(std::time(nullptr)); put32(rt, arg(c, 0), t); ret(c, t);
    });
    b.bind("UtilsForUser", "sceKernelLibcGettimeofday", [](Runtime &rt, AllegrexContext &c) {
        std::uint64_t us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        put32(rt, arg(c, 0), std::uint32_t(us / 1000000)); put32(rt, arg(c, 0) + 4, std::uint32_t(us % 1000000));
        ret(c, 0);
    });
    b.bind("UtilsForUser", "sceKernelDcacheWritebackAll", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("UtilsForUser", "sceKernelDcacheWritebackRange", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceSuspendForUser", "sceKernelPowerTick", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceSuspendForUser", "sceKernelPowerLock", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceSuspendForUser", "sceKernelPowerUnlock", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceSuspendForUser", "sceKernelVolatileMemUnlock", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    // The interpreter decodes from memory and the compiled code is per program,
    // so there is no instruction cache to drop (Symphony of the Night's overlays).
    // Symphony of the Night calls it after loading an overlay: its compiled code goes in (sotn_overlays.cpp).
    b.bind("UtilsForUser", "sceKernelIcacheInvalidateAll", [](Runtime &rt, AllegrexContext &c) { sotn_code_loaded(rt); ret(c, 0); });
    b.bind("UtilsForUser", "sceKernelIcacheInvalidateRange", [](Runtime &rt, AllegrexContext &c) { sotn_code_loaded(rt); ret(c, 0); });
    // ---------------- sub-interrupt handlers (Symphony of the Night: a VBLANK handler
    // drives its frame; its main loop waits for a flag the handler clears)
    struct SubIntr { std::uint32_t handler{}, arg{}; bool enabled{}; };
    static std::map<std::pair<int, int>, SubIntr> sub_intrs;
    static bool vblank_hooked = false;
    b.bind("InterruptManager", "sceKernelRegisterSubIntrHandler", [](Runtime &, AllegrexContext &c) {
        const int intno = sarg(c, 0), no = sarg(c, 1);
        if (intno < 0 || intno >= 67) { ret(c, 0x80020065u); return; }        // ILLEGAL_INTRCODE
        auto &h = sub_intrs[{intno, no}];
        if (h.handler) { ret(c, 0x80020067u); return; }                       // FOUND_HANDLER
        h.handler = arg(c, 2); h.arg = arg(c, 3); h.enabled = false;
        if (!vblank_hooked) {
            vblank_hooked = true;
            K().add_vblank_hook([] {
                for (auto &[key, s] : sub_intrs)
                    if (key.first == 30 && s.enabled && s.handler) K().raise_interrupt(s.handler, std::uint32_t(key.second), s.arg);
            });
        }
        ret(c, 0);
    });
    b.bind("InterruptManager", "sceKernelReleaseSubIntrHandler", [](Runtime &, AllegrexContext &c) {
        ret(c, sub_intrs.erase({sarg(c, 0), sarg(c, 1)}) ? 0 : 0x80020068u);   // NOTFOUND_HANDLER
    });
    auto sub_enable = [](AllegrexContext &c, bool on) {
        auto it = sub_intrs.find({sarg(c, 0), sarg(c, 1)});
        if (it == sub_intrs.end()) { ret(c, 0x80020068u); return; }
        it->second.enabled = on;
        ret(c, 0);
    };
    b.bind("InterruptManager", "sceKernelEnableSubIntr", [sub_enable](Runtime &, AllegrexContext &c) { sub_enable(c, true); });
    b.bind("InterruptManager", "sceKernelDisableSubIntr", [sub_enable](Runtime &, AllegrexContext &c) { sub_enable(c, false); });
    // ---------------- interrupts: single CPU, HLE calls are atomic
    b.bind("Kernel_Library", "sceKernelCpuSuspendIntr", [](Runtime &, AllegrexContext &c) { ret(c, 1); });
    b.bind("Kernel_Library", "sceKernelCpuResumeIntr", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    // ---------------- memory
    b.bind("SysMemUserForUser", "sceKernelAllocPartitionMemory", [](Runtime &rt, AllegrexContext &c) {
        std::string name = guest_str(rt, arg(c, 1), 32);
        SceUID id = K().alloc_block(name, arg(c, 2), arg(c, 3), arg(c, 4));
        if (config().verbose || id < 0)
            std::fprintf(stderr, "[mem] alloc '%s' part=%u type=%u size=%#x -> %s %08X (free %#x)\n", name.c_str(), arg(c, 0),
                         arg(c, 2), arg(c, 3), id < 0 ? "FAILED" : "at", id < 0 ? std::uint32_t(id) : K().block_addr(id), K().free_total());
        ret(c, std::uint32_t(id));
    });
    b.bind("SysMemUserForUser", "sceKernelGetBlockHeadAddr", [](Runtime &, AllegrexContext &c) { ret(c, K().block_addr(sarg(c, 0))); });
    b.bind("SysMemUserForUser", "sceKernelFreePartitionMemory", [](Runtime &, AllegrexContext &c) { ret(c, K().free_block(sarg(c, 0))); });
    // The SDK the game was built with (0x0MMmm...): the save-data utility picks
    // the encryption mode from it (SDK 4 and later: mode 5, older: mode 3).
    b.bind("SysMemUserForUser", "sceKernelSetCompiledSdkVersion", [](Runtime &, AllegrexContext &c) {
        g_compiled_sdk_version = arg(c, 0);
        std::fprintf(stderr, "[kernel] compiled SDK version %08X\n", g_compiled_sdk_version);
        ret(c, 0);
    });
    b.bind("SysMemUserForUser", "sceKernelSetCompilerVersion", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("SysMemUserForUser", "sceKernelPrintf", [](Runtime &rt, AllegrexContext &c) {
        if (config().verbose) std::fprintf(stderr, "[guest] %s\n", guest_str(rt, arg(c, 0)).c_str());
        ret(c, 0);
    });
    // ---------------- modules / exit
    b.bind("ModuleMgrForUser", "sceKernelGetModuleIdByAddress", [](Runtime &, AllegrexContext &c) { ret(c, 0x1001); });
    b.bind("ModuleMgrForUser", "sceKernelGetModuleId", [](Runtime &, AllegrexContext &c) { ret(c, 0x1001); });
    b.bind("ModuleMgrForUser", "sceKernelStopModule", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("ModuleMgrForUser", "sceKernelUnloadModule", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("ModuleMgrForUser", "sceKernelStopUnloadSelfModuleWithStatus", [](Runtime &rt, AllegrexContext &c) {
        exit_request().pending = true; rt.stop("module unloaded itself"); ret(c, 0);
    });
    b.bind("LoadExecForUser", "sceKernelRegisterExitCallback", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("LoadExecForUser", "sceKernelExitGame", [](Runtime &rt, AllegrexContext &c) {
        exit_request().pending = true; rt.stop("sceKernelExitGame"); ret(c, 0);
    });
    b.bind("LoadExecForUser", "sceKernelLoadExec", [](Runtime &rt, AllegrexContext &c) {
        auto &r = exit_request();
        r.pending = true; r.path = guest_str(rt, arg(c, 0));
        r.args.clear();
        if (std::uint32_t p = arg(c, 1)) {           // SceKernelLoadExecParam {size, args, argp, key}
            std::uint32_t n = rt.memory().load32(p + 4), a = rt.memory().load32(p + 8);
            for (std::uint32_t i = 0; i < n && a; i++) r.args.push_back(rt.memory().load8(a + i));
        }
        rt.stop("sceKernelLoadExec " + r.path);
        ret(c, 0);
    });
}

}  // namespace aljibaxc
