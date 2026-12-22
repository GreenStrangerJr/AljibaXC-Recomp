// SPDX-License-Identifier: GPL-2.0-or-later
// Rondo of Blood (PCE.ELF): faults of the PSP port itself, not of the recompilation,
// put right by writing the game's own variables once per vblank. PCE.ELF is the PC Engine
// game converted to native code, with an ATRAC3 player in place of the CD.
// Addresses and measurements: docs/RESEARCH.md, "Rondo of Blood: fades, room changes, CD".
//
// 1. Music fades. The player's per-frame update (0x089825E8) computes a fade out as
//    start + remaining/duration * (target - start): from silence up to full volume, then
//    it pauses or stops. The two ends are swapped as a fade begins, so the same formula
//    goes down. A pause then leaves the volume at 0, where the game expects it unchanged:
//    it is put back once the player is paused, or at once when the music resumes.
//    ALJIBAXC_RONDO_FADE=0: as the port does it.
// 2. Cuts between rooms. The PC Engine cleared the screen and stayed black for a moment;
//    the port does it all in one frame, and shows the old room in the new one's colours
//    for four more. FRAME (0x08829E5C) can repeat itself without running the game (a flag
//    nothing sets), and has a black overlay for the game's picture; both are used here.
//    Doors that scroll do not clear the screen and are left alone.
//    ALJIBAXC_RONDO_ROOM_BLACK=N: N vblanks of black (10); 0: none.
// 3. Scenes ahead of their music. Starting a CD track held the PC Engine until it played.
//    The port returns at once and loads the file while the scene goes on (13 vblanks in the
//    intro). FRAME repeats until the track plays. Stage music (looping) and the short jingles
//    (bgm/BGM_*) are not waited for. ALJIBAXC_RONDO_CD_WAIT=0: no waiting.
// 4. The prologue ahead of its music. The PC Engine went black between two shots to load the
//    next one from the CD, and the music, a CD track, played on; the port cuts at once and is
//    2.5 seconds early by the last shot (Richter's Item Crash). Each shot is held back, in
//    black, by what the PC Engine took, measured shot by shot against the same music.
//    ALJIBAXC_RONDO_SCENE_LOADS=0: no loading times.
#include "rondo_fixes.hpp"
#include "kernel.hpp"
#include "release.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace aljibaxc {
namespace {

// The European addresses; the US program is the same code with its data moved.
struct Addresses {
    std::uint32_t mode, submode, script;             // the PC Engine's zero page: $30, $31, $7A (16 bits)
    std::uint32_t fade_left, fade_length;            // the overlay's alpha is (length - left) * 256 / length
    std::uint32_t keep_picture;                      // frames the old picture is kept; set as the screen is cleared
    std::uint32_t repeat;                            // FRAME runs again while this is not 0
    std::uint32_t sound;                             // the object that holds the fade
    std::uint32_t path, request, volume, flags, state, volume_changed;   // the ATRAC3 player
};
constexpr std::uint32_t kUsPicture = 0x7D80, kUsSound = 0x7DC8, kUsPlayer = 0x7DC0;
constexpr Addresses kEurope{0x08CF7230, 0x08CF7231, 0x08CF727A, 0x096CC104, 0x096CC108, 0x096CC134, 0x096CC13C,
                            0x09727E78, 0x09728CCC, 0x09728FDC, 0x09728FE8, 0x09728FF0, 0x09728FF4, 0x09728FF5};
constexpr Addresses kUsa{kEurope.mode - kUsPicture, kEurope.submode - kUsPicture, kEurope.script - kUsPicture, kEurope.fade_left - kUsPicture,
                         kEurope.fade_length - kUsPicture, kEurope.keep_picture - kUsPicture, kEurope.repeat - kUsPicture,
                         kEurope.sound - kUsSound, kEurope.path - kUsPlayer, kEurope.request - kUsPlayer,
                         kEurope.volume - kUsPlayer, kEurope.flags - kUsPlayer, kEurope.state - kUsPlayer,
                         kEurope.volume_changed - kUsPlayer};

constexpr std::uint32_t kFadeFrom = 0x57C, kFadeTo = 0x580, kFadeLength = 0x584, kFadeLeft = 0x588, kFadeKind = 0x58C;
constexpr std::uint32_t kFadeStop = 2, kFadePause = 3;                 // kFadeKind: fade out, then stop or pause
constexpr std::uint32_t kPlay = 1, kLoop = 2, kPaused = 4;             // the player's flags
constexpr std::uint32_t kPlaying = 0x0F;                               // its state; 1 to 0x0E: opening and loading
constexpr std::uint32_t kModeStage = 5, kModeScene = 0x0A;
constexpr std::uint32_t kPictureKept = 4;                              // keep_picture as the screen is cleared
constexpr unsigned kPauseSettles = 10;                                 // vblanks; queued sound is out by then
constexpr unsigned kUnseenFrames = 4;
constexpr unsigned kLongestWait = 120;                                 // vblanks, for a track that never starts

// The prologue (bgm/CD_004): the script's frame at each cut, and the vblanks the PC Engine
// took to load the shot, beyond the 4 for which the port keeps the old picture.
struct ShotLoad { std::uint16_t frame, vblanks; };
constexpr char kPrologueTrack[] = "bgm/CD_004";
constexpr unsigned kPrologueStart = 10;                                // from the track playing to its first note
constexpr ShotLoad kPrologueLoads[] = {
    {176, 1}, {576, 10}, {960, 2}, {1248, 5}, {1512, 4}, {1552, 4}, {1592, 4}, {1632, 4}, {1808, 14}, {2016, 2},
    {2080, 6}, {2208, 10}, {2560, 45}, {2640, 8}, {2800, 4}, {2960, 4}, {3024, 4}, {3184, 6}, {3248, 8}};

class RondoFixes {
public:
    RondoFixes(psprecomp::GuestMemory &memory, const Addresses &addresses) : m_(memory), a_(addresses) {
        const auto number = [](const char *text, int otherwise) { return text ? std::atoi(text) : otherwise; };
        fade_on_ = number(std::getenv("ALJIBAXC_RONDO_FADE"), 1) != 0;
        cd_wait_on_ = number(std::getenv("ALJIBAXC_RONDO_CD_WAIT"), 1) != 0;
        scene_loads_on_ = number(std::getenv("ALJIBAXC_RONDO_SCENE_LOADS"), 1) != 0;
        const int black = number(std::getenv("ALJIBAXC_RONDO_ROOM_BLACK"), 10);
        room_black_ = black > 0 ? unsigned(black) : 0u;
    }

