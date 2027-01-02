// SPDX-License-Identifier: GPL-2.0-or-later
// The OPTIONS screen reworked (GAME SETTINGS, DISPLAY, GRAPHICS, LANGUAGE, EXTRA), and
// END GAME on the title menu.
//
// The OPTIONS screen is one state of the title task (TaskOpening, states
// 0x258-0x25C; logic in func_0003BDC4, drawing in func_00041388). Its bars are
// 34 pixels apart (y 52, 86, 120, 154) with EXIT lower at 228: the slot at
// y 188 is free, and the drawing code already treats EXIT as entry 5 - the EU
// build dropped entry 4 (the Japanese/US LANGUAGE option, whose label is still
// in the texture). EXTRA goes there, and our screens reuse the same screen: the
// game draws the background, title plate, bars, flames, the light following the
// cursor and the fades, and plays its own sounds; only the labels and what the
// entries do are ours (host hooks in both functions). OPTIONS' labels are all ours
// (drawn from rows of key_c00 we write), so the names can be longer than the game's:
//   GAME SETTINGS (the game's KEY CONFIG / BUTTON CONFIG, renamed; opens it as before),
//            with TOUCHSCREEN under its two entries on Android: VIBRATION, SIZE (-9..+9)
//   DISPLAY: DISPLAY SIZE (the game's, save byte +0x13: 0 NORMAL, 1 FULL), SOTN SIZE,
//            window mode, frame rate, aspect ratio (window size: settings.ini window_scale)
//   GRAPHICS: WALLPAPER (the game's TYPE 1-6, and 7), resolution, scaling, 2D and 3D textures
//   LANGUAGE: DXC VOICE (the game's), ROB VOICE, SOTN VOICE, and on the European disc
//            TEXT: the language of all the games' text (the game restarts on leaving OPTIONS)
//   EXTRA: CHEATS (infinite health, infinite hearts, unlock games), TEXTURE PACK,
//            SAVE FILE, RESTORE DEFAULTS
//   TEXTURE PACK: HD PACK (an installed HD texture pack on or off), COMPATIBILITY (our
//            own pack's textures win over the HD pack's; core/gpu/embedded_pack.hpp)
//   SAVE FILE: import, export (the system's folder dialog), erase (YES / NO)
// While the cursor is on DISPLAY SIZE or WALLPAPER, the background is the game's own
// preview (its DISPLAY SIZE and WALLPAPER screens draw the same).
// The game's DISPLAY SIZE and WALLPAPER screens are no longer reached (their hooks
// below stay for its code paths shared with Rondo of Blood and SotN).
// Values change with left/right or confirm; back is EXIT or the back button.
//
// The title menu (START GAME .. OPTIONS, func_00041388 0x423E4..0x42980 and the
// logic at 0x3CFE8/0x3D084) gets END GAME as its last entry: the same font,
// sizes and fade as the others; choosing it closes the game.
//
// All labels are pictures in the game, so new words are built from the game's
// own letters: native_menu_glyphs.inc says where each letter sits in the label
// textures of the disc (coordinates only; tools/menu_font); the pixels are read
// from the player's disc, and the words are written into rows of the label
// textures in guest memory (every copy: the resource file and the GPU's copy)
// that the screen is not using: key_c00 row 12 (the dropped LANGUAGE label) on
// OPTIONS, rows 0-3, 5, 6 on our screens (the originals are put back on
// leaving), press00 row 5 (empty) for END GAME.
#include "native_menu.hpp"
#include "release.hpp"
#include <psprecomp/guest_memory.hpp>
#include "hle.hpp"
#include "iso.hpp"
#include "kernel.hpp"
#include "settings.hpp"
#include <algorithm>
#include <array>
#include <utility>
#include <atomic>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

namespace aljibaxc {
namespace {

constexpr std::uint32_t kBase = 0x08804000u;
constexpr BootAddr A(std::uint32_t off) { return BootAddr(kBase + off); }   // BOOT.BIN, European addresses (release.hpp)

// ---- The game's code ---------------------------------------------------------
// OPTIONS logic (func_0003BDC4; $s5 = the task, +0x30 state, +0x3C cursor, +0x4C fade).
constexpr BootAddr kGlowTarget = A(0x3E058);    // state 0x25A: the light's target for the cursor
constexpr BootAddr kGlowDone = A(0x3E0D8);
constexpr BootAddr kConfirmCheck = A(0x3E0EC);  // $v0 = confirm pressed
constexpr BootAddr kConfirmed = A(0x3E12C);     // confirm (sound played, state 0x25B): EXIT -> 0x25C
constexpr BootAddr kCancelCheck = A(0x3E154);   // $v0 = back pressed
constexpr BootAddr kUpDownCheck = A(0x3E19C);   // $s0 = up/down (-1, 0, +1)
constexpr BootAddr kCursorMove = A(0x3E1D8);    // up/down (sound played): wrap
constexpr BootAddr kDispatch = A(0x3E23C);      // state 0x25B, faded out: open the entry
constexpr BootAddr kLogicNext = A(0x3F964);     // the end of the state switch
// Title menu logic.
constexpr BootAddr kTitleWrap = A(0x3D014);     // $v1 cursor, $s0 up/down, $s1 last entry
constexpr BootAddr kTitleDispatch = A(0x3D0BC); // faded out: $s0 = extra entries unlocked (0..2)
// OPTIONS drawing (func_00041388, states 0x258-0x25C). Bars 0-3: one call per pass.
constexpr BootAddr kBarCalls[3][4] = {
    {A(0x43F44), A(0x44068), A(0x4418C), A(0x442B0)},   // pass 1: shadow from the light (+0x64)
    {A(0x444F8), A(0x4461C), A(0x44740), A(0x44864)},   // pass 2: shadow from the light (+0x6C)
    {A(0x44A24), A(0x44AB8), A(0x44B4C), A(0x44BE0)}};  // pass 3: the bars and their flames
constexpr BootAddr kAfterShadow1 = A(0x442B8);  // pass 1 drew bar 3
constexpr BootAddr kAfterShadow2 = A(0x4486C);  // pass 2 drew bar 3
constexpr BootAddr kAfterBar = A(0x44BE8);      // pass 3 drew bar 3
constexpr BootAddr kLabelsDraw = A(0x44C88);        // key_c00 bound: the labels follow (to 0x44E28)
constexpr BootAddr kAfterLabels = A(0x44E28);
constexpr BootAddr kAfterLabel = A(0x44DF0);    // VOICE LANGUAGE's label drawn
// Title menu drawing: press00 bound, $s0 = extra entries unlocked, $v0 = the second test.
constexpr BootAddr kTitleItems = A(0x4240C);
constexpr BootAddr kTitleItemsDone = A(0x42980);

// CONTROL METHOD (KEY CONFIG's screen, states 0x28B-0x28C; value in task+0x44:
// 0 directional buttons, 1 analog stick; ours: 2 analog + buttons).
constexpr BootAddr kCtrlInit = A(0x3F438);      // $v0 = the game's method (0x2C498): into +0x44, state 0x28B
constexpr BootAddr kCtrlStep = A(0x3F62C);      // left/right (sound and arrows done): $v1 += $s4, 0..1
constexpr BootAddr kCtrlSave1 = A(0x3F550);     // EXIT confirmed: jal 0x2C4A4 (sets the method)
constexpr BootAddr kCtrlSave2 = A(0x3F5AC);     // back: the same
constexpr BootAddr kCtrlDraw = A(0x49028);      // drawing: $v0 = +0x44 picks the label and description
constexpr BootAddr kCtrlDrawDone = A(0x49130);  // both drawn: key_c00 bound again
constexpr BootAddr kMethodByte = A(0x370142);   // the game's control method (0x2C498 / 0x2C4A4)
constexpr BootAddr kBindTexture = A(0x4B71C);   // (name)
constexpr BootAddr kDescTexName = A(0x2C0000 - 0x38C);   // "key_c02"
constexpr int kCtrlRow = 14;

// WALLPAPER (states 0x276-0x278; task+0x40 the row: 0 TYPE, 1 EXIT). The type is
// kept in settings.ini (wallpaper=1-7); the save keeps the game's own 0-5, so
// TYPE 7 (black: no wallpaper) never reaches it. The game reads and writes the
// type only through 0x2C468 / 0x2C474.
constexpr BootAddr kWpGet = A(0x2C468);         // () -> type 0-5
constexpr BootAddr kWpSet = A(0x2C474);         // (type)
constexpr BootAddr kWpByte = A(0x370130);       // the type in the save data
constexpr BootAddr kWpStep = A(0x3EFEC);        // left/right on TYPE (sound and arrows done): get, wrap 0..5, set
constexpr BootAddr kWpPreview = A(0x47948);     // WALLPAPER's preview: get, "wp0%d", bind, full-screen sprite
constexpr BootAddr kWpPreviewDraw = A(0x479A4); //   its sprite ([sp] colour)
// The wallpaper behind Rondo of Blood and Symphony of the Night (the full-screen
// sprite drawn under their picture): get, "wp0%d", bind, sprite. TYPE 7 bound
// "wp07", which is not there (SotN: a white screen; ROB: the last one bound).
// DISPLAY SIZE's preview runs the same call: kWpBackdrop's hook covers it. A
// second hook there chained the two forever (any wallpaper but TYPE 7 froze
// DISPLAY SIZE); install_native_menu now refuses two hooks at one address.
constexpr BootAddr kWpBackdrop = A(0x4707C);    // the call of get (its delay slot a nop)
constexpr BootAddr kWpBackdropDraw = A(0x470B0); //   after its colour went to [sp]
constexpr BootAddr kDsPreviewDraw = A(0x470D8); // DISPLAY SIZE's preview sprite
constexpr int kBlackType = 6;                        // TYPE 7
// SOTN SIZE: a second row on DISPLAY SIZE's screen, between DISPLAY SIZE (plate at
// y 96) and EXIT (bar at y 218). Its cursor value in task+0x40 is 2, so the game's
// own code treats it as a third row (DISPLAY SIZE and EXIT lit by their distance
// from it); up/down goes DISPLAY SIZE (0), SOTN SIZE (2), EXIT (1). The screen's
// states are 0x26C-0x26E (entering, shown, leaving).
constexpr BootAddr kDsGlow = A(0x3EB3C);        // the light's targets by row (DISPLAY SIZE: 81,60 twice)
constexpr BootAddr kDsGlowDone = A(0x3EB80);
constexpr BootAddr kDsConfirm = A(0x3EBD0);     // confirmed: row 1 (EXIT) leaves
constexpr BootAddr kDsLeftRight = A(0x3EC74);   // $s4 left/right: on row 0 the display size changes
constexpr BootAddr kDsUpDown = A(0x3ED70);      // $s0 up/down (sound played): row wraps 0..1
constexpr BootAddr kDsPass1 = A(0x473C4);       // the shadows from the light at +0x64 drawn
constexpr BootAddr kDsPass2 = A(0x4760C);       // ... from +0x6C
constexpr BootAddr kDsPass3 = A(0x4773C);       // the plate and bar drawn (labels follow)
constexpr BootAddr kDsLabels = A(0x47840);      // the labels drawn (DISPLAY SIZE's, its value, EXIT's; arrows follow)
constexpr BootAddr kDsPlate = A(0x3FFEC);       // DISPLAY SIZE's wide plate: as kDrawBar
constexpr BootAddr kDsByte = A(0x37012F);       // DISPLAY SIZE in the save data (0 NORMAL, 1 FULL; get 0x2C450, set 0x2C45C)
constexpr BootAddr kWpName = A(0x2EE498);       // the game's buffer for "wp0%d" (its previews format the name there)
constexpr BootAddr kWpSample = A(0x2BFC64);     // "wp00": the sample game picture DISPLAY SIZE's preview sizes
// GAME SETTINGS' screen (the game's KEY CONFIG): its title, drawn by one of two calls
// as a flag at 0x2EE464 says: BUTTON CONFIG (key_c00 row 16's right half, which its
// first entry reads too) or KEY CONFIG (row 1). Ours instead, from row 11 (VOICE
// LANGUAGE's, a screen no longer reached). Optional hooks: a release whose code has
// no entry there (the US one until its hook list has them) keeps the game's title.
constexpr BootAddr kKcTitleButton = A(0x457B4); // the call drawing BUTTON CONFIG as the title
constexpr BootAddr kKcTitleKey = A(0x457F0);    // ... or KEY CONFIG
constexpr int kKcTitleRow = 11;
constexpr BootAddr kKeyTexName = A(0x2BFC4C);   // "key_c00"
constexpr std::uint32_t kDsStateFirst = 0x26C, kDsStateLast = 0x26E;
constexpr int kPlateX = 0xCE, kPlateY = 0x60, kSizeY = 0x98, kSizeRow = 2;
constexpr int kSizeLabelX = 0x76;                    // as DISPLAY SIZE's label (box 0x9E wide)
constexpr int kSizeValueCentre = 0x162, kSizeValueW = 0x62;   // as its value (0x131, 0x62 wide)
constexpr int kSizeArrowL = 0x112, kSizeArrowR = 0x192;       // as its arrows
constexpr int kSizeLabelRow = 5, kSizeValueRow = 6;  // key_c00 rows KEY CONFIG's screen uses, not DISPLAY SIZE's
                         // key_c00 (ENGLISH, VOICE LANGUAGE's): ANALOG + BUTTONS here
// The game's functions.
constexpr BootAddr kDrawBar = A(0x3FB50);       // (x, y, colour, flame colour; f12 scale)
constexpr BootAddr kDrawSprite = A(0x301C8);    // (x, y, w, h, u, v, uw, vh; [sp] colour, 0, 0xFFFF)
constexpr BootAddr kDrawPlate = A(0x40D40);     // VOICE LANGUAGE's label + value plate: as kDrawBar
constexpr BootAddr kDrawArrows = A(0xBC930);    // its red arrows (left x, right x, y, frame; t0 colour)
constexpr BootAddr kPlaySound = A(0x7E0F4);     // (bank, name, id, 0, -1, -1, -1, 0; [sp] 1)
constexpr BootAddr kSoundBank = A(0x4450D0), kSoundName = A(0x2BFAA8);   // the title's sounds (setitle)
enum Sound { kSoundConfirm = 1, kSoundBack = 2, kSoundDenied = 3, kSoundMove = 4 };

constexpr int kEntryY0 = 0x34, kEntryStep = 34;      // bar i at 52 + 34 i; EXIT is entry 5
constexpr int kExit = 5;
constexpr int kMainLabelRow = 12;                    // key_c00: VOICE LANGUAGE's "LANGUAGE" (OFF on its right kept):
                                                     // ours on OPTIONS, the game's again in its screens
constexpr int kScreenRows[6] = {0, 1, 2, 3, 5, 6};   // our title and entries 0-4 (row 4 holds EXIT)
constexpr int kValueRows[5] = {7, 8, 9, 10, 13};     // the values of entries 0-4 (DISPLAY, GRAPHICS)
constexpr int kPlateDx = 0xF0 - 0xBA;                // the plate's x, left of the bar's
constexpr int kNameX = 0x62, kValueX = 0x113, kBoxW = 0x9E;   // as VOICE LANGUAGE
constexpr int kValueMaxW = 128;                      // between the arrows
constexpr int kEndGameRow = 5;                       // press00: empty

// TOUCHSCREEN on GAME SETTINGS (the game's KEY CONFIG screen, states 0x29E-0x2A1;
// cursor +0x3C: 0 BUTTON CONFIG, 1 CONTROL METHOD, 2 EXIT; ours, 3: TOUCHSCREEN, a
// third bar at y 120, between CONTROL METHOD and EXIT, drawn as OPTIONS draws its
// third). It opens our screen with VIBRATION and SIZE (the touch controls,
// TouchControls.kt). Android only, or ALJIBAXC_TOUCH_MENU=1 (tests).
constexpr BootAddr kKcEnter = A(0x3E2B4);       // state 0x29E: the light's start from the cursor, then 0x29F
constexpr BootAddr kKcGlow = A(0x3E384);        // 0x29F, faded in: the light's target for the cursor
constexpr BootAddr kKcGlowDone = A(0x3E404);    //   then confirm, back, up/down
constexpr BootAddr kKcWrap = A(0x3E500);        // up/down (sound played): cursor += $s0, wrapped 0..2
constexpr BootAddr kKcOpen = A(0x3E564);        // 0x2A0, faded out: 0 BUTTON CONFIG (0x262), 1 CONTROL METHOD (0x28A)
constexpr BootAddr kKcShadow1 = A(0x45110);     // drawing, pass 1 (shadows from the light at +0x64): bar 1 drawn
constexpr BootAddr kKcShadow2 = A(0x4547C);     // pass 2 (+0x6C): bar 1 drawn
constexpr BootAddr kKcBar0 = A(0x45634);        // pass 3: bar 0's call, flames lit by the cursor's distance
constexpr BootAddr kKcBar1 = A(0x456C8);        //   bar 1's
constexpr BootAddr kKcExitBar = A(0x4575C);     //   EXIT's (kDrawExit)
constexpr BootAddr kKcAfterBars = A(0x456D0);   //   bar 1 drawn (EXIT's follows)
constexpr BootAddr kKcAfterLabels = A(0x458A0); // BUTTON CONFIG, CONTROL METHOD and EXIT drawn (key_c00 bound)
constexpr BootAddr kDrawExit = A(0x3FDF8);      // EXIT's bar: as kDrawBar
constexpr int kKcTouch = 3, kKcExitCursor = 2;
constexpr int kKcTouchY = kEntryY0 + 2 * kEntryStep; // 120, as OPTIONS' third bar
constexpr int kKcTouchRow = kMainLabelRow;      // key_c00 row 12 (not on this screen): TOUCHSCREEN
constexpr int kTouchSizeMax = 9;                // SIZE -9..+9: x 2^(n/9), half to double (TouchControls.kt)

// ---- Hooks and their way back into the original code ------------------------------
constexpr std::uint32_t kTrampBase = 0x08000420u;    // unused guest addresses
constexpr int kMaxHooks = 80;
struct Hook { std::uint32_t at; psprecomp::Runtime::RecompiledFunction orig; std::uint32_t tramp; };
Hook g_hook_list[kMaxHooks];
std::map<std::uint32_t, int> g_hook_index;
template <int I> void continue_original(psprecomp::Runtime &r, AllegrexContext &c) { c.pc = g_hook_list[I].at; g_hook_list[I].orig(r, c); }
template <int... I> constexpr std::array<psprecomp::Runtime::RecompiledFunction, sizeof...(I)> make_continues(std::integer_sequence<int, I...>) {
    return {continue_original<I>...};
}
constexpr auto kContinue = make_continues(std::make_integer_sequence<int, kMaxHooks>{});
// Runs the original instruction at a hooked address (and what follows).
std::uint32_t original(std::uint32_t hook) { return g_hook_list[g_hook_index.at(hook)].tramp; }

std::uint32_t task(AllegrexContext &c) { return c.gpr[21]; }   // $s5
float f(std::uint32_t bits) { return std::bit_cast<float>(bits); }

// ---- Letters from the disc ---------------------------------------------------
// dy: rows down to the font's usual baseline (labels: their row's text sits higher or
// lower); h: the cell's rows when not the font's usual height (descriptions).
struct Glyph { char32_t ch; std::uint8_t src, tex; std::uint16_t x, y, w, off, core; std::int8_t dy = 0; std::uint8_t h = 0; };
struct GlyphTable { const char *lang; std::vector<Glyph> glyphs; };
#include "native_menu_glyphs.inc"

struct Texture {                         // a 4- or 8-bit GIM, unswizzled: one palette index per pixel
    int w = 0, h = 0, bpp = 4;
    std::vector<std::uint8_t> idx;
    std::vector<std::uint32_t> pal;      // ABGR (0xAABBGGRR)
    std::vector<std::uint8_t> raw;       // the swizzled pixel bytes as on the disc
};

const char *lang_dir(int language) {     // PSP system language -> the disc's folder
    switch (language) { case 0: return "jp"; case 2: return "fr"; case 3: return "sp"; case 4: return "ge"; case 5: return "it"; default: return "en"; }
}
int table_index(const std::string &dir) {          // kGlyphTables / kLabels: en fr ge it sp (jp: English)
    static const char *const order[] = {"en", "fr", "ge", "it", "sp"};
    for (int i = 0; i < 5; i++) if (dir == order[i]) return i;
    return 0;
}
int press_index(const std::string &dir) {          // kPressTables: en fr ge it sp jp
    return dir == "jp" ? 5 : table_index(dir);
}

std::vector<std::uint8_t> read_disc(const std::string &path) {
    auto e = iso().lookup(path);
    if (!e) return {};
    std::vector<std::uint8_t> d(e->size);
    if (iso().read(std::uint64_t(e->lba) * IsoImage::kSector, d.data(), d.size()) != d.size()) return {};
    return d;
}

std::uint32_t rd32(const std::vector<std::uint8_t> &d, std::size_t o) { std::uint32_t v; std::memcpy(&v, d.data() + o, 4); return v; }
std::uint16_t rd16(const std::vector<std::uint8_t> &d, std::size_t o) { std::uint16_t v; std::memcpy(&v, d.data() + o, 2); return v; }

// RESC: "RESC", count, version, then 32-byte entries: name (8 bytes, reversed),
// type (4, reversed), size, offset.
std::vector<std::uint8_t> res_entry(const std::vector<std::uint8_t> &res, const std::string &name) {
    if (res.size() < 16 || std::memcmp(res.data(), "RESC", 4) != 0) return {};
    const std::uint32_t n = rd32(res, 4);
    for (std::uint32_t i = 0; i < n && 0x10 + i * 0x20 + 0x20 <= res.size(); i++) {
        const std::size_t o = 0x10 + i * 0x20;
        std::string nm;
        for (int k = 7; k >= 0; k--) if (res[o + k]) nm += char(res[o + k]);
        if (nm != name) continue;
        const std::uint32_t size = rd32(res, o + 12), off = rd32(res, o + 16);
        if (std::size_t(off) + size > res.size()) return {};
        return {res.begin() + off, res.begin() + off + size};
    }
    return {};
}

std::uint32_t texel_offset(int w, int bpp, int x, int y) {          // byte offset in a swizzled texture
    const int wb = (w * bpp / 8 + 15) / 16 * 16, bx = x * bpp / 8;
    return std::uint32_t(((y / 8) * (wb / 16) + bx / 16) * 8 + y % 8) * 16 + bx % 16;
}

bool decode_gim(const std::vector<std::uint8_t> &g, Texture &t) {
    if (g.size() < 0x20 || std::memcmp(g.data(), "MIG.", 4) != 0) return false;
    std::size_t img = 0, pal = 0;
    struct Walk { static void go(const std::vector<std::uint8_t> &g, std::size_t p, std::size_t end, std::size_t &img, std::size_t &pal) {
        while (p + 0x10 <= end) {
            const std::uint16_t id = rd16(g, p);
            const std::uint32_t size = rd32(g, p + 4);
            if (id == 2 || id == 3) go(g, p + 0x10, std::min(end, p + size), img, pal);
            else if (id == 4) img = p;
            else if (id == 5) pal = p;
            if (!size) break;
            p += size;
        }
    } };
    Walk::go(g, 0x10, g.size(), img, pal);
    if (!img || !pal) return false;
    const std::size_t ih = img + 0x10, ph = pal + 0x10;
    const int fmt = rd16(g, ih + 4);
    if ((fmt != 4 && fmt != 5) || rd16(g, ph + 4) != 3 || rd16(g, ih + 6) == 0) return false;   // swizzled 4/8-bit, RGBA8888 palette
    t.bpp = fmt == 4 ? 4 : 8;
    t.w = rd16(g, ih + 8); t.h = rd16(g, ih + 10);
    const std::size_t pix = ih + rd32(g, ih + 0x1C), pp = ph + rd32(g, ph + 0x1C);
    const int pw = rd16(g, ph + 8) * rd16(g, ph + 10);
    const int wb = (t.w * t.bpp / 8 + 15) / 16 * 16, hh = (t.h + 7) / 8 * 8;
    if (pix + std::size_t(wb) * hh > g.size() || pp + std::size_t(pw) * 4 > g.size()) return false;
    t.raw.assign(g.begin() + pix, g.begin() + pix + std::size_t(wb) * hh);
    t.pal.resize(pw);
    for (int i = 0; i < pw; i++) t.pal[i] = rd32(g, pp + 4 * i);
    t.idx.assign(std::size_t(t.w) * t.h, 0);
    for (int y = 0; y < t.h; y++)
        for (int x = 0; x < t.w; x++) {
            const std::uint8_t b = t.raw[texel_offset(t.w, t.bpp, x, y)];
            t.idx[std::size_t(y) * t.w + x] = t.bpp == 8 ? b : (x & 1) ? b >> 4 : b & 15;
        }
    return true;
}

// Source textures: src 0..4 = en fr ge it sp, 6 = jp (opening.res: key_c00, menu01,
// press00), 5 = gl_pack.res (menu04).
std::map<int, Texture> g_src;
const Texture *source(int src, int tex) {
    const int key = src * 8 + tex;
    if (auto it = g_src.find(key); it != g_src.end()) return it->second.w ? &it->second : nullptr;
    static const char *const dirs[] = {"en", "fr", "ge", "it", "sp", "en", "jp"};
    static const char *const names[] = {"key_c00", "menu01", "menu04", "press00", "save00", "key_c02"};
    Texture &t = g_src[key];
    if (src < 0 || src > 6 || tex < 0 || tex > 5) return nullptr;
    const std::string file = std::string("PSP_GAME/USRDIR/res/psp/") + dirs[src] + (tex == 2 || tex == 4 ? "/gl_pack.res" : "/opening.res");
    if (!decode_gim(res_entry(read_disc(file), names[tex]), t)) {
        std::fprintf(stderr, "[recomp-menu] cannot read %s from %s\n", names[tex], file.c_str());
        t = Texture{};
        return nullptr;
    }
    return &t;
}

std::u32string utf8(const std::string &s) {
    std::u32string out;
    for (std::size_t i = 0; i < s.size();) {
        char32_t c = static_cast<unsigned char>(s[i++]);
        if (c >= 0xC0 && c < 0xE0 && i < s.size()) c = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i++]) & 0x3F);
        out += c;
    }
    return out;
}

