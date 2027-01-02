// SPDX-License-Identifier: GPL-2.0-or-later
#include "release.hpp"
#include "psprecomp/runtime.hpp"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <mutex>
#include <set>
#include <string>

namespace aljibaxc {
namespace {
// The releases AljibaXC has compiled code for: Europe
// (disc and PSN), and with the US code (build_windows.ps1 -IsoUs) the USA (disc
// and PSN) and Korea, whose programs differ from the USA's in a few words
// (install_release_fixes). Test builds of one region (-Region EU or US) list
// only theirs. A build without compiled code (the interpreter) runs Europe.
const ReleaseInfo kReleases[] = {
#if defined(ALJIBAXC_AOT) || !defined(ALJIBAXC_AOT_US)
    {Release::Europe, "Europe", "ULES00841", "1.03", "256da5c56dfd5be7796c29beb2a350371cd7ad2c", true, Release::Europe},
#endif
#ifdef ALJIBAXC_AOT_US
    {Release::Usa, "USA", "ULUS10277", "1.02", "c2fc9a5bbee7403183ad879eb6c7b71f8cc67096", false, Release::Usa},
    {Release::Korea, "Korea", "ULKS46155", "2.00", "d1ef509c0132c7f0f77bc5f532b22ea5f69a6273", false, Release::Usa},
#endif
};
const ReleaseInfo *g_current = &kReleases[0];
// The first release may not be the European one (the US build): addresses are
// translated from the start then.
[[maybe_unused]] const bool g_translate_set = (detail::g_translate = kReleases[0].code != Release::Europe, true);

// A European address range [lo, hi) and how far another release has it moved.
struct Range { std::uint32_t lo, hi; std::int32_t delta; };

#ifdef ALJIBAXC_AOT_US
// USA, BOOT.BIN: generated from the
// two BOOT.BINs and checked: every address the host uses, with
// the code around it (or its data) the same in both. Code: the function (or the
// identical stretch of a changed one) around each address; data: the runs that
// code references move as one.
constexpr Range kUsaBoot[] = {
    {0x08806860u, 0x08806908u, 0x0},
    {0x08806D20u, 0x08806D98u, 0x0},
    {0x08806F54u, 0x08806F78u, 0x0},
    {0x08807550u, 0x0880756Cu, 0x0},
    {0x08807778u, 0x088077A4u, 0x0},
    {0x08825464u, 0x088254FCu, 0x0},
    {0x088254FCu, 0x08825504u, 0x0},
    {0x0882561Cu, 0x08825660u, 0x0},
    {0x08825898u, 0x088258D4u, 0x0},     // fps60 (tools/region 2027-01-02, exact match)
    {0x0882DAF0u, 0x0882DE90u, -0xB4},
    {0x08830450u, 0x088304C4u, -0x8E4},
    {0x088341C8u, 0x08834310u, -0x8E4},
    {0x08834DBCu, 0x08834DD8u, -0x8E4},
    {0x0883C900u, 0x0883C99Cu, -0x8E4},     // fps60 (tools/region 2027-01-02, exact match)
    {0x0883CBD0u, 0x0883D0E0u, -0x8E4},
    {0x0883D18Cu, 0x0883D240u, -0x8E4},
    {0x0883D240u, 0x0883D360u, -0x8E4},
    {0x0883D360u, 0x0883D70Cu, -0x8E4},
    {0x0883D714u, 0x0883D964u, -0x8E4},     // fps60 (tools/region 2027-01-02, exact match)
    {0x0883FDC4u, 0x088411B0u, -0x8E4},
    {0x088411B4u, 0x08843A9Cu, -0x8E4},
    {0x08843B50u, 0x08843DF8u, -0x8E4},
    {0x08843DF8u, 0x08843DFCu, -0x8E4},      // EXIT's bar (native_menu.cpp kDrawExit)
    {0x08843FECu, 0x08844344u, -0x8E4},
    {0x08844D40u, 0x08845098u, -0x8E4},
    {0x08846300u, 0x088469C4u, -0x8E4},
    {0x08847DE0u, 0x08848CC0u, -0x8E4},
    {0x08848D10u, 0x08848E7Cu, -0x934},
    {0x08848E90u, 0x0884976Cu, -0x934},      // KEY CONFIG's drawing (TOUCHSCREEN), compared word by word
    {0x088497C0u, 0x0884D2C8u, -0x984},
    {0x0884F71Cu, 0x0884F74Cu, -0x984},
    {0x08850B18u, 0x08850E5Cu, -0x984},
    {0x088551C4u, 0x08855290u, -0x984},   // local_coop (tools/region 2027-01-02, exact match)
    {0x0886B0ECu, 0x0886BC20u, -0x984},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088820F4u, 0x08882194u, -0x984},
    {0x08886720u, 0x08886964u, -0x984},   // local_coop (tools/region 2027-01-02, exact match)
    {0x08886994u, 0x088869F4u, -0x984},   // local_coop (tools/region 2027-01-02, exact match)
    {0x088888CCu, 0x0888892Cu, -0x984},   // local_coop (tools/region 2027-01-02, exact match)
    {0x08896964u, 0x08897204u, -0xA2C},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088972CCu, 0x08897C30u, -0xA2C},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088AFCFCu, 0x088B03C8u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088B98ECu, 0x088BAA50u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088BDF20u, 0x088BEB90u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088C0930u, 0x088C0B4Cu, -0xD80},
    {0x088C4164u, 0x088C4524u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088D521Cu, 0x088D5544u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088D5788u, 0x088D5CE4u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x088D9DA0u, 0x088DA730u, -0xD80},   // local_coop (tools/region 2027-01-02, aligned; ±6 words equal)
    {0x0890AC1Cu, 0x0890BC38u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08924614u, 0x089248D0u, -0xD80},   // local_coop (tools/region 2027-01-02, exact match)
    {0x08979380u, 0x089799BCu, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08992EB0u, 0x08993364u, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089A0264u, 0x089A0B3Cu, -0xD80},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089C67FCu, 0x089C6FECu, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089CB908u, 0x089CC390u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089D1260u, 0x089D12ACu, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089D5604u, 0x089D5E74u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089D864Cu, 0x089D8F00u, -0xE54},   // local_coop (tools/region 2027-01-02, exact match)
    {0x089D9B7Cu, 0x089DA0A4u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x089ECAD4u, 0x089EE0F4u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08A006B0u, 0x08A00AFCu, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08A07A10u, 0x08A07DF4u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08A16960u, 0x08A17CE8u, -0xE54},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08A32640u, 0x08A32CE0u, -0xE54},      // .sceStub.text (the import stubs)
    {0x08A34D10u, 0x08A39B50u, -0xF00},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08A39BD8u, 0x08A80834u, -0xF00},      // .data
    {0x08A80EC0u, 0x08ACADBCu, -0xF00},
    {0x08ACB2C0u, 0x08ACD060u, -0xF00},     // fps60 (tools/region 2027-01-02, exact match)
    {0x08ACD064u, 0x08BB56CCu, -0xF00},      // .data, .bss
    {0x08BB6A80u, 0x08C8C7ACu, -0xF00},      // .bss
};
// USA, PS.ELF (Symphony of the Night): found by hand. The US PS.ELF is built with
// optimization, so its code differs from the European one throughout; each
// function was matched by what it does and has the same
// arguments, and the data it uses sits in the same layout, 0x62C0 lower.
constexpr Range kUsaPs[] = {
    {0x08901F68u, 0x08901F88u, 0},           // sceGuSpriteMode, the start of sceGuDrawSprite: the same place
    {0x08903F0Cu, 0x08903F10u, 0},           // DebugPrint: the same place
    {0x08914440u, 0x08914444u, -0x998},      // the movie player's return addresses from those two
    {0x08914464u, 0x08914468u, -0x974},
    {0x08919E6Cu, 0x08919F28u, -0x183C},     // LoadWallpaper
    {0x0891B2CCu, 0x0891B400u, -0x1D94},     // DrawSolidRect
    {0x0891D68Cu, 0x0891D9F4u, -0x29F8},     // PutDispEnv
    {0x08932228u, 0x0893222Cu, -0x4C18},     // the last routine that adds to a frame's list
    {0x08932768u, 0x0893277Cu, -0x4CF0},     // GetDxCWallpaperIndex
    {0x0893B2F0u, 0x0893B5F0u, -0x62C0},     // the debug text's font
    {0x089464D8u, 0x089464E8u, -0x62C0},     // screen width/height, scale x/y
    {0x08B1F19Cu, 0x08B1F1A0u, -0x62C0},     // the GE list's write pointer
    {0x08B1F6D0u, 0x08B1F6D4u, -0x62C0},     // DrawSolidRect's state list
    {0x08C629D8u, 0x08C62A3Cu, -0x62C0},     // display environment, clip, screen mode, offsets
    {0x08DED050u, 0x08DED051u, -0x62C0},     // DxCSaveData's wallpaper byte
};
#endif

