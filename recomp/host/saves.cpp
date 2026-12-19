// SPDX-License-Identifier: GPL-2.0-or-later
#include "saves.hpp"
#include "save_data/param_sfo.hpp"
#include "platform/utf8_path.hpp"
#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <iterator>
#include <system_error>

namespace fs = std::filesystem;

namespace aljibaxc::saves {
namespace {

bool starts_with(const std::string &s, const char *prefix) { return s.rfind(prefix, 0) == 0; }

// Files a save never carries but copies of one often do (Windows' thumbnail
// cache, Finder's metadata); left behind on import and export.
bool junk(const fs::path &p) {
    std::string n = p.filename().string();
    std::transform(n.begin(), n.end(), n.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return n == "thumbs.db" || n == "desktop.ini" || n == ".ds_store" || starts_with(n, "._");
}

bool is_save_folder(const fs::path &dir) {
    std::error_code ec;
    return fs::is_directory(dir, ec) && fs::is_regular_file(dir / "PARAM.SFO", ec);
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

std::string format_time(fs::file_time_type ft) {
    using namespace std::chrono;
    const auto sys = time_point_cast<system_clock::duration>(ft - fs::file_time_type::clock::now() + system_clock::now());
    const std::time_t t = system_clock::to_time_t(sys);
    std::tm tm{};
#ifdef _WIN32
    localtime_s(&tm, &t);
#else
    localtime_r(&t, &tm);
#endif
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H:%M", &tm);
    return buf;
}

std::string clean(std::string s) {                  // PARAM.SFO strings end in NUL; detail may hold newlines
    while (!s.empty() && s.back() == '\0') s.pop_back();
    for (char &c : s) if (c == '\n' || c == '\r') c = ' ';
    return s;
}

// Copies the files of save folder `from` into `to` (created), leaving junk out.
bool copy_save(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) { error = ec.message(); return false; }
    for (const auto &e : fs::directory_iterator(from, ec)) {
        if (!e.is_regular_file() || junk(e.path())) continue;
        fs::copy_file(e.path(), to / e.path().filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) { error = e.path().filename().string() + ": " + ec.message(); return false; }
        std::error_code keep;                       // the save's own time, not the copy's
        fs::last_write_time(to / e.path().filename(), fs::last_write_time(e.path(), keep), keep);
    }
    if (ec) { error = ec.message(); return false; }
    return true;
}

// The save folders `source` stands for (see import_saves).
std::vector<fs::path> save_folders_in(const fs::path &source) {
    std::vector<fs::path> out;
    std::error_code ec;
    if (is_save_folder(source)) { out.push_back(source); return out; }
    for (const fs::path &dir : {source, source / "SAVEDATA", source / "PSP" / "SAVEDATA"}) {
        if (!fs::is_directory(dir, ec)) continue;
        for (const auto &e : fs::directory_iterator(dir, ec))
            if (is_save_folder(e.path())) out.push_back(e.path());
        if (!out.empty()) break;
    }
    std::sort(out.begin(), out.end());
    return out;
}

}  // namespace

fs::path savedata_dir(const fs::path &ms_dir) { return ms_dir / "PSP" / "SAVEDATA"; }

std::vector<SaveInfo> list(const fs::path &ms_dir) {
    std::vector<SaveInfo> out;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(savedata_dir(ms_dir), ec)) {
        const std::string name = e.path().filename().string();
        if (!starts_with(name, game_id()) || !is_save_folder(e.path())) continue;
        SaveInfo info;
        info.folder = name;
        fs::file_time_type newest = fs::file_time_type::min();
        for (const auto &f : fs::directory_iterator(e.path(), ec)) {
            if (!f.is_regular_file()) continue;
            info.bytes += f.file_size(ec);
            newest = std::max(newest, f.last_write_time(ec));
        }
        info.modified = format_time(newest);
        std::ifstream in(e.path() / "PARAM.SFO", std::ios::binary);
        const std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
        if (auto sfo = portablekit::savedata::ParamSfo::parse(bytes)) {
            if (auto t = sfo->string("SAVEDATA_TITLE"); t && !clean(*t).empty()) info.title = clean(*t);
            else if (auto t2 = sfo->string("TITLE")) info.title = clean(*t2);
            if (auto d = sfo->string("SAVEDATA_DETAIL")) info.detail = clean(*d);
        }
        out.push_back(std::move(info));
    }
    std::sort(out.begin(), out.end(), [](const SaveInfo &a, const SaveInfo &b) { return a.folder < b.folder; });
    return out;
}

Result import_saves(const fs::path &source, const fs::path &ms_dir, const fs::path &backup_root) {
    Result r;
    const std::vector<fs::path> found = save_folders_in(source);
    if (found.empty()) {
        r.lines.push_back("No save found there. Choose a save folder (one with a PARAM.SFO, such as " +
                          std::string(game_id()) + "), a SAVEDATA folder, or a memory stick.");
        return r;
    }
    const fs::path backups = backup_root / stamp_now();
    std::error_code ec;
    int imported = 0;
    for (const fs::path &from : found) {
        const std::string name = from.filename().string();
        if (!starts_with(name, game_id())) {
            r.lines.push_back(name + ": a save of another game or another release (this one is " + std::string(game_id()) +
                              "), left out");
            continue;
        }
        const fs::path to = savedata_dir(ms_dir) / name;
        if (fs::equivalent(from, to, ec)) { r.lines.push_back(name + ": already this memory stick's save"); continue; }
        if (fs::exists(to, ec)) {                        // the current save goes to the backups first
            std::string error;
            if (!copy_save(to, backups / name, error)) { r.lines.push_back(name + ": could not back up the current save (" + error + "), not imported"); continue; }
            r.location = backups;
            fs::remove_all(to, ec);
        }
        std::string error;
        if (!copy_save(from, to, error)) { r.lines.push_back(name + ": copy failed (" + error + ")"); continue; }
        r.lines.push_back(name + ": imported");
        ++imported;
    }
    if (!r.location.empty()) r.lines.push_back("The saves that were replaced are in " + aljibaxc::core::path_to_utf8(r.location));
    r.ok = imported > 0;
    return r;
}

Result export_saves(const fs::path &ms_dir, const fs::path &destination) {
    Result r;
    const std::vector<SaveInfo> saves = list(ms_dir);
    if (saves.empty()) { r.lines.push_back("There are no saves to export yet."); return r; }
    const fs::path root = destination / ("AljibaXC saves " + stamp_now());
    for (const SaveInfo &s : saves) {
        std::string error;
        if (!copy_save(savedata_dir(ms_dir) / s.folder, root / "PSP" / "SAVEDATA" / s.folder, error)) {
            r.lines.push_back(s.folder + ": copy failed (" + error + ")");
            continue;
        }
        r.lines.push_back(s.folder + ": exported");
        r.ok = true;
    }
    r.location = root;
    if (r.ok) r.lines.push_back("Copy the PSP folder inside it to a memory stick's root, or into PPSSPP's memstick folder.");
    return r;
}

}  // namespace aljibaxc::saves