struct Bitmap { int w = 0, h = 14; std::vector<std::uint32_t> px; };   // ABGR

// The game's label spacing: 2 pixels between letters, 6 for a space (8 in the title font).
// The cell around a letter can hold bits of its neighbours (and of the lines above
// and below): keep only the strokes (8-connected) that reach the letter's own
// columns and its body rows. Returns 0/1 per pixel of the cell.
std::vector<std::uint8_t> glyph_mask(const Texture &t, const Glyph &g, int h) {
    const int w = g.w;
    std::vector<int> label(std::size_t(w) * h, -1);
    std::vector<std::uint8_t> keep(std::size_t(w) * h, 0);
    const auto ink = [&](int x, int y) {
        if (g.y + y >= t.h || g.x + x >= t.w) return false;
        return (t.pal[t.idx[std::size_t(g.y + y) * t.w + g.x + x] % t.pal.size()] >> 24) > 0;
    };
    int n = 0;
    for (int y0 = 0; y0 < h; y0++)
        for (int x0 = 0; x0 < w; x0++) {
            if (label[std::size_t(y0) * w + x0] >= 0 || !ink(x0, y0)) continue;
            std::vector<std::pair<int, int>> stack{{x0, y0}}, pixels;
            label[std::size_t(y0) * w + x0] = n;
            bool core = false, body = false;
            while (!stack.empty()) {
                const auto [x, y] = stack.back(); stack.pop_back();
                pixels.push_back({x, y});
                core = core || (x >= g.off && x < g.off + g.core);
                body = body || (y >= 2 && y <= h - 3);
                for (int dy = -1; dy <= 1; dy++)
                    for (int dx = -1; dx <= 1; dx++) {
                        const int X = x + dx, Y = y + dy;
                        if (X < 0 || Y < 0 || X >= w || Y >= h || label[std::size_t(Y) * w + X] >= 0 || !ink(X, Y)) continue;
                        label[std::size_t(Y) * w + X] = n;
                        stack.push_back({X, Y});
                    }
            }
            if (core && (body || pixels.size() > 2))
                for (const auto &[x, y] : pixels) keep[std::size_t(y) * w + x] = 1;
            n++;
        }
    return keep;
}

// A line of letters (14 rows), `gap` apart between their cores, or as `kern` has the pair.
Bitmap render_text(const GlyphTable &table, const std::string &text, int space = 6, int gap = 2,
                   const std::vector<Kern> *kern = nullptr) {
    auto find = [&](char32_t ch) -> const Glyph * {
        for (const auto &g : table.glyphs) if (g.ch == ch) return &g;
        return nullptr;
    };
    auto pair_gap = [&](char32_t a, char32_t b) {
        if (kern) for (const Kern &k : *kern) if (k.a == a && k.b == b) return k.gap;
        return gap;
    };
    const std::u32string s = utf8(text);
    // ':' (not in the font): two of its '.', one above the other.
    const bool colon_made = !find(U':') && find(U'.');
    auto glyph_for = [&](char32_t ch) { return ch == U':' && colon_made ? find(U'.') : find(ch); };
    int width = 2;
    for (char32_t ch : s) {
        if (ch == U' ') { width += space; continue; }
        if (const Glyph *g = glyph_for(ch)) width += g->core + std::max(gap, 4);
    }
    Bitmap b; b.w = width + 1; b.px.assign(std::size_t(b.w) * b.h, 0);
    int x = 1;
    char32_t prev = 0;
    for (char32_t ch : s) {
        if (ch == U' ') { x += space + (prev ? gap : 0); prev = 0; continue; }
        const Glyph *g = glyph_for(ch);
        if (!g) { std::fprintf(stderr, "[recomp-menu] no letter U+%04X in the game's font\n", unsigned(ch)); continue; }
        if (prev) x += pair_gap(prev, ch);
        if (const Texture *t = source(g->src, g->tex)) {
            const auto mask = glyph_mask(*t, *g, 14);
            for (int copy = 0; copy < (ch == U':' && colon_made ? 2 : 1); copy++)
            for (int yy = 0; yy < 14 && g->y + yy < t->h; yy++)
                for (int xx = 0; xx < g->w; xx++) {
                    const int X = x - g->off + xx, Y = yy + g->dy - 5 * copy;
                    if (X < 0 || X >= b.w || Y < 0 || Y >= 14 || !mask[std::size_t(yy) * g->w + xx]) continue;
                    const std::uint32_t c = t->pal[t->idx[std::size_t(g->y + yy) * t->w + g->x + xx] % t->pal.size()];
                    std::uint32_t &d = b.px[std::size_t(Y) * b.w + X];
                    if ((c >> 24) > (d >> 24)) d = c;
                }
        }
        x += g->core;
        prev = ch;
    }
    // Only the ink: callers centre the label by its width.
    int lo = b.w, hi = -1;
    for (int y = 0; y < b.h; y++)
        for (int xx = 0; xx < b.w; xx++) if (b.px[std::size_t(y) * b.w + xx] >> 24) { lo = std::min(lo, xx); hi = std::max(hi, xx); }
    if (hi < lo) return b;
    Bitmap o; o.w = hi - lo + 1; o.h = b.h; o.px.assign(std::size_t(o.w) * o.h, 0);
    for (int y = 0; y < b.h; y++)
        for (int xx = 0; xx < o.w; xx++) o.px[std::size_t(y) * o.w + xx] = b.px[std::size_t(y) * b.w + lo + xx];
    return o;
}

Bitmap join(const Bitmap &a, const Bitmap &b, int gap) {               // "NAME   VALUE"
    Bitmap o; o.w = a.w + gap + b.w; o.px.assign(std::size_t(o.w) * o.h, 0);
    for (int y = 0; y < 14; y++) {
        for (int x = 0; x < a.w; x++) o.px[std::size_t(y) * o.w + x] = a.px[std::size_t(y) * a.w + x];
        for (int x = 0; x < b.w; x++) o.px[std::size_t(y) * o.w + a.w + gap + x] = b.px[std::size_t(y) * b.w + x];
    }
    return o;
}

int nearest(const std::vector<std::uint32_t> &pal, std::uint32_t c) {
    int best = 0; long bd = -1;
    for (std::size_t i = 0; i < pal.size(); i++) {
        const std::uint32_t p = pal[i];
        long d = 0;
        for (int k = 0; k < 4; k++) {
            const long a = long((c >> (8 * k)) & 255) - long((p >> (8 * k)) & 255);
            d += (k == 3 ? 3 : 1) * a * a;           // alpha counts most: the labels are light on clear
        }
        if (bd < 0 || d < bd) { bd = d; best = int(i); }
    }
    return best;
}

// The language folder the running game uses: a release with English and Japanese
// only (the US one) shows English for the other system languages (release.hpp).
std::string dir_now() {
    const std::string dir = lang_dir(config().language);
    if (!current_release().five_languages && dir != "jp") return "en";
    return dir;
}

// ---- A label texture in guest memory, with some rows replaced -----------------------
// The game keeps more than one copy of a texture (its resource file in RAM, and the
// copy the GPU reads, e.g. in VRAM): every copy gets the rows.
struct TexTarget {
    const char *name;
    std::vector<int> touched;            // every row this texture ever gets from us
    bool centre = false;                 // labels centred in the row (drawn row-wide), or at its left
    const char *file = "opening.res";
    std::pair<int, int> touched_px{0, 0};   // a pixel band we replace (y0, y1), besides rows
    std::map<int, std::pair<int, std::vector<std::uint8_t>>> bands;   // y0 -> (height, indices w x h)
    std::string dir;
    Texture tex;                         // as on the disc
    std::vector<std::uint32_t> addrs;
    std::map<int, std::vector<std::uint8_t>> rows;   // row -> palette indices (w x 14), as wanted
    std::map<int, int> widths;           // row -> the label's width
    std::uint32_t last_vcount = 0;
    bool dirty = true;
    std::size_t probe = 0;               // a 256-byte stretch of pixels in no touched row: finds the copies
    int clear = 0;                       // the palette index of a clear pixel
    bool told = false;

