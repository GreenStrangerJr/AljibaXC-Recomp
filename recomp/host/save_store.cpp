// SPDX-License-Identifier: GPL-2.0-or-later
#include "save_store.hpp"
#include "save_data/param_sfo.hpp"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <system_error>
#include <thread>
#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;
namespace sd = portablekit::savedata;

namespace aljibaxc::save_store {
namespace {

constexpr const char *kSfo = "PARAM.SFO";
constexpr const char *kNew = ".new";                       // being written; no PSP save file ends like this
constexpr std::size_t kSector = 512;

bool unfinished(const fs::path &p) { return p.extension() == kNew; }

fs::path new_name(fs::path p) { p += kNew; return p; }

bool write_new(const fs::path &path, std::span<const std::uint8_t> bytes, bool flush, std::string &error) {
#ifdef _WIN32
    std::FILE *f = _wfopen(path.c_str(), L"wb");
#else
    std::FILE *f = std::fopen(path.c_str(), "wb");
#endif
    if (!f) { error = std::strerror(errno); return false; }
    bool ok = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size() && std::fflush(f) == 0;
#ifdef _WIN32
    if (ok && flush) ok = _commit(_fileno(f)) == 0;
#else
    if (ok && flush) ok = ::fsync(fileno(f)) == 0;
#endif
    if (!ok) error = std::strerror(errno);
    if (std::fclose(f) != 0 && ok) { ok = false; error = std::strerror(errno); }
    if (!ok) { std::error_code ec; fs::remove(path, ec); }
    return ok;
}

// On Windows a virus scanner or a cloud drive may hold the old file for a moment.
bool rename_over(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    for (int tries = 0; tries < 15; ++tries) {
        fs::rename(from, to, ec);
        if (!ec) return true;
#ifndef _WIN32
        break;
#else
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
#endif
    }
    error = ec.message();
    return false;
}

std::string stamp_now() {
    const std::time_t t = std::time(nullptr);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H%M%S", &tm);
    return buf;
}

// Copies a save folder's files into `to`, which must not exist yet.
bool copy_folder(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) { error = ec.message(); return false; }
    fs::directory_iterator it(from, ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        std::error_code e;
        if (!it->is_regular_file(e) || unfinished(it->path())) continue;
        fs::copy_file(it->path(), to / it->path().filename(), e);
        if (e) { error = e.message(); return false; }
    }
    if (ec) { error = ec.message(); return false; }
    return true;
}

struct Copy { unsigned long number; fs::path top, save; };

// "<number> <date time>": the number gives the order, so a clock set back does not matter.
std::optional<unsigned long> copy_number(const std::string &n) {
    std::size_t digits = 0;
    while (digits < n.size() && std::isdigit(static_cast<unsigned char>(n[digits]))) ++digits;
    if (digits < 4 || digits > 9 || digits == n.size() || n[digits] != ' ' || n.size() != digits + 18) return std::nullopt;
    return std::strtoul(n.c_str(), nullptr, 10);
}

// The copies of this save folder, newest first; `last`: the highest number any copy has.
std::vector<Copy> copies(const fs::path &root, const fs::path &folder, unsigned long &last) {
    std::vector<Copy> out;
    std::vector<fs::path> empty;                           // stopped while an old copy was removed
    last = 0;
    std::error_code ec;
    fs::directory_iterator it(root / "auto", ec);
    for (; !ec && it != fs::directory_iterator(); it.increment(ec)) {
        const auto number = copy_number(it->path().filename().string());
        if (!number) continue;
        last = std::max(last, *number);
        std::error_code e;
        if (fs::is_directory(it->path() / folder, e)) out.push_back({*number, it->path(), it->path() / folder});
        else if (fs::is_empty(it->path(), e) && !e) empty.push_back(it->path());
    }
    for (const fs::path &p : empty) { std::error_code e; fs::remove(p, e); }
    std::sort(out.begin(), out.end(), [](const Copy &a, const Copy &b) { return a.number > b.number; });
    return out;
}

// The game's data: two saves of the same data differ on the disk (a random header).
Bytes game_data(Bytes data, const Check &c, const Key &key) {
    if (c.hash_ok)
        if (auto plain = sd::decrypt_data(data, *c.mode, &*key)) return *plain;
    return data;
}

// A cut-off write or a power cut leaves whole sectors of zeros; encrypted data has none.
bool zeroed_sector(std::span<const std::uint8_t> d) {
    for (std::size_t at = 0; at < d.size(); at += kSector) {
        const auto s = d.subspan(at, std::min(kSector, d.size() - at));
        if (s.size() >= 32 && std::all_of(s.begin(), s.end(), [](std::uint8_t b) { return b == 0; })) return true;
    }
    return false;
}

}  // namespace

