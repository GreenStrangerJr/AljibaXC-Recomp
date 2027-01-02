// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC - runs Castlevania: The Dracula X Chronicles (ULES00841) BOOT.BIN on
// PSPRecomp with the AljibaXC host kernel and HLE. Headless for now.
//
//   AljibaXC [BOOT.BIN] --iso FILE [--ms DIR] [--frames N] [--press FROM-TO:BUTTONS]
//                     [--language N] [--realtime] [--verbose] [--max-dispatches N]
//                     [--headless] [--scale N] [--screenshot FILE FRAME] [--dump-index]
//                     [--dump-audio DIR] [--no-audio] [--gedump FRAME FILE]
#include "sotn_overlays.hpp"
#include "sotn_options.hpp"
#include "backends.hpp"
#include "hle.hpp"
#include "iso.hpp"
#include "release.hpp"
#include "Core/ELF/PrxDecrypter.h"   // recomp/third_party/ppsspp (GPL; CREDITS.md)
#include "crash.hpp"
#include "fps60.hpp"
#include "cow_snapshot.hpp"
#include "native_menu.hpp"
#include "input_replay.hpp"
#include "debug_warp.hpp"
#include "game_fixes.hpp"
#include "local_coop.hpp"
#include "rondo_fixes.hpp"
#include "rondo_scenes.hpp"
#include "debug_flags.hpp"
#include <cstdlib>
#include <array>
#include <cstring>
#include "settings.hpp"
#include "gpu_raster.hpp"
#ifdef ALJIBAXC_YAKUMO_RENDERER
#include "yakumo_video.hpp"
#include "core/gpu/graphics_test.hpp"
#include "core/gpu/ge_state.hpp"   // geometry_reuse_next_frame (ALJIBAXC_GE_REUSE_STATS)
#include "menu.hpp"
#include "saves.hpp"
#include "platform/utf8_path.hpp"
#include "perf/frame_stats.hpp"
#include "settings/settings.hpp"
#include <SDL3/SDL.h>
#endif
#ifdef __ANDROID__
// The app's code is libmain.so: SDL's activity calls SDL_main, which this
// header makes of main() below.
#include <SDL3/SDL_main.h>
#include <SDL3/SDL_system.h>
#include "platform/android_jni.hpp"
#include "platform/android_touch.hpp"
#include <fcntl.h>
#include <pthread.h>
#endif
#include "anim_trace.hpp"
#include "write_probe.hpp"
#include "quad_probe.hpp"
#include "write_watch.hpp"
#include "paths.hpp"
#include "frontend.hpp"
#include "ge_soft.hpp"
#include "png.hpp"
#include "audio_out.hpp"
#ifdef ALJIBAXC_SDL
#include "platform_sdl.hpp"
#endif
#include "psprecomp/common.hpp"
#include "psprecomp/elf32.hpp"
#include <chrono>
#include <thread>
#include <deque>
#include <fstream>
#include <ctime>
#include <cstdint>
#include <cctype>
#ifdef _WIN32
#include <process.h>
extern "C" __declspec(dllimport) unsigned long __stdcall WaitForSingleObject(void *, unsigned long);
extern "C" __declspec(dllimport) void *__stdcall GetStdHandle(unsigned long);
extern "C" __declspec(dllimport) unsigned long __stdcall GetFileType(void *);
#else
#include <unistd.h>
#include <sys/wait.h>
#endif
#include <algorithm>
#include <fstream>
#include <cstdlib>
#include <array>
#include <cstring>
#include <cstring>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <iostream>
#include <map>
#include <sstream>

static void setenv_portable(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
}

using namespace psprecomp;
namespace aljibaxc { std::uint64_t ge_prim_count(); }

#if defined(__ANDROID__) && defined(ALJIBAXC_PGO_GENERATE)
// AljibaXC: the instrumented build for profile-guided optimisation
// (CMake -DALJIBAXC_ANDROID_PGO=GENERATE). The counts go to aljibaxc-pgo-%m.profraw in the app's folder
// (reachable with adb, as the log); %m merges every run and every restart into the same file. Android may
// kill the app without running exit handlers, so a thread writes the counts every 20 s (and resets them, so
// no count is added twice); restarts and a normal end write too.
#include <mutex>
extern "C" {
int __llvm_profile_write_file(void);
void __llvm_profile_set_filename(const char *);
void __llvm_profile_reset_counters(void);
}
namespace {
std::mutex g_pgo_mutex;
void pgo_flush() {
    std::lock_guard<std::mutex> lock(g_pgo_mutex);
    if (__llvm_profile_write_file() == 0) __llvm_profile_reset_counters();
}
void pgo_start() {
    static const std::string name = (aljibaxc::app_dir() / "aljibaxc-pgo-%m.profraw").string();
    __llvm_profile_set_filename(name.c_str());
    std::thread([] { for (;;) { std::this_thread::sleep_for(std::chrono::seconds(20)); pgo_flush(); } }).detach();
    std::fprintf(stderr, "[pgo] instrumented build (slow on purpose): counts to %s every 20 s\n", name.c_str());
}
}  // namespace
#endif

namespace {
constexpr std::uint32_t kLoadBase = kDefaultPspUserLoadBase;
constexpr std::uint32_t kUserEnd = 0x0A000000;
constexpr std::uint32_t kBootPathAddr = 0x08000200;

struct Stub { std::string lib; std::uint32_t nid; };
std::map<std::uint32_t, Stub> g_stub_at;

void stub_trampoline(Runtime &rt, AllegrexContext &c) {
    auto it = g_stub_at.find(c.pc);
    if (it == g_stub_at.end()) { rt.stop("no import at stub"); return; }
    // (ALJIBAXC_TRACE_HLE tracing lives in Binder::bind, for interpreter and AOT builds.)
    rt.invoke_import(it->second.lib, it->second.nid, c);
}

// ALJIBAXC_SHOT_EVERY=N (tests): ALJIBAXC_SHOT_RANGE keeps one frame in N.
bool shot_every(unsigned since_start) {
    static const unsigned n = [] { const char *e = std::getenv("ALJIBAXC_SHOT_EVERY"); return e && std::atoi(e) > 1 ? unsigned(std::atoi(e)) : 1u; }();
    return since_start % n == 0;
}

std::uint32_t parse_buttons(const std::string &s) {
    static const std::map<std::string, std::uint32_t> names = {
        {"SELECT", 0x1}, {"START", 0x8}, {"UP", 0x10}, {"RIGHT", 0x20}, {"DOWN", 0x40}, {"LEFT", 0x80},
        {"L", 0x100}, {"R", 0x200}, {"TRIANGLE", 0x1000}, {"CIRCLE", 0x2000}, {"CROSS", 0x4000}, {"SQUARE", 0x8000}};
    std::uint32_t b = 0; std::stringstream ss(s); std::string t;
    while (std::getline(ss, t, '+')) { auto it = names.find(t); if (it != names.end()) b |= it->second; }
    return b;
}

std::uint32_t image_end(const Elf32Image &elf) {
    std::uint64_t end = 0;
    for (std::size_t i = 0; i < elf.segments().size(); ++i) {
        const auto &seg = elf.segments()[i];
        if (seg.type != 1u) continue;
        end = std::max<std::uint64_t>(end, elf.segment_runtime_address(i, kLoadBase) + seg.memory_size);
    }
    return std::uint32_t(end);
}
}  // namespace


static int run_host(int argc, char **argv);