    bool load(const std::string &d) {
        if (dir == d && tex.w) return true;
        const auto keep_touched = touched; const bool keep_centre = centre;
        const char *keep_file = file; const auto keep_px = touched_px; const char *keep_name = name;
        *this = TexTarget{};
        name = keep_name; touched = keep_touched; centre = keep_centre; file = keep_file; touched_px = keep_px;
        dir = d;
        if (!decode_gim(res_entry(read_disc("PSP_GAME/USRDIR/res/psp/" + d + "/" + file), name), tex)) {
            std::fprintf(stderr, "[recomp-menu] cannot read %s (%s) from the disc\n", name, d.c_str());
            return false;
        }
        // Swizzled blocks are 8 rows of pixels: the first block row none of our rows
        // reach (the probe must stay as on the disc in every copy).
        // Of those, the busiest 256 bytes (an empty stretch would match all over memory).
        const std::size_t block_row = std::size_t((tex.w * tex.bpp / 8 + 15) / 16 * 16) * 8;
        int best = -1;
        for (int b = 0; b * 8 < tex.h; b++) {
            bool free = true;
            for (int r : touched) if (b * 8 < r * 14 + 14 && r * 14 < b * 8 + 8) free = false;
            if (b * 8 < touched_px.second && touched_px.first < b * 8 + 8) free = false;
            if (!free) continue;
            for (std::size_t o = std::size_t(b) * block_row; o + 256 <= std::size_t(b + 1) * block_row && o + 256 <= tex.raw.size(); o += 64) {
                bool seen[256] = {};
                int distinct = 0, nonzero = 0;
                for (std::size_t k = o; k < o + 256; k++) {
                    if (!seen[tex.raw[k]]) { seen[tex.raw[k]] = true; distinct++; }
                    nonzero += tex.raw[k] != 0;
                }
                const int score = distinct * 4 + nonzero;
                if (score > best) { best = score; probe = o; }
            }
        }
        if (best < 4 * 8 + 128) {                // nothing distinctive enough: leave the texture alone
            std::fprintf(stderr, "[recomp-menu] %s: no distinctive part to find it by\n", name);
            tex = Texture{};
            return false;
        }
        clear = 0;
        for (std::size_t i = 0; i < tex.pal.size(); i++) if ((tex.pal[i] >> 24) == 0) { clear = int(i); break; }
        return true;
    }
    void set_row(int row, const Bitmap &b, int max_w, int box = 0) {
        std::vector<std::uint8_t> v(std::size_t(tex.w) * 14, std::uint8_t(clear));
        const int w = std::min({b.w, max_w, tex.w});
        const int x0 = centre ? (tex.w - w) / 2 : (box > w ? (box - w) / 2 : 0);
        if (b.w > tex.w) std::fprintf(stderr, "[recomp-menu] a label is %d pixels wide; cut to %d\n", b.w, tex.w);
        std::map<std::uint32_t, std::uint8_t> cache;
        for (int y = 0; y < 14; y++)
            for (int x = 0; x < w; x++) {
                const std::uint32_t c = b.px[std::size_t(y) * b.w + x];
                if ((c >> 24) < 8) continue;                    // clear: the texture's clear index
                auto it = cache.find(c);
                if (it == cache.end()) it = cache.emplace(c, std::uint8_t(nearest(tex.pal, c))).first;
                v[std::size_t(y) * tex.w + x0 + x] = it->second;
            }
        // Keep what the row has beyond max_w (key_c00 row 12: OFF on its right).
        for (int y = 0; y < 14; y++)
            for (int x = max_w; x < tex.w; x++)
                if (row * 14 + y < tex.h) v[std::size_t(y) * tex.w + x] = tex.idx[std::size_t(row * 14 + y) * tex.w + x];
        if (rows[row] != v) { rows[row] = std::move(v); dirty = true; }
        widths[row] = w;
    }
    void restore_row(int row) {          // the disc's own row again
        std::vector<std::uint8_t> v(std::size_t(tex.w) * 14, 0);
        for (int y = 0; y < 14 && row * 14 + y < tex.h; y++)
            std::copy_n(tex.idx.begin() + std::ptrdiff_t(std::size_t(row * 14 + y) * tex.w), tex.w, v.begin() + std::ptrdiff_t(std::size_t(y) * tex.w));
        if (rows[row] != v) { rows[row] = std::move(v); dirty = true; }
        widths.erase(row);
    }
    int get(psprecomp::Runtime &rt, std::uint32_t a, int x, int y) const {
        const std::uint8_t b = rt.memory().load8(a + texel_offset(tex.w, tex.bpp, x, y));
        return tex.bpp == 8 ? b : (x & 1) ? b >> 4 : b & 15;
    }
    void put(psprecomp::Runtime &rt, std::uint32_t a, int x, int y, int v) const {
        const std::uint32_t o = a + texel_offset(tex.w, tex.bpp, x, y);
        if (tex.bpp == 8) { rt.memory().store8(o, std::uint8_t(v)); return; }
        std::uint8_t b = rt.memory().load8(o);
        b = (x & 1) ? std::uint8_t((b & 0x0F) | (v << 4)) : std::uint8_t((b & 0xF0) | v);
        rt.memory().store8(o, b);
    }
    bool is_copy(psprecomp::Runtime &rt, std::uint32_t a) const {
        if (probe + 64 > tex.raw.size()) return false;
        for (int i = 0; i < 64; i++) if (rt.memory().load8(a + std::uint32_t(probe) + i) != tex.raw[probe + i]) return false;
        return true;
    }
    bool has_rows(psprecomp::Runtime &rt, std::uint32_t a) const {
        for (const auto &[row, v] : rows)
            for (int y = 0; y < 14; y += 3)
                for (int x = 0; x < tex.w; x += 7)
                    if (get(rt, a, x, row * 14 + y) != v[std::size_t(y) * tex.w + x]) return false;
        for (const auto &[y0, b] : bands)
            for (int y = 0; y < b.first; y += 3)
                for (int x = 0; x < tex.w; x += 7)
                    if (get(rt, a, x, y0 + y) != b.second[std::size_t(y) * tex.w + x]) return false;
        return true;
    }
    void write(psprecomp::Runtime &rt, std::uint32_t a) const {
        for (const auto &[row, v] : rows)
            for (int y = 0; y < 14 && row * 14 + y < tex.h; y++)
                for (int x = 0; x < tex.w; x++) put(rt, a, x, row * 14 + y, v[std::size_t(y) * tex.w + x]);
        for (const auto &[y0, b] : bands)
            for (int y = 0; y < b.first && y0 + y < tex.h; y++)
                for (int x = 0; x < tex.w; x++) put(rt, a, x, y0 + y, b.second[std::size_t(y) * tex.w + x]);
    }
    std::vector<std::uint32_t> find_copies(psprecomp::Runtime &rt) const {
        std::vector<std::uint32_t> out;
        if (probe + 256 > tex.raw.size()) return out;
        const auto first = tex.raw.begin() + std::ptrdiff_t(probe);
        const std::boyer_moore_horspool_searcher search(first, first + 256);
        const auto scan = [&](const std::vector<std::uint8_t> &mem, std::uint32_t base) {
            for (auto it = mem.begin(); out.size() < 64 && (it = std::search(it, mem.end(), search)) != mem.end();
                 it = (mem.end() - it > 256) ? it + 256 : mem.end())
                if (std::size_t(it - mem.begin()) >= probe) out.push_back(base + std::uint32_t(std::size_t(it - mem.begin()) - probe));
        };
        scan(rt.memory().bytes(), psprecomp::GuestMemory::kPhysicalBase);
        scan(rt.memory().vram_bytes(), 0x04000000u);
        // Every copy must match the disc's probe whole (64 bytes was the first check).
        std::erase_if(out, [&](std::uint32_t a) {
            for (std::size_t i = 0; i < 256; i++) if (rt.memory().load8(a + std::uint32_t(probe + i)) != tex.raw[probe + i]) return true;
            return false;
        });
        if (out.size() > 4) {                    // not one texture: never write into memory like that
            std::fprintf(stderr, "[recomp-menu] %s: %zu matches in memory; left alone\n", name, out.size());
            out.clear();
        }
        return out;
    }
    // Makes every copy hold the rows; looks for copies again whenever the screen is
    // (re)entered (textures are reloaded and copied when the title comes back).
    bool sync(psprecomp::Runtime &rt) {
        if (!tex.w) return false;
        const std::uint32_t now = kernel().vcount();
        const bool reentered = now - last_vcount > 10u;
        last_vcount = now;
        bool ok = !addrs.empty() && !dirty;
        for (std::uint32_t a : addrs) ok = ok && is_copy(rt, a) && has_rows(rt, a);
        if (ok && !reentered) return true;
        if (reentered || addrs.empty() || !std::all_of(addrs.begin(), addrs.end(), [&](std::uint32_t a) { return is_copy(rt, a); }))
            addrs = find_copies(rt);
        if (addrs.empty()) {
            if (!told && bands.empty()) { told = true; std::fprintf(stderr, "[recomp-menu] %s not found in memory: no labels\n", name); }
            return false;
        }
        std::string where;
        for (std::uint32_t a : addrs) {
            if (dirty || !has_rows(rt, a)) write(rt, a);
            char buf[16]; std::snprintf(buf, sizeof buf, " %08X", a); where += buf;
        }
        if (reentered) std::fprintf(stderr, "[recomp-menu] labels in %s (%s) at%s\n", name, dir.c_str(), where.c_str());
        dirty = false;
        return true;
    }
};
TexTarget g_key{"key_c00", {0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14}, false}, g_press{"press00", {5}, true};
// The save messages: the notice at start-up (rows 0-71) and "not enough space" (72-113).
TexTarget g_save{"save00", {}, false, "gl_pack.res", {0, 114}};
// CONTROL METHOD's descriptions: the analog one (rows 0-63) becomes ANALOG + BUTTONS' while chosen.
TexTarget g_desc{"key_c02", {}, false, "opening.res", {0, 64}};
// The BOSS RUSH menus' labels: row 2 is HOST and, right of it, what the entry does (in
// Spanish on into row 3, whose left is CLIENT). Row 17: END ad hoc mode? and START ad hoc mode?
TexTarget g_net{"boss01", {2, 3, 17}, false, "net.res"};
psprecomp::Runtime *g_rt = nullptr;

// A line of a save message in its language's own font (15 rows; centred by the caller).
Bitmap render_save_line(const SaveFont &font, const std::string &text) {
    const std::u32string s = utf8(text);
    auto find = [&](char32_t ch) -> const Glyph * {
        for (const auto &g : font.glyphs) if (g.ch == ch) return &g;
        return nullptr;
    };
    int width = 4;
    for (char32_t ch : s) width += ch == U' ' ? font.space : (find(ch) ? find(ch)->core + font.gap : 0);
    Bitmap b; b.h = 15; b.w = width; b.px.assign(std::size_t(b.w) * b.h, 0);
    int x = 2;
    for (char32_t ch : s) {
        if (ch == U' ') { x += font.space; continue; }
        const Glyph *g = find(ch);
        if (!g) { std::fprintf(stderr, "[recomp-menu] no letter U+%04X in the save messages' font\n", unsigned(ch)); continue; }
        if (const Texture *t = source(g->src, g->tex)) {
            const auto mask = glyph_mask(*t, *g, 15);
            for (int yy = 0; yy < 15 && g->y + yy < t->h; yy++)
                for (int xx = 0; xx < g->w; xx++) {
                    const int X = x - g->off + xx, Y = yy + g->dy;
                    if (X < 0 || X >= b.w || Y < 0 || Y >= b.h || !mask[std::size_t(yy) * g->w + xx]) continue;
                    const std::uint32_t c = t->pal[t->idx[std::size_t(g->y + yy) * t->w + g->x + xx] % t->pal.size()];
                    std::uint32_t &d = b.px[std::size_t(Y) * b.w + X];
                    if ((c >> 24) > (d >> 24)) d = c;
                }
        }
        x += g->core + font.gap;
    }
    return b;
}

// Builds rows 0-113 of save00 from the new texts (kSaveTexts): lines 14 apart,
// centred in each message's own rows, "=y" lines copied from the original.
void build_save_messages() {
    const std::string dir = dir_now();
    if (dir == "jp" || !g_save.load(dir)) return;
    const Texture &t = g_save.tex;
    const int lang = table_index(dir);
    std::vector<std::uint8_t> band(std::size_t(t.w) * 114, std::uint8_t(g_save.clear));
    const auto alpha = [&](int i) { return t.pal[std::size_t(i) % t.pal.size()] >> 24; };
    const auto place = [&](const std::vector<const char *> &lines, int top, int height) {
        int y = top + (height - 14 * int(lines.size())) / 2;
        for (const char *line : lines) {
            if (line[0] == '=') {
                const int src = std::atoi(line + 1);
                for (int yy = 0; yy < 14 && y + yy < 114 && src + yy < t.h; yy++)
                    for (int x = 0; x < t.w; x++) {
                        const std::uint8_t v = t.idx[std::size_t(src + yy) * t.w + x];
                        std::uint8_t &d = band[std::size_t(y + yy) * t.w + x];
                        if (alpha(v) > alpha(d)) d = v;
                    }
            } else {
                const Bitmap b = render_save_line(kSaveFonts[lang], line);
                int lo = b.w, hi = -1;                              // centre the ink
                for (int x = 0; x < b.w; x++)
                    for (int yy = 0; yy < b.h; yy++) if (b.px[std::size_t(yy) * b.w + x] >> 24) { lo = std::min(lo, x); hi = std::max(hi, x); }
                if (hi >= lo) {
                    const int x0 = (t.w - (hi - lo + 1)) / 2 - lo;
                    std::map<std::uint32_t, std::uint8_t> cache;
                    for (int yy = 0; yy < 15 && y + yy < 114; yy++)
                        for (int x = lo; x <= hi; x++) {
                            const std::uint32_t c = b.px[std::size_t(yy) * b.w + x];
                            if (!(c >> 24) || x0 + x < 0 || x0 + x >= t.w) continue;
                            auto it = cache.find(c);
                            if (it == cache.end()) it = cache.emplace(c, std::uint8_t(nearest(t.pal, c))).first;
                            std::uint8_t &d = band[std::size_t(y + yy) * t.w + std::size_t(x0 + x)];
                            if (alpha(it->second) > alpha(d)) d = it->second;
                        }
                }
            }
            y += 14;
        }
    };
    place(kSaveTexts[lang].notice, 0, 72);
    place(kSaveTexts[lang].space, 72, 42);
    g_save.bands[0] = {114, std::move(band)};
    g_save.dirty = true;
}

const char *text(int label) { return kLabels[table_index(dir_now())][label]; }

// ---- The screens ---------------------------------------------------------------
enum Mode { kMain, kRecomp, kDisplay, kGraphics, kSaves, kAskRestore, kAskErase, kGame, kVoice, kTouch,
            kKeyConfig, kTexPack };   // kKeyConfig: back to the game's GAME SETTINGS, on TOUCHSCREEN
Mode g_mode = kMain;
struct Pending { bool on = false; Mode mode = kMain; int cursor = 0; } g_pending;
NativeMenuServices g_services;
bool g_game_screen = false;              // one of OPTIONS' own screens is open: key_c00 as on the disc
bool g_size_rows = false;                // key_c00 rows 5-6 hold DISPLAY SIZE's SOTN SIZE and its value
int g_kick_left = 0, g_kick_right = 0, g_arrow_frame = 0;   // the arrows, as VOICE LANGUAGE moves them
std::atomic<bool> g_quit{false};
int g_sound_later = 0;                   // a sound for an action finished outside the game's code
std::uint32_t g_prev_pad = 0;

struct DialogResult { std::mutex lock; bool done = false; int action = 0; std::string path; } g_dialog;

int entries(Mode m) {
    switch (m) {
    case kRecomp: return 4;
    case kSaves: return 3;
    case kTexPack: return 2;
    case kGame: return 3;
    case kVoice: return current_release().five_languages ? 4 : 3;   // TEXT: the European disc
    case kTouch: return 2;
    case kDisplay: return 5;
    case kGraphics: return 5;
    case kAskRestore: case kAskErase: return 2;
    default: return 5;
    }
}
bool visible(Mode m, int i) { return i == kExit || (i >= 0 && i < entries(m)); }
bool disabled(Mode m, int i) {
#ifdef __ANDROID__
    if (m == kDisplay && i == 2) return true;                        // window mode: always the whole screen
#endif
    if (m == kSaves && (i == 0 || i == 1)) return !g_services.pick_folder;
    if (m == kSaves && i == 2) return !g_services.erase_saves;
    if (m == kTexPack && i == 1) return settings().texture_pack == 0;   // COMPATIBILITY: only with the HD pack
    return false;
}
bool has_values(Mode m) { return m == kDisplay || m == kGraphics || m == kGame || m == kVoice || m == kTouch || m == kTexPack; }
bool g_touch_entry = false;              // TOUCHSCREEN on GAME SETTINGS (install_native_menu)

// VOICE LANGUAGE (OPTIONS' entry 3) is our screen: DXC is the game's own choice
// (the save's byte +0x25: 1 English, 0 Japanese, as the game's screen sets it);
// ROB and SOTN are ours (settings voice_rob / voice_sotn), put in the save each of
// them loads (hle_system.cpp).
constexpr BootAddr kSaveVoiceByte = A(0x0037011C) + 0x25;
bool dxc_voice_english() { return !g_rt || g_rt->memory().load8(kSaveVoiceByte) != 0; }

