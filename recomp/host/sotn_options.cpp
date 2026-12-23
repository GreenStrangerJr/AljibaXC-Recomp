// SPDX-License-Identifier: GPL-2.0-or-later
// Symphony of the Night's options that the recompilation keeps in settings.ini
// (see sotn_options.hpp). Addresses are PS.ELF's (EU ULES00841 v1.03); the
// names follow the sotn-decomp project's (main_psp), the code here is written
// from PS.ELF's own instructions.
#include "sotn_options.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include "settings.hpp"
#include <algorithm>
#include <bit>
#include <cstdio>

namespace aljibaxc {
namespace {
using psprecomp::AllegrexContext;

// The DXC save data the game loads at start (DxCSaveData): its wallpaper byte.
constexpr PsAddr kSaveWallpaper = 0x08DED050;
// GetDxCWallpaperIndex(): lbu of kSaveWallpaper. LoadWallpaper(0, tm2): loads
// WALLPAPER/16/wp0<index+1>.tm2; when it fails, the screen around the picture
// is drawn black (IsWallpaperValid() is false).
constexpr PsAddr kGetWallpaperIndex = 0x08932768;
constexpr PsAddr kLoadWallpaper = 0x08919E6C;

// PutDispEnv(env): copies the PS1 display environment and sizes the picture on
// the PSP's 480x272 screen. FULL display size: the menus (a 512 wide display,
// scaled) get 362x272 (4:3), the game itself (a 256x240 display, drawn 1:1
// into a buffer that is then stretched) 418x272: wider than the menus.
constexpr PsAddr kPutDispEnv = 0x0891D68C;
constexpr PsAddr kDispEnv = 0x08C629D8;      // disp (x, y, w, h), screen, isinter, isrgb24, pad0, pad1
constexpr PsAddr kClip = 0x08C629EC;         // the draw environment's clip (x, y, w, h)
constexpr PsAddr kScreenMode = 0x08C62A30;   // 0 FULL, 1 PERFECT (320x240)
constexpr PsAddr kOffsetX = 0x08C62A34, kOffsetY = 0x08C62A38;
constexpr PsAddr kScreenW = 0x089464D8, kScreenH = 0x089464DC;
constexpr PsAddr kScaleX = 0x089464E0, kScaleY = 0x089464E4;
constexpr int kMenuWidth = 362, kGameWidth = 418;   // FULL: the game's own
// Each frame of play the game first fills the picture's place with black: a
// fixed 418x272 (FULL) at x 31, DrawSolidRect(x, y, w - 1, h - 1, colour).
// With a narrower picture that black would stay beside it.
constexpr PsAddr kDrawSolidRect = 0x0891B2CC;
// The movies (and the logos at the start, movies too): the player's draw at
// 0x089140DC has its own sizes, FULL 418x272 and PERFECT 369x240, set with sceGuSpriteMode(w, h, dest w,
// dest h) and placed with sceGuDrawSprite(x, y, ...). Its two calls are told apart by
// their return addresses; the same functions draw the wallpaper and other things.
constexpr PsAddr kSpriteMode = 0x08901F68, kDrawSprite = 0x08901F84;
constexpr PsAddr kMovieModeReturn = 0x08914440, kMovieSpriteReturn = 0x08914464;
constexpr int kMoviePerfectWidth = 369;
// SOTN SIZE 4:3: the movie's width for the game's own; 0: not one of its two.
constexpr int movie_width_43(std::uint32_t own) { return own == std::uint32_t(kGameWidth) ? 362 : own == std::uint32_t(kMoviePerfectWidth) ? 320 : 0; }

psprecomp::Runtime::RecompiledFunction g_orig_load_wallpaper = nullptr, g_orig_solid_rect = nullptr;
psprecomp::Runtime::RecompiledFunction g_orig_sprite_mode = nullptr, g_orig_draw_sprite = nullptr;
int g_full_menu_width = kMenuWidth, g_full_game_width = kGameWidth;

// The WALLPAPER TYPE in use, 0-5 the game's, 6 black (TYPE 7).
int wallpaper_index(psprecomp::Runtime &rt) {
    const int s = settings().wallpaper;
    if (s >= 1 && s <= 7) return s - 1;
    return std::clamp(int(rt.memory().load8(kSaveWallpaper)), 0, 5);   // not chosen in the recomp yet
}

void hook_get_wallpaper_index(psprecomp::Runtime &rt, AllegrexContext &c) {
    c.gpr[2] = std::uint32_t(std::min(wallpaper_index(rt), 5));       // a valid index for the game's table
    c.pc = c.gpr[31];
}

void hook_load_wallpaper(psprecomp::Runtime &rt, AllegrexContext &c) {
    // TYPE 7: the sixth is loaded, and the disc gives it black (hle_io.cpp). Not
    // loading one left the screen around the picture white.
    if (wallpaper_index(rt) == 6) std::fprintf(stderr, "[sotn-options] wallpaper: TYPE 7 (black)\n");
    c.pc = kLoadWallpaper;
    g_orig_load_wallpaper(rt, c);
}

std::int32_t s16(psprecomp::Runtime &rt, std::uint32_t a) { return std::int16_t(rt.memory().load16(a)); }
void store_f(psprecomp::Runtime &rt, std::uint32_t a, float f) { rt.memory().store32(a, std::bit_cast<std::uint32_t>(f)); }

// PutDispEnv as the game does it, with the FULL widths of SOTN SIZE.
void hook_put_disp_env(psprecomp::Runtime &rt, AllegrexContext &c) {
    auto &m = rt.memory();
    const std::uint32_t env = c.gpr[4];
    for (std::uint32_t i = 0; i < 16; i += 2) m.store16(kDispEnv + i, m.load16(env + i));   // disp, screen
    for (std::uint32_t i = 16; i < 20; i++) m.store8(kDispEnv + i, m.load8(env + i));       // isinter .. pad1
    const std::int32_t mode = std::int32_t(m.load32(kScreenMode));
    if (mode == 1) { m.store32(kScreenW, 320); m.store32(kScreenH, 240); }
    else if (mode == 0) { m.store32(kScreenW, std::uint32_t(g_full_menu_width)); m.store32(kScreenH, 272); }
    std::int32_t w = std::int32_t(m.load32(kScreenW)), h = std::int32_t(m.load32(kScreenH));
    m.store32(kOffsetX, std::uint32_t((480 - w) / 2));
    m.store32(kOffsetY, std::uint32_t((272 - h) / 2));
    const std::int32_t dw = s16(rt, kDispEnv + 4), dh = s16(rt, kDispEnv + 6);
    if (dw == 256 && dh == 240) {
        if (mode == 1) {                                               // PERFECT: the clip, 1:1
            m.store32(kOffsetX, m.load32(kOffsetX) + std::uint32_t(s16(rt, kClip)));
            m.store32(kOffsetY, m.load32(kOffsetY) + std::uint32_t(s16(rt, kClip + 2)));
            m.store32(kScreenH, std::uint32_t(s16(rt, kClip + 6)));
            m.store32(kScreenW, 320);
        } else {
            w = mode == 0 ? g_full_game_width : 320;
            m.store32(kScreenW, std::uint32_t(w));
            m.store32(kOffsetX, std::uint32_t((480 - w) / 2));
            store_f(rt, kScaleX, 1.0f); store_f(rt, kScaleY, 1.0f);
        }
    } else if (dw <= 480 && dh <= 256) {
        store_f(rt, kScaleX, 1.0f); store_f(rt, kScaleY, 1.0f);
    } else {
        store_f(rt, kScaleX, float(std::int32_t(m.load32(kScreenW))) / float(dw));
        store_f(rt, kScaleY, float(std::int32_t(m.load32(kScreenH))) / float(dh));
    }
    c.gpr[2] = env;
    c.pc = c.gpr[31];
}

void hook_draw_solid_rect(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (c.gpr[4] == std::uint32_t((480 - kGameWidth) / 2) && c.gpr[5] == 0 && c.gpr[6] == std::uint32_t(kGameWidth - 1) &&
        c.gpr[7] == 271 && rt.memory().load32(kScreenMode) == 0) {
        c.gpr[4] = std::uint32_t((480 - g_full_game_width) / 2);
        c.gpr[6] = std::uint32_t(g_full_game_width - 1);
    }
    c.pc = kDrawSolidRect;
    g_orig_solid_rect(rt, c);
}

void hook_sprite_mode(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (c.gpr[31] == kMovieModeReturn)
        if (const int w = movie_width_43(c.gpr[6])) c.gpr[6] = std::uint32_t(w);
    c.pc = kSpriteMode;
    g_orig_sprite_mode(rt, c);
}

void hook_draw_sprite(psprecomp::Runtime &rt, AllegrexContext &c) {
    if (c.gpr[31] == kMovieSpriteReturn)
        for (int own : {kGameWidth, kMoviePerfectWidth})
            if (c.gpr[4] == std::uint32_t((480 - own) / 2)) { c.gpr[4] = std::uint32_t((480 - movie_width_43(std::uint32_t(own))) / 2); break; }
    c.pc = kDrawSprite;
    g_orig_draw_sprite(rt, c);
}

}  // namespace

void install_sotn_options(psprecomp::Runtime &rt) {
    kernel().set_merge_naps(true);                                 // its wait for each frame (kernel.cpp nap)
    rt.register_function(kGetWallpaperIndex, &hook_get_wallpaper_index, "sotn_wallpaper_index");
    g_orig_load_wallpaper = rt.lookup_function(kLoadWallpaper);
    if (g_orig_load_wallpaper) rt.register_function(kLoadWallpaper, &hook_load_wallpaper, "sotn_load_wallpaper");
    const int idx = settings().wallpaper;
    std::fprintf(stderr, "[sotn-options] wallpaper: %s%s\n",
                 idx >= 1 && idx <= 7 ? ("TYPE " + std::to_string(idx) + " (settings.ini)").c_str() : "the save's",
                 g_orig_load_wallpaper ? "" : " (TYPE 7 needs the compiled code)");
    const int size = settings().sotn_size;
    if (size == 1 || size == 2) {
        // 4:3 (362) or "3:2": the game's own play width, 418 (418:272 is about 3:2);
        // exactly 3:2 (408) left the wallpaper's opening, cut for 418 as the
        // movies fill it, 5 pixels short on each side.
        g_full_menu_width = g_full_game_width = size == 1 ? 362 : 418;
        rt.register_function(kPutDispEnv, &hook_put_disp_env, "sotn_put_disp_env");
        g_orig_solid_rect = rt.lookup_function(kDrawSolidRect);
        if (g_orig_solid_rect) rt.register_function(kDrawSolidRect, &hook_draw_solid_rect, "sotn_draw_solid_rect");
        else std::fprintf(stderr, "[sotn-options] SOTN SIZE: black beside the picture in play (needs the compiled code)\n");
    }
    if (size == 1) {                                               // ORIGINAL and 3:2: the movies' own width
        g_orig_sprite_mode = rt.lookup_function(kSpriteMode);
        g_orig_draw_sprite = rt.lookup_function(kDrawSprite);
        if (g_orig_sprite_mode && g_orig_draw_sprite) {
            rt.register_function(kSpriteMode, &hook_sprite_mode, "sotn_movie_size");
            rt.register_function(kDrawSprite, &hook_draw_sprite, "sotn_movie_place");
        } else std::fprintf(stderr, "[sotn-options] SOTN SIZE: movies keep their own width (needs the compiled code)\n");
    }
    std::fprintf(stderr, "[sotn-options] SOTN SIZE: %s (FULL display size: menus %d, game %d pixels wide)\n",
                 size == 1 ? "4:3" : size == 2 ? "3:2" : "original", g_full_menu_width, g_full_game_width);
}

}  // namespace aljibaxc
