// SPDX-License-Identifier: GPL-2.0-or-later
// How a save reaches the disk and what protects it (sceUtilitySavedata, hle_system.cpp):
//   - a new save is written beside the old one, flushed to the disk, then renamed over it, so
//     a crash, a power cut or a full disk leaves one of the two, never a part of one;
//   - the last kKept saves that differ are kept in <root>/auto/<number> <date time>/<save folder>,
//     which SAVE FILE > IMPORT accepts like any other save folder;
//   - a save that is plainly damaged (cut short, or with zeroed disk sectors) is moved aside to
//     <root>/<date time> damaged and the newest good copy takes its place;
//     a PARAM.SFO that does not belong to a kept save is put right.
// The files themselves are the PSP's, unchanged.
#pragma once
#include "save_data/savedata_crypto.hpp"
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace aljibaxc::save_store {

using Bytes = std::vector<std::uint8_t>;
using Key = std::optional<portablekit::savedata::Block>;   // the game's key, when it gives one

inline constexpr std::size_t kKept = 5;

Bytes read_file(const std::filesystem::path &path);

// Replaces `path` as a whole; on failure the old file is untouched. `flush`: wait for the disk.
bool replace_file(const std::filesystem::path &path, std::span<const std::uint8_t> bytes, bool flush, std::string &error);

// Replaces a save's data file and PARAM.SFO; on failure the old save is still there.
bool write_save(const std::filesystem::path &dir, const std::string &name, std::span<const std::uint8_t> data,
                std::span<const std::uint8_t> sfo, std::string &error);

// What PARAM.SFO says about the data file `name`.
struct Check {
    std::optional<portablekit::savedata::CryptMode> mode;
    bool hash_ok{};                                        // the file is exactly the one PARAM.SFO was written for
};
Check check(std::span<const std::uint8_t> data, std::span<const std::uint8_t> sfo, const std::string &name, const Key &key);

// Keeps a copy of the save in `dir`, unless the newest copy holds the same game data. Never fails the caller.
// `written`: the game data write_save has just put there.
void keep_copy(const std::filesystem::path &dir, const std::string &name, const Key &key, const std::filesystem::path &root,
               const Bytes *written = nullptr);

// Puts the newest good copy in place of a plainly damaged save. True when it did. Saves that are
// only unusual (decrypted, edited or re-encrypted by a PC tool, older plaintext ones) are left alone.
bool repair(const std::filesystem::path &dir, const std::string &name, const Key &key, const std::filesystem::path &root);

}  // namespace aljibaxc::save_store
