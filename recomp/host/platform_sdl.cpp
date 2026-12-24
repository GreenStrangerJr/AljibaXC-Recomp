// SPDX-License-Identifier: GPL-2.0-or-later
// SDL3 platform layer: window, frame presentation, keyboard and gamepad input.
#include "platform_sdl.hpp"
#include "local_coop.hpp"
#include <cstdlib>
#include <cstring>
#include <string>
#include <random>
#include <filesystem>
#include "postfx.hpp"
#include "settings.hpp"
#include "paths.hpp"
#include "png.hpp"
#include "audio_out.hpp"
#include <vector>
#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include "platform/android_jni.hpp"
#include "platform/android_touch.hpp"
#endif
#include <algorithm>
#include <cstdio>
#ifdef ALJIBAXC_WINDOW_ICON
#define STB_IMAGE_STATIC
#define STB_IMAGE_NO_STDIO
#define STB_ONLY_PNG
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
extern const unsigned char kAljibaXCWindowIcon[];   // recomp/icon/aljibaxc_icon.png (window_icon_data.cpp, made by CMake)
extern const unsigned long kAljibaXCWindowIconSize;
#endif

namespace aljibaxc {

// The window's icon (title bar, taskbar, Alt+Tab) from the picture built into the program.
static void set_window_icon(SDL_Window *w) {
#ifdef ALJIBAXC_WINDOW_ICON
    int iw = 0, ih = 0, n = 0;
    unsigned char *px = stbi_load_from_memory(kAljibaXCWindowIcon, int(kAljibaXCWindowIconSize), &iw, &ih, &n, 4);
    if (!px) { std::fprintf(stderr, "[sdl] window icon: not decoded\n"); return; }
    if (SDL_Surface *s = SDL_CreateSurfaceFrom(iw, ih, SDL_PIXELFORMAT_RGBA32, px, iw * 4)) {
        if (!SDL_SetWindowIcon(w, s)) std::fprintf(stderr, "[sdl] window icon: %s\n", SDL_GetError());
        SDL_DestroySurface(s);          // SDL copies the picture into the window's icon
    }
    stbi_image_free(px);
#else
    (void)w;
#endif
}

#define WIN static_cast<SDL_Window *>(window_)
#define REN static_cast<SDL_Renderer *>(renderer_)
#define TEX static_cast<SDL_Texture *>(texture_)

bool SdlAudio::init() {
    int rate = 44100;                                   // the game's (the channels' streams convert)
#ifdef __ANDROID__
    // The device at the system output's own rate and buffer size (AudioManager), and its
    // low-latency mode (settings.ini android_low_latency): at 44.1 kHz on a 48 kHz output,
    // in the power-saving mode with 1024-frame buffers, the sound came a fraction of a
    // second late (user, both devices; PPSSPP was on time). Desktop: as before.
    const core::android::AudioOutput out = core::android::audio_output();
    if (out.rate >= 8000 && out.rate <= 192000) rate = out.rate;
    // AljibaXC (1.02): the system's burst (often 192-256 frames = 4-5 ms) is the device
    // callback's size, and SDL keeps only two such buffers ahead of it: a mixing thread
    // that is a few ms late on a busy phone then underruns (crackling). A floor
    // (android_audio_min_frames) when the buffer is the system's own; 0 = as in 1.00/1.01.
    int frames = settings().android_audio_frames;
    if (frames <= 0) frames = std::max(out.frames, settings().android_audio_min_frames);
    SDL_SetHint(SDL_HINT_ANDROID_LOW_LATENCY_AUDIO, settings().android_low_latency ? "1" : "0");
    if (frames > 0) SDL_SetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES, std::to_string(frames).c_str());
    else SDL_ResetHint(SDL_HINT_AUDIO_DEVICE_SAMPLE_FRAMES);
    std::fprintf(stderr, "[sdl] audio output: system rate %d Hz, buffer %d frames; asking %d Hz, %d frames, low latency %s\n",
                 out.rate, out.frames, rate, frames, settings().android_low_latency ? "on" : "off");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO)) { std::fprintf(stderr, "[sdl] audio init: %s\n", SDL_GetError()); return false; }
    SDL_AudioSpec spec{SDL_AUDIO_S16LE, 2, rate};
    dev_ = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!dev_) { std::fprintf(stderr, "[sdl] audio device: %s\n", SDL_GetError()); return false; }
    SDL_AudioSpec got{};
    int got_frames = 0;
    SDL_GetAudioDeviceFormat(dev_, &got, &got_frames);
    // A device at another rate than the game's 44.1 kHz: each channel's stream resamples,
    // and the resampler keeps its last few input frames back until more come (SDL keeps
    // the right-hand padding of an unflushed stream). They are not "still to play": a
    // channel the game waits to drain (sceAudioGetChannelRestLength 0, before LoadExec)
    // would wait forever (Android at 48 kHz: black screen starting RoB or SotN). How many:
    // measured once on a stream like the channels' (SDL's resampler, not a guess).
    held_ = 0;
    if (got.freq > 0 && got.freq != 44100) {
        const SDL_AudioSpec game{SDL_AUDIO_S16LE, 2, 44100}, device{SDL_AUDIO_S16LE, 2, got.freq};
        if (SDL_AudioStream *probe = SDL_CreateAudioStream(&game, &device)) {
            std::vector<std::int16_t> in(2 * 4096, 0), out(2 * 8192);
            SDL_PutAudioStreamData(probe, in.data(), int(in.size() * 2));
            while (SDL_GetAudioStreamData(probe, out.data(), int(out.size() * 2)) > 0) {}
            held_ = std::max(0, SDL_GetAudioStreamQueued(probe) / 4);
            SDL_DestroyAudioStream(probe);
        }
    }
    std::fprintf(stderr, "[sdl] audio driver %s: %d Hz, %d channels, %d frames per buffer; converter keeps %ld frames\n",
                 SDL_GetCurrentAudioDriver(), got.freq, got.channels, got_frames, held_);
    return true;
}