Bytes read_file(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    Bytes out;
    char part[16384];
    while (in.read(part, sizeof part), in.gcount() > 0) out.insert(out.end(), part, part + in.gcount());
    return out;
}

bool replace_file(const fs::path &path, std::span<const std::uint8_t> bytes, bool flush, std::string &error) {
    const fs::path fresh = new_name(path);
    if (!write_new(fresh, bytes, flush, error)) return false;
    if (rename_over(fresh, path, error)) return true;
    std::error_code ec;
    fs::remove(fresh, ec);
    return false;
}

bool write_save(const fs::path &dir, const std::string &name, std::span<const std::uint8_t> data,
                std::span<const std::uint8_t> sfo, std::string &error) {
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) { error = ec.message(); return false; }
    const fs::path file = dir / name, info = dir / kSfo;
    const bool had_info = fs::exists(info, ec);
    const Bytes old_info = read_file(info);
    // Both are complete on the disk before either replaces anything.
    bool ok = write_new(new_name(file), data, true, error) && write_new(new_name(info), sfo, true, error);
    if (ok && (ok = rename_over(new_name(info), info, error)) && !(ok = rename_over(new_name(file), file, error))) {
        std::string ignored;                               // the old data keeps its own PARAM.SFO
        if (had_info) replace_file(info, old_info, true, ignored);
        else fs::remove(info, ec);
    }
    if (!ok) { fs::remove(new_name(file), ec); fs::remove(new_name(info), ec); }
    return ok;
}

Check check(std::span<const std::uint8_t> data, std::span<const std::uint8_t> sfo, const std::string &name, const Key &key) {
    Check c;
    const auto info = sd::ParamSfo::parse(sfo);
    if (!info) return c;
    if (const auto *params = info->binary("SAVEDATA_PARAMS"); params && !params->empty()) c.mode = sd::mode_from_flags((*params)[0]);
    const auto *list = info->binary("SAVEDATA_FILE_LIST");
    if (!list || !c.mode || !key || data.size() <= sd::kEncryptedHeaderSize) return c;
    for (std::size_t e = 0; e + 32u <= list->size(); e += 32u) {
        const char *entry = reinterpret_cast<const char *>(list->data() + e);
        if (std::string(entry, strnlen(entry, 13)) != name) continue;
        sd::Block stored{};
        std::copy(list->begin() + std::ptrdiff_t(e + 13u), list->begin() + std::ptrdiff_t(e + 29u), stored.begin());
        c.hash_ok = !sd::is_zero(stored) && sd::data_file_hash(data, *c.mode, &*key) == stored;
    }
    return c;
}

