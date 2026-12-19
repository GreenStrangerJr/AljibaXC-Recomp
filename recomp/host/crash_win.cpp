// SPDX-License-Identifier: GPL-2.0-or-later
// Windows: print the exception code and address of a fatal crash (a stack
// overflow otherwise terminates the process without any message), and set the
// system timer resolution to 1 ms for accurate frame pacing.
#include "crash.hpp"
#ifdef _WIN32
#include <windows.h>
#include <timeapi.h>
#include <cstdio>
#pragma comment(lib, "winmm.lib")

namespace aljibaxc {
namespace {
LONG WINAPI on_crash(EXCEPTION_POINTERS *info) {
    const DWORD code = info->ExceptionRecord->ExceptionCode;
    const char *what = code == EXCEPTION_STACK_OVERFLOW ? " (stack overflow)"
                     : code == EXCEPTION_ACCESS_VIOLATION ? " (access violation)" : "";
    std::fprintf(stderr, "[host] crash: exception 0x%08lX%s at %p\n", static_cast<unsigned long>(code), what,
                 info->ExceptionRecord->ExceptionAddress);
    std::fflush(stderr);
    return EXCEPTION_EXECUTE_HANDLER;
}
}  // namespace

void install_crash_handler() {
    timeBeginPeriod(1);                        // 1 ms timer resolution: sleeps stop overshooting by ~15 ms
    ULONG reserve = 64 * 1024;                 // stack kept free so the handler can run after an overflow
    SetThreadStackGuarantee(&reserve);
    SetUnhandledExceptionFilter(&on_crash);
}
}  // namespace aljibaxc
#else
namespace aljibaxc { void install_crash_handler() {} }
#endif