void SdlAudio::shutdown() {
    for (auto &s : streams_) if (s) { SDL_DestroyAudioStream(static_cast<SDL_AudioStream *>(s)); s = nullptr; }
    if (dev_) SDL_CloseAudioDevice(dev_);
    dev_ = 0;
}

void SdlAudio::output(int ch, const std::int16_t *samples, std::uint32_t count, bool stereo, int vol_l, int vol_r) {
    if (!dev_ || ch < 0 || ch >= 8) return;
    if (!streams_[ch]) {
        SDL_AudioSpec spec{SDL_AUDIO_S16LE, 2, 44100};          // the game's; binding sets the device's side
        auto *st = SDL_CreateAudioStream(&spec, &spec);
        if (!st || !SDL_BindAudioStream(dev_, st)) return;
        streams_[ch] = st;
    }
    std::vector<std::int16_t> out;
    to_stereo(samples, count, stereo, vol_l, vol_r, out);
    auto *stream = static_cast<SDL_AudioStream *>(streams_[ch]);
    // A channel that was playing and ran dry before this output came: the game fed it
    // late (a slow frame), not the device (a device that underruns shows nothing here).
    // A gap of a second or more is the game's own silence, not counted.
    const std::uint64_t now = SDL_GetTicksNS();
    if (due_ns_[ch] != 0 && now > due_ns_[ch] + 3'000'000ull && now - due_ns_[ch] < 1'000'000'000ull &&
        SDL_GetAudioStreamQueued(stream) / 4 <= held_) {
        if (++dry_events_ <= 60u)
            std::fprintf(stderr, "[sdl] audio ch%d: ran dry %.1f ms before this output (event %u)\n", ch,
                         double(now - due_ns_[ch]) / 1e6, dry_events_);
    }
    std::uint64_t frames = count;
    if (lead_ > 0) {
        long queued = long(SDL_GetAudioStreamQueued(stream)) / 4;
        // The device plays slower than the game feeds it (or not at all): start over
        // rather than fall further and further behind the picture.
        if (queued > lead_ * 4) { SDL_ClearAudioStream(stream); queued = 0; due_ns_[ch] = 0; }
        if (queued <= held_) {
            out.insert(out.begin(), std::size_t(lead_) * 2, std::int16_t{0});
            frames += std::uint64_t(lead_);
        }
    }
    SDL_PutAudioStreamData(stream, out.data(), int(out.size() * 2));
    due_ns_[ch] = std::max(now, due_ns_[ch]) + frames * 1'000'000'000ull / 44100u;
}