    void vblank() {
        if (fade_on_) music_fade();
        const bool room = room_change();
        const bool wait = cd_wait_on_ && track_loading();
        const bool scene = scene_loads_on_ && shot_loading(wait);
        // The game runs again a little before the picture shows: a room's first frame has no sprites yet.
        repeat_frame((room && black_left_ > kUnseenFrames) || (scene && scene_left_ > kUnseenFrames) || wait);
        overlay(room || scene);
    }

private:
    void music_fade() {
        const std::uint32_t from = a_.sound + kFadeFrom, to = a_.sound + kFadeTo;
        const std::uint32_t kind = m_.load8(a_.sound + kFadeKind), flags = m_.load32(a_.flags);
        const bool out = kind == kFadeStop || kind == kFadePause;
        // Only a fade the port has just set up runs to 0 from something.
        if (out && m_.load32(to) == 0u && std::int32_t(m_.load32(from)) > 0) {
            full_ = m_.load32(from);
            m_.store32(from, 0u); m_.store32(to, full_);
            restore_ = kind == kFadePause; paused_for_ = 0; still_for_ = 0;
            left_ = m_.load32(a_.sound + kFadeLeft);
            log("music fade", full_);
        } else if (kind == kFadeStop && m_.load8(a_.state) == kPlaying && full_) {
            // Leaving a stage: the game waits 30 vblanks for the fade without running its update.
            const std::uint32_t left = m_.load32(a_.sound + kFadeLeft), length = m_.load32(a_.sound + kFadeLength);
            still_for_ = left == left_ ? still_for_ + 1u : 0u; left_ = left;
            if (still_for_ > 1u && length) set_volume(still_for_ < length ? full_ - full_ / length * still_for_ : 0u);
        }
        if (!restore_ || out) return;
        // The fade is over. Not paused and not at 0: a new track has set its own volume.
        if (m_.load32(a_.volume) != 0u || (flags & (kPlay | kPaused)) == 0u) { restore_ = false; return; }
        paused_for_ = flags & kPaused ? paused_for_ + 1u : kPauseSettles;
        if (paused_for_ >= kPauseSettles) { set_volume(full_); restore_ = false; }
    }