// ---- sceKernelLoadExec support ----------------------------------------------
#ifdef ALJIBAXC_AOT_PCE
namespace psprecomp { void register_pce_functions(Runtime &runtime); }
#endif
#ifdef ALJIBAXC_AOT_PEKE
namespace psprecomp { void register_peke_functions(Runtime &runtime); }
#endif
// The US release's code (tools/release_aot.py): BOOT.BIN, PCE.ELF, PEKE.ELF.
#ifdef ALJIBAXC_AOT_US
namespace psprecomp { void register_us_functions(Runtime &runtime); }
#endif
#ifdef ALJIBAXC_AOT_US_PCE
namespace psprecomp { void register_us_pce_functions(Runtime &runtime); }
#endif
#ifdef ALJIBAXC_AOT_US_PEKE
namespace psprecomp { void register_us_peke_functions(Runtime &runtime); }
#endif
namespace {
bool is_eboot_path(const std::string &p) {            // the game's own executable
    std::string u; for (char ch : p) u += char(std::toupper(static_cast<unsigned char>(ch)));
    return u.find("SYSDIR/EBOOT.BIN") != std::string::npos || u.find("SYSDIR/BOOT.BIN") != std::string::npos;
}
std::string disc_relative(const std::string &p) {      // "disc0:/PSP_GAME/..." -> "PSP_GAME/..."
    std::string r = p;
    if (auto c = r.find(':'); c != std::string::npos) r = r.substr(c + 1);
    while (!r.empty() && r[0] == '/') r.erase(0, 1);
    return r;
}
std::string hex_encode(const std::vector<std::uint8_t> &b) {
    static const char *d = "0123456789ABCDEF";
    std::string s; for (auto x : b) { s += d[x >> 4]; s += d[x & 15]; }
    return s;
}
std::vector<std::uint8_t> hex_decode(const std::string &s) {
    std::vector<std::uint8_t> b;
    for (std::size_t i = 0; i + 1 < s.size(); i += 2) b.push_back(std::uint8_t(std::stoul(s.substr(i, 2), nullptr, 16)));
    return b;
}
// Threads writing F12 reports' frames from before F12 (joined before the host ends).
std::vector<std::thread> &report_writers() { static std::vector<std::thread> w; return w; }

// The command line for the program sceKernelLoadExec asked for: this one's, with
// the new --exec (and none of the options that belonged to this start only). A
// replay belongs to the program it was recorded in; --record goes on, into a
// file of the new program's own (record_segment_path).
std::vector<std::string> relaunch_args(int argc, char **argv) {
    std::vector<std::string> args;
    // After --replay-until the player is playing: the next program runs in real time.
    bool took_over = false;
    for (int i = 0; i < argc; i++) took_over |= std::strcmp(argv[i], "--replay-until") == 0;
    for (int i = 0; i < argc; i++) {
        std::string a = argv[i];
        if (took_over && a == "--fast") continue;
        if (a == "--exec" || a == "--exec-args" || a == "--handover" || a == "--window-pos" || a == "--replay" ||
            a == "--replay-until") { ++i; continue; }
        if (a == "--language" && aljibaxc::exit_request().new_language) { ++i; continue; }   // the menu's choice instead
        args.push_back(a);
    }
    args.push_back("--exec"); args.push_back(aljibaxc::exit_request().path);
    if (!aljibaxc::exit_request().args.empty()) { args.push_back("--exec-args"); args.push_back(hex_encode(aljibaxc::exit_request().args)); }
    return args;
}

// ---- Window handover -------------------------------------------------------------
// A program started by sceKernelLoadExec is a new process (a clean machine). So
// that the player never sees the window go: this process starts the next one
// while its own window still shows the last frame; the next one builds its window
// hidden, in the same place and mode, shows it with its first frame and then
// creates the file named by --handover; only then does this window close.
#ifdef _WIN32
using ChildProcess = intptr_t;
constexpr ChildProcess kNoChild = -1;
#else
using ChildProcess = pid_t;
constexpr ChildProcess kNoChild = -1;
#endif
ChildProcess g_child = kNoChild;          // started by the handover; main() waits for it
int g_child_status = 0; bool g_child_done = false;

ChildProcess spawn_nowait(const std::vector<std::string> &args) {
#ifdef _WIN32
    std::vector<std::string> quoted;
    for (const auto &a : args) quoted.push_back(a.find_first_of(" \t") != std::string::npos ? "\"" + a + "\"" : a);
    std::vector<const char *> av;
    for (const auto &a : quoted) av.push_back(a.c_str());
    av.push_back(nullptr);
    return _spawnv(_P_NOWAIT, args[0].c_str(), av.data());
#else
    const pid_t pid = fork();
    if (pid == 0) {
        std::vector<char *> av;
        for (const auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
        av.push_back(nullptr);
        execv(args[0].c_str(), av.data());
        _exit(127);
    }
    return pid;
#endif
}
bool child_exited() {                     // without waiting
    if (g_child == kNoChild || g_child_done) return true;
#ifdef _WIN32
    return WaitForSingleObject(reinterpret_cast<void *>(g_child), 0) == 0;
#else
    int st = 0;
    if (waitpid(g_child, &st, WNOHANG) == g_child) { g_child_done = true; g_child_status = WIFEXITED(st) ? WEXITSTATUS(st) : 1; return true; }
    return false;
#endif
}
int wait_child() {
    if (g_child == kNoChild) return 1;
    if (g_child_done) return g_child_status;
#ifdef _WIN32
    int st = 0;
    if (_cwait(&st, g_child, 0) == -1) return 1;
    return st;
#else
    int st = 0;
    if (waitpid(g_child, &st, 0) != g_child) return 1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : 1;
#endif
}

int restart_self(const std::vector<std::string> &args) {
#ifdef _WIN32
    // _spawnv joins arguments with spaces: quote the ones that contain spaces.
    std::vector<std::string> quoted;
    for (const auto &a : args) quoted.push_back(a.find_first_of(" \t") != std::string::npos ? "\"" + a + "\"" : a);
    std::vector<const char *> av;
    for (const auto &a : quoted) av.push_back(a.c_str());
    av.push_back(nullptr);
    intptr_t rc = _spawnv(_P_WAIT, args[0].c_str(), av.data());
    if (rc == -1) { std::perror("[host] restart failed"); return 1; }
    return int(rc);
#elif defined(__ANDROID__)
    // An app cannot exec itself: the arguments wait in a file, and the activity
    // starts the app afresh (a new process) which reads them (main()).
    {
        std::ofstream out(aljibaxc::app_dir() / "aljibaxc_next_args.txt", std::ios::trunc);
        for (std::size_t i = 1; i < args.size(); i++) out << args[i] << "\n";
    }
#ifdef ALJIBAXC_PGO_GENERATE
    pgo_flush();
#endif
    aljibaxc::core::android::relaunch();
    std::fprintf(stderr, "[host] restart failed (the activity could not start again)\n");
    return 1;
#else
    std::vector<char *> av;
    for (const auto &a : args) av.push_back(const_cast<char *>(a.c_str()));
    av.push_back(nullptr);
    execv(args[0].c_str(), av.data());
    std::perror("[host] restart failed");
    return 1;
#endif
}
// SHA-1 (FIPS 180-4), for the disc check below.
std::array<std::uint8_t, 20> sha1(const std::uint8_t *data, std::size_t size) {
    std::uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    const auto rol = [](std::uint32_t x, int n) { return (x << n) | (x >> (32 - n)); };
    const auto block = [&](const std::uint8_t *p) {
        std::uint32_t w[80];
        for (int i = 0; i < 16; i++) w[i] = std::uint32_t(p[4 * i]) << 24 | std::uint32_t(p[4 * i + 1]) << 16 | std::uint32_t(p[4 * i + 2]) << 8 | p[4 * i + 3];
        for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        std::uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; i++) {
            const std::uint32_t f = i < 20 ? ((b & c) | (~b & d)) + 0x5A827999u : i < 40 ? (b ^ c ^ d) + 0x6ED9EBA1u
                                  : i < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDCu : (b ^ c ^ d) + 0xCA62C1D6u;
            const std::uint32_t t = rol(a, 5) + f + e + w[i];
            e = d; d = c; c = rol(b, 30); b = a; a = t;
        }
        h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    };
    std::size_t i = 0;
    for (; i + 64 <= size; i += 64) block(data + i);
    std::uint8_t tail[128] = {};
    const std::size_t rest = size - i;
    std::memcpy(tail, data + i, rest);
    tail[rest] = 0x80;
    const std::size_t len = rest < 56 ? 64 : 128;
    const std::uint64_t bits = std::uint64_t(size) * 8;
    for (int k = 0; k < 8; k++) tail[len - 1 - k] = std::uint8_t(bits >> (8 * k));
    block(tail);
    if (len == 128) block(tail + 64);
    std::array<std::uint8_t, 20> out{};
    for (int k = 0; k < 20; k++) out[k] = std::uint8_t(h[k / 4] >> (24 - 8 * (k % 4)));
    return out;
}

bool is_plain_elf(const std::vector<std::uint8_t> &b) {
    return b.size() >= 4 && b[0] == 0x7F && b[1] == 'E' && b[2] == 'L' && b[3] == 'F';
}

std::vector<std::uint8_t> read_disc_file(const char *path) {
    const auto e = aljibaxc::iso().lookup(path);
    if (!e) return {};
    std::vector<std::uint8_t> bytes(e->size);
    aljibaxc::iso().read(std::uint64_t(e->lba) * aljibaxc::IsoImage::kSector, bytes.data(), bytes.size());
    return bytes;
}

// The game's program from the open disc image: PSP_GAME/SYSDIR/BOOT.BIN, the
// plain copy discs carry, or else EBOOT.BIN decrypted (PSN images have a blank
// BOOT.BIN; PPSSPP's PrxDecrypter, recomp/third_party/ppsspp). Empty if neither
// gives a plain ELF. *source tells which one it came from.
std::vector<std::uint8_t> read_disc_boot(const char **source = nullptr) {
    std::vector<std::uint8_t> boot = read_disc_file("PSP_GAME/SYSDIR/BOOT.BIN");
    if (is_plain_elf(boot)) {
        if (source) *source = "BOOT.BIN";
        return boot;
    }
    const std::vector<std::uint8_t> eboot = read_disc_file("PSP_GAME/SYSDIR/EBOOT.BIN");
    if (eboot.size() < 0x150 || std::memcmp(eboot.data(), "~PSP", 4) != 0) return {};
    std::vector<std::uint8_t> plain(eboot.size());
    const int n = pspDecryptPRX(eboot.data(), plain.data(), std::uint32_t(eboot.size()));
    if (n <= 0) {
        std::fprintf(stderr, "[host] the disc's BOOT.BIN is blank and its EBOOT.BIN does not decrypt (%d)\n", n);
        return {};
    }
    plain.resize(std::size_t(n));
    if (!is_plain_elf(plain)) return {};
    std::fprintf(stderr, "[host] the disc's BOOT.BIN is blank: EBOOT.BIN decrypted (%d bytes)\n", n);
    if (source) *source = "EBOOT.BIN (decrypted)";
    return plain;
}

// The open disc image holds the executable the game code was generated from
// (Europe, ULES00841, version 1.03: the disc, or the PSN release with the same game).
// Which one it is becomes the running release (release.hpp).
bool disc_is_supported() {
    const std::vector<std::uint8_t> bytes = read_disc_boot();
    if (bytes.empty()) return false;
    char hex[41] = {};
    const auto sum = sha1(bytes.data(), bytes.size());
    for (int k = 0; k < 20; k++) std::snprintf(hex + 2 * k, 3, "%02x", sum[k]);
    if (const aljibaxc::ReleaseInfo *r = aljibaxc::release_by_boot_sha1(hex)) {
        aljibaxc::set_current_release(*r);
        return true;
    }
    std::fprintf(stderr, "[host] the disc's BOOT.BIN has SHA-1 %s, not one of a supported release\n", hex);
    return false;
}
}  // namespace

#ifdef __ANDROID__
// RECOMP SETTINGS → SAVES on Android: IMPORT and EXPORT through the system's
// folder picker. Its folders are content:// documents, not paths, so a save is
// copied through the app's own folder: IMPORT copies the save folders found in
// the picked folder there and imports them from there as on the desktop;
// EXPORT writes the export there and copies it into the picked folder.
namespace android_saves {
namespace fs = std::filesystem;
using namespace aljibaxc;

bool copy_document_to_file(const std::string &uri, const fs::path &to) {
    const int fd = aljibaxc::core::android::open_document(uri, "r");
    if (fd < 0) return false;
    std::FILE *out = std::fopen(to.c_str(), "wb");
    bool ok = out != nullptr;
    char buffer[1 << 16];
    std::uint64_t total = 0;
    while (ok) {
        const ssize_t n = ::read(fd, buffer, sizeof buffer);
        if (n == 0) break;
        if (n < 0 || std::fwrite(buffer, 1, std::size_t(n), out) != std::size_t(n)) ok = false;
        total += std::uint64_t(n);
        if (total > (64u << 20)) ok = false;                 // no save file is this big
    }
    if (out) std::fclose(out);
    ::close(fd);
    return ok;
}

bool copy_file_to_document(const fs::path &from, const std::string &folder_uri) {
    const std::optional<std::string> uri = aljibaxc::core::android::create(folder_uri, from.filename().string(), false);
    if (!uri) return false;
    const int fd = aljibaxc::core::android::open_document(*uri, "w");
    if (fd < 0) return false;
    std::FILE *in = std::fopen(from.c_str(), "rb");
    bool ok = in != nullptr;
    char buffer[1 << 16];
    while (ok) {
        const std::size_t n = std::fread(buffer, 1, sizeof buffer, in);
        if (n == 0) break;
        for (std::size_t done = 0; done < n;) {
            const ssize_t w = ::write(fd, buffer + done, n - done);
            if (w <= 0) { ok = false; break; }
            done += std::size_t(w);
        }
    }
    if (in) std::fclose(in);
    ::close(fd);
    return ok;
}

// The save folders (those holding a PARAM.SFO) in a picked folder, at most four
// levels down (memory stick root, PSP, SAVEDATA, the save), copied under `to`.
int copy_saves_from(const std::string &folder_uri, const std::string &name, const fs::path &to, int depth, int &listed) {
    if (++listed > 400) return 0;                            // not a whole phone's storage
    const auto entries = aljibaxc::core::android::list_folder(folder_uri);
    if (!entries) return 0;
    const bool is_save = std::any_of(entries->begin(), entries->end(), [](const aljibaxc::core::android::Entry &e) {
        return !e.directory && e.name == "PARAM.SFO";
    });
    if (is_save) {
        std::error_code ec;
        const fs::path dir = to / name;
        fs::create_directories(dir, ec);
        for (const auto &e : *entries)
            if (!e.directory && e.name.find('/') == std::string::npos && e.name != "." && e.name != ".." &&
                !copy_document_to_file(e.uri, dir / e.name)) {
                std::fprintf(stderr, "[saves] %s/%s: could not be read\n", name.c_str(), e.name.c_str());
                return 0;
            }
        return 1;
    }
    int found = 0;
    if (depth < 4)
        for (const auto &e : *entries)
            if (e.directory) found += copy_saves_from(e.uri, e.name, to, depth + 1, listed);
    return found;
}

bool copy_folder_to_documents(const fs::path &from, const std::string &folder_uri) {
    const std::optional<std::string> dir = aljibaxc::core::android::create(folder_uri, from.filename().string(), true);
    if (!dir) return false;
    std::error_code ec;
    for (const auto &e : fs::directory_iterator(from, ec)) {
        const bool ok = e.is_directory() ? copy_folder_to_documents(e.path(), *dir) : copy_file_to_document(e.path(), *dir);
        if (!ok) return false;
    }
    return !ec;
}

fs::path work_dir(const char *what) {
    std::error_code ec;
    const fs::path dir = app_dir() / what;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

constexpr const char *kTreePrefix = "content-tree:";

// The menu's pick_folder on Android: the picked folder as a path to import from
// (its saves copied into the app first), or for EXPORT the folder's document.
void pick(int action) {
    const std::optional<std::string> tree = aljibaxc::core::android::pick_folder();
    if (!tree) { native_menu_folder_chosen(action, ""); return; }
    const std::string root = aljibaxc::core::android::tree_root(*tree);
    if (action == 2) { native_menu_folder_chosen(2, kTreePrefix + root); return; }
    const fs::path to = work_dir("save-import");
    int listed = 0;
    const std::string name = aljibaxc::core::android::document_name(root).value_or("picked");
    const int found = copy_saves_from(root, name, to, 0, listed);
    std::fprintf(stderr, "[saves] %d save folder%s copied from the picked folder\n", found, found == 1 ? "" : "s");
    native_menu_folder_chosen(1, aljibaxc::core::path_to_utf8(to));     // none found: import says so
}

// EXPORT: as on the desktop into the app's own folder, then copied into the picked one.
saves::Result export_to(const fs::path &ms, const std::string &target) {
    if (target.rfind(kTreePrefix, 0) != 0) return saves::export_saves(ms, aljibaxc::core::path_from_utf8(target));
    const fs::path staging = work_dir("save-export");
    saves::Result r = saves::export_saves(ms, staging);
    if (r.ok) {
        if (copy_folder_to_documents(r.location, target.substr(std::strlen(kTreePrefix)))) {
            r.lines.push_back("Copied into the picked folder as " + r.location.filename().string());
        } else {
            r.ok = false;
            r.lines.push_back("Could not write into the picked folder");
        }
    }
    std::error_code ec;
    fs::remove_all(staging, ec);
    return r;
}

}  // namespace android_saves

// First start on Android: the player picks the disc image with the system's
// document picker, and it is copied into the app's game folder once (the
// picker's document can only be read through a file descriptor, and the
// permission does not outlive the app).
// On failure: empty, and why in `problem` (for the Choose .iso / Close box).
static std::string android_import_iso(const std::filesystem::path &game_dir, bool intro, std::string &problem) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_Init(SDL_INIT_VIDEO);
    const char *title = "AljibaXC";
    if (intro)
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title,
            "Please choose your disc image (.iso) of the game.\n\n"
            "It is copied into the app once (about 1 GB, it takes a minute); the game starts after that.", nullptr);
    problem = "No disc image was chosen.";
    const std::optional<std::string> uri = aljibaxc::core::android::pick_document();
    if (!uri) return {};
    const int fd = aljibaxc::core::android::open_document(*uri, "r");
    if (fd < 0) {
        std::fprintf(stderr, "[host] cannot open the chosen document %s\n", uri->c_str());
        problem = "The chosen file could not be opened.";
        return {};
    }
    std::error_code ec;
    std::filesystem::create_directories(game_dir, ec);
    const std::filesystem::path out = game_dir / "game.iso", part = game_dir / "game.iso.part";
    std::FILE *f = std::fopen(part.c_str(), "wb");
    problem = "The disc image could not be copied (is there enough free space?).";
    if (!f) { ::close(fd); return {}; }
    std::vector<char> buf(4u << 20);
    std::uint64_t total = 0; bool ok = true;
    for (;;) {
        const ssize_t n = ::read(fd, buf.data(), buf.size());
        if (n < 0) { ok = false; break; }
        if (n == 0) break;
        if (std::fwrite(buf.data(), 1, std::size_t(n), f) != std::size_t(n)) { ok = false; break; }
        total += std::uint64_t(n);
        if ((total & ((256u << 20) - 1)) < std::uint64_t(n)) std::fprintf(stderr, "[host] copying the disc image: %llu MB\n", (unsigned long long)(total >> 20));
    }
    ::close(fd);
    if (std::fclose(f) != 0) ok = false;
    if (!ok || total < 32 * 2048) {
        std::filesystem::remove(part, ec);
        return {};
    }
    std::filesystem::rename(part, out, ec);
    std::fprintf(stderr, "[host] disc image copied: %llu bytes -> %s\n", (unsigned long long)total, out.c_str());
    if (ec) return {};
    problem.clear();
    return out.string();
}