long SdlAudio::queued_frames(int ch) {
    if (!dev_ || ch < 0 || ch >= 8 || !streams_[ch]) return -1;
    if (lead_ > 0) return -1;                                  // game time answers instead (set_lead)
    auto *st = static_cast<SDL_AudioStream *>(streams_[ch]);
    const long q = std::max(0L, long(SDL_GetAudioStreamQueued(st)) / 4 - held_);   // stereo s16; held_: init()
    // A device that stops taking audio (seen on Android) would make every
    // blocking output wait for a queue that never drains, and the game waits on
    // its sound threads: the queue is dropped once it has not gone down for half
    // a second, so the game goes on (silently until the device plays again).
    static std::uint64_t since[8]{}; static long lowest[8]{};
    const std::uint64_t now = SDL_GetTicks();
    if (q <= 0 || q < lowest[ch] || !since[ch]) { lowest[ch] = q; since[ch] = now; return q; }
    if (now - since[ch] > 500 && q > 8192) {
        std::fprintf(stderr, "[sdl] audio ch%d: the device took nothing for %llu ms (%ld frames queued): dropped\n",
                     ch, (unsigned long long)(now - since[ch]), q);
        SDL_ClearAudioStream(st);
        lowest[ch] = 0; since[ch] = now;
        return 0;
    }
    return q;
}

std::uint64_t SdlAudio::queued_bytes() const {
    std::uint64_t n = 0;
    for (auto *s : streams_) if (s) n += std::uint64_t(SDL_GetAudioStreamQueued(static_cast<SDL_AudioStream *>(s)));
    return n;
}

bool SdlPlatform::attach(void *window) {
    if (!window) return false;
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) std::fprintf(stderr, "[sdl] gamepads unavailable: %s\n", SDL_GetError());
    // Exclusive fullscreen: SDL minimizes the window when it loses focus, and
    // on Windows a click on the taskbar button brought it back for a moment
    // before it minimized again. It stays up instead (Alt+Tab still leaves it).
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    window_ = window; owns_window_ = false;
    set_window_icon(WIN);
    renderer_ = nullptr; texture_ = nullptr;
    std::fprintf(stderr, "[sdl] video driver %s, window from the Vulkan renderer\n", SDL_GetCurrentVideoDriver());
    apply_display_settings();                 // window_mode / window_scale on the Vulkan window
    return true;
}

bool SdlPlatform::init(int scale, const char *title) {
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "[sdl] init failed: %s\n", SDL_GetError());
        return false;
    }
    window_ = SDL_CreateWindow(title, 480 * scale, 272 * scale, SDL_WINDOW_RESIZABLE);
    if (!window_) { std::fprintf(stderr, "[sdl] window: %s\n", SDL_GetError()); return false; }
    set_window_icon(WIN);
    renderer_ = SDL_CreateRenderer(WIN, nullptr);
    if (!renderer_) { std::fprintf(stderr, "[sdl] renderer: %s\n", SDL_GetError()); return false; }
    SDL_SetRenderLogicalPresentation(REN, 480, 272, SDL_LOGICAL_PRESENTATION_LETTERBOX);
    SDL_SetRenderVSync(REN, 0);                          // pacing comes from the guest vblank
    texture_ = SDL_CreateTexture(REN, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, 480, 272);
    if (!texture_) { std::fprintf(stderr, "[sdl] texture: %s\n", SDL_GetError()); return false; }
    SDL_SetTextureScaleMode(TEX, SDL_SCALEMODE_NEAREST);
    std::fprintf(stderr, "[sdl] video driver %s, renderer %s\n", SDL_GetCurrentVideoDriver(), SDL_GetRendererName(REN));
    apply_display_settings();
    return true;
}

void SdlPlatform::apply_display_settings() {
    if (!window_) return;
    const Settings &st = settings();
#ifdef __ANDROID__
    SDL_SetWindowFullscreen(WIN, true);                    // a phone or handheld: always the whole screen
    if (renderer_) SDL_SetRenderVSync(REN, st.vsync ? 1 : 0);
    return;
#endif
    if (st.window_mode == 0) {
        SDL_SetWindowFullscreen(WIN, false);
        SDL_SetWindowBordered(WIN, true);
        if (st.window_scale <= 0) SDL_MaximizeWindow(WIN);           // the screen's size (less the taskbar)
        else {
            SDL_RestoreWindow(WIN);
            SDL_SetWindowSize(WIN, 480 * st.window_scale, 272 * st.window_scale);
        }
    } else if (st.window_mode == 1) {                      // borderless: the desktop's own mode
        SDL_SetWindowFullscreenMode(WIN, nullptr);
        SDL_SetWindowFullscreen(WIN, true);
    } else {                                               // exclusive fullscreen at the desktop's size
        SDL_DisplayID d = SDL_GetDisplayForWindow(WIN);
        const SDL_DisplayMode *desk = SDL_GetDesktopDisplayMode(d);
        SDL_DisplayMode m{};
        if (desk && SDL_GetClosestFullscreenDisplayMode(d, desk->w, desk->h, desk->refresh_rate, true, &m))
            SDL_SetWindowFullscreenMode(WIN, &m);
        SDL_SetWindowFullscreen(WIN, true);
    }
    if (renderer_) SDL_SetRenderVSync(REN, st.vsync ? 1 : 0);
    SDL_SetTextureScaleMode(TEX, st.output_filter ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST);
}

