// SPDX-License-Identifier: GPL-2.0-or-later
// Saves that are interrupted, cut short, edited or refused by the disk (recomp/host/save_store.hpp).
// Stand-alone, in recomp/host (g++; with cl: /TP /std:c++20 /EHsc /I. /Ipk /I../third_party /I../../deps/PSPRecomp/include and the same files):
//   g++ -std=c++20 -I. -Ipk -I../third_party -I../../deps/PSPRecomp/include ../tools/save_store_test.cpp save_store.cpp
//       pk/save_data/*.cpp pk/crypto_keys_builtin.cpp ../third_party/tiny_aes/aes.c -o save_store_test
//   save_store_test <new empty folder>            the checks
//   save_store_test <folder> hammer               saves without end, to be killed at any moment
//   save_store_test <folder> verify               what a killed run left: a whole save?
#include "save_store.hpp"
#include "save_data/param_sfo.hpp"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <set>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace fs = std::filesystem;
namespace sd = portablekit::savedata;
using namespace aljibaxc::save_store;
namespace {
constexpr std::size_t kSize = 0x20AC0;
const std::string kName = "DRACULA.BIN";
const Key kKey = sd::Block{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
int failures = 0;
void expect(bool ok, const char *what) { failures += !ok; std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what); }

struct Saved { Bytes data, sfo; };
Bytes plain(unsigned n) { Bytes d(kSize, 0); std::memcpy(d.data() + 100, &n, 4); return d; }   // mostly zeros, as a save is
Saved make(const Bytes &d, std::uint8_t random) {
    sd::Block r{}; r.fill(random);
    Saved s; s.data = sd::encrypt_data(d, sd::CryptMode::Mode3, &*kKey, r);
    Bytes list(3168, 0), params(128, 0);
    std::copy(kName.begin(), kName.end(), list.begin());
    const sd::Block h = sd::data_file_hash(s.data, sd::CryptMode::Mode3, &*kKey);
    std::copy(h.begin(), h.end(), list.begin() + 13);
    sd::ParamSfo sfo; sfo.set_binary("SAVEDATA_FILE_LIST", list, 3168); sfo.set_binary("SAVEDATA_PARAMS", params, 128);
    s.sfo = sfo.serialize(); sd::sign_param_sfo(s.sfo, *sfo.data_offset("SAVEDATA_PARAMS"), sd::CryptMode::Mode3);
    return s;
}
void put(const fs::path &p, const Bytes &b) { std::ofstream(p, std::ios::binary).write(reinterpret_cast<const char *>(b.data()), std::streamsize(b.size())); }

struct Stick {
    fs::path dir, root; std::uint8_t random = 1;
    double times[3]{}; int timed = 0;
    explicit Stick(const fs::path &at) : dir(at / "saves" / "ULES00841"), root(at / "save-backups") {}
    bool save(unsigned n) {                                // the same steps as savedata() in hle_system.cpp
        const Bytes d = plain(n);
        const Saved s = make(d, random++);
        const auto t0 = std::chrono::steady_clock::now();
        keep_copy(dir, kName, kKey, root);
        std::string e;
        const auto t1 = std::chrono::steady_clock::now();
        if (!write_save(dir, kName, s.data, s.sfo, e)) return false;
        const auto t2 = std::chrono::steady_clock::now();
        keep_copy(dir, kName, kKey, root, &d);
        const auto t3 = std::chrono::steady_clock::now();
        const auto ms = [](auto a, auto b) { return std::chrono::duration<double, std::milli>(b - a).count(); };
        times[0] += ms(t0, t1); times[1] += ms(t1, t2); times[2] += ms(t2, t3); ++timed;
        return true;
    }
    // The save's number, or -1 when it is not a whole, matching save.
    long now(const fs::path &d) const {
        const Bytes f = read_file(d / kName);
        const Check c = check(f, read_file(d / "PARAM.SFO"), kName, kKey);
        if (!c.hash_ok) return -1;
        const Bytes p = *sd::decrypt_data(f, *c.mode, &*kKey);
        unsigned n; std::memcpy(&n, p.data() + 100, 4); return long(n);
    }
    long now() const { return now(dir); }
    std::set<long> kept() const {
        std::set<long> out; std::error_code ec;
        for (const auto &e : fs::directory_iterator(root / "auto", ec)) if (e.path().extension() != ".new" && fs::exists(e.path() / "ULES00841")) out.insert(now(e.path() / "ULES00841"));
        return out;
    }
    int aside() const { int n = 0; std::error_code ec; for (const auto &e : fs::directory_iterator(root, ec)) n += e.path().filename() != "auto"; return n; }
    bool empties() const { for (const auto &e : fs::directory_iterator(root / "auto")) if (fs::is_empty(e.path())) return true; return false; }
    bool leftovers() const { for (const auto &e : fs::directory_iterator(dir)) if (e.path().extension() == ".new") return true; return false; }
    bool fix() { return repair(dir, kName, kKey, root); }
};
}  // namespace

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const fs::path at = argv[1];
    if (argc > 2) {
        Stick s(at);
        if (!std::strcmp(argv[2], "hammer")) for (unsigned n = 1;; ++n) if (!s.save(n)) return 1;
        // The two renames are not one step: between them the data is the previous save, still whole.
        const Bytes f = read_file(s.dir / kName);
        const auto p = sd::decrypt_data(f, sd::CryptMode::Mode3, &*kKey);
        unsigned n = 0; if (p && p->size() >= 104) std::memcpy(&n, p->data() + 100, 4);
        const bool whole = f.size() == kSize + 16 && p && *p == plain(n) && n > 0;
        bool copies = true;
        for (long k : s.kept()) copies = copies && k > 0;
        const long before = long(n); const bool matched = s.now() > 0;
        const bool again = s.save(n + 1) && s.now() == before + 1 && !s.leftovers() && !s.empties() && !fs::exists(s.root / "auto" / "unfinished.new");
        const bool ok = whole && copies && again;
        std::printf("%s save %u %s, %s; copies %s; next save %s\n", ok ? "ok  " : "FAIL", n, whole ? "whole" : "DAMAGED",
                    matched ? "matched" : "between the renames", copies ? "whole" : "NOT ALL WHOLE", again ? "works" : "FAILED");
        return ok ? 0 : 1;
    }
    { Stick s(at / "keep"); for (unsigned n = 1; n <= 8; ++n) s.save(n);
      expect(s.now() == 8, "the last save is in place");
      expect(s.kept() == std::set<long>{4, 5, 6, 7, 8}, "five copies, the newest ones");
      s.save(8); s.save(8); expect(s.kept() == std::set<long>{4, 5, 6, 7, 8}, "the same data again takes no copy");
      expect(!s.leftovers() && s.aside() == 0, "nothing left over");
      fs::create_directories(s.root / "2026-01-01 000000" / "ULES00841"); s.save(9);
      expect(fs::exists(s.root / "2026-01-01 000000" / "ULES00841"), "a backup of an import is not touched");
      fs::create_directories(s.root / "auto" / "my copy" / "x"); s.save(10); s.save(11);
      expect(fs::exists(s.root / "auto" / "my copy"), "a folder with another name is not touched"); }
    { Stick s(at / "first"); const Saved a = make(plain(77), 9); fs::create_directories(s.dir); put(s.dir / kName, a.data); put(s.dir / "PARAM.SFO", a.sfo);
      s.save(1); expect(s.kept() == std::set<long>{1, 77}, "a save from elsewhere is kept before it is replaced"); }
    const auto damage = [&](const char *where, const char *what, auto change, bool repaired, int aside = 1) {
        Stick s(at / where); s.save(1); s.save(2); s.save(3); change(s);
        const Bytes before = read_file(s.dir / kName);
        const bool did = s.fix();
        expect(did == repaired && (repaired ? s.now() == 3 && s.aside() == aside : s.aside() == 0 && read_file(s.dir / kName) == before), what);
    };
    damage("empty", "empty file: put back", [](Stick &s) { put(s.dir / kName, {}); }, true);
    damage("cut", "cut short: put back", [](Stick &s) { fs::resize_file(s.dir / kName, 70000); }, true);
    damage("zeros", "all zeros, right size: put back", [](Stick &s) { put(s.dir / kName, Bytes(kSize + 16, 0)); }, true);
    damage("tail", "zeros from the middle on: put back", [](Stick &s) { Bytes b = read_file(s.dir / kName); std::fill(b.begin() + 65536, b.end(), std::uint8_t(0)); put(s.dir / kName, b); }, true);
    damage("info", "PARAM.SFO empty: put back", [](Stick &s) { put(s.dir / "PARAM.SFO", {}); }, true, 0);
    damage("between", "stopped between the renames: PARAM.SFO put back", [](Stick &s) { put(s.dir / "PARAM.SFO", make(plain(4), 8).sfo); }, true, 0);
    damage("fine", "a good save: left alone", [](Stick &) {}, false);
    damage("gone", "an erased save: stays erased", [](Stick &s) { fs::remove(s.dir / kName); }, false);
    damage("plain", "decrypted by a tool: left alone", [](Stick &s) { put(s.dir / kName, plain(50)); }, false);
    damage("edited", "edited and encrypted, old PARAM.SFO: left alone", [](Stick &s) { put(s.dir / kName, make(plain(50), 7).data); }, false);
    { Stick s(at / "older"); s.save(1); s.save(2); s.save(3); put(s.dir / kName, {});
      for (const auto &e : fs::directory_iterator(s.root / "auto")) if (s.now(e.path() / "ULES00841") == 3) put(e.path() / "ULES00841" / kName, Bytes(100, 1));
      expect(s.fix() && s.now() == 2, "newest copy damaged too: the one before"); }
    { Stick s(at / "none"); s.save(1); fs::remove_all(s.root); put(s.dir / kName, {}); expect(!s.fix() && read_file(s.dir / kName).empty(), "damaged without copies: left as it is"); }
    { Stick s(at / "over"); for (unsigned n = 1; n <= 5; ++n) s.save(n); fs::resize_file(s.dir / kName, 5000); s.save(6);
      expect(s.now() == 6 && s.kept() == std::set<long>{2, 3, 4, 5, 6} && s.aside() == 1, "saving over a damaged save pushes out no good copy early"); }
    { Stick s(at / "refused"); s.save(1); fs::create_directories(s.dir / (kName + ".new") / "x");
      expect(!s.save(2) && s.now() == 1, "the new file cannot be made: error, old save whole"); }
    { Stick s(at / "nobackup"); put(at / "nobackup-file", {1}); s.root = at / "nobackup-file"; expect(s.save(1) && s.save(2) && s.now() == 2, "copies impossible: the save itself still works"); }
#ifdef _WIN32
    { Stick s(at / "locked"); s.save(1);
      HANDLE h = CreateFileW((s.dir / kName).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
      const bool saved = s.save(2); CloseHandle(h);
      expect(!saved && s.now() == 1 && !s.leftovers(), "save file held by another program: error, old save whole"); s.save(3); expect(s.now() == 3, "... and the next save works"); }
#else
    { Stick s(at / "full"); s.save(1); fs::create_symlink("/dev/full", s.dir / (kName + ".new"));
      expect(!s.save(2) && s.now() == 1 && !s.leftovers(), "disk full (data): error, old save whole");
      fs::create_symlink("/dev/full", s.dir / "PARAM.SFO.new");
      expect(!s.save(2) && s.now() == 1 && !s.leftovers(), "disk full (PARAM.SFO): error, old save whole"); s.save(3); expect(s.now() == 3, "... and the next save works"); }
#endif
    { Stick s(at / "time"); for (unsigned n = 1; n <= 40; ++n) s.save(n);
      std::printf("ms a save, on average: old one kept %.1f, written %.1f, copied %.1f\n", s.times[0] / s.timed, s.times[1] / s.timed, s.times[2] / s.timed); }
    std::printf("%d failed\n", failures);
    return failures != 0;
}
