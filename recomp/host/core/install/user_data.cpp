// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/install/user_data.cpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "install/user_data.hpp"

#include "app_paths.hpp"
#include "psprecomp/common.hpp"

#include <string>
#include <system_error>
#include <utility>

#if defined(ALJIBAXC_HAS_SDL)
#include <SDL3/SDL_filesystem.h>
#include <SDL3/SDL_stdinc.h>
#endif

namespace aljibaxc::core::install {
namespace {

// AljibaXC: the per-user fallback; normally the host points the data directory at a
// folder next to the executable (set_data_directory_override).
constexpr const char *kOrganization = "PSPRecomp";
constexpr const char *kApplication = "DraculaXChronicles";

std::filesystem::path &command_line_directory() {
    static std::filesystem::path directory;
    return directory;
}

bool &portable_requested() {
    static bool requested = false;
    return requested;
}

} // namespace

std::filesystem::path per_user_data_directory() {
#if defined(ALJIBAXC_HAS_SDL)
    char *pref = SDL_GetPrefPath(kOrganization, kApplication);
    if (pref == nullptr)
        throw psprecomp::Error(std::string("Cannot determine the user data directory: ") + SDL_GetError());
    std::filesystem::path result = path_from_utf8(pref);
    SDL_free(pref);
    return result;
#else
    std::filesystem::path result = expected_per_user_data_directory();
    if (result.empty()) throw psprecomp::Error("Cannot determine the user data directory; set ALJIBAXC_DATA_DIR");
    return result;
#endif
}

std::filesystem::path expected_per_user_data_directory() {
    // The locations SDL_GetPrefPath uses, so builds with and without SDL agree.
    std::filesystem::path base;
#if defined(_WIN32)
    base = environment_path("APPDATA");
#elif defined(__APPLE__)
    if (const auto home = environment_path("HOME"); !home.empty()) base = home / "Library" / "Application Support";
#else
    base = environment_path("XDG_DATA_HOME");
    if (const auto home = environment_path("HOME"); base.empty() && !home.empty()) base = home / ".local" / "share";
#endif
    if (base.empty()) return {};
    return base / kOrganization / kApplication;
}

std::filesystem::path portable_data_directory(
    const std::filesystem::path &executable_dir, bool portable, bool no_portable) {
    if (executable_dir.empty() || no_portable) return {};
    const std::filesystem::path data = executable_dir / kPortableDataFolder;
    std::error_code ec;
    if (portable || std::filesystem::exists(executable_dir / kPortableMarkerFile, ec) ||
        std::filesystem::is_directory(data, ec))
        return data;
    return {};
}

void set_data_directory_override(std::filesystem::path directory) {
    command_line_directory() = std::move(directory);
}

namespace {
std::filesystem::path &texture_packs_folder() {
    static std::filesystem::path directory;
    return directory;
}
} // namespace

void set_texture_packs_directory(std::filesystem::path directory) {
    texture_packs_folder() = std::move(directory);
}

const std::filesystem::path &texture_packs_directory() {
    return texture_packs_folder();
}

void set_portable_requested() {
    portable_requested() = true;
}

const DataDirectory &data_directory() {
    static const DataDirectory resolved = [] {
        DataDirectory result;
        if (!command_line_directory().empty()) {
            result.path = command_line_directory();
            result.source = DataSource::CommandLine;
            return result;
        }
        if (std::filesystem::path dir = environment_path("ALJIBAXC_DATA_DIR"); !dir.empty()) {
            result.path = std::move(dir);
            result.source = DataSource::Environment;
            return result;
        }
#if !defined(ALJIBAXC_ANDROID_APP)
        const std::optional<std::string> portable_env = environment_utf8("ALJIBAXC_PORTABLE");
        const bool env_on = portable_env == "1";
        const bool env_off = portable_env == "0";
        const std::filesystem::path portable =
            portable_data_directory(executable_directory(), portable_requested() || env_on, env_off);
        if (!portable.empty()) {
            result.path = portable;
            result.source = DataSource::Portable;
            return result;
        }
#endif
        result.path = per_user_data_directory();
        result.source = DataSource::PerUser;
        return result;
    }();
    return resolved;
}

std::filesystem::path user_data_directory() {
    return data_directory().path;
}

} // namespace aljibaxc::core::install