void SdlPlatform::set_title(const char *t) { if (window_) SDL_SetWindowTitle(WIN, t); }

void SdlPlatform::shutdown() {
    for (void *p : pads_) SDL_CloseGamepad(static_cast<SDL_Gamepad *>(p));
    pads_.clear();
    if (texture_) SDL_DestroyTexture(TEX);
    if (renderer_) SDL_DestroyRenderer(REN);
    if (window_ && owns_window_) SDL_DestroyWindow(WIN);
    SDL_Quit();
}

void SdlPlatform::frame(const std::uint32_t *rgba, int w, int h) {
    last_ = rgba; last_w_ = w; last_h_ = h;
    static const long burst_at = [] { const char *e = std::getenv("ALJIBAXC_BURST_AT"); return e ? std::atol(e) : -1L; }();
    static long presented = 0;
    // Tests: ALJIBAXC_PRESS_KEYS="frame:key,..." presses F7-F12 at given displayed frames.
    static const std::vector<std::pair<long, SDL_Keycode>> test_keys = [] {
        std::vector<std::pair<long, SDL_Keycode>> v;
        const char *e = std::getenv("ALJIBAXC_PRESS_KEYS");
        for (std::string spec = e ? e : ""; !spec.empty();) {
            const auto comma = spec.find(',');
            const std::string item = spec.substr(0, comma);
            spec = comma == std::string::npos ? "" : spec.substr(comma + 1);
            const auto colon = item.find(':');
            if (colon == std::string::npos) continue;
            const long f = std::atol(item.substr(0, colon).c_str());
            const int k = std::atoi(item.substr(colon + 2).c_str());       // "F8" -> 8
            if (k >= 7 && k <= 12) v.push_back({f, SDL_Keycode(SDLK_F7 + (k - 7))});
        }
        return v;
    }();
    for (const auto &[f, key] : test_keys)
        if (presented + 1 == f) { SDL_Event ev{}; ev.type = SDL_EVENT_KEY_DOWN; ev.key.key = key; SDL_PushEvent(&ev); }
    if (++presented == burst_at && burst_left_ == 0) {          // automatic burst (tests, reproducible captures)
        SDL_Event ev{}; ev.type = SDL_EVENT_KEY_DOWN; ev.key.key = SDLK_F9; SDL_PushEvent(&ev);
    }
    if (burst_left_ > 0 && rgba) {                           // F9 burst: every displayed image, as presented
        // Copied to memory only (writing PNGs here would slow the very frames being measured).
        burst_imgs_.emplace_back(rgba, rgba + std::size_t(w) * std::size_t(h));
        burst_w_ = w; burst_h_ = h;
        if (--burst_left_ == 0) {
            for (std::size_t k = 0; k < burst_imgs_.size(); k++) {
                char f[32]; std::snprintf(f, sizeof f, "f%02zu.png", k);
                write_png((std::filesystem::path(burst_dir_) / f).string(), burst_imgs_[k].data(), burst_w_, burst_h_);
            }
            burst_imgs_.clear();
            std::fprintf(stderr, "[sdl] burst capture complete: %s\n", burst_dir_.c_str());
        }
    }
    if (!renderer_ || !rgba) { pump(); return; }                // attached to another renderer's window
    if (settings().anti_aliasing) { smooth_edges(rgba, w, h, post_); rgba = post_.data(); }
    SDL_UpdateTexture(TEX, nullptr, rgba, w * 4);
    SDL_SetRenderDrawColor(REN, 0, 0, 0, 255);
    SDL_RenderClear(REN);
    SDL_RenderTexture(REN, TEX, nullptr, nullptr);
    SDL_RenderPresent(REN);
    pump();
}

