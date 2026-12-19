// SPDX-License-Identifier: GPL-2.0-or-later
// The release of the game that is running (docs/REGION_SUPPORT.md), and the
// guest addresses the host uses, translated to it.
//
// The host's addresses are written for the European release, ULES00841 v1.03:
// BootAddr for BOOT.BIN's, PsAddr for PS.ELF's (Symphony of the Night). Using
// one as a number translates it to the running release; adding an offset (+)
// stays in the European address space until then. For the European release the
// translation is the address itself.
#pragma once
#include <cstdint>
#include <type_traits>

namespace psprecomp { class Runtime; }

namespace aljibaxc {

enum class Release { Europe, Usa, Korea };

struct ReleaseInfo {
    Release id;
    const char *name;        // "Europe"
    const char *disc_id;     // "ULES00841"
    const char *version;     // "1.03"
    const char *boot_sha1;   // its BOOT.BIN (EBOOT.BIN decrypted, on PSN images)
    bool five_languages;     // English, French, German, Italian, Spanish (and Japanese); else English and Japanese
    Release code;            // whose compiled code and addresses it runs: Korea runs the USA's
};

// The supported release whose BOOT.BIN has this SHA-1 (40 hex digits), or nullptr.
// A release is supported when its compiled code is in the program (ALJIBAXC_AOT_US...).
const ReleaseInfo *release_by_boot_sha1(const char *sha1_hex);
// The running release: the European one until set_current_release.
const ReleaseInfo &current_release();
void set_current_release(const ReleaseInfo &release);
// The supported releases, for messages ("Europe (ULES00841) v1.03, USA (ULUS10277) v1.02").
const char *supported_releases_text();
// What makes a release that runs another's compiled code behave as its own
// (Korea on the US code: docs/REGION_SUPPORT.md). BOOT.BIN, after its code is registered.
void install_release_fixes(psprecomp::Runtime &rt);

enum class Program { Boot, Ps };

namespace detail {
inline bool g_translate = false;   // false while the European release runs
std::uint32_t translate_address(Program program, std::uint32_t eu);
}

template <Program P> struct GuestAddr {
    std::uint32_t eu;   // the address in the European release
    constexpr GuestAddr(std::uint32_t european) : eu(european) {}
    operator std::uint32_t() const { return detail::g_translate ? detail::translate_address(P, eu) : eu; }
    template <class T, class = std::enable_if_t<std::is_integral_v<T>>>
    friend constexpr GuestAddr operator+(GuestAddr a, T offset) { return GuestAddr(a.eu + std::uint32_t(offset)); }
};
using BootAddr = GuestAddr<Program::Boot>;
using PsAddr = GuestAddr<Program::Ps>;

}  // namespace aljibaxc
