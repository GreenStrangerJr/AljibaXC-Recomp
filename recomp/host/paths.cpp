// SPDX-License-Identifier: GPL-2.0-or-later
#include "paths.hpp"
#include <system_error>
#ifdef _WIN32
#include <windows.h>
#elif defined(__ANDROID__)
#include <SDL3/SDL_system.h>
#else
#include <unistd.h>
#include <climits>
#endif
namespace aljibaxc {
const std::filesystem::path &app_dir() {
    static const std::filesystem::path dir = [] {
        std::error_code ec;
#if defined(__ANDROID__)
        // The app's folder on the shared storage (Android/data/<package>/files):
        // a PC sees it over USB, so the log, settings and saves can be reached
        // there. The private internal folder if the shared one is missing.
        if (const char *external = SDL_GetAndroidExternalStoragePath()) {
            std::filesystem::create_directories(external, ec);
            return std::filesystem::path(external);
        }
        if (const char *internal = SDL_GetAndroidInternalStoragePath()) return std::filesystem::path(internal);
        return std::filesystem::current_path(ec);
#elif defined(_WIN32)
        wchar_t buf[MAX_PATH * 4];
        DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(sizeof buf / sizeof buf[0]));
        if (n > 0 && n < sizeof buf / sizeof buf[0]) return std::filesystem::path(buf).parent_path();
#else
        auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
        if (!ec) return exe.parent_path();
#endif
        return std::filesystem::current_path(ec);
    }();
    return dir;
}
std::filesystem::path captures_dir() {
    std::filesystem::path d = app_dir() / "captures";
    std::error_code ec;
    std::filesystem::create_directories(d, ec);
    return d;
}
}  // namespace aljibaxc