void SdlPlatform::pump() {
    // The mouse cursor hides once the mouse has not moved for a second, and comes
    // back as soon as it moves, clicks or scrolls.
    static std::uint64_t mouse_seen = SDL_GetTicks();
    static bool cursor_hidden = false;
    auto mouse_used = [&] {
        mouse_seen = SDL_GetTicks();
        if (cursor_hidden) { SDL_ShowCursor(); cursor_hidden = false; }
    };
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (event_observer) event_observer(&e);
        switch (e.type) {
        case SDL_EVENT_QUIT: quit_ = true; break;
        case SDL_EVENT_MOUSE_MOTION:
        case SDL_EVENT_MOUSE_WHEEL:
        case SDL_EVENT_MOUSE_BUTTON_UP: mouse_used(); break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:                  // bug reports: where the user points
            mouse_used();
            if (window_) {
                int ww = 0, wh = 0;
                SDL_GetWindowSize(WIN, &ww, &wh);
                if (ww > 0 && wh > 0) clicks_.push_back({int(e.button.x * 480.0f / float(ww)), int(e.button.y * 272.0f / float(wh))});
            }
            break;
        case SDL_EVENT_KEY_DOWN: {
            const bool dbg = settings().debug_mode != 0;
            if (e.key.key == SDLK_ESCAPE && !e.key.repeat && menu_available_) menu_req_ = true;   // the overlay (ALJIBAXC_OVERLAY=1); END GAME quits
            // The F keys are debug tools: only with debug mode on (settings.ini [debug] debug_mode=1).
            if (dbg && e.key.key == SDLK_F1 && !e.key.repeat && menu_available_) menu_req_ = true;
            if (dbg && e.key.key == SDLK_F11) dump_req_ = true;
            if (dbg && e.key.key == SDLK_F4 && !e.key.repeat) debug_toggle_ = true;   // debug mode: the overlay (settings [debug] debug_mode=1)
            if (dbg && e.key.key == SDLK_F5 && !e.key.repeat) debug_pause_ = true;    // debug mode: pause, then step (SettingsMenu::debug_pause)
            if (dbg && e.key.key == SDLK_F12) report_req_ = true;   // bug report: clip, frame log, captures, clicks
            if (e.key.key == SDLK_RETURN && (e.key.mod & SDL_KMOD_ALT)) {   // Alt+Enter: windowed <-> borderless
                settings().window_mode = settings().window_mode == 0 ? 1 : 0;
                save_settings();
                apply_display_settings();
                std::fprintf(stderr, "[settings] window mode %s\n", settings().window_mode ? "borderless fullscreen" : "windowed");
            }
            if (dbg && e.key.key == SDLK_F9 && burst_left_ == 0) {   // burst: the next 60 displayed images
                for (unsigned k = 0;; ++k) {
                    char d[32]; std::snprintf(d, sizeof d, "burst_%03u", k);
                    std::error_code ec;
                    const auto dir = captures_dir() / d;
                    if (!std::filesystem::exists(dir, ec)) { std::filesystem::create_directories(dir, ec); burst_dir_ = dir.string(); break; }
                }
                burst_left_ = 60;
                std::fprintf(stderr, "[sdl] burst capture: next 60 images into %s\n", burst_dir_.c_str());
            }
            if (dbg && e.key.key == SDLK_F12 && last_) {
                std::string name;
                for (;; ++shots_) {                                  // next free number in captures/
                    char file[64]; std::snprintf(file, sizeof file, "screenshot_%03u.png", shots_);
                    name = (captures_dir() / file).string();
                    std::error_code ec;
                    if (!std::filesystem::exists(name, ec)) break;
                }
                write_png(name, last_, last_w_, last_h_);
                std::fprintf(stderr, "[sdl] saved %s\n", name.c_str());
            }
            }
            break;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:                    // the menu: Guide, or Back and Start together
            if (auto *pad = static_cast<SDL_Gamepad *>(open_pad(e.gbutton.which)); pad && menu_available_) {
                const bool back = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_BACK), start = SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START);
                if (e.gbutton.button == SDL_GAMEPAD_BUTTON_GUIDE || (back && start)) menu_req_ = true;
            }
            // Without reaching for the keyboard: both sticks pressed in (L3 + R3) = F12 (a bug
            // report; the game has no use for them), Back with both shoulder buttons = F11
            // (a frame dump). Only the press that completes the pair counts.
            if (auto *pad = static_cast<SDL_Gamepad *>(open_pad(e.gbutton.which))) {
                const auto held = [&](SDL_GamepadButton b) { return SDL_GetGamepadButton(pad, b); };
                const auto b = SDL_GamepadButton(e.gbutton.button);
                if ((b == SDL_GAMEPAD_BUTTON_LEFT_STICK || b == SDL_GAMEPAD_BUTTON_RIGHT_STICK) &&
                    held(SDL_GAMEPAD_BUTTON_LEFT_STICK) && held(SDL_GAMEPAD_BUTTON_RIGHT_STICK) && settings().debug_mode != 0) report_req_ = true;
                if ((b == SDL_GAMEPAD_BUTTON_BACK || b == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER || b == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) &&
                    held(SDL_GAMEPAD_BUTTON_BACK) && held(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER) && held(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER) && settings().debug_mode != 0) dump_req_ = true;
            }
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            gamepad_plugged(e.gdevice.which);
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            gamepad_unplugged(e.gdevice.which);
            break;
        default: break;
        }
    }
    if (!cursor_hidden && SDL_GetTicks() - mouse_seen > 1000u) { SDL_HideCursor(); cursor_hidden = true; }
}

