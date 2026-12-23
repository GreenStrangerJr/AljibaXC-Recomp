// SPDX-License-Identifier: GPL-2.0-or-later
// Shared helpers for the AljibaXC host's HLE (system call) implementations.
#pragma once
#include "kernel.hpp"
#include <cstdio>
#include <set>
#include <string>
#include <unordered_map>

namespace aljibaxc {

// Arguments: a0-a3 = gpr 4-7, then t0-t3 = gpr 8-11 (PSP EABI).
inline std::uint32_t arg(const AllegrexContext &c, int i) { return c.gpr[i < 4 ? 4 + i : 8 + (i - 4)]; }
inline std::int32_t sarg(const AllegrexContext &c, int i) { return std::int32_t(arg(c, i)); }
inline void ret(AllegrexContext &c, std::uint32_t v) { Kernel::finish(c, v); }

struct HostConfig {
    std::string iso_path;                 // disc image (the only disc source)
    std::string ms_dir = "memstick";      // memory stick root ("ms0:/")
    int language = 1;                     // PSP system language (1 = English)
    int button_swap = 1;                  // 1 = cross confirms
    bool verbose = false;
    // scripted input: frame range -> buttons
    struct Press { unsigned from, to; std::uint32_t buttons; };
    std::vector<Press> presses, presses2;   // --press, --press2 (player 2)
};
HostConfig &config();
// The SDK version the game reported (sceKernelSetCompiledSdkVersion), 0 if none.
extern std::uint32_t g_compiled_sdk_version;

class Binder {
public:
    explicit Binder(Runtime &rt);
    // Bind by library and function name (as in tools/nids.json).
    void bind(const char *lib, const char *name, Runtime::HleFunction f);
    bool bound(const std::string &lib, std::uint32_t nid) const { return bound_.count({lib, nid}) != 0; }
    std::size_t count() const { return bound_.size(); }
    std::size_t missing() const { return missing_; }
private:
    Runtime &rt_;
    std::unordered_map<std::string, std::pair<std::string, std::uint32_t>> by_name_;  // "lib::name"
    std::set<std::pair<std::string, std::uint32_t>> bound_;
    std::size_t missing_{};
};

inline std::string guest_str(Runtime &rt, std::uint32_t a, std::size_t max = 256) {
    return a ? rt.memory().read_c_string(a, max) : std::string();
}
inline void put32(Runtime &rt, std::uint32_t a, std::uint32_t v) { if (a) rt.memory().store32(a, v); }
inline void put64(Runtime &rt, std::uint32_t a, std::uint64_t v) {
    if (a) { rt.memory().store32(a, std::uint32_t(v)); rt.memory().store32(a + 4, std::uint32_t(v >> 32)); }
}
inline void put_str(Runtime &rt, std::uint32_t a, const std::string &s, std::size_t cap) {
    if (!a || !cap) return;
    std::size_t n = std::min(s.size(), cap - 1);
    for (std::size_t i = 0; i < n; i++) rt.memory().store8(a + std::uint32_t(i), std::uint8_t(s[i]));
    rt.memory().store8(a + std::uint32_t(n), 0);
}

// Registration of each HLE group.
void register_kernel(Binder &b);     // ThreadMan, SysMem, Utils, LoadExec, ModuleMgr, interrupts
void register_io(Binder &b);         // IoFileMgr, Stdio, UMD
void set_save_voice(int english);    // Rondo of Blood / SotN: their voice language in the save they load (-1: as saved)
void set_async_umd_timing(bool on);  // async IO at UMD speed (Rondo of Blood's music player needs it)
std::string io_file_read_into(std::uint32_t addr);   // the file whose start was last read to addr ("" if none)
void register_av(Binder &b);         // display, GE, controller, audio, SAS, Atrac, MPEG
void register_system(Binder &b);     // utility dialogs/savedata, power, net
void install_vfpu_ext();             // host emulation of VFPU ops the interpreter lacks
std::uint32_t last_pad_buttons();    // the buttons the game read last (PSP_CTRL_* bits; native_menu.cpp)
std::uint32_t vfpu_rng_state();      // the VFPU random generator (host state, saved around the 60 fps extra draw)
void vfpu_rng_set(std::uint32_t state);
std::uint64_t vfpu_rng_calls();

unsigned saves_written();            // saves the game has written since this program started (hle_system.cpp)

// CHEATS, UNLOCK GAMES: what native_menu.cpp puts in the main game's three "extra unlocked"
// bytes (save +0x10: Rondo of Blood, Symphony of the Night, Peke; the game's own are 0 and 1).
// The save written to disk gets 0 in its place, so the cheat never unlocks anything for good.
constexpr std::uint32_t kSaveExtras = 0x10, kSaveExtraCount = 3;
constexpr std::uint8_t kUnlockedByCheat = 0x80;

// Set when the game requests sceKernelLoadExec / sceKernelExitGame.
// new_language: the restart is for the language chosen in the menu, over any --language.
struct ExitRequest { bool pending = false; std::string path; std::vector<std::uint8_t> args; bool new_language = false; };
ExitRequest &exit_request();

}  // namespace aljibaxc
