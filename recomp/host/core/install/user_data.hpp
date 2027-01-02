// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/install/user_data.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include "platform/utf8_path.hpp"

#include <filesystem>
#include <string>

namespace aljibaxc::core::install {

// AljibaXC: the renderer's data directory: its pipeline cache and texture packs
// (textures/<disc id>). The host points it at gpu/ next to the executable.
// Yakumo's installer (its executable, disc image and settings.ini kept here)
// is not part of this project.

// Where the data directory is, and why. The first that applies wins:
//
//   CommandLine  --data-dir DIR
//   Environment  ALJIBAXC_DATA_DIR
//   Portable     data/ next to the executable, when portable.txt or data/ is
//                there, --portable was given or ALJIBAXC_PORTABLE=1 is set
//   PerUser      SDL_GetPrefPath("PSPRecomp", "DraculaXChronicles")
//
// ALJIBAXC_PORTABLE=0 turns the portable check off.
enum class DataSource { CommandLine, Environment, Portable, PerUser };

// A portable copy: a file of this name next to the executable, or the data
// folder itself, keeps all of the renderer's data in that folder.
inline constexpr const char *kPortableMarkerFile = "portable.txt";
inline constexpr const char *kPortableDataFolder = "data";

struct DataDirectory {
    std::filesystem::path path;
    DataSource source = DataSource::PerUser;
};

// Command-line choices, made before the first call below.
void set_data_directory_override(std::filesystem::path directory); // --data-dir
void set_portable_requested();                                     // --portable
// AljibaXC: the "textures" folder beside the program, where players put packs as
// textures/<disc id>; looked in before <data directory>/textures. Empty: none.
void set_texture_packs_directory(std::filesystem::path directory);
[[nodiscard]] const std::filesystem::path &texture_packs_directory();

// The data directory for this run, decided once and then kept.
[[nodiscard]] const DataDirectory &data_directory();
// data_directory().path.
[[nodiscard]] std::filesystem::path user_data_directory();

// The rules above, without the process's own state, for tests: executable_dir
// is where the executable is, portable whether --portable or ALJIBAXC_PORTABLE=1
// asked for portable mode, and no_portable whether ALJIBAXC_PORTABLE=0 turned
// the check off. Empty when portable mode is not on there.
[[nodiscard]] std::filesystem::path portable_data_directory(
    const std::filesystem::path &executable_dir, bool portable, bool no_portable);
// SDL_GetPrefPath("PSPRecomp", "DraculaXChronicles"), or the same location computed by hand in
// a build without SDL: where an installed copy keeps its data. SDL creates the
// directory if it does not exist yet.
[[nodiscard]] std::filesystem::path per_user_data_directory();
// The same location worked out from the environment, without creating it;
// empty when it cannot be told.
[[nodiscard]] std::filesystem::path expected_per_user_data_directory();

// UTF-8 conversions for paths shown in dialogs, stored in settings or received
// from SDL (platform/utf8_path.hpp).
using aljibaxc::core::path_from_utf8;
using aljibaxc::core::path_to_utf8;

} // namespace aljibaxc::core::install