void SdlPlatform::device_event(const void *event) {
    const SDL_Event &e = *static_cast<const SDL_Event *>(event);
    if (e.type == SDL_EVENT_GAMEPAD_ADDED) gamepad_plugged(e.gdevice.which);
    if (e.type == SDL_EVENT_GAMEPAD_REMOVED) gamepad_unplugged(e.gdevice.which);
}

// One gamepad plays the game, the first; with two players on this machine (local_coop.cpp)
// every one is opened, and who plays with which is settled in the lobby.
void SdlPlatform::gamepad_plugged(std::uint32_t id) {
    if (open_pad(id) || (!pads_.empty() && !local_coop_enabled())) return;
    if (SDL_Gamepad *pad = SDL_OpenGamepad(id)) {
        pads_.push_back(pad);
        if (local_coop_enabled()) std::fprintf(stderr, "[local2p] gamepad %u: %s\n", id, SDL_GetGamepadName(pad));
    }
}

void SdlPlatform::gamepad_unplugged(std::uint32_t id) {
    if (void *pad = open_pad(id)) {
        SDL_CloseGamepad(static_cast<SDL_Gamepad *>(pad));
        std::erase(pads_, pad);
    }
}

void *SdlPlatform::open_pad(std::uint32_t id) const {
    for (void *p : pads_) if (SDL_GetGamepadID(static_cast<SDL_Gamepad *>(p)) == id) return p;
    return nullptr;
}

namespace {
enum : std::uint32_t { SELECT = 0x1, START = 0x8, UP = 0x10, RIGHT = 0x20, DOWN = 0x40, LEFT = 0x80,
               R3 = 0x4,   // a DualShock 3 on a PSP Go
               L = 0x100, R = 0x200, TRIANGLE = 0x1000, CIRCLE = 0x2000, CROSS = 0x4000, SQUARE = 0x8000 };
// Keyboard: WASD the d-pad, I/J/K/L the face buttons (as they sit on the
// pad), U/O the shoulders, Enter/Space Start/Select; the arrow keys are the
// analog stick (keyboard_stick()).
std::uint32_t keyboard_buttons() {
    const bool *k = SDL_GetKeyboardState(nullptr);
    std::uint32_t b = 0;
    if (k[SDL_SCANCODE_W]) b |= UP;
    if (k[SDL_SCANCODE_S]) b |= DOWN;
    if (k[SDL_SCANCODE_A]) b |= LEFT;
    if (k[SDL_SCANCODE_D]) b |= RIGHT;
    if (k[SDL_SCANCODE_K]) b |= CROSS;
    if (k[SDL_SCANCODE_L]) b |= CIRCLE;
    if (k[SDL_SCANCODE_J]) b |= SQUARE;
    if (k[SDL_SCANCODE_I]) b |= TRIANGLE;
    if (k[SDL_SCANCODE_U]) b |= L;
    if (k[SDL_SCANCODE_O]) b |= R;
    if (k[SDL_SCANCODE_RETURN]) b |= START;
    if (k[SDL_SCANCODE_SPACE]) b |= SELECT;
    return b;
}
constexpr struct { SDL_GamepadButton g; std::uint32_t p; } kGamepadMap[] = {
        {SDL_GAMEPAD_BUTTON_SOUTH, CROSS}, {SDL_GAMEPAD_BUTTON_EAST, CIRCLE}, {SDL_GAMEPAD_BUTTON_WEST, SQUARE},
        {SDL_GAMEPAD_BUTTON_NORTH, TRIANGLE}, {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, L}, {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, R},
        {SDL_GAMEPAD_BUTTON_START, START}, {SDL_GAMEPAD_BUTTON_BACK, SELECT}, {SDL_GAMEPAD_BUTTON_DPAD_UP, UP},
        {SDL_GAMEPAD_BUTTON_DPAD_DOWN, DOWN}, {SDL_GAMEPAD_BUTTON_DPAD_LEFT, LEFT}, {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, RIGHT}};
std::uint32_t g_virtual_keys = 0;       // virtual_pads()
std::uint32_t gamepad_buttons(SDL_Gamepad *pad) {
    std::uint32_t b = 0;
    for (auto &m : kGamepadMap) if (SDL_GetGamepadButton(pad, m.g)) b |= m.p;
    return b;
}
void gamepad_stick(SDL_Gamepad *pad, std::uint8_t &lx, std::uint8_t &ly) {
    auto conv = [](std::int16_t v) { return std::uint8_t(std::clamp((int(v) + 32768) >> 8, 0, 255)); };
    lx = conv(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX));
    ly = conv(SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY));
}
// The arrow keys push the stick all the way (they win over the gamepad's stick).
void keyboard_stick(std::uint8_t &lx, std::uint8_t &ly) {
    const bool *k = SDL_GetKeyboardState(nullptr);
    const int kx = int(k[SDL_SCANCODE_RIGHT]) - int(k[SDL_SCANCODE_LEFT]);
    const int ky = int(k[SDL_SCANCODE_DOWN]) - int(k[SDL_SCANCODE_UP]);
    if (kx) lx = kx > 0 ? 255 : 0;
    if (ky) ly = ky > 0 ? 255 : 0;
}
}  // namespace