    // True while the picture is to be black. The rooms change in stage states 2 (over an
    // edge) and 3 (through a door), which end in state 1 one frame later.
    bool room_change() {
        const std::uint32_t before = submode_;
        const bool stage = m_.load8(a_.mode) == kModeStage;
        submode_ = m_.load8(a_.submode);
        if (!stage) { black_left_ = 0; return false; }
        if (black_left_) return --black_left_ != 0u;
        if (!room_black_ || (before != 2u && before != 3u) || submode_ != 1u || !m_.load32(a_.keep_picture)) return false;
        black_left_ = room_black_;
        log("room change, black for", room_black_);
        return true;
    }

    // True while the prologue's picture is to be black: a shot is loading.
    bool shot_loading(bool track_loads) {
        const std::uint32_t before = kept_;
        kept_ = m_.load32(a_.keep_picture);
        if (m_.load8(a_.mode) != kModeScene || !track_is(kPrologueTrack)) { scene_left_ = 0; opening_ = false; return false; }
        if (track_loads) { opening_ = true; return true; }
        if (scene_left_) return --scene_left_ != 0u;
        unsigned loads = 0;
        if (opening_) loads = kPrologueStart;
        else if (kept_ == kPictureKept && before != kPictureKept) {
            const std::uint32_t frame = m_.load8(a_.script) | std::uint32_t(m_.load8(a_.script + 1u)) << 8;
            for (const ShotLoad &shot : kPrologueLoads) if (shot.frame == frame) loads = shot.vblanks;
            log(loads ? "shot loads, script frame" : "unknown shot, script frame", frame);
        }
        opening_ = false;
        if (!loads) return false;
        scene_left_ = loads + kUnseenFrames;
        return true;
    }

    bool track_loading() {
        const std::uint32_t flags = m_.load32(a_.flags), state = m_.load8(a_.state);
        const bool loading = m_.load32(a_.request) != 0u || (state != 0u && state < kPlaying);
        if (!loading || (flags & (kPlay | kLoop | kPaused)) != kPlay || track_is("bgm/BGM_")) { waited_ = 0; return false; }
        if (waited_ >= kLongestWait) return false;
        if (waited_++ == 0u) log("waiting for a CD track, state", state);
        return true;
    }

    // The path has the voice language's folder in front: "jp/bgm/CD_004.at3", "eng/bgm/CD_004.at3".
    // "eng" is as long as "bgm": the name decides, not the length.
    bool track_is(const char *start) const {
        std::uint32_t at = a_.path;
        const bool folder = m_.load8(at) != 'b' || m_.load8(at + 1u) != 'g' || m_.load8(at + 2u) != 'm';
        for (std::uint32_t i = 0; folder && i < 4u; i++)
            if (m_.load8(a_.path + i) == '/') { at += i + 1u; break; }
        for (std::uint32_t i = 0; start[i]; i++)
            if (m_.load8(at + i) != std::uint8_t(start[i])) return false;
        return true;
    }

    void repeat_frame(bool on) {
        if (on == repeating_) return;
        repeating_ = on;
        m_.store32(a_.repeat, on ? 1u : 0u);
    }

    void overlay(bool on) {
        if (!on && !covered_) return;
        covered_ = on;                               // 255/256 of the way: opaque. FRAME counts fade_left down.
        m_.store32(a_.fade_left, on ? 1u : 0u);
        m_.store32(a_.fade_length, on ? 256u : 0u);
    }

    void set_volume(std::uint32_t volume) { m_.store32(a_.volume, volume); m_.store8(a_.volume_changed, 1u); }

    static void log(const char *what, std::uint32_t value) {
        static unsigned lines = 0;
        if (++lines <= 80u) std::fprintf(stderr, "[rondo] v%u %s %u\n", kernel().vcount(), what, value);
    }

    psprecomp::GuestMemory &m_;
    const Addresses &a_;
    bool fade_on_ = true, cd_wait_on_ = true, scene_loads_on_ = true, opening_ = false, restore_ = false, repeating_ = false, covered_ = false;
    std::uint32_t full_ = 0, left_ = 0, submode_ = 0, kept_ = 0;
    unsigned room_black_ = 10, black_left_ = 0, scene_left_ = 0, waited_ = 0, paused_for_ = 0, still_for_ = 0;
};

} // namespace

void rondo_fixes_install(psprecomp::Runtime &rt) {
    static RondoFixes fixes(rt.memory(), current_release().code == Release::Usa ? kUsa : kEurope);
    kernel().add_vblank_hook([] { fixes.vblank(); });
}

} // namespace aljibaxc