std::uint32_t lookup(const Range *table, std::size_t n, std::uint32_t eu, const char *what) {
    const Range *end = table + n;
    const Range *r = std::upper_bound(table, end, eu, [](std::uint32_t a, const Range &x) { return a < x.lo; });
    if (r != table && eu < (r - 1)->hi) return std::uint32_t(std::int64_t(eu) + (r - 1)->delta);
    // An address no table has: the host would read or hook the wrong place.
    static std::mutex m;
    static std::set<std::uint32_t> told;
    std::lock_guard<std::mutex> lock(m);
    if (told.insert(eu).second)
        std::fprintf(stderr, "[host] %s address %08X has no translation for %s: left as it is\n", what, eu, g_current->name);
    return eu;
}
}  // namespace

const ReleaseInfo *release_by_boot_sha1(const char *sha1_hex) {
    for (const ReleaseInfo &r : kReleases)
        if (std::strcmp(r.boot_sha1, sha1_hex) == 0) return &r;
    return nullptr;
}

const ReleaseInfo &current_release() { return *g_current; }

void set_current_release(const ReleaseInfo &release) {
    g_current = &release;
    detail::g_translate = release.code != Release::Europe;
    std::fprintf(stderr, "[host] release: %s, %s v%s\n", release.name, release.disc_id, release.version);
}