// A disc image that cannot be used: Choose .iso (true) picks another, Close (false,
// also the Back key) ends the app.
static bool android_choose_again(const std::string &problem) {
    if (!SDL_WasInit(SDL_INIT_VIDEO)) SDL_Init(SDL_INIT_VIDEO);
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose .iso"},
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Close"},
    };
    const SDL_MessageBoxData box = {SDL_MESSAGEBOX_ERROR | SDL_MESSAGEBOX_BUTTONS_LEFT_TO_RIGHT, nullptr, "AljibaXC",
                                    problem.c_str(), 2, buttons, nullptr};
    int chosen = 0;
    return SDL_ShowMessageBox(&box, &chosen) && chosen == 1;
}
#endif

static int run_guarded(int argc, char **argv) {
    try {
        return run_host(argc, argv);
    } catch (const std::exception &e) {               // never die silently (Windows shows only an exit code)
        std::fprintf(stderr, "[host] fatal: %s\n", e.what());
#if defined(ALJIBAXC_SDL) && !defined(__ANDROID__)
        bool test = false;                           // a test must not wait for a click
        for (int i = 1; i < argc; i++) test |= std::strcmp(argv[i], "--headless") == 0 || std::strcmp(argv[i], "--test-window") == 0;
        if (!test) aljibaxc::show_error_box(std::string("AljibaXC had to stop:\n\n") + e.what());
#endif
        return 1;
    }
}

static int run_host(int argc, char **argv) {
    using namespace aljibaxc;
    // No arguments is the normal portable start (a double-click): the disc image
    // comes from the game folder and saves go to the saves folder.
    if (argc >= 2 && (std::strcmp(argv[1], "--help") == 0 || std::strcmp(argv[1], "-h") == 0)) {
        std::cerr << "usage: AljibaXC [BOOT.BIN] --iso FILE [--ms DIR] [--frames N] [--press FROM-TO:BUTTONS]\n"
                     "                [--language N] [--realtime] [--verbose] [--max-dispatches N]\n"
                     "                [--headless] [--scale N] [--screenshot FILE FRAME] [--dump-index]\n"
                     "                [--dump-audio DIR] [--no-audio] [--gedump FRAME FILE]\n";
        return 2;
    }
    auto &cfg = config();
    // BOOT.BIN is optional: if the first argument is an option, it comes from the disc.
    int first_opt = 2;
    std::string boot = argc >= 2 ? argv[1] : "--";
    if (boot.rfind("--", 0) == 0) { boot = "BOOT.BIN"; first_opt = 1; }
    unsigned max_frames = 0;
    bool dump_index = false;
    bool headless = false;
    int scale = 2;
    std::string exec_path;
    bool fps60 = false, fps30 = false;
    bool ms_given = false, language_given = false;
    std::vector<std::uint8_t> exec_args;
    std::string handover_file; int window_x = 0, window_y = 0; bool have_window_pos = false;
    std::string shot_path; unsigned shot_frame = 0;
    std::string dump_audio; bool no_audio = false;
    std::string gedump_path; unsigned gedump_frame = 0;
    std::uint64_t max_dispatches = 50'000'000'000ull;
    Kernel::Clock clock = Kernel::Clock::Virtual;
    std::string record_path, replay_path, replay_until;
    bool test_window = false, fast = false;
    for (int i = first_opt; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&] { return i + 1 < argc ? std::string(argv[++i]) : std::string(); };
        if (a == "--iso") cfg.iso_path = next();
        else if (a == "--ms") { cfg.ms_dir = next(); ms_given = true; }
        else if (a == "--frames") max_frames = unsigned(std::strtoul(next().c_str(), nullptr, 0));
        else if (a == "--language") { cfg.language = std::atoi(next().c_str()); language_given = true; }
        else if (a == "--realtime") clock = Kernel::Clock::RealTime;
        else if (a == "--verbose") cfg.verbose = true;
        else if (a == "--dump-index") dump_index = true;
        else if (a == "--headless") headless = true;
        else if (a == "--dump-audio") dump_audio = next();
        else if (a == "--no-audio") no_audio = true;
        else if (a == "--gedump") { gedump_frame = unsigned(std::strtoul(next().c_str(), nullptr, 0)); gedump_path = next(); }
        else if (a == "--scale") scale = std::max(1, std::atoi(next().c_str()));
        else if (a == "--screenshot") { shot_path = next(); shot_frame = unsigned(std::strtoul(next().c_str(), nullptr, 0)); }
        else if (a == "--max-dispatches") max_dispatches = std::strtoull(next().c_str(), nullptr, 0);
        else if (a == "--fps60") fps60 = true;                     // 60 fps for this session (AOT)
        else if (a == "--fps30") fps30 = true;                     // 30 fps for this session (tests: compare)
        else if (a == "--settings") set_settings_path(next());
        else if (a == "--exec") exec_path = next();                // program started by sceKernelLoadExec
        else if (a == "--exec-args") exec_args = hex_decode(next());
        else if (a == "--handover") handover_file = next();         // set by the process this one takes over from
        else if (a == "--window-pos") { const std::string p = next(); have_window_pos = std::sscanf(p.c_str(), "%d,%d", &window_x, &window_y) == 2; }
        else if (a == "--record") record_path = next();            // tests: write the controller input
        else if (a == "--replay") replay_path = next();            // tests: play it back, then stop
        else if (a == "--replay-until") replay_until = next();     // ... or hand the controls over there (pad read, mN, end)
        else if (a == "--test-window") test_window = true;         // tests: small, unfocused, minimized window
        else if (a == "--fast") fast = true;                       // tests: game time, not wall-clock time (as fast as it runs)
        else if (a == "--press" || a == "--press2") {              // --press2: player 2 (local_coop.cpp)
            std::string p = next(); auto colon = p.find(':'), dash = p.find('-');
            unsigned from = unsigned(std::strtoul(p.c_str(), nullptr, 0));
            unsigned to = dash != std::string::npos && dash < colon ? unsigned(std::strtoul(p.c_str() + dash + 1, nullptr, 0)) : from;
            (a == "--press2" ? cfg.presses2 : cfg.presses).push_back({from, to, parse_buttons(p.substr(colon + 1))});
        }
    }

    if (!ms_given) {
        // Portable: the memory stick is the "saves" folder next to the executable
        // (saves in saves/PSP/SAVEDATA/ULES00841). Older portable folders called it
        // "memstick": it is renamed once.
        std::error_code ec;
        const std::filesystem::path saves = app_dir() / "saves", old_ms = app_dir() / "memstick";
        if (!std::filesystem::exists(saves, ec) && std::filesystem::is_directory(old_ms, ec)) std::filesystem::rename(old_ms, saves, ec);
        cfg.ms_dir = saves.string();
    }
    {   // A real memory stick always has these folders; the game rescans until it finds them.
        std::error_code ec;
        for (const char *d : {"PSP/SAVEDATA", "PSP/GAME", "PSP/COMMON"})
            std::filesystem::create_directories(std::filesystem::path(cfg.ms_dir) / d, ec);
    }
    // Portable defaults: settings and the memory stick live next to the executable.
    if (!load_settings()) save_settings();                         // first start: write the defaults
#ifdef __ANDROID__
    aljibaxc::core::android::set_touch_controls(settings().touch_controls, settings().touch_vibration,   // the on-screen
                                                settings().touch_size, false);                          // controls (TouchControls.kt)
#endif
#ifdef ALJIBAXC_YAKUMO_RENDERER
    // [debug] perf_overlay / perf_csv (ALJIBAXC_PERF and ALJIBAXC_PERF_CSV=<file> take precedence).
    {
        auto &perf = aljibaxc::core::settings::current().perf;
        if (perf == aljibaxc::core::settings::PerfDisplay::Off && settings().perf_overlay != 0)
            perf = settings().perf_overlay == 1 ? aljibaxc::core::settings::PerfDisplay::Compact : aljibaxc::core::settings::PerfDisplay::Overlay;
        std::string csv;
        if (const char *e = std::getenv("ALJIBAXC_PERF_CSV"); e && *e) csv = e;
        else if (settings().perf_csv) {
            char name[64]; const std::time_t t = std::time(nullptr); std::tm tm{};
#ifdef _WIN32
            localtime_s(&tm, &t);
#else
            localtime_r(&t, &tm);
#endif
            std::strftime(name, sizeof name, "perf_%Y%m%d_%H%M%S.csv", &tm);
            std::error_code ec; std::filesystem::create_directories(captures_dir(), ec);
            csv = (captures_dir() / name).string();
        }
        if (!csv.empty()) {
            if (std::FILE *f = std::fopen(csv.c_str(), "w")) {
                aljibaxc::core::perf::set_frame_csv(f);
                std::fprintf(stderr, "[perf] one line per frame to %s\n", csv.c_str());
            } else std::fprintf(stderr, "[perf] cannot write %s\n", csv.c_str());
        }
    }
#endif
    if (test_window) {
        settings().window_mode = 0;                                // in memory only: never saved by a test
        setenv_portable("ALJIBAXC_TEST_WINDOW", "1");
    }
    if (!replay_path.empty() && !input_replay_start(replay_path)) return 2;
    if (!replay_until.empty() && (replay_path.empty() || !input_replay_until(replay_until))) {
        if (replay_path.empty()) std::fprintf(stderr, "--replay-until needs --replay\n");
        return 2;
    }
    // A program started by sceKernelLoadExec (Rondo of Blood, Symphony of the Night)
    // records into a file of its own next to the first: input.rec, input-PS.ELF-1.rec...
    if (!record_path.empty() && !exec_path.empty()) {
        // (Command-line text as the system gives it, as --record's own path.)
        const std::filesystem::path p(record_path);
        const std::string prog = std::filesystem::path(disc_relative(exec_path)).filename().string();
        std::error_code ec;
        for (int k = 1;; k++) {
            const std::filesystem::path q = p.parent_path() / (p.stem().string() + "-" + prog + "-" + std::to_string(k) + p.extension().string());
            if (!std::filesystem::exists(q, ec)) { record_path = q.string(); break; }
        }
    }
    // Recording during a replay (--replay-until) holds the replayed part too.
    if (!record_path.empty() && (replay_path.empty() || !replay_until.empty()) && !input_record_start(record_path)) return 2;
    // The disc image: --iso, else the one last used if it is still in the "game"
    // folder next to the executable, else the first .iso there (any name), else the
    // one last used elsewhere, else a .iso next to the executable (older portable
    // folders). Remembered in settings.ini once it is found and supported.
    // Android: else the player picks one (copied into the app's game folder); a disc
    // image that cannot be used asks Choose .iso (its copy is removed, another is
    // picked) or Close.
#ifdef __ANDROID__
    bool pick_again = false;