// LANGUAGE > TEXT (settings language): the PSP system language the games see. The game
// reads it once, at its start, and keeps its texts and label textures loaded from then
// on, so a new choice restarts it (language_leaving, language_restart).
constexpr BootAddr kSaveData = A(0x37011C), kSaveShadow = A(0x390BEC);   // the save, and its copy from when OPTIONS opened
constexpr BootAddr kFadeLevel = A(0x48661C);          // 0 clear .. 255 black

// CHEATS, UNLOCK GAMES: ORIGINAL GAME on the title menu lists the extras whose byte
// (save +0x10: Rondo of Blood, Symphony of the Night, Peke) is not 0.
// The cheat puts its own value (kUnlockedByCheat) where a byte is 0, every vblank, since
// loading a save replaces them; the game's 1 is left alone. Switched off, its values go
// back to 0. The file on disk never has them (hle_system.cpp), nor does the file's record
// (+0x3E), so finding a game in a stage still unlocks it as on the disc.
void apply_unlock_games(psprecomp::Runtime &rt) {
    auto &m = rt.memory();
    const bool on = settings().unlock_games != 0;
    for (std::uint32_t i = 0; i < kSaveExtraCount; i++) {
        const std::uint32_t at = kSaveData + (kSaveExtras + i);
        const std::uint8_t v = m.load8(at);
        if (on && v == 0) m.store8(at, kUnlockedByCheat);
        else if (!on && v == kUnlockedByCheat) m.store8(at, 0);
    }
}
bool original_game_listed(psprecomp::Runtime &rt) {
    for (std::uint32_t i = 0; i < kSaveExtraCount; i++)
        if (rt.memory().load8(kSaveData + (kSaveExtras + i)) != 0) return true;
    return false;
}
bool g_original_game_was_listed = false;   // when the title menu was left (hook_title_dispatch)
// OPTIONS is being left: the title's cursor stays on OPTIONS when the cheat added or
// removed ORIGINAL GAME, the row above it.
void unlock_games_leaving(psprecomp::Runtime &rt, std::uint32_t title_task) {
    apply_unlock_games(rt);
    const bool now = original_game_listed(rt);
    if (now == g_original_game_was_listed) return;
    auto &m = rt.memory();
    m.store32(title_task + 0x38, std::uint32_t(std::max(0, int(m.load32(title_task + 0x38)) + (now ? 1 : -1))));
    g_original_game_was_listed = now;
}
int g_start_language = 1;                // settings' language when this program started
unsigned g_language_saves = 0;           // saves written until then (saves_written)
bool g_saves_replaced = false;           // SAVE FILE imported or erased the saves: the disk's count, not the game's
std::uint32_t g_language_task = 0;       // OPTIONS was left with another language chosen: the title task
// Each language by its own name, in its own letters (the font has no C with a cedilla).
const char *language_name(int language) {
    switch (language) { case 2: return "FRANCAIS"; case 3: return "ESPA\303\221OL"; case 4: return "DEUTSCH"; case 5: return "ITALIANO"; default: return "ENGLISH"; }
}

std::string size_text(int scale) {
    char b[48]; std::snprintf(b, sizeof b, "%dX  %d X %d", scale, 480 * scale, 272 * scale);
    return b;
}
bool display_full() { return g_rt && g_rt->memory().load8(kDsByte) != 0; }
int wallpaper_type(psprecomp::Runtime &rt);
void set_wallpaper_type(psprecomp::Runtime &rt, int v);
int size_label(int v) { return v == 1 ? L_4_3 : v == 2 ? L_3_2 : L_ORIGINAL; }

std::string title_text(Mode m) {
    switch (m) {
    case kRecomp: return text(L_EXTRA);
    case kGame: return text(L_GAME);
    case kVoice: return text(L_LANGUAGE);
    case kTouch: return text(L_TOUCHSCREEN);
    case kDisplay: return text(L_DISPLAY);
    case kGraphics: return text(L_GRAPHICS);
    case kSaves: return text(L_SAVES);
    case kTexPack: return text(L_TEX_PACK);
    case kAskRestore: return text(L_Q_RESTORE);
    case kAskErase: return text(L_Q_ERASE);
    default: return "";
    }
}
// Entry i: its name, and its value (empty for none).
std::pair<std::string, std::string> entry_text(Mode m, int i) {
    const Settings &s = settings();
    switch (m) {
    case kMain: {
        static const int names[] = {L_GAME_SETTINGS, L_DISPLAY, L_GRAPHICS, L_LANGUAGE, L_EXTRA};
        return {text(names[i]), ""};
    }
    case kRecomp: {
        static const int names[] = {L_GAME, L_TEX_PACK, L_SAVES, L_RESTORE};
        return {text(names[i]), ""};
    }
    case kTexPack:
        if (i == 0) return {text(L_HD_PACK), text(s.texture_pack ? L_ON : L_OFF)};
        return {text(L_COMPAT), text(s.texture_compat ? L_ON : L_OFF)};
    case kDisplay:
        switch (i) {
        case 0: return {text(L_DISPLAY_SIZE), text(display_full() ? L_FULL : L_NORMAL)};
        case 1: return {text(L_SOTN_SIZE), text(size_label(s.sotn_size))};
        case 2: { static const int v[] = {L_WINDOWED, L_BORDERLESS, L_FULLSCREEN}; return {text(L_WINDOW_MODE), text(v[std::clamp(s.window_mode, 0, 2)])}; }
        case 3: return {text(L_FRAME_RATE), text(s.framerate == 60 ? L_FPS60 : L_FPS30)};
        default: return {text(L_ASPECT), text(s.aspect == 0 ? L_ORIGINAL : L_STRETCH)};
        }
    case kGraphics:
        switch (i) {
        case 0: return {text(L_WALLPAPER), std::string(text(L_TYPE)) + " " + std::to_string(g_rt ? wallpaper_type(*g_rt) + 1 : 1)};
        case 1: return {text(L_RESOLUTION), s.gpu_res == 0 ? std::string(text(L_NATIVE)) : size_text(std::clamp(s.gpu_res, 1, 8))};
        case 2: return {text(L_SCALING), text(s.screen_filter == 0 ? L_SHARP : L_SMOOTH)};
        case 3: return {text(L_TEX2D), text(s.upscale_2d ? L_SHARP : L_ORIGINAL)};
        default: return {text(L_TEX3D), text(s.sharp_3d ? L_SHARP : L_ORIGINAL)};
        }
    case kGame:
        if (i == 0) return {text(L_INF_HEALTH), text(s.infinite_health ? L_ON : L_OFF)};
        if (i == 1) return {text(L_INF_HEARTS), text(s.infinite_hearts ? L_ON : L_OFF)};
        return {text(L_UNLOCK_GAMES), text(s.unlock_games ? L_ON : L_OFF)};
    case kVoice: {
        if (i == 3) return {text(L_TEXT), language_name(s.language)};
        static const int names[] = {L_DXC_VOICE, L_ROB_VOICE, L_SOTN_VOICE};
        const bool en = i == 0 ? dxc_voice_english() : (i == 1 ? s.voice_rob : s.voice_sotn) == 0;
        return {text(names[i]), text(en ? L_ENGLISH : L_JAPANESE)};
    }
    case kSaves: { static const int names[] = {L_IMPORT, L_EXPORT, L_ERASE}; return {text(names[i]), ""}; }
    case kTouch:
        if (i == 0) return {text(L_VIBRATION), text(s.touch_vibration ? L_ON : L_OFF)};
        return {text(L_SIZE), s.touch_size > 0 ? "+" + std::to_string(s.touch_size) : std::to_string(s.touch_size)};
    case kAskRestore: case kAskErase: return {text(i == 0 ? L_YES : L_NO), ""};
    default: return {"", ""};
    }
}

// A label in the menu font, spaced as the game spaces its own.
// A language's pairs, then the other languages' for pairs its own labels never set (the
// game's labels set the same pair alike in nearly every language), so that a pair
// none of its labels has (TOUCHSCREEN's OU, RE in English) is spaced as the game spaces it.
// Only for TOUCHSCREEN's labels (kEven first): the older screens' labels keep their spacing.
const std::vector<Kern> &kerns_all(int t) {
    static const auto merged = [] {
        constexpr int n = int(sizeof(kKerns) / sizeof(kKerns[0]));
        std::vector<std::vector<Kern>> m(n);
        // TOUCHSCREEN's C: the game's own UC (1) and CH (3) leave it near its U and far from its H.
        static const Kern kEven[] = {{U'U', U'C', 2}, {U'C', U'H', 2}};
        for (int i = 0; i < n; i++) {
            m[i].assign(std::begin(kEven), std::end(kEven));
            for (const Kern &k : kKerns[i])
                if (std::none_of(m[i].begin(), m[i].end(), [&](const Kern &h) { return h.a == k.a && h.b == k.b; })) m[i].push_back(k);
            for (int o = 0; o < n; o++)
                for (const Kern &k : kKerns[o])
                    if (std::none_of(m[i].begin(), m[i].end(), [&](const Kern &h) { return h.a == k.a && h.b == k.b; })) m[i].push_back(k);
        }
        return m;
    }();
    return merged[std::size_t(t) < merged.size() ? t : 0];
}
Bitmap menu_text(int t, const std::string &text, bool all_pairs = false) {
    return render_text(kGlyphTables[t], text, 6, 2, all_pairs ? &kerns_all(t) : &kKerns[t]);
}

// A signed number (TOUCHSCREEN's SIZE): its digits in the menu font, and a sign drawn
// to their size (the font's own '-' is a hyphen, small and low beside its digits; it
// has no '+'): strokes 2 pixels thick and 8 long, about the digits' middle, in their colour.
Bitmap number_text(int t, int v) {
    const Bitmap digits = menu_text(t, std::to_string(v < 0 ? -v : v));
    if (v == 0) return digits;
    int y0 = 14, y1 = -1;
    std::uint32_t ink = 0xFFFFFFFFu;
    unsigned best = 0;
    for (int y = 0; y < digits.h; y++)
        for (int x = 0; x < digits.w; x++) {
            const std::uint32_t c = digits.px[std::size_t(y) * digits.w + x];
            if ((c >> 24) < 0x80) continue;
            y0 = std::min(y0, y); y1 = std::max(y1, y);
            const unsigned light = (c & 0xFF) + ((c >> 8) & 0xFF) + ((c >> 16) & 0xFF) + (c >> 24);
            if (light > best) { best = light; ink = c; }
        }
    if (y1 < y0) return digits;
    Bitmap sign; sign.w = 8; sign.px.assign(std::size_t(sign.w) * sign.h, 0);
    const int cy = (y0 + y1) / 2;                       // the bar: rows cy, cy + 1
    for (int x = 0; x < 8; x++) for (int y = cy; y <= cy + 1 && y < sign.h; y++) sign.px[std::size_t(y) * sign.w + x] = ink;
    if (v > 0)
        for (int y = std::max(0, cy - 3); y <= std::min(sign.h - 1, cy + 4); y++)
            for (int x = 3; x <= 4; x++) sign.px[std::size_t(y) * sign.w + x] = ink;
    return join(sign, digits, 2);
}

// A label in the smaller letters of GAME SETTINGS' own entries (CONTROL METHOD's screen's
// font, as ANALOG + BUTTONS); a language whose small letters lack one of the word's: the
// menu font, drawn smaller (g_kc_label_small false).
bool g_kc_label_small = true;
Bitmap kc_label(const std::string &text) {
    const int lang = press_index(dir_now());
    const GlyphTable &table = kCtrlTables[lang];
    bool all = true;
    for (char32_t ch : utf8(text))
        if (ch != U' ' && std::none_of(table.glyphs.begin(), table.glyphs.end(), [ch](const Glyph &g) { return g.ch == ch; })) all = false;
    g_kc_label_small = all;
    if (all) return render_text(table, text, kCtrlSpacing[lang][1], kCtrlSpacing[lang][0]);
    return menu_text(table_index(dir_now()), text, true);
}

// Writes our screen's title and entries into key_c00 (or the original rows back on OPTIONS).
void build_labels() {
    const int t = table_index(dir_now());
    if (!g_key.load(dir_now())) return;
    g_key.restore_row(kMainLabelRow);
    if (g_game_screen) {                                            // the game's own screen (KEY CONFIG): the disc's rows
        for (int r : kScreenRows) g_key.restore_row(r);
        for (int r : kValueRows) g_key.restore_row(r);
        g_key.restore_row(kCtrlRow);
        g_key.set_row(kKcTitleRow, menu_text(t, text(L_GAME_SETTINGS)), 256, kBoxW);   // its title (hook_kc_title)
        if (g_touch_entry) g_key.set_row(kKcTouchRow, kc_label(text(L_TOUCHSCREEN)), 256);   // hook_kc_after_labels
        return;
    }
    g_key.restore_row(kKcTitleRow);
    const Bitmap none{1, 14, std::vector<std::uint32_t>(14, 0)};
    if (g_mode == kMain) {                                          // OPTIONS: the game's title, our five names
        g_key.restore_row(kScreenRows[0]);
        for (int i = 0; i < 5; i++) {
            g_key.set_row(kScreenRows[i + 1], menu_text(t, entry_text(kMain, i).first), 256);
            g_key.set_row(kValueRows[i], none, 256);
        }
        g_key.restore_row(kCtrlRow);
        return;
    }
    const bool touch = g_mode == kTouch;                              // its labels: kerns_all
    g_key.set_row(kScreenRows[0], menu_text(t, title_text(g_mode), touch), 256);
    for (int i = 0; i < 5; i++) {
        if (!visible(g_mode, i)) { g_key.set_row(kScreenRows[i + 1], none, 256); g_key.set_row(kValueRows[i], none, 256); continue; }
        const auto [name, value] = entry_text(g_mode, i);
        if (has_values(g_mode)) {                                   // name and value in boxes, as VOICE LANGUAGE
            g_key.set_row(kScreenRows[i + 1], menu_text(t, name, touch), 256, kBoxW);
            const bool number = touch && i == 1;                       // SIZE: -9..+9
            const int vt = g_mode == kVoice && i == 3 ? table_index(lang_dir(settings().language)) : t;   // TEXT: its own letters
            g_key.set_row(kValueRows[i], number ? number_text(t, settings().touch_size) : menu_text(vt, value, touch), 256, kBoxW);
        } else {
            g_key.set_row(kScreenRows[i + 1], menu_text(t, name), 256);
            g_key.set_row(kValueRows[i], none, 256);
        }
    }
}

void touch_preview(bool on) { if (g_touch_entry && g_services.apply_touch) g_services.apply_touch(on); }

void enter(Mode m, int cursor, psprecomp::Runtime &rt, AllegrexContext &c) {
    if ((m == kTouch) != (g_mode == kTouch)) touch_preview(m == kTouch);   // the controls shown while sized
    g_mode = m;
    rt.memory().store32(task(c) + 0x3C, std::uint32_t(cursor));
    g_prev_pad = last_pad_buttons();
    build_labels();
    std::fprintf(stderr, "[recomp-menu] screen %d\n", int(m));
}

std::pair<Mode, int> parent(Mode m) {
    switch (m) {
    case kRecomp: return {kMain, 4};
    case kDisplay: return {kMain, 1};
    case kGraphics: return {kMain, 2};
    case kSaves: return {kRecomp, 2};
    case kGame: return {kRecomp, 0};
    case kTexPack: return {kRecomp, 1};
    case kVoice: return {kMain, 3};
    case kTouch: return {kKeyConfig, kKcTouch};
    case kAskRestore: return {kRecomp, 3};
    case kAskErase: return {kSaves, 2};
    default: return {kMain, 4};
    }
}

// Plays one of the title's sounds, then continues at `next`.
void play(AllegrexContext &c, psprecomp::Runtime &rt, int id, std::uint32_t next) {
    kernel().call_guest(c, kPlaySound, {kSoundBank, kSoundName, std::uint32_t(id), 0},
                        [next](AllegrexContext &ctx, std::uint32_t) { ctx.pc = next; });
    c.gpr[8] = 0xFFFFFFFFu; c.gpr[9] = 0xFFFFFFFFu; c.gpr[10] = 0xFFFFFFFFu; c.gpr[11] = 0;
    rt.memory().store32(c.gpr[29], 1);
}

// Fade out, then open `m` (the game's own fade: state 0x25B, then kDispatch).
void go(psprecomp::Runtime &rt, AllegrexContext &c, Mode m, int cursor) {
    g_pending = {true, m, cursor};
    rt.memory().store32(task(c) + 0x30, 0x25B);
}

void apply(bool display) {
    if (display && g_services.apply_display) g_services.apply_display();
    if (!display && g_services.apply_video) g_services.apply_video();
    save_settings();
}

