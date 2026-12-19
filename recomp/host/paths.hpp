// SPDX-License-Identifier: GPL-2.0-or-later
// Program-relative paths (portable builds): everything the program writes lives
// next to its executable, wherever that folder is.
#pragma once
#include <filesystem>
namespace aljibaxc {
const std::filesystem::path &app_dir();          // the executable's folder
std::filesystem::path captures_dir();            // screenshots and frame dumps (created on demand)
}