// The devices that are no gamepad, as CoopSeats counts them (SDL numbers gamepads from 1 up).
constexpr std::uint32_t kKeyboard = ~0u, kTouch = ~0u - 1u;

std::uint32_t SdlPlatform::device_buttons(std::uint32_t id) const {
    if (id == kKeyboard) return keyboard_buttons() | g_virtual_keys;
#ifdef __ANDROID__
    if (id == kTouch) return core::android::touch_buttons();   // the on-screen touch controls (TouchControls.kt)
#endif
    void *pad = id ? open_pad(id) : nullptr;
    return pad ? gamepad_buttons(static_cast<SDL_Gamepad *>(pad)) : 0u;
}

void SdlPlatform::device_stick(std::uint32_t id, std::uint8_t &lx, std::uint8_t &ly) const {
    if (id == kKeyboard) keyboard_stick(lx, ly);
    else if (void *pad = id ? open_pad(id) : nullptr) gamepad_stick(static_cast<SDL_Gamepad *>(pad), lx, ly);
}

// One player: every device in use. Two: the one player 1 has.
std::uint32_t SdlPlatform::buttons(std::uint32_t frame) {
    virtual_pads(frame);
    std::vector<CoopSeats::Device> devices{{kKeyboard, device_buttons(kKeyboard)}};
#ifdef __ANDROID__
    devices.push_back({kTouch, device_buttons(kTouch)});
#endif
    for (void *p : pads_) devices.push_back({SDL_GetGamepadID(static_cast<SDL_Gamepad *>(p)), gamepad_buttons(static_cast<SDL_Gamepad *>(p))});
    std::uint32_t b = 0;
    if (local_coop_enabled()) {
        seats_.update(devices, frame);
        for (int p = 0; p < 2; p++) {
            const std::uint32_t id = seats_.seat(p);
            if (id == told_[p]) continue;
            told_[p] = id;
            void *pad = id ? open_pad(id) : nullptr;
            std::fprintf(stderr, "[local2p] v%u player %d: %s (%u)\n", frame, p + 1, pad ? SDL_GetGamepadName(static_cast<SDL_Gamepad *>(pad))
                         : id == kKeyboard ? "the keyboard" : id == kTouch ? "the touch controls" : "no device", id);
        }
    }
    for (const auto &d : devices) if (!seats_.on() || d.id == seats_.seat(0)) b |= d.held;
    if (sotn_debug_menu_ && settings().debug_mode != 0)
        for (void *p : pads_) {                         // not with L3: both together are the bug report (pump)
            auto *pad = static_cast<SDL_Gamepad *>(p);
            if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_RIGHT_STICK) && !SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_LEFT_STICK)) b |= R3;
        }
    suppressed_ &= b;                                   // released buttons count again
    return b & ~suppressed_;
}

void SdlPlatform::sticks(std::uint8_t &lx, std::uint8_t &ly) {
    lx = ly = 128;
    if (seats_.on()) { device_stick(seats_.seat(0), lx, ly); return; }
    int farthest = -1;                                  // of several gamepads, the stick that is pushed
    for (void *p : pads_) {
        std::uint8_t x = 128, y = 128;
        gamepad_stick(static_cast<SDL_Gamepad *>(p), x, y);
        const int push = std::max(std::abs(int(x) - 128), std::abs(int(y) - 128));
        if (push > farthest) { farthest = push; lx = x; ly = y; }
    }
    keyboard_stick(lx, ly);
}