// Left/right (or confirm, +1) on a value entry. False: nothing to change.
bool change(Mode m, int i, int dir) {
    Settings &s = settings();
    const auto cycle = [dir](int v, int lo, int hi) { v += dir; return v < lo ? hi : v > hi ? lo : v; };
    if (m == kDisplay) {
        switch (i) {
        case 0:                                                     // the game's own byte, saved by the game
            if (g_rt) g_rt->memory().store8(kDsByte, display_full() ? 0 : 1);
            std::fprintf(stderr, "[recomp-menu] DISPLAY SIZE %s\n", display_full() ? "FULL" : "NORMAL");
            break;
        case 1: s.sotn_size = cycle(s.sotn_size, 0, 2); save_settings(); break;
        case 2: s.window_mode = cycle(s.window_mode, 0, 2); apply(true); break;
        case 3: s.framerate = s.framerate == 60 ? 30 : 60; save_settings(); break;
        case 4: s.aspect = s.aspect == 0 ? 1 : 0; apply(false); break;
        default: return false;
        }
    } else if (m == kGraphics) {
        switch (i) {
        case 0:
            if (g_rt) {
                const int v = wallpaper_type(*g_rt) + dir;
                set_wallpaper_type(*g_rt, v < 0 ? kBlackType : v > kBlackType ? 0 : v);
                std::fprintf(stderr, "[recomp-menu] wallpaper TYPE %d\n", wallpaper_type(*g_rt) + 1);
            }
            break;
        case 1: s.gpu_res = cycle(s.gpu_res, 0, 8); apply(false); break;
        case 2: s.screen_filter = s.screen_filter == 0 ? 1 : 0; apply(false); break;
        case 3: s.upscale_2d = s.upscale_2d ? 0 : 1; apply(false); break;
        case 4: s.sharp_3d = s.sharp_3d ? 0 : 1; apply(false); break;
        default: return false;
        }
    } else if (m == kGame) {
        switch (i) {
        case 0: s.infinite_health = s.infinite_health ? 0 : 1; save_settings(); break;
        case 1: s.infinite_hearts = s.infinite_hearts ? 0 : 1; save_settings(); break;
        case 2: s.unlock_games = s.unlock_games ? 0 : 1; save_settings(); break;
        default: return false;
        }
    } else if (m == kTexPack) {
        switch (i) {
        case 0: s.texture_pack = s.texture_pack ? 0 : 1; break;
        case 1: s.texture_compat = s.texture_compat ? 0 : 1; break;
        default: return false;
        }
        apply(false);                                               // the renderer reloads its textures at the next frame
        std::fprintf(stderr, "[recomp-menu] texture pack: HD pack %s, compatibility %s\n", s.texture_pack ? "on" : "off", s.texture_compat ? "on" : "off");
    } else if (m == kTouch) {
        switch (i) {
        case 0: s.touch_vibration = s.touch_vibration ? 0 : 1; break;
        case 1: {
            const int v = s.touch_size + dir;
            if (v < -kTouchSizeMax || v > kTouchSizeMax) return false;   // the ends: no wrap
            s.touch_size = v;
            break;
        }
        default: return false;
        }
        save_settings();
        touch_preview(true);
        std::fprintf(stderr, "[recomp-menu] touch controls: vibration %s, size %+d\n", s.touch_vibration ? "on" : "off", s.touch_size);
    } else if (m == kVoice) {
        switch (i) {
        case 0: if (g_rt) g_rt->memory().store8(kSaveVoiceByte, dxc_voice_english() ? 0 : 1); break;   // saved by the game
        case 1: s.voice_rob = s.voice_rob ? 0 : 1; save_settings(); break;
        case 2: s.voice_sotn = s.voice_sotn ? 0 : 1; save_settings(); break;
        case 3:                                                     // in the menus' order: en fr ge it sp
            {
                static const int order[] = {1, 2, 4, 5, 3};
                int k = 0;
                while (k < 4 && order[k] != s.language) k++;
                s.language = order[cycle(k, 0, 4)];
            }
            save_settings();
            std::fprintf(stderr, "[recomp-menu] text language %d (running: %d)\n", s.language, config().language);
            break;
        default: return false;
        }
    } else {
        return false;
    }
    (dir < 0 ? g_kick_left : g_kick_right) = dir < 0 ? -10 : 10;
    build_labels();
    return true;
}

// ---- A new text language: the game restarts -------------------------------------------
// OPTIONS is being left (state 0x25C: fade out, 0x294: autosave if the save changed,
// 0x194: the title menu). With another language chosen, the save is made to count as
// changed, so that the game saves everything it holds, by its own autosave.
void language_leaving(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!current_release().five_languages || settings().language == g_start_language) return;
    auto &m = rt.memory();
    g_language_saves = saves_written();
    // After an import or an erase, a save would put the old one back: restart without.
    if (g_saves_replaced) --g_language_saves;
    else m.store8(kSaveShadow, std::uint8_t(~m.load8(kSaveData)));
    g_language_task = task(c);
}
// Back on the title menu (still black), with the save written: time to restart. A save
// that was not written (no space, declined) keeps the game running: nothing is lost,
// and the language comes with the next start.
bool language_restart_due(psprecomp::Runtime &rt) {
    if (!g_language_task) return false;
    auto &m = rt.memory();
    const std::uint32_t state = m.load32(g_language_task + 0x30);
    if (state != 0x194 && state != 0x195) return false;
    if (saves_written() != g_language_saves) return true;
    std::fprintf(stderr, "[recomp-menu] the game was not saved: the new language comes with the next start\n");
    g_language_task = 0;
    return false;
}
// Starts BOOT.BIN again as the extras do on their way back: argument block "PSPDRAQ",
// code (any but 1, a cold start): no logos, the save loaded, the title menu.
void language_restart(psprecomp::Runtime &rt) {
    g_language_task = 0;
    auto &r = exit_request();
    r.pending = true;
    r.new_language = true;
    r.path = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN";
    r.args = {'P', 'S', 'P', 'D', 'R', 'A', 'Q', 0, 2, 0};
    std::fprintf(stderr, "[recomp-menu] restarting in language %d\n", settings().language);
    rt.stop("new language");
}

// ---- OPTIONS logic hooks ------------------------------------------------------------
// The light's target: EXIT (entry 5) has its own place; the others follow the bars.
void hook_glow_target(psprecomp::Runtime &rt, AllegrexContext &c) {
    auto &m = rt.memory();
    const std::uint32_t t = task(c);
    const int idx = int(m.load32(t + 0x3C));
    if (idx == kExit) {
        m.store32(t + 0x54, 0x43330000u); m.store32(t + 0x58, 0x434D0000u);
        m.store32(t + 0x5C, 0x43868000u); m.store32(t + 0x60, 0x434D0000u);
    } else if (has_values(g_mode)) {                   // as CONTROL METHOD: both in the cup at the plate's left end (x 61)
        const float y = float(idx * kEntryStep + 16);
        m.store32(t + 0x54, 0x42740000u); m.store32(t + 0x58, std::bit_cast<std::uint32_t>(y));
        m.store32(t + 0x5C, 0x42740000u); m.store32(t + 0x60, std::bit_cast<std::uint32_t>(y));
    } else {
        const float y = float(idx * kEntryStep + 16);
        m.store32(t + 0x54, 0x42C00000u); m.store32(t + 0x58, std::bit_cast<std::uint32_t>(y));
        m.store32(t + 0x5C, 0x43B08000u); m.store32(t + 0x60, std::bit_cast<std::uint32_t>(y));
    }
    c.pc = kGlowDone;
}

void hook_confirm_check(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (g_mode == kMain || c.gpr[2] == 0) { c.pc = original(kConfirmCheck); return; }
    const int i = int(rt.memory().load32(task(c) + 0x3C));
    if (i == kExit) {
        const auto [m, cur] = parent(g_mode);
        go(rt, c, m, cur);
        play(c, rt, kSoundConfirm, kLogicNext);
        return;
    }
    if (disabled(g_mode, i)) { play(c, rt, kSoundDenied, kLogicNext); return; }
    if (has_values(g_mode)) { play(c, rt, change(g_mode, i, +1) ? kSoundMove : kSoundDenied, kLogicNext); return; }
    switch (g_mode) {
    case kRecomp:
        if (i == 3) go(rt, c, kAskRestore, 1);
        else go(rt, c, i == 0 ? kGame : i == 1 ? kTexPack : kSaves, 0);
        break;
    case kSaves:
        if (i == 2) { go(rt, c, kAskErase, 1); break; }
        {
            std::lock_guard<std::mutex> guard(g_dialog.lock);
            g_dialog.done = false; g_dialog.path.clear(); g_dialog.action = i == 0 ? 1 : 2;
        }
        g_services.pick_folder(i == 0 ? 1 : 2);                     // the result comes in native_menu_poll
        break;
    case kAskRestore:
        if (i == 0) {
            restore_default_settings();
            if (g_services.apply_display) g_services.apply_display();
            if (g_services.apply_video) g_services.apply_video();
            std::fprintf(stderr, "[recomp-menu] settings restored to their defaults\n");
        }
        go(rt, c, kRecomp, 3);
        break;
    case kAskErase:
        if (i == 0) {
            const bool ok = g_services.erase_saves && g_services.erase_saves();
            g_saves_replaced |= ok;
            std::fprintf(stderr, "[recomp-menu] erase saves: %s\n", ok ? "done (kept in save-backups)" : "failed");
        }
        go(rt, c, kSaves, 2);
        break;
    default: break;
    }
    play(c, rt, (g_mode == kAskRestore || g_mode == kAskErase) && i == 1 ? kSoundBack : kSoundConfirm, kLogicNext);
}

void hook_confirmed(psprecomp::Runtime &rt, AllegrexContext &c) {     // OPTIONS: EXIT leaves
    if (rt.memory().load32(task(c) + 0x3C) == kExit) { rt.memory().store32(task(c) + 0x30, 0x25C); unlock_games_leaving(rt, task(c)); language_leaving(rt, c); }
    c.pc = kLogicNext;
}

void hook_cancel_check(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (g_mode == kMain && c.gpr[2] != 0) { unlock_games_leaving(rt, task(c)); language_leaving(rt, c); }
    if (g_mode == kMain || c.gpr[2] == 0) { c.pc = original(kCancelCheck); return; }
    const auto [m, cur] = parent(g_mode);
    go(rt, c, m, cur);
    play(c, rt, kSoundBack, kLogicNext);
}

// Every frame of the menu with no confirm or back: left/right on value entries, and
// sounds for actions finished outside the game's code (the folder dialog).
void hook_updown_check(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t pad = last_pad_buttons(), pressed = pad & ~g_prev_pad;
    g_prev_pad = pad;
    if (g_mode != kMain && g_sound_later) {
        const int s = g_sound_later; g_sound_later = 0;
        build_labels();
        play(c, rt, s, kLogicNext);
        return;
    }
    const int dir = (pressed & 0x20u) ? 1 : (pressed & 0x80u) ? -1 : 0;     // PSP_CTRL_RIGHT / LEFT
    if (has_values(g_mode) && dir) {
        const int i = int(rt.memory().load32(task(c) + 0x3C));
        if (i != kExit) {
            if (disabled(g_mode, i)) play(c, rt, kSoundDenied, kLogicNext);
            else play(c, rt, change(g_mode, i, dir) ? kSoundMove : kSoundDenied, kLogicNext);
            return;
        }
    }
    c.pc = original(kUpDownCheck);
}

void hook_cursor_move(psprecomp::Runtime &rt, AllegrexContext &c) {
    const int step = int(c.gpr[16]) < 0 ? -1 : 1;
    int idx = int(rt.memory().load32(task(c) + 0x3C));
    for (int k = 0; k < 6; k++) {
        idx += step;
        if (idx < 0) idx = kExit; else if (idx > kExit) idx = 0;
        if (visible(g_mode, idx)) break;
    }
    rt.memory().store32(task(c) + 0x3C, std::uint32_t(idx));
    c.pc = kLogicNext;
}

void hook_dispatch(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t t = task(c);
    if (g_pending.on && g_pending.mode == kKeyConfig) {             // TOUCHSCREEN's EXIT: GAME SETTINGS again
        g_pending.on = false;
        touch_preview(false);
        g_mode = kMain;
        g_game_screen = true;
        build_labels();
        g_key.sync(rt);
        rt.memory().store32(t + 0x3C, std::uint32_t(g_pending.cursor));
        rt.memory().store32(t + 0x30, 0x29E);                      // its light from TOUCHSCREEN (hook_kc_enter)
    } else if (g_pending.on) {
        g_pending.on = false;
        enter(g_pending.mode, g_pending.cursor, rt, c);
        rt.memory().store32(t + 0x30, 0x259);                       // fade back in
    } else {
        const std::uint32_t entry = rt.memory().load32(t + 0x3C);
        if (entry == 0) { g_game_screen = true; build_labels(); g_key.sync(rt); }   // its labels back
        switch (entry) {                                            // OPTIONS
        case 0: rt.memory().store32(t + 0x30, 0x29E); break;       // GAME SETTINGS: the game's KEY CONFIG
        case 1: enter(kDisplay, 0, rt, c); rt.memory().store32(t + 0x30, 0x259); break;
        case 2: enter(kGraphics, 0, rt, c); rt.memory().store32(t + 0x30, 0x259); break;
        case 3: enter(kVoice, 0, rt, c); rt.memory().store32(t + 0x30, 0x259); break;
        case 4: enter(kRecomp, 0, rt, c); rt.memory().store32(t + 0x30, 0x259); break;   // EXTRA: CHEATS first
        default: break;
        }
    }
    c.pc = kLogicNext;
}

// ---- Title menu logic ---------------------------------------------------------------
void hook_title_wrap(psprecomp::Runtime &rt, AllegrexContext &c) {
    const int last = int(c.gpr[17]) + 1;                            // END GAME after OPTIONS
    int v = int(c.gpr[3]) + int(c.gpr[16]);
    if (v < 0) v = last; else if (v > last) v = 0;
    rt.memory().store32(task(c) + 0x38, std::uint32_t(v));
    c.pc = kLogicNext;
}

void hook_title_dispatch(psprecomp::Runtime &rt, AllegrexContext &c) {
    g_original_game_was_listed = original_game_listed(rt);
    if (int(rt.memory().load32(task(c) + 0x38)) == int(c.gpr[16]) + 2) {
        std::fprintf(stderr, "[recomp-menu] END GAME\n");
        g_quit = true;
        c.pc = kLogicNext;
        return;
    }
    c.pc = original(kTitleDispatch);
}

// ---- Drawing hooks -----------------------------------------------------------------
struct Sprite { int x, y, w, h, u, v, uw, vh; std::uint32_t colour; bool arrows = false; std::uint32_t bind = 0; };   // bind: a texture by name   // arrows: x, w = left, right; h frame
void draw_sprites(psprecomp::Runtime &rt, AllegrexContext &c, std::shared_ptr<std::vector<Sprite>> list, std::size_t i, std::uint32_t done) {
    if (i == list->size()) { c.pc = done; return; }
    const Sprite s = (*list)[i];
    if (s.bind) {
        kernel().call_guest(c, kBindTexture, {s.bind, 0, 0, 0},
                            [&rt, list, i, done](AllegrexContext &ctx, std::uint32_t) { draw_sprites(rt, ctx, list, i + 1, done); });
        return;
    }
    if (s.arrows) {
        kernel().call_guest(c, kDrawArrows, {std::uint32_t(s.x), std::uint32_t(s.w), std::uint32_t(s.y), std::uint32_t(s.h)},
                            [&rt, list, i, done](AllegrexContext &ctx, std::uint32_t) { draw_sprites(rt, ctx, list, i + 1, done); });
        c.gpr[8] = s.colour;
        return;
    }
    kernel().call_guest(c, kDrawSprite, {std::uint32_t(s.x), std::uint32_t(s.y), std::uint32_t(s.w), std::uint32_t(s.h)},
                        [&rt, list, i, done](AllegrexContext &ctx, std::uint32_t) { draw_sprites(rt, ctx, list, i + 1, done); });
    c.gpr[8] = std::uint32_t(s.u); c.gpr[9] = std::uint32_t(s.v); c.gpr[10] = std::uint32_t(s.uw); c.gpr[11] = std::uint32_t(s.vh);
    rt.memory().store32(c.gpr[29] + 0, s.colour);
    rt.memory().store32(c.gpr[29] + 4, 0);
    rt.memory().store32(c.gpr[29] + 8, 0xFFFF);
}

// A label from a row of key_c00, centred at x 240 and shrunk to fit `max_w`.
Sprite label_sprite(int row, int y, int max_w, std::uint32_t colour) {
    const int w = g_key.widths.count(row) ? g_key.widths[row] : 0;
    int dw = w, dh = 14;
    if (w > max_w) { dw = max_w; dh = std::max(8, (14 * max_w + w / 2) / w); }
    return {240 - dw / 2, y + (14 - dh) / 2, dw, dh, 0, row * 14, w, 14, colour};
}

// A label in a box of kBoxW at x (1:1 as the game's; narrowed, then shrunk, past max_w).
Sprite box_sprite(int row, int x, int y, int max_w, std::uint32_t colour) {
    const int w = std::max(g_key.widths.count(row) ? g_key.widths[row] : 0, kBoxW);
    if (w <= kBoxW && max_w >= kBoxW) return {x, y, kBoxW, 14, 0, row * 14, kBoxW, 14, colour};
    const int text_w = g_key.widths.count(row) ? g_key.widths[row] : 0;
    if (text_w <= max_w) {                                        // fits: the box's middle, 1:1
        const int u = (w - kBoxW) / 2 + (kBoxW - max_w) / 2;
        return {x + (kBoxW - max_w) / 2, y, max_w, 14, std::max(0, u), row * 14, max_w, 14, colour};
    }
    int dw = max_w, dh = 14;                                      // narrower up to 4/5, then smaller
    if (text_w * 4 > max_w * 5) dh = std::max(9, (14 * max_w * 5 + text_w * 2) / (text_w * 4));
    const int u = w > kBoxW ? 0 : (kBoxW - text_w) / 2;
    return {x + (kBoxW - dw) / 2, y + (14 - dh) / 2, dw, dh, u, row * 14, text_w, 14, colour};
}