const char *supported_releases_text() {
    static const std::string text = [] {
        std::string s;
        for (const ReleaseInfo &r : kReleases) {
            if (!s.empty()) s += ", ";
            s += std::string(r.name) + " (" + r.disc_id + ") v" + r.version;
        }
        return s;
    }();
    return text.c_str();
}

namespace detail {
std::uint32_t translate_address(Program program, std::uint32_t eu) {
#ifdef ALJIBAXC_AOT_US
    if (g_current->code == Release::Usa) {
        if (program == Program::Boot) return lookup(kUsaBoot, std::size(kUsaBoot), eu, "BOOT.BIN");
        return lookup(kUsaPs, std::size(kUsaPs), eu, "PS.ELF");
    }
#endif
    (void)program;
    return eu;
}
}  // namespace detail

namespace {
// Korea's BOOT.BIN passes 0xB4 and 0xC6 to a drawing call where the USA's passes
// 0xC6 and 0xB4 (li a1 at 0x0885C904 and 0x0885C93C): probably the circle and
// cross icons' positions, swapped for the Asian button layout. Hooks just after
// each (config/boot_hooks_us.txt) put Korea's value in $a1.
constexpr std::uint32_t kKoreaIconHooks[2] = {0x0885C908u, 0x0885C940u};
constexpr std::uint32_t kKoreaIconA1[2] = {0xB4u, 0xC6u};
psprecomp::Runtime::RecompiledFunction g_korea_orig[2]{};
template <int I> void korea_icon_hook(psprecomp::Runtime &rt, psprecomp::AllegrexContext &c) {
    c.gpr[5] = kKoreaIconA1[I];
    c.pc = kKoreaIconHooks[I];
    g_korea_orig[I](rt, c);
}
}  // namespace

void install_release_fixes(psprecomp::Runtime &rt) {
    // The parental level Korea's code writes into its saves (7, the USA's 5): hle_system.cpp.
    if (g_current->id != Release::Korea) return;
    const psprecomp::Runtime::RecompiledFunction hooks[2] = {&korea_icon_hook<0>, &korea_icon_hook<1>};
    for (int i = 0; i < 2; ++i) {
        g_korea_orig[i] = rt.lookup_function(kKoreaIconHooks[i]);
        if (!g_korea_orig[i]) {
            std::fprintf(stderr, "[host] Korea: no hook at %08X (config/boot_hooks_us.txt): the USA's value stays\n", kKoreaIconHooks[i]);
            continue;
        }
        rt.register_function(kKoreaIconHooks[i], hooks[i], "korea_icon");
    }
}

}  // namespace aljibaxc