std::uint32_t SdlPlatform::buttons2() { return seats_.on() ? device_buttons(seats_.seat(1)) : 0u; }
void SdlPlatform::sticks2(std::uint8_t &lx, std::uint8_t &ly) {
    lx = ly = 128;
    if (seats_.on()) device_stick(seats_.seat(1), lx, ly);
}
void SdlPlatform::coop(bool on) { if (on) seats_.begin(); else seats_.end(); }
bool SdlPlatform::coop_joined() { return seats_.on() && seats_.seat(1) != 0; }
void SdlPlatform::coop_leave() { seats_.leave(1); }

// ALJIBAXC_VIRTUAL_PADS="PAD:FROM-TO:BUTTONS,..." (diagnostics): SDL gamepads that no one
// holds, to test what --press goes around. PAD 1, 2...: made at the start; 0: the keyboard.
// FROM and TO are vblanks, BUTTONS the PSP's bits in hex; 0 unplugs the gamepad at FROM.
void SdlPlatform::virtual_pads(std::uint32_t frame) {
    struct Press { unsigned pad, from, to, buttons; };
    static std::vector<Press> presses;
    static std::vector<SDL_JoystickID> ids;
    static bool started = false;
    if (!started) {
        started = true;
        const char *e = std::getenv("ALJIBAXC_VIRTUAL_PADS");
        for (Press p{}; e && std::sscanf(e, "%u:%u-%u:%x", &p.pad, &p.from, &p.to, &p.buttons) == 4;) {
            if (p.pad <= 8) presses.push_back(p);
            e = std::strchr(e, ',');
            if (e) e++;
        }
        unsigned count = 0;
        for (const Press &p : presses) count = std::max(count, p.pad);
        if (count) SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");     // a test's window has no focus
        for (unsigned i = 0; i < count; i++) {
            SDL_VirtualJoystickDesc d;
            SDL_INIT_INTERFACE(&d);
            const std::string name = "virtual gamepad " + std::to_string(i + 1);
            d.type = SDL_JOYSTICK_TYPE_GAMEPAD; d.naxes = SDL_GAMEPAD_AXIS_COUNT; d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
            d.name = name.c_str();
            ids.push_back(SDL_AttachVirtualJoystick(&d));
            if (!ids.back()) std::fprintf(stderr, "[sdl] %s: %s\n", name.c_str(), SDL_GetError());
        }
    }
    if (presses.empty()) return;
    g_virtual_keys = 0;
    std::vector<std::uint32_t> held(ids.size());
    for (const Press &p : presses) {
        if (frame < p.from) continue;
        if (p.pad && !p.buttons && ids[p.pad - 1]) { SDL_DetachVirtualJoystick(ids[p.pad - 1]); ids[p.pad - 1] = 0; }
        if (frame <= p.to) (p.pad ? held[p.pad - 1] : g_virtual_keys) |= p.buttons;
    }
    for (std::size_t i = 0; i < ids.size(); i++)
        if (void *pad = ids[i] ? open_pad(ids[i]) : nullptr)
            for (const auto &m : kGamepadMap)
                SDL_SetJoystickVirtualButton(SDL_GetGamepadJoystick(static_cast<SDL_Gamepad *>(pad)), m.g, (held[i] & m.p) != 0);
    SDL_UpdateJoysticks();
}

}  // namespace aljibaxc

namespace aljibaxc {
// Asks the user for the disc image (portable start without --iso). Empty if cancelled.
std::string pick_disc_image() {
    if (!SDL_WasInit(SDL_INIT_VIDEO) && !SDL_Init(SDL_INIT_VIDEO)) return {};
    struct State { bool done = false; std::string path; } st;
    static const SDL_DialogFileFilter filters[] = {{"PSP disc image (*.iso)", "iso;ISO"}};
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, "AljibaXC",
                             "Please choose your game disc image (.iso).\n"
                             "It is remembered for the next start (settings.ini).", nullptr);
    const std::string start = app_dir().string();
    SDL_ShowOpenFileDialog([](void *u, const char *const *files, int) {
        auto *s = static_cast<State *>(u);
        if (files && files[0]) s->path = files[0];
        s->done = true;
    }, &st, nullptr, filters, 1, start.c_str(), false);
    while (!st.done) { SDL_PumpEvents(); SDL_Delay(10); }
    return st.path;
}
void show_error_box(const std::string &text) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "AljibaXC", text.c_str(), nullptr);
}
}  // namespace aljibaxc
