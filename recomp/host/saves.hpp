// SPDX-License-Identifier: GPL-2.0-or-later
// Save management for the settings menu: listing the game's saves on the
// memory stick, importing saves (from PPSSPP, a PSP or the internet) and
// exporting them in the layout a PSP memory stick and PPSSPP use.
#pragma once
#include <cstdint>
#include "release.hpp"
#include <filesystem>
#include <string>
#include <vector>

namespace aljibaxc::saves {

// The running release's save folders begin with its disc ID (ULES00841,
// ULUS10277: release.hpp).
inline const char *game_id() { return current_release().disc_id; }

struct SaveInfo {
    std::string folder;   // the folder name, e.g. ULES00841
    std::string title;    // PARAM.SFO SAVEDATA_TITLE (or TITLE)
    std::string detail;   // PARAM.SFO SAVEDATA_DETAIL
    std::string modified; // the newest file's time, "YYYY-MM-DD HH:MM"
    std::uintmax_t bytes{};
};

// ms_dir/PSP/SAVEDATA.
std::filesystem::path savedata_dir(const std::filesystem::path &ms_dir);
// The game's saves on the memory stick, by folder name.
std::vector<SaveInfo> list(const std::filesystem::path &ms_dir);

struct Result {
    bool ok{};
    std::vector<std::string> lines;   // what happened, for the menu
    std::filesystem::path location;   // export: the folder made; import: the backup folder, if any
};

// Imports the game's saves from `source`: a save folder (one with a
// PARAM.SFO), a SAVEDATA folder holding save folders, or a folder holding
// PSP/SAVEDATA (a memory stick or PPSSPP's memstick folder). Encrypted saves
// (PSP, PPSSPP) and decrypted ones (save tools) are both taken as they are;
// the game reads either. A save that is replaced is first moved to
// `backup_root`/<date time>/<folder>.
Result import_saves(const std::filesystem::path &source, const std::filesystem::path &ms_dir,
                    const std::filesystem::path &backup_root);

// Copies every save of the game to `destination`/AljibaXC saves <date time>/PSP/SAVEDATA/<folder>:
// the PSP folder goes to the root of a memory stick, or into PPSSPP's memstick folder.
Result export_saves(const std::filesystem::path &ms_dir, const std::filesystem::path &destination);

}  // namespace aljibaxc::saves