#endif
    for (;;) {
        std::error_code ec;
        const std::filesystem::path game_dir = app_dir() / "game";
        std::string problem;
#ifdef __ANDROID__
        if (pick_again) {
            cfg.iso_path = android_import_iso(game_dir, false, problem);
        } else
#endif
        {
            if (cfg.iso_path.empty()) std::filesystem::create_directories(game_dir, ec);
            auto usable = [&](const std::string &p) { return !p.empty() && std::filesystem::is_regular_file(p, ec); };
            auto first_iso = [&](const std::filesystem::path &dir) {
                std::vector<std::filesystem::path> found;
                for (auto &e : std::filesystem::directory_iterator(dir, ec)) {
                    std::string ext = e.path().extension().string();
                    for (auto &ch : ext) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                    if (ext == ".iso" && e.is_regular_file(ec)) found.push_back(e.path());
                }
                std::sort(found.begin(), found.end());
                if (found.size() > 1) std::fprintf(stderr, "[host] %zu disc images in %s: using %s\n", found.size(),
                                                   dir.string().c_str(), found[0].filename().string().c_str());
                return found.empty() ? std::string() : found[0].string();
            };
            // Several in the folder: the last one used, not the first by name.
            if (cfg.iso_path.empty() && usable(settings().iso_path) &&
                std::filesystem::equivalent(std::filesystem::path(settings().iso_path).parent_path(), game_dir, ec))
                cfg.iso_path = settings().iso_path;
            if (cfg.iso_path.empty()) cfg.iso_path = first_iso(game_dir);
            if (cfg.iso_path.empty() && usable(settings().iso_path)) cfg.iso_path = settings().iso_path;
            if (cfg.iso_path.empty()) cfg.iso_path = first_iso(app_dir());
#ifdef __ANDROID__
            if (cfg.iso_path.empty()) cfg.iso_path = android_import_iso(game_dir, true, problem);
#endif
        }
        if (cfg.iso_path.empty()) {
#ifndef __ANDROID__
            const std::string msg = "No disc image found.\n\nPut your disc image (.iso) of Castlevania: The Dracula X Chronicles "
                                    "into the \"game\" folder, then start the game again:\n\n" + game_dir.string();
            std::cerr << msg << "\n";
#ifdef ALJIBAXC_SDL
            if (!headless) show_error_box(msg);
#endif
            return 2;
#endif
        } else if (!iso().open(cfg.iso_path)) {
            problem = "Cannot read the disc image:\n\n" + cfg.iso_path + "\n\nIs it a complete .iso of the game?";
        }
#ifdef ALJIBAXC_AOT
        // The game code is compiled in for one executable: any other disc (another
        // region or version) would crash. Check its BOOT.BIN before anything runs.
        else if (!disc_is_supported()) {
            problem = "This disc image is not the supported version of the game:\n\n" + cfg.iso_path +
                      "\n\nIt must be Castlevania: The Dracula X Chronicles: " + std::string(supported_releases_text()) + ".";
        }
#endif
        if (problem.empty() && !cfg.iso_path.empty()) {
            const std::string abs_iso = std::filesystem::absolute(cfg.iso_path, ec).string();
            if (settings().iso_path != abs_iso) { settings().iso_path = abs_iso; save_settings(); }
            break;
        }
        std::cerr << problem << "\n";
#ifdef __ANDROID__
        // Not found again at the next start: the unusable image (the app's own copy,
        // in its own storage) and the remembered path go.
        if (!cfg.iso_path.empty()) {
            const std::filesystem::path bad = std::filesystem::absolute(cfg.iso_path, ec);
            for (const std::filesystem::path &dir : {game_dir, app_dir()})
                if (std::filesystem::equivalent(bad.parent_path(), dir, ec)) { std::filesystem::remove(bad, ec); break; }
        }
        if (!settings().iso_path.empty()) { settings().iso_path.clear(); save_settings(); }
        cfg.iso_path.clear();
        if (!android_choose_again(problem + "\n\nChoose your disc image of Castlevania: The Dracula X Chronicles, "
                                  "or close the app.")) return 1;
        pick_again = true;
#else
#ifdef ALJIBAXC_SDL
        if (!headless) show_error_box(problem);
#endif
        return 1;
#endif
    }
    std::fprintf(stderr, "[host] disc image %s: %u sectors\n", cfg.iso_path.c_str(), iso().sectors());
    // The language the games see (OPTIONS > LANGUAGE > TEXT); --language, for tests, goes first.
    // The other releases have no such choice: English.
    if (!language_given) cfg.language = current_release().five_languages ? settings().language : 1;
    // The program: BOOT.BIN (the given file, or PSP_GAME/SYSDIR/BOOT.BIN from the
    // disc image), or the executable a previous run started with sceKernelLoadExec.
    const bool is_boot = exec_path.empty() || is_eboot_path(exec_path);