void keep_copy(const fs::path &dir, const std::string &name, const Key &key, const fs::path &root, const Bytes *written) {
    unsigned long last = 0;
    std::vector<Copy> kept = copies(root, dir.filename(), last);
    Bytes newest, newest_sfo;
    if (!kept.empty()) { newest = read_file(kept.front().save / name); newest_sfo = read_file(kept.front().save / kSfo); }
    // The hashes and the encryption are slow on a phone, so they are left out where they can tell nothing new.
    if (written) {                                         // just written, so whole: only "is the data new?" is open
        if (!newest.empty()) {
            const auto info = sd::ParamSfo::parse(newest_sfo);
            const auto *params = info ? info->binary("SAVEDATA_PARAMS") : nullptr;
            const auto mode = key && params && !params->empty() ? sd::mode_from_flags((*params)[0]) : std::nullopt;
            const auto plain = mode ? sd::decrypt_data(newest, *mode, &*key) : std::optional<Bytes>(newest);
            if (plain && plain->size() >= written->size() && plain->size() < written->size() + 16u &&
                std::equal(written->begin(), written->end(), plain->begin())) return;
        }
    } else {
        Bytes data = read_file(dir / name);
        if (!newest.empty() && data == newest && read_file(dir / kSfo) == newest_sfo) return;
        if (repair(dir, name, key, root)) return;          // a damaged save never pushes out a good copy
        if (data.size() <= sd::kEncryptedHeaderSize) return;
        if (!newest.empty() && game_data(newest, check(newest, newest_sfo, name, key), key) ==
                                   game_data(data, check(data, read_file(dir / kSfo), name, key), key)) return;
    }
    char number[16];
    std::snprintf(number, sizeof number, "%04lu ", last + 1);
    const fs::path top = root / "auto" / (number + stamp_now()), fresh = root / "auto" / "unfinished.new";
    std::error_code ec;
    std::string error;
    fs::remove_all(fresh, ec);                             // left by a crash
    if (!copy_folder(dir, fresh / dir.filename(), error) || !rename_over(fresh, top, error)) {
        std::fprintf(stderr, "[save] could not keep a copy of the save: %s\n", error.c_str());
        fs::remove_all(fresh, ec);
        return;
    }
    for (std::size_t i = kKept - 1; i < kept.size(); ++i) {
        if (!rename_over(kept[i].save, fresh, error)) continue;   // whole or gone, also when stopped here
        fs::remove_all(fresh, ec);
        fs::remove(kept[i].top, ec);                       // only when nothing else is in it
    }
}

bool repair(const fs::path &dir, const std::string &name, const Key &key, const fs::path &root) {
    const fs::path file = dir / name;
    std::error_code ec;
    if (!key || !fs::is_regular_file(file, ec)) return false;   // no save, or erased: nothing to repair
    const Bytes data = read_file(file), sfo = read_file(dir / kSfo);
    if (check(data, sfo, name, key).hash_ok) return false;
    unsigned long last = 0;
    for (const Copy &copy : copies(root, dir.filename(), last)) {
        const Bytes good = read_file(copy.save / name), good_sfo = read_file(copy.save / kSfo);
        if (!check(good, good_sfo, name, key).hash_ok) continue;
        std::string error;
        if (data == good) {                                // only PARAM.SFO is wrong: broken, or the program was stopped between the two renames
            if (!replace_file(dir / kSfo, good_sfo, true, error)) return false;
            std::fprintf(stderr, "[save] PARAM.SFO did not belong to the save: put back from copy %lu\n", copy.number);
            return true;
        }
        // Shorter than the same save decrypted (up to 15 bytes of padding and the header less), or as long
        // as the encrypted one with a sector of zeros.
        const bool cut = data.size() + sd::kEncryptedHeaderSize + 15u < good.size();
        const bool zeroed = data.size() == good.size() && zeroed_sector(data);
        if (!cut && !zeroed) return false;
        fs::path aside = root / (stamp_now() + " damaged");
        for (int n = 2; fs::exists(aside, ec); ++n) aside = root / (stamp_now() + " damaged " + std::to_string(n));
        if (!copy_folder(dir, aside / dir.filename(), error) || !write_save(dir, name, good, good_sfo, error)) {
            std::fprintf(stderr, "[save] the save is damaged and its copy could not be put back: %s\n", error.c_str());
            return false;
        }
        std::fprintf(stderr, "[save] the save was damaged (%zu bytes of %zu%s): copy %lu put back, the damaged one kept in %s\n", data.size(),
                     good.size(), zeroed ? ", parts of it zero" : "", copy.number, aside.string().c_str());
        return true;
    }
    return false;
}

}  // namespace aljibaxc::save_store