// A bar call of passes 1-3: skipped for entries this screen does not have, and the
// VOICE LANGUAGE plate instead on screens with values. Its delay slot sets a1 (passes
// 1-2) or a3 (pass 3).
bool draw_preview(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t again);
template <int Pass, int Bar> void hook_bar_call(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t at = kBarCalls[Pass][Bar];
    if (Pass == 0 && Bar == 0 && draw_preview(rt, c, at)) return;  // the preview first, then this call again
    if (!visible(g_mode, Bar)) { c.pc = at + 8; return; }
    if (!has_values(g_mode)) { c.pc = original(at); return; }
    const std::uint32_t a1 = Pass < 2 ? c.fpr_bits(0) : c.gpr[5];
    const std::uint32_t a3 = Pass == 2 ? (c.gpr[3] | c.gpr[2]) : c.gpr[7];
    kernel().call_guest(c, kDrawPlate, {c.gpr[4] - std::uint32_t(kPlateDx), a1, c.gpr[6], a3},
                        [at](AllegrexContext &ctx, std::uint32_t) { ctx.pc = at + 8; });
}
std::uint32_t bar_or_plate() { return has_values(g_mode) ? kDrawPlate : kDrawBar; }
int bar_x() { return has_values(g_mode) ? 0xF0 - kPlateDx : 0xF0; }

// Entry 4's bar in the shadow passes: as the game draws the others, seen from the light.
// A bar at y (its centre at x 240), seen from the light at task+light: shifted away
// from it and faded with the distance, as the game draws its own; then on at `hook`.
void shadow_at(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t hook, std::uint32_t light, int y4,
               std::uint32_t draw, int bar_x0) {
    auto &m = rt.memory();
    const std::uint32_t t = task(c);
    const int lx = int(std::trunc(f(m.load32(t + light)))), ly = int(std::trunc(f(m.load32(t + light + 4))));
    const float dx = float(0xF0 - (lx + 16)), dy = float(y4 - (ly + 16));
    const float dist = std::sqrt(dx * dx + dy * dy);
    const float scale = 1.0f + 0.005f * float(int(std::trunc(dist)));
    float a = 255.0f - 1.5f * dist;
    a = a < 0 ? 0 : (a > 255 ? 255 : a);
    const float k = 0.2f + 0.05f * f(m.load32(t + 0x98));
    const std::uint32_t x = std::uint32_t(int(std::trunc(float(bar_x0) + dx * k)));
    const std::uint32_t y = std::uint32_t(int(std::trunc(float(y4) + dy * k)));
    const std::uint32_t back = original(hook);
    kernel().call_guest(c, draw, {x, y, std::uint32_t(int(std::trunc(a))) << 24, 0},
                        [back](AllegrexContext &ctx, std::uint32_t) { ctx.pc = back; });
    c.fpr[12] = scale;
}
void shadow_bar(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t hook, std::uint32_t light) {
    if (!visible(g_mode, 4)) { c.pc = original(hook); return; }
    shadow_at(rt, c, hook, light, kEntryY0 + 4 * kEntryStep, bar_or_plate(), bar_x());
}
void hook_shadow1(psprecomp::Runtime &rt, AllegrexContext &c) { shadow_bar(rt, c, kAfterShadow1, 0x64); }
void hook_shadow2(psprecomp::Runtime &rt, AllegrexContext &c) { shadow_bar(rt, c, kAfterShadow2, 0x6C); }

// Entry 4's bar: its flames are lit by the cursor's distance (255, 0x5C, 0x40).
void hook_bar(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!visible(g_mode, 4)) { c.pc = original(kAfterBar); return; }
    auto &m = rt.memory();
    const std::uint32_t t = task(c);
    const int d = std::abs(4 - int(m.load32(t + 0x3C)));
    const int lit = d == 0 ? 0xFF : d == 1 ? 0x5C : d == 2 ? 0x40 : 0;
    const std::uint32_t flame = (std::uint32_t(int(std::trunc(float(lit) * f(m.load32(t + 0x98))))) << 24) | 0x00FFFFFFu;
    const std::uint32_t back = original(kAfterBar);
    kernel().call_guest(c, bar_or_plate(), {std::uint32_t(bar_x()), std::uint32_t(kEntryY0 + 4 * kEntryStep), 0xFFFFFFFFu, flame},
                        [back](AllegrexContext &ctx, std::uint32_t) { ctx.pc = back; });
    c.fpr[12] = 1.0f;
}

// OPTIONS: RECOMP SETTINGS after VOICE LANGUAGE.
// (OPTIONS' own labels are no longer drawn: hook_labels draws them all, so this point
// in the game's label code is not reached; kept as a plain pass-through.)
void hook_label(psprecomp::Runtime &, AllegrexContext &c) { c.pc = original(kAfterLabel); }

// Every label (title, entries, EXIT), instead of OPTIONS' own: on OPTIONS the game's
// title and our five names (longer than the game's boxes allow), on our screens ours.
void hook_labels(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (g_mode == kMain && g_game_screen) { g_game_screen = false; g_size_rows = false; build_labels(); }   // back from KEY CONFIG
    if (g_key.load(dir_now()) && g_key.rows.empty()) build_labels();
    auto list = std::make_shared<std::vector<Sprite>>();
    if (g_key.sync(rt)) {
        if (g_mode == kMain) list->push_back({0xA1, 0x16, kBoxW, 14, 0, kScreenRows[0] * 14, kBoxW, 14, 0xFFFFFFFFu});   // OPTIONS, as the game
        else list->push_back(label_sprite(kScreenRows[0], 0x16, 166, 0xFFFFFFFFu));
        for (int i = 0; i < 5; i++) {
            if (!visible(g_mode, i)) continue;
            const int y = kEntryY0 + i * kEntryStep + 2;
            const std::uint32_t colour = disabled(g_mode, i) ? 0x70FFFFFFu : 0xFFFFFFFFu;
            if (has_values(g_mode)) {
                list->push_back(box_sprite(kScreenRows[i + 1], kNameX, y, kBoxW, colour));
                list->push_back(box_sprite(kValueRows[i], kValueX, y, kValueMaxW, colour));
            } else {
                list->push_back(label_sprite(kScreenRows[i + 1], y, 210, colour));
            }
        }
    }
    list->push_back({0xD4, 0xED, 0x38, 0xE, 0x33, 0x38, 0x38, 0xE, 0xFFFFFFFFu});   // EXIT, as the game
    // The arrows round the chosen value (they bind their own texture: last).
    g_arrow_frame = (g_arrow_frame + 1) % 32;
    g_kick_left = int(float(g_kick_left) * 0.625f); g_kick_right = int(float(g_kick_right) * 0.625f);
    const int cur = int(rt.memory().load32(task(c) + 0x3C));
    if (has_values(g_mode) && cur >= 0 && cur < 5 && !disabled(g_mode, cur)) {
        Sprite a{g_kick_left + 0xFE, kEntryY0 + cur * kEntryStep - 1, g_kick_right + 0x1A6, g_arrow_frame / 4, 0, 0, 0, 0, 0xFFFFFFFFu};
        a.arrows = true;
        list->push_back(a);
    }
    draw_sprites(rt, c, list, 0, kAfterLabels);
}

// END GAME and a texture pack: a pack's image of press00 was made from the disc's, where
// row 5 (END GAME's) is empty. With TEXTURE PACK > COMPATIBILITY on, the renderer draws
// press00 as the game has it (kept_texture.hpp), END GAME included; the pack's other
// images stay. Sent when the texture's copies or the language change. Planned: our own
// HD press00 (DECISIONS 2027-01-01).
void send_title_texture(const std::string &dir) {
    static std::string sent_dir;
    static std::vector<std::uint32_t> sent_addrs;
    if (!g_services.kept_texture || !g_press.tex.w || (dir == sent_dir && g_press.addrs == sent_addrs)) return;
    const Texture &t = g_press.tex;
    if (g_press.probe + 256 > t.raw.size()) return;
    sent_dir = dir;
    sent_addrs = g_press.addrs;
    core::gpu::KeptTexture kept;
    kept.addresses = g_press.addrs;
    kept.width = std::uint32_t(t.w);
    kept.height = std::uint32_t(t.h);
    kept.probe_offset = std::uint32_t(g_press.probe);                  // in rows our labels never reach (TexTarget::load)
    kept.probe.assign(t.raw.begin() + std::ptrdiff_t(g_press.probe), t.raw.begin() + std::ptrdiff_t(g_press.probe + 256));
    g_services.kept_texture(std::move(kept));
    std::fprintf(stderr, "[recomp-menu] title menu texture kept from texture packs while COMPATIBILITY is on (%s)\n", dir.c_str());
}

// Title menu: START GAME, ORIGINAL GAME, SOUND TEST (when unlocked), OPTIONS and END GAME.
void hook_title_items(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (language_restart_due(rt)) rt.memory().store32(kFadeLevel, 255);   // black until the restart (native_menu_poll)
    const std::string dir = dir_now();
    if (g_press.load(dir) && g_press.rows.empty())
        g_press.set_row(kEndGameRow, render_text(kPressTables[press_index(dir)], kLabels[table_index(dir)][L_END_GAME], 8), 256);
    const bool have_end = g_press.sync(rt);
    if (have_end) send_title_texture(dir);
    const int unlocked = int(c.gpr[16]);
    const bool second = c.gpr[2] != 0;                               // the second unlock test
    std::vector<int> rows = {1};
    if (unlocked == 2 || (unlocked == 1 && !second)) rows.push_back(2);   // ORIGINAL GAME
    if (unlocked == 2 || (unlocked == 1 && second)) rows.push_back(3);    // SOUND TEST
    rows.push_back(4);                                                    // OPTIONS
    rows.push_back(kEndGameRow);
    static const int sel3[] = {0xC3, 0xCF, 0xD9}, uns3[] = {0xC3, 0xD0, 0xDB};
    static const int sel4[] = {0xBE, 0xCA, 0xD5, 0xDF}, uns4[] = {0xBE, 0xCB, 0xD6, 0xE1};
    static const int sel5[] = {0xB8, 0xC4, 0xCF, 0xD9, 0xE3}, uns5[] = {0xB8, 0xC5, 0xD0, 0xDB, 0xE5};
    const int n = int(rows.size());
    const int *sel = n == 3 ? sel3 : n == 4 ? sel4 : sel5;
    const int *uns = n == 3 ? uns3 : n == 4 ? uns4 : uns5;
    const int cursor = int(rt.memory().load32(task(c) + 0x38));
    auto list = std::make_shared<std::vector<Sprite>>();
    for (int k = 0; k < n; k++) {
        if (rows[k] == kEndGameRow && !have_end) continue;
        const int v = rows[k] * 14;
        if (k == cursor) list->push_back({0x70, sel[k], 0x100, 0xE, 0, v, 0x100, 0xE, 0xFFFFFFFFu});
        else list->push_back({0x82, uns[k], 0xDC, 0xC, 0, v, 0x100, 0xE, 0x78FFFFFFu});
    }
    draw_sprites(rt, c, list, 0, kTitleItemsDone);
}

// ---- CONTROL METHOD: ANALOG + BUTTONS ------------------------------------------------
// The game keeps DIRECTIONAL BUTTONS (0) then, and the host adds the stick to the
// directional buttons (settings control_both; hle_av.cpp).
// ---- WALLPAPER: the type in settings.ini, TYPE 7 ----------------------------------
int wallpaper_type(psprecomp::Runtime &rt) {          // 0-5 the game's, 6 black
    int s = settings().wallpaper;
    if (s < 1 || s > 7) {                              // first time: the save's becomes ours
        s = std::clamp(int(rt.memory().load8(kWpByte)), 0, 5) + 1;
        settings().wallpaper = s;
        save_settings();
    }
    return s - 1;
}
void set_wallpaper_type(psprecomp::Runtime &rt, int v) {
    v = std::clamp(v, 0, kBlackType);
    if (v < kBlackType) rt.memory().store8(kWpByte, std::uint8_t(v));   // the save: the game's types only
    if (settings().wallpaper != v + 1) { settings().wallpaper = v + 1; save_settings(); }
}
void hook_wp_get(psprecomp::Runtime &rt, AllegrexContext &c) { c.gpr[2] = std::uint32_t(wallpaper_type(rt)); c.pc = c.gpr[31]; }
void hook_wp_set(psprecomp::Runtime &rt, AllegrexContext &c) { set_wallpaper_type(rt, int(c.gpr[4] & 0xFF)); c.pc = c.gpr[31]; }
void hook_wp_step(psprecomp::Runtime &rt, AllegrexContext &c) {
    int v = wallpaper_type(rt) + int(c.gpr[20]);                       // $s4: -1 / +1
    v = v < 0 ? kBlackType : v > kBlackType ? 0 : v;
    set_wallpaper_type(rt, v);
    std::fprintf(stderr, "[recomp-menu] wallpaper TYPE %d\n", v + 1);
    c.pc = kLogicNext;
}
// The previews: TYPE 7 draws the first wallpaper's sprite in black.
bool g_black_preview = false;
void preview(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t hook) {
    if (wallpaper_type(rt) == kBlackType) {
        c.gpr[2] = 0;                                  // "wp01": a texture that is there
        g_black_preview = true;
        c.pc = hook + 8;                               // past the call (its delay slot is a nop)
        return;
    }
    c.pc = original(hook);
}
void preview_draw(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t hook) {
    if (g_black_preview) { rt.memory().store32(c.gpr[29], 0xFF000000u); g_black_preview = false; }   // [sp]: colour
    c.pc = original(hook);
}
void hook_wp_preview(psprecomp::Runtime &rt, AllegrexContext &c) { preview(rt, c, kWpPreview); }
void hook_wp_backdrop(psprecomp::Runtime &rt, AllegrexContext &c) { preview(rt, c, kWpBackdrop); }
void hook_wp_backdrop_draw(psprecomp::Runtime &rt, AllegrexContext &c) { preview_draw(rt, c, kWpBackdropDraw); }
void hook_wp_preview_draw(psprecomp::Runtime &rt, AllegrexContext &c) { preview_draw(rt, c, kWpPreviewDraw); }
void hook_ds_preview_draw(psprecomp::Runtime &rt, AllegrexContext &c) { preview_draw(rt, c, kDsPreviewDraw); }