#ifdef ALJIBAXC_YAKUMO_RENDERER
    {   // Rondo of Blood and Symphony of the Night: sharp pixels (yakumo_video.hpp)
        std::string up = exec_path;
        for (auto &ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        auto ends = [&](const char *x) { const std::size_t n = std::strlen(x); return up.size() >= n && up.compare(up.size() - n, n, x) == 0; };
        set_sharp_program(!is_boot && (ends("/PCE.ELF") || ends("/PS.ELF")));
        set_write_back_targets(!is_boot && ends("/PS.ELF"));
    }
#endif
    {   // Rondo of Blood: async IO at UMD speed (hle_io.cpp)
        std::string up = exec_path;
        for (auto &ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        set_async_umd_timing(!is_boot && up.size() >= 8 && up.compare(up.size() - 8, 8, "/PCE.ELF") == 0);
        // VOICE LANGUAGE's ROB and SOTN rows: the voices they load (hle_system.cpp)
        const auto ends = [&](const char *x) { const std::size_t n = std::strlen(x); return up.size() >= n && up.compare(up.size() - n, n, x) == 0; };
        set_save_voice(is_boot ? -1 : ends("/PCE.ELF") ? (settings().voice_rob ? 0 : 1) : ends("/PS.ELF") ? (settings().voice_sotn ? 0 : 1) : -1);
    }
    std::error_code fec;
    Elf32Image elf = [&] {
        if (!is_boot) {
            std::string rel = disc_relative(exec_path);
            auto e = iso().lookup(rel);
            if (!e) throw std::runtime_error("LoadExec target not found on the disc: " + exec_path);
            std::vector<std::uint8_t> bytes(e->size);
            iso().read(std::uint64_t(e->lba) * IsoImage::kSector, bytes.data(), bytes.size());
            if (bytes.size() < 4 || bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' || bytes[3] != 'F')
                throw std::runtime_error(exec_path + " is not a plain ELF (encrypted?)");
            std::fprintf(stderr, "[host] program %s read from the disc image (%zu bytes)\n", exec_path.c_str(), bytes.size());
            return Elf32Image::from_bytes(std::move(bytes), exec_path);
        }
        if (std::filesystem::exists(boot, fec)) return Elf32Image::from_file(boot);
        if (!iso().is_open())
            throw std::runtime_error("BOOT.BIN not found: " + boot + " (give its path, or use --iso to read it from the disc)");
        const char *source = "";
        std::vector<std::uint8_t> bytes = read_disc_boot(&source);
        if (bytes.empty())
            throw std::runtime_error("the disc image has neither a plain PSP_GAME/SYSDIR/BOOT.BIN nor an EBOOT.BIN "
                                     "that decrypts; pass a decrypted BOOT.BIN with its path");
        std::fprintf(stderr, "[host] program read from the disc image: %s (%zu bytes)\n", source, bytes.size());
        return Elf32Image::from_bytes(std::move(bytes), "disc0:/PSP_GAME/SYSDIR/BOOT.BIN");
    }();
    Runtime rt(elf.required_ram_size(kLoadBase));
    Binder binder(rt);
    (void)elf.load_and_relocate(rt.memory(), kLoadBase);
    auto mod = elf.find_module_info(rt.memory(), kLoadBase);
    if (!mod) { std::cerr << "module info not found\n"; return 1; }

    // Video: software GE renderer; window when built with SDL3 and not --headless.
    SoftGe ge(rt);
    unsigned presented = 0;
#ifdef ALJIBAXC_SDL
    SdlPlatform sdl;
    {   // Symphony of the Night: its developers' debug menu on R3, in debug mode
        std::string up = exec_path;
        for (auto &ch : up) ch = char(std::toupper(static_cast<unsigned char>(ch)));
        sdl.set_sotn_debug_menu(!is_boot && up.ends_with("/PS.ELF"));
    }
    // ALJIBAXC_GPU=1: the Vulkan renderer ported from Yakumo, with its own window; the
    // SDL platform attaches to it for input. Without Vulkan: the software renderer.
    bool windowed = false;
#ifdef ALJIBAXC_YAKUMO_RENDERER
    std::unique_ptr<YakumoVideo> gpu_video;
    // The Vulkan renderer is the default in a window; ALJIBAXC_GPU=0 picks the software one.
    const char *gpu_env = std::getenv("ALJIBAXC_GPU");
    const bool want_gpu = !headless && !(gpu_env && std::string(gpu_env) == "0");
    std::unique_ptr<SettingsMenu> menu;
    if (want_gpu && SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        // Taking over from the program that started this one: the window stays
        // hidden until its first frame (shown in on_present below).
        if (!handover_file.empty()) setenv_portable("ALJIBAXC_WINDOW_HIDDEN", "1");
        gpu_video = std::make_unique<YakumoVideo>(rt);
        setenv_portable("ALJIBAXC_WINDOW_HIDDEN", "0");           // this window only (programs started later inherit the environment)
        if (gpu_video->ok()) {
            windowed = sdl.attach(gpu_video->window());
            // Tests: out of the way (minimized, never focused) so the PC stays usable.
            if (test_window) SDL_MinimizeWindow(static_cast<SDL_Window *>(gpu_video->window()));
            ge.set_state_only(true);           // shadow state for bug-report frame dumps (F12)
            gpu_video->shadow = &ge;
            YakumoVideo *video = gpu_video.get();
            std::unique_ptr<SettingsMenu> *menu_ref = &menu;
            sdl.event_observer = [video, menu_ref](const void *event) {
                video->handle_event(event);
                if (*menu_ref) (*menu_ref)->process_event(event);    // the debug overlay's list (F4)
            };
            menu = std::make_unique<SettingsMenu>();
            // The overlay stays, without its shortcuts: the settings are in the game's own
            // OPTIONS (RECOMP SETTINGS). ALJIBAXC_OVERLAY=1 brings Esc / F1 / Guide back.
            // Debug mode (settings.ini [debug] debug_mode=1) keeps it for the object overlay (F4).
            const bool menu_ok = menu->init(*video, sdl, cfg.ms_dir);
            if (menu_ok && std::getenv("ALJIBAXC_OVERLAY")) sdl.set_menu_available(true);
            else if (!(menu_ok && settings().debug_mode)) menu.reset();
            {   // RECOMP SETTINGS in the game's OPTIONS (native_menu.cpp): what it needs from the host.
                NativeMenuServices svc;
                SdlPlatform *platform = &sdl;
                const std::filesystem::path ms = cfg.ms_dir;             // the system's encoding, as path::string() made it: not always UTF-8 on Windows
                SDL_Window *window = static_cast<SDL_Window *>(video->window());
                svc.apply_display = [platform] { platform->apply_display_settings(); };
                svc.apply_video = [video] { video->apply_settings(); };
                svc.kept_texture = [video](aljibaxc::core::gpu::KeptTexture kept) { video->set_kept_texture(std::move(kept)); };
#ifndef __ANDROID__   // Android: the system's folder picker (android_saves)
                svc.pick_folder = [window](int action) {
                    SDL_ShowOpenFolderDialog(
                        [](void *user, const char *const *list, int) {
                            native_menu_folder_chosen(int(reinterpret_cast<std::intptr_t>(user)), (list && list[0]) ? list[0] : "");
                        },
                        reinterpret_cast<void *>(std::intptr_t(action)), window, nullptr, false);
                };
#else
                (void)window;
                svc.pick_folder = [](int action) { android_saves::pick(action); };   // blocks until the player has chosen
                svc.apply_touch = [](bool preview) {                                  // GAME SETTINGS > TOUCHSCREEN
                    aljibaxc::core::android::set_touch_controls(settings().touch_controls, settings().touch_vibration,
                                                                settings().touch_size, preview);
                };
#endif
                svc.import_saves = [ms](const std::string &path) {
                    const saves::Result r = saves::import_saves(aljibaxc::core::path_from_utf8(path), ms, app_dir() / "save-backups");
                    for (const auto &l : r.lines) std::fprintf(stderr, "[saves] %s\n", l.c_str());
#ifdef __ANDROID__
                    std::error_code ec;
                    std::filesystem::remove_all(app_dir() / "save-import", ec);
#endif
                    return r.ok;
                };
                svc.export_saves = [ms](const std::string &path) {
#ifdef __ANDROID__
                    const saves::Result r = android_saves::export_to(ms, path);
#else
                    const saves::Result r = saves::export_saves(ms, aljibaxc::core::path_from_utf8(path));
#endif
                    for (const auto &l : r.lines) std::fprintf(stderr, "[saves] %s\n", l.c_str());
                    return r.ok;
                };
                svc.erase_saves = [ms] {
                    // Moved, not deleted: save-backups/<date time> erased/<folder> next to the game.
                    namespace fs = std::filesystem;
                    std::error_code ec;
                    const std::time_t now = std::time(nullptr);
                    char stamp[32]; std::strftime(stamp, sizeof stamp, "%Y-%m-%d %H%M%S", std::localtime(&now));
                    const fs::path to = app_dir() / "save-backups" / (std::string(stamp) + " erased");
                    bool any = false;
                    for (const auto &e : fs::directory_iterator(saves::savedata_dir(ms), ec)) {
                        if (!e.is_directory() || e.path().filename().string().rfind(saves::game_id(), 0) != 0) continue;
                        fs::create_directories(to, ec);
                        fs::rename(e.path(), to / e.path().filename(), ec);
                        if (ec) { std::fprintf(stderr, "[saves] cannot move %s: %s\n", e.path().string().c_str(), ec.message().c_str()); return false; }
                        std::fprintf(stderr, "[saves] erased %s (kept in %s)\n", e.path().filename().string().c_str(), to.string().c_str());
                        any = true;
                    }
                    return any;
                };
                set_native_menu_services(std::move(svc));
            }
            kernel().set_idle_hook([video](std::chrono::steady_clock::time_point wake) { video->idle_until(wake); });
        }
        else gpu_video.reset();
    }
    if (!gpu_video)
#endif
    windowed = !headless && sdl.init(scale, "AljibaXC");
    if (windowed && !fast) {
        if (record_path.empty()) clock = Kernel::Clock::RealTime;
        else kernel().pace_to_real_time();                         // the replay's clock: no drift
    }
    // --fast --replay-until: the replay runs as fast as it can, the game after it in real time.
    if (windowed && fast && !replay_until.empty()) {
        if (record_path.empty()) input_replay_on_take_over([] { kernel().use_real_time(); });
        else input_replay_on_take_over([] { kernel().pace_to_real_time(); });
    }
#else
    bool windowed = false;
    (void)scale;
#endif
    // Performance readout: fps and renderer cost per presented frame.
    auto perf_t0 = std::chrono::steady_clock::now();
    unsigned perf_frames = 0, perf_logs = 0;
    double perf_render0 = 0, perf_present0 = 0;
    std::uint64_t perf_idle0 = 0;
    double perf_fps60_0 = 0;
    double perf_flush0 = 0, perf_tex0 = 0, perf_replay0 = 0, perf_sync0 = 0;
    ge.on_frame = [&](const std::uint32_t *rgba, int w, int h) {
        ++presented;
        if (++perf_frames >= 30) {
            auto now = std::chrono::steady_clock::now();
            double secs = std::chrono::duration<double>(now - perf_t0).count();
            if (secs > 0.5) {
                // Per presented frame (60 per second at full speed): game code, rendering,
                // presenting and waiting. Game = wall time minus the other three.
                double fps = perf_frames / secs;
                double rms = (ge.stats.prim_ms - perf_render0) / perf_frames, pms = (ge.stats.present_ms - perf_present0) / perf_frames;
                double ims = double(kernel().idle_us() - perf_idle0) / 1000.0 / perf_frames;
                double fms = (fps60_overhead_ms() - perf_fps60_0) / perf_frames;   // RAM save/restore (60 fps)
                double gms = std::max(0.0, secs * 1000.0 / perf_frames - rms - pms - ims - fms);
                // Render breakdown: raster/GPU (flushes), textures (decode), vertex (the rest of
                // render: decode, skinning, lighting, transform, clipping), replay (60 fps
                // interpolation's second pass, part of the others), GPU wait (waiting for results).
                const double flm = (ge.stats.flush_ms - perf_flush0) / perf_frames, txm = (ge.stats.tex_ms - perf_tex0) / perf_frames;
                const double rpm = (ge.stats.replay_ms - perf_replay0) / perf_frames, swm = (gpu_sync_ms() - perf_sync0) / perf_frames;
                const double vxm = std::max(0.0, rms - flm - txm);
                perf_flush0 = ge.stats.flush_ms; perf_tex0 = ge.stats.tex_ms; perf_replay0 = ge.stats.replay_ms; perf_sync0 = gpu_sync_ms();
                char line[220];
                std::snprintf(line, sizeof line, "%.1f fps | game %.1f | render %.1f | present %.1f | 60fps-copy %.1f | idle %.1f ms/frame",
                              fps, gms, rms, pms, fms, ims);
                char detail[200];
                std::snprintf(detail, sizeof detail, "render = vertex %.1f + raster/GPU %.1f + textures %.1f (replay %.1f of it) | GPU wait %.1f",
                              vxm, flm, txm, rpm, swm);
#ifdef ALJIBAXC_SDL
                if (windowed) {
                    char title[260]; std::snprintf(title, sizeof title, "AljibaXC - %s", line);
                    sdl.set_title(title);
                }
#endif
                if (++perf_logs % 4 == 0 || !windowed) std::fprintf(stderr, "[perf] frame %u: %s\n[perf]   %s\n", presented, line, detail);
                perf_t0 = now; perf_frames = 0; perf_render0 = ge.stats.prim_ms; perf_present0 = ge.stats.present_ms;
                perf_idle0 = kernel().idle_us();
                perf_fps60_0 = fps60_overhead_ms();
            }
        }
        if (!gedump_path.empty() && presented == gedump_frame) ge.start_dump(gedump_path);       // capture the next drawn frame
        static const bool trace_opening = std::getenv("ALJIBAXC_TRACE_OPENING") != nullptr;
        if (trace_opening && is_boot) {
            static int last = -2, last_t = -2;
            int st = opening_state(rt), tt = title_state(rt);
            if (st != last) { std::fprintf(stderr, "[opening] frame %u: state %d\n", presented, st); last = st; }
            if (tt != last_t) { std::fprintf(stderr, "[title] frame %u: state %d\n", presented, tt); last_t = tt; }
        }
        static const char *shot_range = std::getenv("ALJIBAXC_SHOT_RANGE");     // tests: "start:end:dir", every frame
        if (shot_range) {
            unsigned a0 = 0, a1 = 0; char dir[512] = {};
            if (std::sscanf(shot_range, "%u:%u:%511s", &a0, &a1, dir) == 3 && presented >= a0 && presented <= a1 && shot_every(presented - a0))
                write_png(std::string(dir) + "/f" + std::to_string(presented) + ".png", rgba, w, h);
            // Which list made the image shown now (for the test harness): at this
            // present the next list is being drawn, so an extra list in progress means a
            // real image on screen.
            if (presented >= a0 && presented <= a1) std::fprintf(stderr, "[shot] f%u v%u %s\n", presented, kernel().vcount(), fps60_drawing_extra() ? "real" : "extra");
        }
        if (!shot_path.empty() && presented == shot_frame) {
            write_png(shot_path, rgba, w, h);
            std::fprintf(stderr, "[host] screenshot frame %u -> %s\n", presented, shot_path.c_str());
        }
#ifdef ALJIBAXC_SDL
        if (windowed) {
            sdl.frame(rgba, w, h);
            if (sdl.quit_requested()) rt.stop("window closed");
            native_menu_poll();
            if (native_menu_quit_requested()) rt.stop("END GAME");
            if (sdl.take_dump_request() && !ge.dumping()) {          // F11: capture the next frame
                static unsigned n = 0;
                char file[64]; std::string name;
                do { std::snprintf(file, sizeof file, "gedump_%03u.bin", n++); name = (captures_dir() / file).string(); }
                while (std::filesystem::exists(name));
                ge.start_dump(name);
            }
        }
#endif
    };
#ifdef ALJIBAXC_YAKUMO_RENDERER
    if (gpu_video) {
        gpu_video->on_present = [&]() {
            ++presented;
            aljibaxc::core::gpu::geometry_reuse_next_frame();   // [reuse] lines with ALJIBAXC_GE_REUSE_STATS=1, else nothing
            {   // The frame statistics (overlay, CSV, Android performance hints): one
                // frame per present; the kernel's sleeps holding the game to real time are its pacing.
                static std::uint64_t idle_prev = kernel().idle_us();
                const std::uint64_t idle = kernel().idle_us();
                aljibaxc::core::perf::add_pacing_time(std::chrono::microseconds(idle - idle_prev));
                idle_prev = idle;
                aljibaxc::core::perf::end_frame(kernel().now_us(), false);
            }
            if (!gedump_path.empty() && presented == gedump_frame) ge.start_dump(gedump_path);   // --gedump with this renderer too
            if (!handover_file.empty()) {                    // taking over the previous program's window
                SDL_Window *w = static_cast<SDL_Window *>(gpu_video->window());
                if (presented == 1) {
                    if (have_window_pos && settings().window_mode == 0) SDL_SetWindowPosition(w, window_x, window_y);
                    SDL_ShowWindow(w);
                    sdl.apply_display_settings();            // the mode again, now that it is shown
                    if (have_window_pos && settings().window_mode == 0) SDL_SetWindowPosition(w, window_x, window_y);
                    SDL_RaiseWindow(w);
                } else if (presented >= 3) {                 // frames are on screen: the old window may go
                    std::ofstream(aljibaxc::core::path_from_utf8(handover_file)) << "ready\n";
                    std::fprintf(stderr, "[host] window taken over\n");
                    handover_file.clear();
                }
            }
            static auto t0 = std::chrono::steady_clock::now();
            static unsigned frames = 0, logs = 0;
            static double list0 = 0, pres0 = 0; static std::uint64_t idle0 = 0, flips0 = 0, skipped0 = 0;
            if (++frames >= 30) {
                const auto now = std::chrono::steady_clock::now();
                const double secs = std::chrono::duration<double>(now - t0).count();
                if (secs > 0.5) {
                    const double fps = frames / secs;
                    const double lms = (gpu_video->stats.list_ms - list0) / frames, pms = (gpu_video->stats.present_ms - pres0) / frames;
                    const double ims = double(kernel().idle_us() - idle0) / 1000.0 / frames;
                    const double gms = std::max(0.0, secs * 1000.0 / frames - lms - pms - ims);
                    // fps counts vblank presents (repeats of an unchanged picture included); "new" is the
                    // game's own new frames a second (what the player sees move), "skipped" the repeat
                    // presents not made (Android).
                    const double new_per_s = double(gpu_video->stats.flips - flips0) / secs;
                    const double skipped = double(gpu_video->stats.repeats_skipped - skipped0) / frames;
                    // 60 fps extra draw's RAM snapshot (cow_snapshot.cpp): time in its begin()+restore() a frame,
                    // pages that fault (a signal each) and pages saved up front, per extra draw. The faults' own
                    // time is inside "game".
                    static aljibaxc::CowSnapshot::Stats cow0;
                    const aljibaxc::CowSnapshot::Stats &cs = aljibaxc::CowSnapshot::stats();
                    const double cdraws = std::max<double>(1.0, double(cs.draws - cow0.draws));
                    const double cms = (cs.begin_ms - cow0.begin_ms + cs.restore_ms - cow0.restore_ms) / frames;
                    const double cfault = double(cs.faulted - cow0.faulted) / cdraws, cpre = double(cs.presaved - cow0.presaved) / cdraws;
                    cow0 = cs;
                    // What a GE worker thread would have to wait for, per second:
                    // draws and list runs it would be fed; block transfers (a GPU readback each) and the shown
                    // picture's copy into guest VRAM, with the time they take (ms of each second).
                    static YakumoVideo::Stats gw0;
                    const YakumoVideo::Stats &gw = gpu_video->stats;
                    char drains[200];
                    std::snprintf(drains, sizeof drains, " | per s: %.0f draws, %.0f lists, %.1f transfers (%.1f ms), %.1f picture copies (%.1f ms)",
                                  double(gw.draws - gw0.draws) / secs, double(gw.lists - gw0.lists) / secs,
                                  double(gw.transfers - gw0.transfers) / secs, (gw.readback_ms - gw0.readback_ms) / secs,
                                  double(gw.writebacks - gw0.writebacks) / secs, (gw.writeback_ms - gw0.writeback_ms) / secs);
                    gw0 = gw;
                    // The render worker (ALJIBAXC_RENDER_THREAD=1), per second: draws handed to it, draws it could
                    // not take (a render target sampled / other), game-thread waits for it (count, ms), full rings,
                    // and the most draws it was behind by. Nothing is printed while it is off.
                    static YakumoVideo::WorkerCounts rw0;
                    const YakumoVideo::WorkerCounts rw = gpu_video->worker_counts();
                    char worker[200] = "";
                    if (rw.queued > 0.0 || rw.inline_target > 0.0 || rw.inline_other > 0.0)
                        std::snprintf(worker, sizeof worker, " | worker per s: %.0f queued, %.0f+%.0f inline, %.1f drains (%.1f ms), %.1f full, behind max %.0f",
                                      (rw.queued - rw0.queued) / secs, (rw.inline_target - rw0.inline_target) / secs,
                                      (rw.inline_other - rw0.inline_other) / secs, (rw.drains - rw0.drains) / secs,
                                      (rw.drain_ms - rw0.drain_ms) / secs, (rw.full_waits - rw0.full_waits) / secs, rw.high_water);
                    rw0 = rw;
                    // GeState's state refreshes per second (slice B1): how many of the draws had to copy any
                    // of the DrawCall's state; the check-mode failures (ALJIBAXC_CHECK_GE_STATE=1) when any.
                    static std::uint64_t sc0 = 0;
                    const std::uint64_t sc = gpu_video->ge_state_copies();
                    const std::uint64_t sf = gpu_video->ge_state_check_failures();
                    // The renderer's state cache (slice B2) per second: draws that reused it / computed it / could not use it.
                    static YakumoVideo::StateCacheCounts cc0;
                    const YakumoVideo::StateCacheCounts cc = gpu_video->state_cache_counts();
                    char states[200] = "";
                    std::snprintf(states, sizeof states, " | %.0f state copies/s | state cache %.0f hit, %.0f miss, %.0f n/a per s%s",
                                  double(sc - sc0) / secs, (cc.hits - cc0.hits) / secs, (cc.misses - cc0.misses) / secs,
                                  (cc.ineligible - cc0.ineligible) / secs,
                                  (sf != 0 || cc.failures != 0) ? " (CHECK FAILED)" : "");
                    sc0 = sc;
                    cc0 = cc;
                    char line[800];
                    std::snprintf(line, sizeof line, "%.1f fps | game %.1f | GE lists %.2f | present %.1f | idle %.1f | snapshot %.1f ms/frame | snapshot pages: %.0f faulted + %.0f saved up front per extra draw | new frames %.1f/s, %.0f%% of presents skipped%s%s%s%s (Vulkan renderer)",
                                  fps, std::max(0.0, gms - cms), lms, pms, ims, cms, cfault, cpre, new_per_s, skipped * 100.0,
                                  drains, worker, states, fps60_auto_shedding() ? " | 60 fps dropped to 30 (auto)" : "");
                    sdl.set_title(("AljibaXC - " + std::string(line)).c_str());
                    if (++logs % 4 == 0) std::fprintf(stderr, "[perf] frame %u: %s\n", presented, line);
                    t0 = now; frames = 0; list0 = gpu_video->stats.list_ms; pres0 = gpu_video->stats.present_ms; idle0 = kernel().idle_us();
                    flips0 = gpu_video->stats.flips; skipped0 = gpu_video->stats.repeats_skipped;
                }
            }
            static const char *shot_range = std::getenv("ALJIBAXC_SHOT_RANGE");     // tests: "start:end:dir"
            const bool want_shot = (!shot_path.empty() && presented == shot_frame);
            unsigned a0 = 0, a1 = 0; char dir[512] = {};
            const bool in_range = shot_range && std::sscanf(shot_range, "%u:%u:%511s", &a0, &a1, dir) == 3 && presented >= a0 && presented <= a1 && shot_every(presented - a0);
            if (want_shot || in_range) {
                std::vector<std::uint8_t> px; std::uint32_t w = 0, h = 0;
                if (gpu_video->read_frame(px, w, h)) {
                    // The framebuffer's alpha is the GE's stencil (usually 0): opaque for the file.
                    for (std::size_t i = 3; i < px.size(); i += 4) px[i] = 255;
                    const auto *p = reinterpret_cast<const std::uint32_t *>(px.data());
                    if (in_range) {
                        write_png(std::string(dir) + "/f" + std::to_string(presented) + ".png", p, int(w), int(h));
                        std::fprintf(stderr, "[shot] f%u v%u\n", presented, kernel().vcount());
                    }
                    if (want_shot) { write_png(shot_path, p, int(w), int(h)); std::fprintf(stderr, "[host] screenshot frame %u -> %s\n", presented, shot_path.c_str()); }
                }
            }
            sdl.frame(nullptr, 0, 0);                                       // events, hotkeys
            if (sdl.quit_requested()) rt.stop("window closed");
            native_menu_poll();
            if (native_menu_quit_requested()) rt.stop("END GAME");
            {   // Debug mode: F4 shows the game's objects, labelled over the picture (debug_objects.cpp).
                static bool debug_overlay = false;
                bool toggled = false;
                if (sdl.take_debug_toggle() && settings().debug_mode && menu) {
                    debug_overlay = !debug_overlay; toggled = true;
                    std::fprintf(stderr, "[debug] object overlay %s\n", debug_overlay ? "on" : "off");
                }
                if (menu && (debug_overlay || toggled)) menu->overlay_frame(debug_overlay);
                // F5: paused before each picture is shown, until F5 again; F6 lets one
                // picture through, Shift+F6 runs on to the next real one.
                static bool debug_paused = false, until_real = false;
                if (sdl.take_debug_pause() && settings().debug_mode && menu) debug_paused = !debug_paused;
                // The picture just shown: the game draws one ahead, so when the list it
                // drew last is an extra one, the picture on screen is real (as the
                // software path's [shot] line, checked with the test harness). At 30 fps all are.
                const bool real = !fps60_extra_frames_active() || fps60_drawing_extra();
                if (debug_paused && !(until_real && !real)) {
                    until_real = false;
                    char info[96];
                    std::snprintf(info, sizeof info, "picture %u  %s  vblank %u", presented, real ? "real" : "in-between", kernel().vcount());
                    const int r = menu->debug_pause(info, debug_overlay);
                    if (r == 0) debug_paused = false;
                    else if (r == 2) until_real = true;
                    else if (r < 0) rt.stop("window closed while paused");
                    if (debug_overlay) menu->overlay_frame(true);
                }
            }
            if (menu && sdl.take_menu_request() && !menu->run()) rt.stop("quit from the menu");
            // F12 bug report: captures/report_NNN/ with the last seconds before F12
            // (bNNN.png, 480x272, oldest first: settings().report_seconds, kept all
            // along as small copies; no frames from after F12 are saved), frame dumps
            // of the first three game frames (gedump_1..3.bin) and report.txt with
            // the user's clicks (PSP
            // coordinates). It closes by itself after the 120 frames; with a click,
            // F12 again or 30 s closes it.
            static struct Report {
                bool active = false; std::filesystem::path dir; unsigned frames = 0, dumps = 0, start = 0, number = 0;
                std::vector<std::string> clicks; std::chrono::steady_clock::time_point t0;
                std::FILE *watch = nullptr;                        // watch.txt: who writes the clicked draws' data
                // The last seconds before F12: a ring of small frames (and what each present was).
                struct Past { std::vector<std::uint32_t> px; std::string line; };
                std::vector<Past> past; std::size_t past_head = 0, past_count = 0;
                std::vector<std::uint32_t> grab; std::deque<std::string> in_flight;
            } rep;
            static const unsigned report_at = [] { const char *e = std::getenv("ALJIBAXC_REPORT_AT"); return e ? unsigned(std::atoi(e)) : 0u; }();
            const bool toggle = sdl.take_report_request() || (report_at && presented == report_at);
            auto write_summary = [&]() {                              // rewritten as the report grows
                if (std::FILE *f = std::fopen((rep.dir / "report.txt").string().c_str(), "w")) {
                    std::fprintf(f, "AljibaXC bug report %u\nrenderer: Vulkan (ported from Yakumo)\nframerate %d, fps60_mode %d (0 hybrid, 1 extra frame)\n"
                                    "F12 at: presented %u; frame dumps: %u\n"
                                    "before F12: bNNN.png (the last %d s, oldest first; before.txt says what each was)\n"
                                    "clicks (frames after F12, x, y in PSP pixels 480x272):\n",
                                 rep.number, settings().framerate, settings().fps60_mode, rep.start, rep.dumps,
                                 settings().report_seconds);
                    for (const auto &c : rep.clicks) std::fprintf(f, "  %s\n", c.c_str());
                    std::fclose(f);
                }
            };
            auto finish = [&]() {
                write_watch_log_to(nullptr);
                write_watch_clear();
                if (rep.watch) { std::fclose(rep.watch); rep.watch = nullptr; }
                write_summary();
                std::fprintf(stderr, "[report] saved %s (%u frame dumps, %zu clicks): zip this folder and send it\n",
                             rep.dir.string().c_str(), rep.dumps, rep.clicks.size());
                rep.active = false;
            };
            if (toggle && rep.active) finish();
            else if (toggle) {
                std::error_code ec;
                for (unsigned k = 0;; ++k) {
                    char d[32]; std::snprintf(d, sizeof d, "report_%03u", k);
                    const auto dir = captures_dir() / d;
                    if (!std::filesystem::exists(dir, ec)) { std::filesystem::create_directories(dir, ec); rep.dir = dir; rep.number = k; break; }
                }
                rep.active = true; rep.frames = 0; rep.dumps = 0; rep.start = presented; rep.clicks.clear();
                rep.t0 = std::chrono::steady_clock::now();
                // Clicks put the draws under them into the write watch: watch.txt
                // tells which game code writes their data (or that nothing does).
                // It is started by the first click: watching slows the game down
                // (a capture of an animation then held mostly repeated frames).
                (void)sdl.take_clicks();
                std::fprintf(stderr, "[report] recording %s: click on the problems in the window; it closes by itself after 120 frames\n", rep.dir.string().c_str());
                input_mark(rep.dir.filename().string());                 // the point in the input recording (--replay-until mN)
                // The last seconds before F12, oldest first, written by a thread of their own (no pause).
                if (rep.past_count) {
                    const std::size_t cap = rep.past.size();
                    std::vector<Report::Past> frames;
                    for (std::size_t k = 0; k < rep.past_count; ++k)
                        frames.push_back(std::move(rep.past[(rep.past_head + cap - rep.past_count + k) % cap]));
                    rep.past_count = 0;
                    std::fprintf(stderr, "[report] %zu frames from before F12 go to bNNN.png\n", frames.size());
                    report_writers().emplace_back([dir = rep.dir, frames = std::move(frames)]() {
                        std::ofstream info(dir / "before.txt");
                        info << "# bNNN.png, the frames shown before F12 (oldest first): index presented kind(1 new game frame, 2 in-between) "
                                "interpolating extra_game_frame vblank list(the last list drawn: real or extra)\n";
                        for (std::size_t k = 0; k < frames.size(); ++k) {
                            char n[32]; std::snprintf(n, sizeof n, "b%03zu.png", k);
                            if (frames[k].px.size() == 480u * 272u) write_png((dir / n).string(), frames[k].px.data(), 480, 272);
                            info << k << " " << frames[k].line << "\n";
                        }
                    });
                }
            }
            // Not reporting: a small copy of each new picture goes into the ring of the last seconds.
            if (!rep.active && settings().debug_mode != 0 && settings().report_seconds > 0 && gpu_video->last_present != 0) {   // the ring of past frames: debug mode only (F12 reports)
                const std::size_t cap = std::size_t(settings().report_seconds) * 60u;
                if (rep.past.size() != cap) { rep.past.assign(cap, {}); rep.past_head = rep.past_count = 0; rep.in_flight.clear(); }
                char line[200];
                std::snprintf(line, sizeof line, "%u %d %d %d v%u %s | %s", presented, gpu_video->last_present, gpu_video->interpolating() ? 1 : 0,
                              fps60_extra_frames_active() ? 1 : 0, kernel().vcount(), fps60_drawing_extra() ? "extra" : "real",
                              fps60_stopwatch_state().c_str());
                rep.in_flight.emplace_back(line);                     // the picture comes back a few frames later
                if (gpu_video->capture_small(rep.grab)) {
                    Report::Past &slot = rep.past[rep.past_head];
                    slot.px.swap(rep.grab);
                    slot.line = rep.in_flight.front();
                    rep.in_flight.pop_front();
                    rep.past_head = (rep.past_head + 1) % cap;
                    rep.past_count = std::min(rep.past_count + 1, cap);
                }
                while (rep.in_flight.size() > 3) rep.in_flight.pop_front();   // three copies are in flight at most
            }
            if (rep.active) {
                const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - rep.t0).count();
                // The report stays open for 120 new pictures (clicks, frame dumps).
                if (rep.frames < 120 && gpu_video->last_present != 0 && ++rep.frames == 120) {
                    write_summary();
                    // No clicks: nothing more to record, the report closes by itself.
                    // After a click the write watch runs on (F12 or 30 s closes it).
                    if (rep.clicks.empty()) finish();
                    else std::fprintf(stderr, "[report] the write watch runs on: F12 when done (or 30 s)\n");
                }
                if (rep.dumps < 3 && !ge.dumping() && gpu_video->last_present == 1) {
                    ++rep.dumps;
                    ge.start_dump((rep.dir / ("gedump_" + std::to_string(rep.dumps) + ".bin")).string());
                }
                for (const auto &c : sdl.take_clicks()) {
                    if (!rep.watch) {
                        write_watch_start(rt);
                        rep.watch = std::fopen((rep.dir / "watch.txt").string().c_str(), "w");
                        write_watch_log_to(rep.watch);
                    }
                    char line[96]; std::snprintf(line, sizeof line, "frame %u: x %d y %d", rep.frames, c.first, c.second);
                    rep.clicks.push_back(line);
                    std::fprintf(stderr, "[report] click at %d,%d\n", c.first, c.second);
                    gpu_video->pick_at(c.first, c.second);           // watch the draws under it
                    write_summary();
                }
                if (ms > 30000.0) finish();
            }
        };
    }
#endif
    // Audio: per-channel WAV dump if requested, else SDL playback with the window.
    std::unique_ptr<WavDump> wav;
    AudioBackend *audio_out = nullptr;
    if (!dump_audio.empty()) { wav = std::make_unique<WavDump>(dump_audio); audio_out = wav.get(); }
#ifdef ALJIBAXC_SDL
    SdlAudio sdl_audio;
    if (!record_path.empty()) sdl_audio.set_lead(4096);        // ~93 ms, as much as normal play keeps queued
    if (!audio_out && windowed && !no_audio && sdl_audio.init()) audio_out = &sdl_audio;
    // Scripted --press input wins when given (automated tests), else keyboard/gamepad.
    VideoBackend *video_out = &ge;
#ifdef ALJIBAXC_YAKUMO_RENDERER
    if (gpu_video) video_out = gpu_video.get();
#endif
    set_backends(video_out, audio_out, windowed && cfg.presses.empty() ? static_cast<InputBackend *>(&sdl) : nullptr);
#else
    (void)no_audio;
    set_backends(&ge, audio_out, nullptr);
#endif
    (void)windowed;

    kernel().install(rt, mod->gp, image_end(elf), kUserEnd - 0x10000, clock);
    register_kernel(binder);
    register_io(binder);
    register_av(binder);
    register_system(binder);
    install_vfpu_ext();

    // Compiled code belongs to one program: BOOT.BIN's must never run for another
    // executable loaded at the same addresses. Each program uses its own AOT set
    // (psp_recomp --prefix) when compiled in, otherwise the interpreter.
    {
        auto upper = [](std::string v) { for (auto &ch : v) ch = char(std::toupper(static_cast<unsigned char>(ch))); return v; };
        const std::string prog = upper(exec_path);
        auto ends = [&](const char *suffix) { std::string x = suffix; return prog.size() >= x.size() && prog.compare(prog.size() - x.size(), x.size(), x) == 0; };
        bool compiled = false;
        // The running release's compiled code (release.hpp): its own, or Korea the USA's.
        const bool europe = current_release().code == Release::Europe;
        const bool usa = current_release().code == Release::Usa;
        (void)usa;
#ifdef ALJIBAXC_AOT
        if (is_boot && europe) { register_generated_functions(rt); compiled = true; }
#endif
#ifdef ALJIBAXC_AOT_US
        if (is_boot && usa) { register_us_functions(rt); compiled = true; }
#endif
#ifdef ALJIBAXC_AOT_PCE
        if (!is_boot && europe && ends("/PCE.ELF")) { register_pce_functions(rt); compiled = true; }
#endif
#ifdef ALJIBAXC_AOT_US_PCE
        if (!is_boot && usa && ends("/PCE.ELF")) { register_us_pce_functions(rt); compiled = true; }
#endif
#ifdef ALJIBAXC_AOT_PEKE
        if (!is_boot && europe && ends("/PEKE.ELF")) { register_peke_functions(rt); compiled = true; }
#endif
#ifdef ALJIBAXC_AOT_US_PEKE
        if (!is_boot && usa && ends("/PEKE.ELF")) { register_us_peke_functions(rt); compiled = true; }
#endif
        if (!is_boot && ends("/PS.ELF")) compiled = install_sotn_aot(rt);   // sotn_overlays.cpp
        if (!is_boot && ends("/PS.ELF")) install_sotn_options(rt);          // wallpaper, SOTN SIZE (settings.ini)
        // Debug mode: warps to a stage and area, asked for from the F5 pause (debug_warp.cpp),
        // and the saved event flags watched for the F4 window's Flags tab (debug_flags.cpp).
        if (is_boot) debug_warp_install(rt);
        if (is_boot) game_fixes_install(rt);
        if (is_boot) local_coop_install(rt);                            // ALJIBAXC_LOCAL2P=1: BOSS RUSH for two on this machine
        if (!is_boot && ends("/PCE.ELF")) rondo_fixes_install(rt);
        if (!is_boot && ends("/PCE.ELF")) rondo_scenes_install(rt);         // debug mode: cutscenes on demand, from the F5 pause
        if (is_boot) debug_flags_install(rt);
        if (is_boot) install_release_fixes(rt);                         // Korea on the US code
        // CHEATS, INFINITE HEALTH (main game): the real health is a byte at
        // 0x08BF9A28 (player 0; func_00050CFC reads it); the health bar's value
        // (the player's status, pointer at 0x08AF2950: +0x138 shown, +0x13C the
        // maximum) only follows it a step a frame (func_0005AABC). A hit that takes
        // all of it within one frame, or a fall, still ends the life.
        // Refilled once the health has stayed put for 8 vblanks after a drop. At a
        // stage's end the game counts the health down into the score (the no-damage
        // bonus): a drop again and again, every few frames. Refilling that made the
        // count go on for ever, so after 4 drops in a row (each within 8 vblanks of
        // the one before) the health is left alone until it has stayed put for 2 s.
        // CHEATS, INFINITE HEARTS (main game): the hearts are the byte two after
        // the health (0x08BF9A2A; 24 on the HUD in report_005), kept at 99.
        // BOOT.BIN's player status pointer and the health and hearts bytes (release.hpp).
        static constexpr BootAddr kStatusPtr = 0x08AF2950u, kHealth = 0x08BF9A28u, kHearts = 0x08BF9A2Au;
        if (is_boot)
            kernel().add_vblank_hook([&rt] {
                if (!settings().infinite_hearts) return;
                auto &m = rt.memory();
                const std::uint32_t status = m.load32(kStatusPtr);
                if (!m.contains(status + 0x138u, 8) || m.load8(kHealth) == 0) return;   // in a stage, alive
                if (m.load8(kHearts) < 99u) m.store8(kHearts, 99u);
            });
        if (is_boot)
            kernel().add_vblank_hook([&rt] {
                static std::uint32_t last_hp = 0; static unsigned steady = 0, drops = 0, counting = 0;
                bool endless = settings().infinite_health != 0;
#ifdef ALJIBAXC_YAKUMO_RENDERER
                endless |= aljibaxc::core::gpu::graphics_test::enabled();      // the player watches, not plays
#endif
                if (!endless) { drops = counting = 0; return; }
                auto &m = rt.memory();
                const std::uint32_t status = m.load32(kStatusPtr);
                if (!m.contains(status + 0x138u, 8)) return;
                const std::int32_t max = std::int32_t(m.load32(status + 0x13Cu));
                const std::uint32_t hp = m.load8(kHealth);
                if (hp < last_hp) { drops = steady <= 8u ? drops + 1u : 1u; steady = 0; }
                else if (++steady > 8u && counting == 0) drops = 0;
                last_hp = hp;
                if (drops >= 4u) counting = 120u;                  // the health is being counted down
                if (counting) { if (steady > 0 && --counting == 0) drops = 0; return; }
                if (steady >= 8u && max > 0 && max <= 255 && hp > 0 && std::int32_t(hp) < max) {
                    m.store8(kHealth, std::uint8_t(max));
                    last_hp = std::uint32_t(max);
                }
            });
        (void)ends;
        // Settings: settings.ini (or --settings), applied live; --fps60 sets 60 for this session.
        if (fps60) settings().framerate = 60;
        if (fps30) settings().framerate = 30;
        g_texture_filter = settings().texture_filter;
#ifdef ALJIBAXC_AOT
        if (is_boot) install_fps60(rt);                        // 30/60 switchable at any time
        if (is_boot) install_native_menu(rt);                  // RECOMP SETTINGS in the title OPTIONS
        if (is_boot) install_anim_trace(rt);                   // ALJIBAXC_TRACE_ANIM=1 (diagnostics)
        if (is_boot) install_write_probe(rt);                  // ALJIBAXC_TRACE_WRITERS=1 (diagnostics)
        if (is_boot) install_quad_probe(rt);                   // ALJIBAXC_TRACE_QUADS=1 (diagnostics)
        if (is_boot) install_write_watch(rt);                  // ALJIBAXC_TRACE_WRITE_RANGE / _TEX (diagnostics)
#else
        if (settings().framerate == 60) std::fprintf(stderr, "[fps60] needs an AOT build; 30 fps\n");
#endif
        if (compiled && !is_boot) std::fprintf(stderr, "[host] %s: using its compiled (AOT) code\n", exec_path.c_str());
        if (!compiled) std::fprintf(stderr, "[host] %s: no compiled code for this program, using the interpreter\n",
                                    is_boot ? "BOOT.BIN" : exec_path.c_str());
    }
    std::size_t stubs = 0;
    const auto imports = elf.scan_imports(rt.memory(), *mod);
    for (const auto &imp : imports) {
        g_stub_at[imp.stub_address] = {imp.library, imp.nid};
        if (!rt.has_function(imp.stub_address))
            rt.register_function(imp.stub_address, stub_trampoline, imp.library + "::" + hex32(imp.nid));
        if (binder.bound(imp.library, imp.nid)) continue;
        std::string label = imp.library + "::" + rt.nids().resolve(imp.library, imp.nid).value_or(hex32(imp.nid));
        auto calls = std::make_shared<std::uint64_t>(0);
        rt.register_hle(imp.library, imp.nid, [label, calls](Runtime &, AllegrexContext &c) {
            if ((*calls)++ == 0) std::fprintf(stderr, "[unimplemented] %s a0=%08X a1=%08X\n", label.c_str(), c.gpr[4], c.gpr[5]);
            Kernel::finish(c, 0);
        });
        ++stubs;
    }
    std::fprintf(stderr, "[host] %zu imports: %zu implemented, %zu unimplemented\n", imports.size(), binder.count(), stubs);

    unsigned frames = 0;
    // ALJIBAXC_WATCH_MEM="ADDR:BYTES,...": each vblank, the watched guest memory ranges
    // that changed, as words (diagnostics: what a program waits for).
    struct MemWatch { std::uint32_t addr, bytes; std::vector<std::uint8_t> last; };
    std::vector<MemWatch> mem_watch;
    if (const char *w = std::getenv("ALJIBAXC_WATCH_MEM")) {
        std::string spec = w;
        for (std::size_t a = 0; a < spec.size();) {
            std::size_t b = spec.find(',', a); if (b == std::string::npos) b = spec.size();
            unsigned addr = 0, bytes = 0;
            if (std::sscanf(spec.substr(a, b - a).c_str(), "%x:%x", &addr, &bytes) == 2 && bytes > 0 && bytes <= 4096)
                mem_watch.push_back({addr & ~3u, (bytes + 3u) & ~3u, {}});
            a = b + 1;
        }
        for (auto &m : mem_watch) std::fprintf(stderr, "[watch] %08X, %u bytes\n", m.addr, m.bytes);
    }
    // ALJIBAXC_DUMP_RAM="VCOUNT,VCOUNT,...:DIR": user RAM (0x08800000, 24 MiB) written
    // to DIR/ram_<vcount>.bin at those vblanks (diagnostics: finding game state).
    std::vector<unsigned> dump_at; std::string dump_dir;
    if (const char *d = std::getenv("ALJIBAXC_DUMP_RAM")) {
        std::string spec = d; const auto colon = spec.rfind(':');
        dump_dir = colon == std::string::npos ? "." : spec.substr(colon + 1);
        for (std::size_t a = 0, e = colon == std::string::npos ? spec.size() : colon; a < e;) {
            std::size_t b = spec.find(',', a); if (b == std::string::npos || b > e) b = e;
            dump_at.push_back(unsigned(std::strtoul(spec.substr(a, b - a).c_str(), nullptr, 10)));
            a = b + 1;
        }
    }
    // ALJIBAXC_POKE="VCOUNT:ADDR=VALUE[/SIZE],..." (diagnostics): stores VALUE (hex,
    // SIZE 1, 2 or 4 bytes, default 1) at ADDR (hex) at that vblank.
    struct Poke { unsigned at; std::uint32_t addr, value, size; };
    std::vector<Poke> pokes;
    if (const char *d = std::getenv("ALJIBAXC_POKE")) {
        std::string spec = d;
        for (std::size_t a = 0; a < spec.size();) {
            std::size_t b = spec.find(',', a); if (b == std::string::npos) b = spec.size();
            const std::string one = spec.substr(a, b - a);
            Poke pk{}; unsigned sz = 1;
            if (std::sscanf(one.c_str(), "%u:%x=%x/%u", &pk.at, &pk.addr, &pk.value, &sz) >= 3) { pk.size = sz; pokes.push_back(pk); }
            a = b + 1;
        }
    }
    kernel().add_vblank_hook([&] {
        ++frames;
        for (const Poke &pk : pokes)
            if (kernel().vcount() == pk.at && rt.memory().contains(pk.addr, pk.size)) {
                if (pk.size == 4) rt.memory().store32(pk.addr, pk.value);
                else if (pk.size == 2) { rt.memory().store8(pk.addr, std::uint8_t(pk.value)); rt.memory().store8(pk.addr + 1, std::uint8_t(pk.value >> 8)); }
                else rt.memory().store8(pk.addr, std::uint8_t(pk.value));
                std::fprintf(stderr, "[poke] %08X = %X at vblank %u\n", pk.addr, pk.value, pk.at);
            }
        for (unsigned at : dump_at)
            if (kernel().vcount() == at) {
                std::vector<std::uint8_t> ram(0x01800000u);
                rt.memory().copy_out(0x08800000u, std::span<std::uint8_t>(ram.data(), ram.size()));
                const std::string path = dump_dir + "/ram_" + std::to_string(at) + ".bin";
                if (std::FILE *f = std::fopen(path.c_str(), "wb")) { std::fwrite(ram.data(), 1, ram.size(), f); std::fclose(f); }
                std::fprintf(stderr, "[dump] %s\n", path.c_str());
            }
        for (auto &m : mem_watch) {
            if (!rt.memory().contains(m.addr, m.bytes)) continue;
            std::vector<std::uint8_t> now(m.bytes);
            rt.memory().copy_out(m.addr, std::span<std::uint8_t>(now.data(), now.size()));
            if (now == m.last) continue;
            std::string line;
            for (std::uint32_t i = 0; i < m.bytes; i += 4) {
                std::uint32_t v; std::memcpy(&v, now.data() + i, 4);
                const bool changed = m.last.size() != now.size() || std::memcmp(m.last.data() + i, now.data() + i, 4) != 0;
                char x[32]; std::snprintf(x, sizeof x, changed ? " %08X:%08X*" : " %08X:%08X", m.addr + i, v);
                line += x;
            }
            std::fprintf(stderr, "[watch] v=%u t=%.1f%s\n", unsigned(kernel().vcount()), double(kernel().now_us()) / 1000.0, line.c_str());
            m.last = std::move(now);
        }
        if (cfg.verbose && frames % 300 == 0) std::fprintf(stderr, "[host] frame %u, %llu prims\n", frames,
                                                           (unsigned long long)ge_prim_count());
        if (max_frames && frames >= max_frames) rt.stop("frame limit reached");
        if (input_replay_finished()) rt.stop("input replay finished");
        static const char *test_le = std::getenv("ALJIBAXC_TEST_LOADEXEC");    // tests: "<frame>:<path>"
        if (test_le && frames == unsigned(std::atoi(test_le)) && exec_path.empty()) {
            auto &r = exit_request(); r.pending = true; r.path = std::strchr(test_le, ':') + 1; r.args = {0xAB, 0xCD};
            rt.stop("sceKernelLoadExec " + r.path + " (test)");
        }
    });

    // Cold boot: argv[0] is the executable path, as the PSP passes it.
    // After sceKernelLoadExec the new program gets the caller's argument block instead.
    const char *path = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    std::uint32_t arg_len = 0;
    if (!exec_path.empty() && !exec_args.empty()) {
        rt.memory().copy_in(kBootPathAddr, std::span<const std::uint8_t>(exec_args.data(), std::min<std::size_t>(exec_args.size(), 1024)));
        arg_len = std::uint32_t(std::min<std::size_t>(exec_args.size(), 1024));
    } else {
        put_str(rt, kBootPathAddr, is_boot ? path : exec_path.c_str(), 256);
        arg_len = std::uint32_t((is_boot ? std::strlen(path) : exec_path.size()) + 1);
    }
    auto &ctx = rt.cpu();
    kernel().start_main_thread(ctx, elf.runtime_entry(kLoadBase), arg_len, kBootPathAddr);
    try {
        rt.run(ctx.pc, max_dispatches);
    } catch (const std::exception &e) {
        auto &c = rt.cpu();
        std::fprintf(stderr, "[host] exception: %s\n       pc=%08X ra=%08X sp=%08X thread=%s\n", e.what(), c.pc, c.gpr[31],
                     c.gpr[29], psprecomp::runtime_thread_name());
    }
    std::fprintf(stderr, "[host] stopped after %u frames: %s\n", frames, rt.stop_reason().c_str());
    for (std::thread &w : report_writers()) w.join();               // F12's frames from before it, still being written
    report_writers().clear();
    input_replay_close();
    fps60_report();
    std::fprintf(stderr, "[host] GE: %llu prims, %llu triangles, %llu sprites, %llu pixels, %llu transfers, %llu unsupported textures; %u frames presented\n%s",
                 (unsigned long long)ge.stats.prims, (unsigned long long)ge.stats.triangles, (unsigned long long)ge.stats.sprites,
                 (unsigned long long)ge.stats.pixels, (unsigned long long)ge.stats.transfers,
                 (unsigned long long)ge.stats.unsupported_tex, presented, kernel().describe().c_str());
    std::fprintf(stderr, "%s", ge.report().c_str());
    if (exit_request().pending && !exit_request().path.empty()) {
        std::fprintf(stderr, "[host] LoadExec requested: %s args:", exit_request().path.c_str());
        for (auto b : exit_request().args) std::fprintf(stderr, " %02X", b);
        std::fprintf(stderr, "\n");
    }
    if (dump_index) {   // the game's resource index: 0x28-byte records in the scratchpad
        std::fprintf(stderr, "[host] resource index (scratchpad 0x00010000):\n");
        for (std::uint32_t r = 0x00010000; r < 0x00014000; r += 0x28) {
            std::string name = rt.memory().read_c_string(r, 0x20);
            if (name.empty()) break;
            std::fprintf(stderr, "  %-32s size %#9x sector %u\n", name.c_str(), rt.memory().load32(r + 0x20), rt.memory().load32(r + 0x24));
        }
    }
    rt.report_hle_histogram(std::getenv("PSPRECOMP_HLE_HISTOGRAM_ALL") ? 1000 : 20);
    if (wav) {
        for (int ch = 0; ch < 8; ch++)
            if (wav->frames(ch)) std::fprintf(stderr, "[host] audio ch%d: %.1f s -> %s/ch%d.wav\n", ch, double(wav->frames(ch)) / 44100.0, dump_audio.c_str(), ch);
        wav.reset();
    }
#ifdef ALJIBAXC_SDL
    sdl_audio.shutdown();
#ifdef ALJIBAXC_YAKUMO_RENDERER
    // sceKernelLoadExec: the next program is started now, while this window still
    // shows its last frame, and the window goes once the next one's is up.
#ifdef __ANDROID__
    static const bool no_handover = true;                     // one window per app process (restart_self)
#else
    static const bool no_handover = std::getenv("ALJIBAXC_NO_HANDOVER") != nullptr;
#endif
    if (gpu_video && windowed && !no_handover && exit_request().pending && !exit_request().path.empty()) {
        std::error_code ec;
        const auto ready = std::filesystem::temp_directory_path(ec) /
            ("aljibaxc_handover_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) + ".tmp");
        std::filesystem::remove(ready, ec);
        std::vector<std::string> args = relaunch_args(argc, argv);
        args.push_back("--handover"); args.push_back(aljibaxc::core::path_to_utf8(ready));
        int x = 0, y = 0;
        if (settings().window_mode == 0 && SDL_GetWindowPosition(static_cast<SDL_Window *>(gpu_video->window()), &x, &y)) {
            args.push_back("--window-pos"); args.push_back(std::to_string(x) + "," + std::to_string(y));
        }
        std::fprintf(stderr, "[host] starting %s; this window stays until its window is up\n", exit_request().path.c_str());
        std::fflush(stderr);
        g_child = spawn_nowait(args);
        if (g_child != kNoChild) {
            const auto t0 = std::chrono::steady_clock::now();
            while (!std::filesystem::exists(ready, ec) && !child_exited() &&
                   std::chrono::steady_clock::now() - t0 < std::chrono::seconds(20)) {
                SDL_PumpEvents();                            // the window stays responsive
                SDL_FlushEvents(SDL_EVENT_FIRST, SDL_EVENT_LAST);
                SDL_Delay(5);
            }
            std::filesystem::remove(ready, ec);
        } else {
            std::perror("[host] cannot start the next program");
        }
    }
    if (menu) menu->shutdown();                                   // the interface before its renderer
    if (gpu_video) gpu_video->shutdown();                                   // before SDL shuts down
#endif
    if (windowed) sdl.shutdown();
#endif
    return 0;
}

// sceKernelLoadExec: the host restarts itself for the new program (a clean
// machine: no threads, files or audio left over), passing the target and the
// argument block. Returning to the game menu is the same call with EBOOT.BIN.
#ifdef _WIN32
// The Windows program has no console window (a GUI program, so a double-click
// shows only the game). Its log still goes where stderr is redirected
// (cmd /c "AljibaXC.exe ... 2> log.txt"); otherwise it is written to aljibaxc.log
// next to the executable (appended to by the programs sceKernelLoadExec starts).
static void open_log_file(int argc, char **argv) {
    void *const h = GetStdHandle(static_cast<unsigned long>(-12));     // STD_ERROR_HANDLE
    if (h && h != reinterpret_cast<void *>(-1) && GetFileType(h) != 0) return;   // a usable handle (not FILE_TYPE_UNKNOWN)
    bool child = false;
    for (int i = 1; i < argc; i++) if (std::strcmp(argv[i], "--exec") == 0) child = true;
    const std::wstring log = (aljibaxc::app_dir() / "aljibaxc.log").wstring();
    if (_wfreopen(log.c_str(), child ? L"a" : L"w", stderr)) std::setvbuf(stderr, nullptr, _IONBF, 0);
}
#endif

static int aljibaxc_main(int argc, char **argv) {
    aljibaxc::install_crash_handler();
    int rc = run_guarded(argc, argv);
    auto &exit_request = aljibaxc::exit_request;
    if (!exit_request().pending || exit_request().path.empty()) return rc;
    if (g_child != kNoChild) return wait_child();           // started by the window handover (run_host)
    const std::vector<std::string> args = relaunch_args(argc, argv);
    std::fprintf(stderr, "[host] restarting for %s\n", exit_request().path.c_str());
    std::fflush(stderr);
    return restart_self(args);
}

#ifdef __ANDROID__
// SDL's activity calls SDL_main (this main()) on a Java thread whose stack is
// far too small for chained AOT calls: the game runs on a thread of its own
// with the 64 MiB stack the desktop programs get (as Yakumo's Android app does).
namespace {
struct AndroidLaunch { int argc; char **argv; int result; };
void *android_game_thread(void *p) {
    auto *l = static_cast<AndroidLaunch *>(p);
    l->result = aljibaxc_main(l->argc, l->argv);
    return nullptr;
}
}  // namespace

int main(int argc, char **argv) {
    // The arguments of a restart (sceKernelLoadExec, restart_self) wait in a
    // file. The log is aljibaxc.log in the app's folder (Android/data/<package>/files,
    // reachable over USB), appended to by the restarted programs; a new start
    // keeps the one before as aljibaxc-previous.log.
    std::vector<std::string> args{argc > 0 ? argv[0] : "aljibaxc"};
    {
        const std::filesystem::path next = aljibaxc::app_dir() / "aljibaxc_next_args.txt";
        std::ifstream in(next);
        for (std::string line; std::getline(in, line);) if (!line.empty()) args.push_back(line);
        in.close();
        std::error_code ec;
        std::filesystem::remove(next, ec);
    }
    // Diagnostics: aljibaxc_env.txt in the app's folder holds NAME=VALUE lines (the
    // environment variables the desktop programs take, e.g. ALJIBAXC_TRACE_AUDIO=1),
    // set before the game starts. Copied there with adb push or over USB.
    std::string env_applied;   // logged below, once the log is open
    {
        std::ifstream env(aljibaxc::app_dir() / "aljibaxc_env.txt");
        for (std::string line; std::getline(env, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            const auto eq = line.find('=');
            if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
            setenv(line.substr(0, eq).c_str(), line.substr(eq + 1).c_str(), 1);
            env_applied += ' ';
            env_applied += line;
        }
    }
    const bool restarted = args.size() > 1;
    const std::string log = (aljibaxc::app_dir() / "aljibaxc.log").string();
    if (!restarted) std::rename(log.c_str(), (aljibaxc::app_dir() / "aljibaxc-previous.log").string().c_str());
    if (std::freopen(log.c_str(), restarted ? "a" : "w", stdout)) {
        std::setvbuf(stdout, nullptr, _IOLBF, 0);
        if (dup2(fileno(stdout), STDERR_FILENO) >= 0) std::setvbuf(stderr, nullptr, _IONBF, 0);   // one file position for both
    }
    if (!env_applied.empty()) std::fprintf(stderr, "[host] aljibaxc_env.txt:%s\n", env_applied.c_str());
#ifdef ALJIBAXC_PGO_GENERATE
    pgo_start();
#endif
    // Back (a handheld's or phone's) does not leave the game.
    SDL_SetHint(SDL_HINT_ANDROID_TRAP_BACK_BUTTON, "1");
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
    // The sound device's mode, rate and buffer: SdlAudio::init (settings.ini [audio]).
    std::vector<char *> av;
    for (auto &a : args) av.push_back(a.data());
    av.push_back(nullptr);
    AndroidLaunch launch{int(args.size()), av.data(), 1};
    pthread_attr_t attr;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 64u << 20);
    pthread_t thread;
    if (pthread_create(&thread, &attr, android_game_thread, &launch) != 0) {
        std::fprintf(stderr, "[host] cannot start the game thread with a 64 MiB stack\n");
        pthread_attr_destroy(&attr);
        return 1;
    }
    pthread_attr_destroy(&attr);
    pthread_join(thread, nullptr);
#ifdef ALJIBAXC_PGO_GENERATE
    pgo_flush();
#endif
    std::fflush(stdout);
    return launch.result;
}
#else
int main(int argc, char **argv) {
#ifdef _WIN32
    open_log_file(argc, argv);
#endif
    return aljibaxc_main(argc, argv);
}
#endif