// ---- DISPLAY SIZE: SOTN SIZE -------------------------------------------------------
int g_size_kick_left = 0, g_size_kick_right = 0, g_size_arrow_frame = 0;
int ds_row(psprecomp::Runtime &rt, AllegrexContext &c) { return int(rt.memory().load32(task(c) + 0x40)); }
bool ds_shown(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t state = rt.memory().load32(task(c) + 0x30);
    return state >= kDsStateFirst && state <= kDsStateLast;
}
void size_rows(psprecomp::Runtime &rt) {
    const int t = table_index(dir_now());
    if (!g_key.load(dir_now())) return;
    g_key.set_row(kSizeLabelRow, menu_text(t, text(L_SOTN_SIZE)), 256, kBoxW);
    g_key.set_row(kSizeValueRow, menu_text(t, text(size_label(settings().sotn_size))), 256);
    g_key.sync(rt);
    g_size_rows = true;
}
void step_size(psprecomp::Runtime &rt, int dir) {
    int v = settings().sotn_size + dir;
    v = v < 0 ? 2 : v > 2 ? 0 : v;
    settings().sotn_size = v;
    save_settings();
    if (dir < 0) g_size_kick_left = -10; else g_size_kick_right = 10;
    size_rows(rt);
    std::fprintf(stderr, "[recomp-menu] SOTN SIZE %s\n", v == 1 ? "4:3" : v == 2 ? "3:2" : "original");
}
void hook_ds_glow(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (ds_row(rt, c) != kSizeRow) { c.pc = original(kDsGlow); return; }
    const std::uint32_t t = task(c);
    const float x = 81.0f, y = float(60 + kSizeY - kPlateY);    // as DISPLAY SIZE's, moved down with the plate
    for (std::uint32_t o : {0x54u, 0x5Cu}) {
        rt.memory().store32(t + o, std::bit_cast<std::uint32_t>(x));
        rt.memory().store32(t + o + 4, std::bit_cast<std::uint32_t>(y));
    }
    c.pc = kDsGlowDone;
}
void hook_ds_confirm(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (ds_row(rt, c) != kSizeRow) { c.pc = original(kDsConfirm); return; }
    step_size(rt, +1);
    play(c, rt, kSoundMove, kLogicNext);
}
void hook_ds_left_right(psprecomp::Runtime &rt, AllegrexContext &c) {
    const int dir = int(c.gpr[20]);                    // $s4
    if (dir == 0 || ds_row(rt, c) != kSizeRow) { c.pc = original(kDsLeftRight); return; }
    step_size(rt, dir < 0 ? -1 : 1);
    play(c, rt, kSoundMove, kLogicNext);
}
void hook_ds_up_down(psprecomp::Runtime &rt, AllegrexContext &c) {
    static const int order[3] = {0, kSizeRow, 1};      // DISPLAY SIZE, SOTN SIZE, EXIT
    const int row = ds_row(rt, c);
    int i = row == 0 ? 0 : row == kSizeRow ? 1 : 2;
    i = (i + (int(c.gpr[16]) < 0 ? 2 : 1)) % 3;        // $s0: -1 up, +1 down
    rt.memory().store32(task(c) + 0x40, std::uint32_t(order[i]));
    c.pc = kLogicNext;
}
// The plate: the shadow passes as the game draws DISPLAY SIZE's (seen from the
// light at +0x64 / +0x6C), then the plate with its flames lit by the cursor's distance.
void size_plate(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t hook, int pass) {
    if (!ds_shown(rt, c)) { c.pc = original(hook); return; }
    auto &m = rt.memory();
    const std::uint32_t t = task(c);
    if (pass == 0 && (m.load32(t + 0x30) == kDsStateFirst || !g_size_rows)) size_rows(rt);
    std::uint32_t x = kPlateX, y = kSizeY, colour = 0xFFFFFFFFu, flame = 0;
    float scale = 1.0f;
    if (pass < 2) {
        const std::uint32_t light = pass == 0 ? 0x64 : 0x6C;
        const int lx = int(std::trunc(f(m.load32(t + light)))), ly = int(std::trunc(f(m.load32(t + light + 4))));
        const float dx = float(kPlateX - (lx + 16)), dy = float(kSizeY - (ly + 16));
        const float dist = std::sqrt(dx * dx + dy * dy);
        scale = 1.0f + 0.005f * float(int(std::trunc(dist)));
        float a = 255.0f - 1.5f * dist;
        a = a < 0 ? 0 : (a > 255 ? 255 : a);
        const float k = 0.2f + 0.05f * f(m.load32(t + 0x98));
        x = std::uint32_t(int(std::trunc(float(kPlateX) + dx * k)));
        y = std::uint32_t(int(std::trunc(float(kSizeY) + dy * k)));
        colour = std::uint32_t(int(std::trunc(a))) << 24;
    } else {
        const int row = int(m.load32(t + 0x40));
        const int d = row == kSizeRow ? 0 : 1;          // DISPLAY SIZE and EXIT are both one row away
        const int lit = d == 0 ? 0xFF : 0x5C;
        flame = (std::uint32_t(int(std::trunc(float(lit) * f(m.load32(t + 0x98))))) << 24) | 0x00FFFFFFu;
    }
    const std::uint32_t back = original(hook);
    kernel().call_guest(c, kDsPlate, {x, y, colour, flame}, [back](AllegrexContext &ctx, std::uint32_t) { ctx.pc = back; });
    c.fpr[12] = scale;
}
void hook_ds_pass1(psprecomp::Runtime &rt, AllegrexContext &c) { size_plate(rt, c, kDsPass1, 0); }
void hook_ds_pass2(psprecomp::Runtime &rt, AllegrexContext &c) { size_plate(rt, c, kDsPass2, 1); }
void hook_ds_pass3(psprecomp::Runtime &rt, AllegrexContext &c) { size_plate(rt, c, kDsPass3, 2); }
// Its label and value (key_c00, bound for them), and arrows when it is chosen.
void hook_ds_labels(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!ds_shown(rt, c) || !g_size_rows || !g_key.sync(rt)) { c.pc = original(kDsLabels); return; }
    const std::uint32_t colour = 0xFFFFFFFFu;
    auto list = std::make_shared<std::vector<Sprite>>();
    Sprite bind{}; bind.bind = kKeyTexName;
    list->push_back(bind);
    list->push_back(box_sprite(kSizeLabelRow, kSizeLabelX, kSizeY + 2, kBoxW, colour));
    const int w = g_key.widths.count(kSizeValueRow) ? g_key.widths[kSizeValueRow] : 0;
    const int dw = std::min(w, kSizeValueW);
    list->push_back({kSizeValueCentre - dw / 2, kSizeY + 2, dw, 14, 0, kSizeValueRow * 14, w, 14, colour});
    g_size_arrow_frame = (g_size_arrow_frame + 1) % 32;
    g_size_kick_left = int(float(g_size_kick_left) * 0.625f); g_size_kick_right = int(float(g_size_kick_right) * 0.625f);
    if (int(rt.memory().load32(task(c) + 0x40)) == kSizeRow) {
        Sprite a{g_size_kick_left + kSizeArrowL, kSizeY - 1, g_size_kick_right + kSizeArrowR, g_size_arrow_frame / 4, 0, 0, 0, 0, 0xFFFFFFFFu};
        a.arrows = true;
        list->push_back(a);
    }
    draw_sprites(rt, c, list, 0, original(kDsLabels));
}

// ---- GAME SETTINGS' title on the game's KEY CONFIG screen ---------------------------
// In place of the call (its arguments set, key_c00 bound): our title in the box the
// KEY CONFIG variant uses (158 wide at x 0xA1), then on past the call.
void kc_title(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t at) {
    if (!g_game_screen || !g_key.widths.count(kKcTitleRow) || !g_key.sync(rt)) { c.pc = original(at); return; }
    auto list = std::make_shared<std::vector<Sprite>>();
    list->push_back(box_sprite(kKcTitleRow, 0xA1, 0x16, kBoxW, 0xFFFFFFFFu));
    draw_sprites(rt, c, list, 0, at + 8);
}
void hook_kc_title_button(psprecomp::Runtime &rt, AllegrexContext &c) { kc_title(rt, c, kKcTitleButton); }
void hook_kc_title_key(psprecomp::Runtime &rt, AllegrexContext &c) { kc_title(rt, c, kKcTitleKey); }

// ---- TOUCHSCREEN on GAME SETTINGS ----------------------------------------------------
// Its cursor value is 3, after EXIT's 2, so the game's own code keeps EXIT as it is;
// on screen it sits between CONTROL METHOD and EXIT, and up/down go in that order.
int kc_cursor(psprecomp::Runtime &rt, AllegrexContext &c) { return int(rt.memory().load32(task(c) + 0x3C)); }
int kc_pos(int cursor) { return cursor == kKcTouch ? 2 : cursor == kKcExitCursor ? 3 : cursor; }   // top to bottom
// The light at TOUCHSCREEN's bar: from x 96 to 353 at its middle, as the game puts it on its bars.
void kc_light(psprecomp::Runtime &rt, AllegrexContext &c, bool start) {
    auto &m = rt.memory();
    const std::uint32_t t = task(c);
    const std::uint32_t y = std::bit_cast<std::uint32_t>(float(2 * kEntryStep + 16));
    const std::uint32_t at[2] = {0x54u, 0x64u};       // the light's target (+0x54); at the start also where it is (+0x64)
    for (int k = 0; k < (start ? 2 : 1); k++) {
        const std::uint32_t o = at[k];
        m.store32(t + o, 0x42C00000u); m.store32(t + o + 4, y);          // 96
        m.store32(t + o + 8, 0x43B08000u); m.store32(t + o + 12, y);     // 353
    }
}
void hook_kc_enter(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry || kc_cursor(rt, c) != kKcTouch) { c.pc = original(kKcEnter); return; }
    kc_light(rt, c, true);                             // where it starts and where it goes
    rt.memory().store32(task(c) + 0x30, 0x29F);
    c.pc = kLogicNext;
}
void hook_kc_glow(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry || kc_cursor(rt, c) != kKcTouch) { c.pc = original(kKcGlow); return; }
    kc_light(rt, c, false);
    c.pc = kKcGlowDone;
}
void hook_kc_wrap(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry) { c.pc = original(kKcWrap); return; }
    static const int order[4] = {0, 1, kKcTouch, kKcExitCursor};
    const int pos = (kc_pos(kc_cursor(rt, c)) + (int(c.gpr[16]) < 0 ? 3 : 1)) % 4;   // $s0: -1 up, +1 down
    rt.memory().store32(task(c) + 0x3C, std::uint32_t(order[pos]));
    c.pc = kLogicNext;
}
// Faded out on TOUCHSCREEN: our screen, faded in as OPTIONS' screens are.
void hook_kc_open(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry || kc_cursor(rt, c) != kKcTouch) { c.pc = original(kKcOpen); return; }
    g_game_screen = false;
    enter(kTouch, 0, rt, c);
    rt.memory().store32(task(c) + 0x30, 0x259);
    c.pc = kLogicNext;
}
void hook_kc_shadow1(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry) { c.pc = original(kKcShadow1); return; }
    shadow_at(rt, c, kKcShadow1, 0x64, kKcTouchY, kDrawBar, 0xF0);
}
void hook_kc_shadow2(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry) { c.pc = original(kKcShadow2); return; }
    shadow_at(rt, c, kKcShadow2, 0x6C, kKcTouchY, kDrawBar, 0xF0);
}
// The flames of the bar at `pos` (0 top .. 3 EXIT): 255, 0x5C, 0x40 by its distance
// from the cursor's place, faded in with the screen (task+0x98), as the game's.
std::uint32_t kc_flame(psprecomp::Runtime &rt, AllegrexContext &c, int pos) {
    const int d = std::abs(pos - kc_pos(kc_cursor(rt, c)));
    const int lit = d == 0 ? 0xFF : d == 1 ? 0x5C : d == 2 ? 0x40 : 0;
    return (std::uint32_t(int(std::trunc(float(lit) * f(rt.memory().load32(task(c) + 0x98))))) << 24) | 0x00FFFFFFu;
}
// The game's bar calls with the flames by place (its own count EXIT as entry 2).
template <int Pos> void hook_kc_bar_call(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t at = Pos == 0 ? kKcBar0 : Pos == 1 ? kKcBar1 : kKcExitBar;
    if (!g_touch_entry) { c.pc = original(at); return; }
    kernel().call_guest(c, Pos == 3 ? kDrawExit : kDrawBar, {c.gpr[4], c.gpr[5], c.gpr[6], kc_flame(rt, c, Pos)},
                        [at](AllegrexContext &ctx, std::uint32_t) { ctx.pc = at + 8; });
}
void hook_kc_after_bars(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry) { c.pc = original(kKcAfterBars); return; }
    const std::uint32_t back = original(kKcAfterBars);
    kernel().call_guest(c, kDrawBar, {0xF0u, std::uint32_t(kKcTouchY), 0xFFFFFFFFu, kc_flame(rt, c, 2)},
                        [back](AllegrexContext &ctx, std::uint32_t) { ctx.pc = back; });
    c.fpr[12] = 1.0f;
}
// Its label, centred on its bar as CONTROL METHOD's on its own.
void hook_kc_after_labels(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (!g_touch_entry || !g_game_screen || !g_key.widths.count(kKcTouchRow) || !g_key.sync(rt)) {
        c.pc = original(kKcAfterLabels);
        return;
    }
    auto list = std::make_shared<std::vector<Sprite>>();
    Sprite label = label_sprite(kKcTouchRow, kKcTouchY + 2, 210, 0xFFFFFFFFu);
    if (!g_kc_label_small) {                           // the menu font at the small letters' size
        const int dw = label.w * 11 / 14;
        label = {240 - dw / 2, kKcTouchY + 4, dw, 11, label.u, label.v, label.uw, label.vh, 0xFFFFFFFFu};
    }
    list->push_back(label);
    draw_sprites(rt, c, list, 0, original(kKcAfterLabels));
}

// ---- The previews on our DISPLAY and GRAPHICS screens --------------------------------
// Drawn at the first bar call of pass 1 (hook_bar_call<0, 0>): OPTIONS has drawn its
// background (key_c01, full screen, at 0x43E20) and nothing else since. With the cursor on DISPLAY SIZE, the game's
// DISPLAY SIZE preview (the wallpaper, then the sample picture "wp00" at the chosen
// size: NORMAL 368x240 at 56,16, FULL 418x272 at 31,0); on WALLPAPER, the game's
// WALLPAPER preview (the wallpaper, full screen). TYPE 7: the first wallpaper in black,
// as the game's own previews show it (preview_draw). The bars bind their own texture.
// True when it started drawing (the bar call runs again once it is done).
std::uint32_t g_preview_vcount = 0;
bool draw_preview(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t again) {
    const std::uint32_t state = rt.memory().load32(task(c) + 0x30);
    const int cur = int(rt.memory().load32(task(c) + 0x3C));
    const bool size = g_mode == kDisplay && cur == 0, wall = g_mode == kGraphics && cur == 0;
    if ((!size && !wall) || state < 0x258 || state > 0x25C) return false;
    const std::uint32_t now = kernel().vcount();
    if (g_preview_vcount == now + 1u) return false;               // drawn this frame (stored +1: 0 means never)
    g_preview_vcount = now + 1u;
    const int type = wallpaper_type(rt);
    char name[8];
    std::snprintf(name, sizeof name, "wp0%d", type == kBlackType ? 1 : type + 1);
    for (int k = 0; k < 8; k++) rt.memory().store8(kWpName + std::uint32_t(k), std::uint8_t(name[k]));
    auto list = std::make_shared<std::vector<Sprite>>();
    Sprite bind{}; bind.bind = kWpName;
    list->push_back(bind);
    list->push_back({0, 0, 0x1E0, 0x110, 0, 0, 0x1E0, 0x110, type == kBlackType ? 0xFF000000u : 0xFFFFFFFFu});
    if (size) {
        Sprite sample{}; sample.bind = kWpSample;
        list->push_back(sample);
        if (display_full()) list->push_back({0x1F, 0, 0x1A2, 0x110, 0, 0, 0x1A2, 0x110, 0xFFFFFFFFu});
        else list->push_back({0x38, 0x10, 0x170, 0xF0, 0, 0, 0x1A2, 0x110, 0xFFFFFFFFu});
    }
    draw_sprites(rt, c, list, 0, again);
    return true;
}

void hook_ctrl_init(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t t = task(c);
    rt.memory().store32(t + 0x44, settings().control_both ? 2u : c.gpr[2]);
    rt.memory().store32(t + 0x30, 0x28B);
    c.pc = kLogicNext;
}
void hook_ctrl_step(psprecomp::Runtime &rt, AllegrexContext &c) {
    const std::uint32_t t = task(c);
    int v = int(rt.memory().load32(t + 0x44)) + int(c.gpr[20]);
    v = v < 0 ? 2 : v > 2 ? 0 : v;
    rt.memory().store32(t + 0x44, std::uint32_t(v));
    c.pc = kLogicNext;
}
void ctrl_save(psprecomp::Runtime &rt, AllegrexContext &c, std::uint32_t next) {
    const std::uint32_t v = rt.memory().load32(task(c) + 0x44);
    rt.memory().store8(kMethodByte, std::uint8_t(v == 2 ? 0 : v));
    if (settings().control_both != (v == 2 ? 1 : 0)) { settings().control_both = v == 2 ? 1 : 0; save_settings(); }
    std::fprintf(stderr, "[recomp-menu] control method %u\n", unsigned(v));
    c.pc = next;
}
void hook_ctrl_save1(psprecomp::Runtime &rt, AllegrexContext &c) { ctrl_save(rt, c, kCtrlSave1 + 8); }
void hook_ctrl_save2(psprecomp::Runtime &rt, AllegrexContext &c) { ctrl_save(rt, c, kCtrlSave2 + 8); }

// The description of ANALOG + BUTTONS: the analog one with its line rewritten
// (kDescEdits) in the letters of the same texture (kDescFonts).
std::vector<std::uint8_t> build_desc(const Texture &t, int lang) {
    const DescFont &font = kDescFonts[lang];
    const DescEdit &edit = kDescEdits[lang];
    const int W = t.w, H = 64;
    std::vector<std::uint8_t> band(t.idx.begin(), t.idx.begin() + std::ptrdiff_t(W * H));
    const auto alpha = [&](int i) { return int(t.pal[std::size_t(i) % t.pal.size()] >> 24); };
    const auto ink = [&](int i) { return alpha(i) > font.ink; };
    // 8-connected strokes of a grid of w x h; calls keep(pixels) for each.
    const auto strokes = [](int w, int h, const std::function<bool(int, int)> &on,
                            const std::function<void(const std::vector<std::pair<int, int>> &)> &each) {
        std::vector<char> seen(std::size_t(w) * h, 0);
        for (int y0 = 0; y0 < h; y0++)
            for (int x0 = 0; x0 < w; x0++) {
                if (seen[std::size_t(y0) * w + x0] || !on(x0, y0)) continue;
                std::vector<std::pair<int, int>> stack{{x0, y0}}, px;
                seen[std::size_t(y0) * w + x0] = 1;
                while (!stack.empty()) {
                    const auto [x, y] = stack.back(); stack.pop_back();
                    px.push_back({x, y});
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            const int X = x + dx, Y = y + dy;
                            if (X < 0 || Y < 0 || X >= w || Y >= h || seen[std::size_t(Y) * w + X] || !on(X, Y)) continue;
                            seen[std::size_t(Y) * w + X] = 1;
                            stack.push_back({X, Y});
                        }
                }
                each(px);
            }
    };
    // The old line: its strokes (starting between its top and its baseline) and the
    // pixel round them become the panel again, from a row with no text.
    int clean = 0;
    for (int y = 0; y < H; y++) {
        bool any = false;
        for (int x = 0; x < W && !any; x++) any = ink(band[std::size_t(y) * W + x]);
        if (!any) { clean = y; break; }
    }
    std::vector<char> erase(std::size_t(W) * H, 0);
    strokes(W, H, [&](int x, int y) { return ink(band[std::size_t(y) * W + x]); },
            [&](const std::vector<std::pair<int, int>> &px) {
                int top = H;
                for (const auto &p : px) top = std::min(top, p.second);
                if (top < edit.top || top > edit.base) return;
                for (const auto &[x, y] : px)
                    for (int dy = -1; dy <= 1; dy++)
                        for (int dx = -1; dx <= 1; dx++) {
                            const int X = x + dx, Y = y + dy;
                            if (X >= 0 && X < W && Y >= std::max(0, edit.top - 1) && Y < std::min(H, edit.bottom)) erase[std::size_t(Y) * W + X] = 1;
                        }
            });
    for (int y = 0; y < H; y++)
        for (int x = 0; x < W; x++)
            if (erase[std::size_t(y) * W + x]) band[std::size_t(y) * W + x] = t.idx[std::size_t(clean) * W + x];
    // The new line, in palette indices (-1: nothing), baseline at row 20.
    constexpr int kRows = 40, kBase = 20;
    const std::u32string text = utf8(edit.text);
    const int LW = 600;
    std::vector<int> line(std::size_t(LW) * kRows, -1);
    int x = 20;
    char32_t prev = 0;
    for (char32_t ch : text) {
        if (ch == U' ') { x += font.space + (prev ? font.gap : 0); prev = 0; continue; }
        const Glyph *g = nullptr;
        for (const auto &q : font.glyphs) if (q.ch == ch) { g = &q; break; }
        if (!g) { std::fprintf(stderr, "[recomp-menu] no letter U+%04X in the description's font\n", unsigned(ch)); continue; }
        if (prev) x += font.gap;
        if (const Texture *s = source(g->src, g->tex)) {
            const int gh = g->h ? g->h : 14;
            const auto cell = [&](int xx, int yy) { return int(s->idx[std::size_t(g->y + yy) * s->w + g->x + xx]); };
            strokes(g->w, gh, [&](int xx, int yy) { return g->y + yy < s->h && alpha(cell(xx, yy)) > font.ink; },
                    [&](const std::vector<std::pair<int, int>> &px) {
                        bool core = false;
                        for (const auto &p : px) core = core || (p.first >= g->off && p.first < g->off + g->core);
                        if (!core) return;
                        for (const auto &[xx, yy] : px) {
                            const int X = x - g->off + xx, Y = kBase + g->dy + yy;
                            if (X < 0 || X >= LW || Y < 0 || Y >= kRows) continue;
                            int &d = line[std::size_t(Y) * LW + X];
                            if (d < 0 || alpha(cell(xx, yy)) > alpha(d)) d = cell(xx, yy);
                        }
                    });
        }
        x += g->core;
        prev = ch;
    }
    int lo = LW, hi = -1;
    for (int yy = 0; yy < kRows; yy++)
        for (int xx = 0; xx < LW; xx++) if (line[std::size_t(yy) * LW + xx] >= 0) { lo = std::min(lo, xx); hi = std::max(hi, xx); }
    if (hi < lo) return band;
    const int x0 = (W - (hi - lo + 1)) / 2 - lo, top = edit.base - kBase;
    for (int yy = 0; yy < kRows; yy++)
        for (int xx = lo; xx <= hi; xx++) {
            const int v = line[std::size_t(yy) * LW + xx], X = x0 + xx, Y = top + yy;
            if (v < 0 || X < 0 || X >= W || Y < 0 || Y >= H) continue;
            std::uint8_t &d = band[std::size_t(Y) * W + X];
            if (alpha(v) > alpha(d)) d = std::uint8_t(v);
        }
    return band;
}

bool g_desc_ours = false;                // key_c02 rows 0-63 hold ANALOG + BUTTONS' description
void desc_band(psprecomp::Runtime &rt, bool ours) {
    const std::string dir = dir_now();
    if (!g_desc.load(dir)) return;
    if (ours != g_desc_ours || g_desc.bands.empty()) {
        const Texture &t = g_desc.tex;
        g_desc.bands[0] = {64, ours ? build_desc(t, press_index(dir))
                                    : std::vector<std::uint8_t>(t.idx.begin(), t.idx.begin() + std::ptrdiff_t(t.w * 64))};
        g_desc.dirty = true;
        g_desc_ours = ours;
    }
    g_desc.sync(rt);
}

// Drawing: ANALOG + BUTTONS and its description; the others as the game.
void hook_ctrl_draw(psprecomp::Runtime &rt, AllegrexContext &c) {
    const bool both = rt.memory().load32(task(c) + 0x44) == 2;
    desc_band(rt, both);
    if (!both) { c.pc = original(kCtrlDraw); return; }
    const std::string dir = dir_now();
    const int lang = press_index(dir);
    if (g_key.load(dir) && !g_key.widths.count(kCtrlRow)) {
        g_key.set_row(kCtrlRow, render_text(kCtrlTables[lang], kCtrlLabels[lang], kCtrlSpacing[lang][1], kCtrlSpacing[lang][0]), 256);
    }
    auto list = std::make_shared<std::vector<Sprite>>();
    if (g_key.sync(rt)) {
        const int w = g_key.widths[kCtrlRow];
        list->push_back({347 - w / 2, 0x62, w, 14, 0, kCtrlRow * 14, w, 14, 0xFFFFFFFFu});   // centred as the other two
    }
    Sprite bind{}; bind.bind = kDescTexName; list->push_back(bind);
    if (g_desc_ours && !g_desc.addrs.empty())
        list->push_back({0x74, 0x91, 0x100, 0x40, 0, 0, 0x100, 0x40, 0xFFFFFFFFu});         // where the analog one goes
    draw_sprites(rt, c, list, 0, kCtrlDrawDone);
}

}  // namespace

void set_native_menu_services(NativeMenuServices s) { g_services = std::move(s); }
void native_menu_coop_labels(psprecomp::Runtime &rt, bool coop) {
    static std::string built;
    static Bitmap row, question;
    const std::string dir = dir_now();
    if (built != dir) {
        built = dir;
        if (!g_net.load(dir)) return;
        // en fr ge it sp; the box has room for about 19 letters.
        static const char *const kWhat[] = {"2 LOCAL PLAYERS", "2 JOUEURS LOCAUX", "2 LOKALE SPIELER", "2 GIOCATORI LOCALI", "2 JUGADORES LOCALES"};
        row.w = g_net.tex.w; row.px.assign(std::size_t(row.w) * row.h, 0);
        const auto centred = [&](const Bitmap &b, int x0, int w) {      // as the game draws them: 170 and 222 wide
            for (int y = 0; y < row.h; y++)
                for (int x = 0; x < std::min(b.w, w); x++) row.px[std::size_t(y) * row.w + x0 + std::max(0, (w - b.w) / 2) + x] = b.px[std::size_t(y) * b.w + x];
        };
        const int lang = table_index(dir);
        centred(render_text(kGlyphTables[0], "COOP"), 0, 170);
        centred(render_text(kGlyphTables[lang], kWhat[lang]), 170, 222);
        static const char *const kEnd[] = {"END COOP?", "QUITTER COOP?", "COOP BEENDEN?", "USCIRE DA COOP?", "SALIR DE COOP?"};
        question = render_text(kGlyphTables[lang], kEnd[lang]);
        if (dir == "sp") {                                              // the font has no turned question mark
            Bitmap turned = render_text(kGlyphTables[lang], "?");
            std::reverse(turned.px.begin(), turned.px.end());
            question = join(turned, question, 2);
        }
    }
    static int shown = -1;
    if (!g_net.tex.w) return;
    if (shown != int(coop) || g_net.rows.empty()) {
        shown = coop;
        for (const int r : g_net.touched) g_net.restore_row(r);
        if (coop) {
            g_net.set_row(2, row, row.w);
            g_net.set_row(17, question, 170, 170);
            for (int y = 0; y < 14; y++) std::fill_n(g_net.rows[3].begin() + std::ptrdiff_t(y * g_net.tex.w + 170), 222, std::uint8_t(g_net.clear));
        }
    }
    g_net.sync(rt);
}

std::string native_menu_name(const std::string &text) {
    constexpr int kColumns = 18, kCell = 14;                // menu04: A-Z, some signs, then the digits from row 2
    static const int space = [] {                           // the first cell with nothing in it
        const Texture *t = source(0, 2);
        for (int i = 0; t && i < 127 && (i / kColumns + 1) * kCell <= t->h; i++) {
            bool empty = true;
            for (int k = 0; k < kCell * kCell && empty; k++)
                empty = (t->pal[t->idx[std::size_t(i / kColumns * kCell + k / kCell) * t->w + i % kColumns * kCell + k % kCell] % t->pal.size()] >> 24) == 0;
            if (empty) return i;
        }
        return 0;
    }();
    std::string out;
    for (const char ch : text.substr(0, 8))
        out += char(ch >= 'A' && ch <= 'Z' ? ch - 'A' : ch >= '0' && ch <= '9' ? ch - '0' + 2 * kColumns : ch == '!' ? 26 : space);
    return out;
}

bool native_menu_quit_requested() { return g_quit.load(); }

void native_menu_folder_chosen(int action, const std::string &path) {
    std::lock_guard<std::mutex> guard(g_dialog.lock);
    g_dialog.action = action; g_dialog.path = path; g_dialog.done = true;
}

void native_menu_poll() {
    if (g_rt && language_restart_due(*g_rt)) { language_restart(*g_rt); return; }
    // The save messages: put in place as soon as gl_pack.res is in memory (looked for
    // every frame at first, then every 15, until then), and kept there.
    if (g_rt) {
        static unsigned frame = 0;
        if (g_save.bands.empty() && g_save.dir.empty()) build_save_messages();
        // Every frame for the first half minute: the start-up notice is drawn as soon
        // as its texture is read, and a search every 15 frames let the original text
        // show for a few frames of its fade-in.
        ++frame;
        if (!g_save.bands.empty() && (!g_save.addrs.empty() || frame < 1800u || frame % 15 == 0)) g_save.sync(*g_rt);
    }
    std::string path; int action = 0;
    {
        std::lock_guard<std::mutex> guard(g_dialog.lock);
        if (!g_dialog.done) return;
        g_dialog.done = false;
        path = g_dialog.path; action = g_dialog.action;
    }
    if (path.empty()) return;                                        // cancelled
    bool ok = false;
    if (action == 1 && g_services.import_saves) { ok = g_services.import_saves(path); g_saves_replaced |= ok; }
    if (action == 2 && g_services.export_saves) ok = g_services.export_saves(path);
    g_sound_later = ok ? kSoundConfirm : kSoundDenied;
}

bool install_native_menu(psprecomp::Runtime &rt) {
    if (const char *e = std::getenv("ALJIBAXC_NATIVE_MENU"); e && std::string(e) == "0") return false;
    using Fn = void (*)(psprecomp::Runtime &, AllegrexContext &);
    std::vector<std::pair<std::uint32_t, Fn>> hooks = {
        {kGlowTarget, hook_glow_target}, {kConfirmCheck, hook_confirm_check}, {kConfirmed, hook_confirmed},
        {kCancelCheck, hook_cancel_check}, {kUpDownCheck, hook_updown_check}, {kCursorMove, hook_cursor_move},
        {kDispatch, hook_dispatch}, {kTitleWrap, hook_title_wrap}, {kTitleDispatch, hook_title_dispatch},
        {kAfterShadow1, hook_shadow1}, {kAfterShadow2, hook_shadow2}, {kAfterBar, hook_bar},
        {kLabelsDraw, hook_labels}, {kAfterLabel, hook_label}, {kTitleItems, hook_title_items},
        {kBarCalls[0][0], hook_bar_call<0, 0>}, {kBarCalls[0][1], hook_bar_call<0, 1>}, {kBarCalls[0][2], hook_bar_call<0, 2>}, {kBarCalls[0][3], hook_bar_call<0, 3>},
        {kBarCalls[1][0], hook_bar_call<1, 0>}, {kBarCalls[1][1], hook_bar_call<1, 1>}, {kBarCalls[1][2], hook_bar_call<1, 2>}, {kBarCalls[1][3], hook_bar_call<1, 3>},
        {kCtrlInit, hook_ctrl_init}, {kCtrlStep, hook_ctrl_step}, {kCtrlSave1, hook_ctrl_save1},
        {kCtrlSave2, hook_ctrl_save2}, {kCtrlDraw, hook_ctrl_draw},
        {kWpGet, hook_wp_get}, {kWpSet, hook_wp_set}, {kWpStep, hook_wp_step},
        {kWpPreview, hook_wp_preview}, {kWpPreviewDraw, hook_wp_preview_draw},
        {kWpBackdrop, hook_wp_backdrop}, {kWpBackdropDraw, hook_wp_backdrop_draw},
        {kDsPreviewDraw, hook_ds_preview_draw},
        {kDsGlow, hook_ds_glow}, {kDsConfirm, hook_ds_confirm}, {kDsLeftRight, hook_ds_left_right}, {kDsUpDown, hook_ds_up_down},
        {kDsPass1, hook_ds_pass1}, {kDsPass2, hook_ds_pass2}, {kDsPass3, hook_ds_pass3}, {kDsLabels, hook_ds_labels},
        {kBarCalls[2][0], hook_bar_call<2, 0>}, {kBarCalls[2][1], hook_bar_call<2, 1>}, {kBarCalls[2][2], hook_bar_call<2, 2>}, {kBarCalls[2][3], hook_bar_call<2, 3>},
    };
    // Optional: without them only that title stays the game's.
    for (const auto &h : std::vector<std::pair<std::uint32_t, Fn>>{{kKcTitleButton, hook_kc_title_button}, {kKcTitleKey, hook_kc_title_key}}) {
        if (rt.lookup_function(h.first)) hooks.push_back(h);
        else std::fprintf(stderr, "[recomp-menu] no hook at %08X (not in config/boot_hooks): GAME SETTINGS' title stays the game's\n", h.first);
    }
    // TOUCHSCREEN on GAME SETTINGS: Android (or ALJIBAXC_TOUCH_MENU=1), and only with all its hooks.
#ifdef __ANDROID__
    bool touch = true;
#else
    const char *touch_env = std::getenv("ALJIBAXC_TOUCH_MENU");
    bool touch = touch_env && std::string(touch_env) == "1";
#endif
    const std::vector<std::pair<std::uint32_t, Fn>> touch_hooks = {
        {kKcEnter, hook_kc_enter}, {kKcGlow, hook_kc_glow}, {kKcWrap, hook_kc_wrap}, {kKcOpen, hook_kc_open},
        {kKcShadow1, hook_kc_shadow1}, {kKcShadow2, hook_kc_shadow2}, {kKcBar0, hook_kc_bar_call<0>},
        {kKcBar1, hook_kc_bar_call<1>}, {kKcExitBar, hook_kc_bar_call<3>}, {kKcAfterBars, hook_kc_after_bars},
        {kKcAfterLabels, hook_kc_after_labels},
    };
    if (touch) {
        for (const auto &h : touch_hooks)
            if (!rt.lookup_function(h.first)) {
                std::fprintf(stderr, "[recomp-menu] no hook at %08X (not in config/boot_hooks): no TOUCHSCREEN on GAME SETTINGS\n", h.first);
                touch = false;
                break;
            }
        if (touch) hooks.insert(hooks.end(), touch_hooks.begin(), touch_hooks.end());
    }
    g_touch_entry = touch;
    if (int(hooks.size()) > kMaxHooks) return false;
    g_rt = &rt;
    g_start_language = settings().language;
    for (const auto &h : hooks)
        if (!rt.lookup_function(h.first)) {
            std::fprintf(stderr, "[recomp-menu] code at %08X not found: off\n", h.first);
            return false;
        }
    int i = 0;
    std::set<std::uint32_t> hooked;
    for (const auto &h : hooks) {
        // A second hook at one address would find the first as its "original"
        // code: each would continue into the other, forever.
        if (!hooked.insert(h.first).second) {
            std::fprintf(stderr, "[recomp-menu] two hooks at %08X: the second is left out\n", h.first);
            continue;
        }
        g_hook_list[i] = Hook{h.first, rt.lookup_function(h.first), kTrampBase + 8u * std::uint32_t(i)};
        g_hook_index[h.first] = i;
        rt.register_function(g_hook_list[i].tramp, kContinue[std::size_t(i)], "menu_continue");
        rt.register_function(h.first, h.second, "menu_hook");
        i++;
    }
    kernel().add_vblank_hook([&rt] { apply_unlock_games(rt); });       // CHEATS, UNLOCK GAMES
    std::fprintf(stderr, "[recomp-menu] OPTIONS: GAME SETTINGS, DISPLAY, GRAPHICS, LANGUAGE, EXTRA; END GAME on the title menu (needs the AOT hooks)\n");
    return true;
}

}  // namespace aljibaxc
