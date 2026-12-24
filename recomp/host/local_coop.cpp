// SPDX-License-Identifier: GPL-2.0-or-later
// BOSS RUSH for two players on one machine: a prototype, off unless ALJIBAXC_LOCAL2P=1.
// European BOOT.BIN only (the code addresses below have no US counterpart in release.cpp).
//
// The game's own two-player rush runs over ad hoc: each PSP simulates its own player and
// is told where the other one is. Here one game plays both. docs/RESEARCH.md, "BOSS RUSH
// for two", has the addresses. What is done, all of it from outside the generated code:
//
//  - The lobby. COOP (the game's HOST) in the BOSS RUSH menu skips the
//    network and goes on to the course as the host of a two-player session.
//  - The partner. The game's receive buffer gets the few messages it waits for (the
//    partner's character, "confirmed", "ready", "at the exit"). The PDP socket id stays 0,
//    so the game's own packet pump only clears its buffers. The two block transfers of the
//    lobby and the stages (PTP) succeed in hle_system.cpp.
//  - Player 2. "Is the local player" (+0x466) is set for the second player too, so the game
//    runs its input, moves and hits. That code reads player 1's globals (health, hearts,
//    sub-weapon, pad, the player pointers), so player 2's are put there while it runs, for
//    its update and for what it picks up, and taken out again after.
//
// Who plays with what (coop_seats.hpp): player 1 keeps the device that chose COOP. Player 2,
// the other character, is the next device that presses a button; the character screen waits
// for it (the game waits for the partner's "confirmed") and shows JOIN IN! in the place of
// player 2's name until then. The back button there gives the seat back.
// Known limits: the camera follows player 1; either player's death ends the rush (the
// game's rule); --record does not keep player 2's input.
#include "local_coop.hpp"
#include "backends.hpp"
#include "kernel.hpp"
#include "native_menu.hpp"
#include "release.hpp"
#include "settings.hpp"
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>

namespace aljibaxc {

std::uint32_t stick_as_buttons(std::uint8_t lx, std::uint8_t ly);   // hle_av.cpp

namespace {

using psprecomp::AllegrexContext;
using psprecomp::GuestMemory;
using psprecomp::Runtime;

constexpr std::uint32_t kBase = 0x08804000;
// Functions
constexpr std::uint32_t kPlayerInit = kBase + 0x82720;      // (player, character): sets kPlayer1 or kPlayer2 and kIsLocal
constexpr std::uint32_t kPlayerUpdate = kBase + 0x82994;    // (player): both characters' updates end in it
constexpr std::uint32_t kPickUp = kBase + 0x848CC;          // (player, item)
constexpr std::uint32_t kPadProcess = kBase + 0x120614;     // (pad, sample): once at the start of each tick
constexpr std::uint32_t kTaskNetUpdate = kBase + 0xD5DA0;   // the BOSS RUSH menus
constexpr std::uint32_t kItemPicksUp = kBase + 0x1D4C58, kItemPicksUpAlone = kBase + 0x1D4C98;   // where kPickUp returns to
// Globals
constexpr std::uint32_t kTwoPlayers = kBase + 0x2EE474;
constexpr std::uint32_t kArea = kBase + 0x2EE47C;
constexpr std::uint32_t kRunTimer = kBase + 0x2EE494;
constexpr std::uint32_t kPad = kBase + 0x2EE8AC, kPadSize = 0x98;
constexpr std::uint32_t kTaskManager = kBase + 0x2EE950, kTaskGameVtable = kBase + 0x2EC5BC;
constexpr std::uint32_t kPlayer1 = kBase + 0x2EF624, kPlayer2 = kBase + 0x2EF628;
constexpr std::uint32_t kHealth = kBase + 0x3F5A28, kHearts = kBase + 0x3F5A2A;   // a byte for each player
constexpr std::uint32_t kSubweapon = kBase + 0x3F5A2C;                            // one byte: the local player's
constexpr std::uint32_t kNetError = kBase + 0x486E74, kNetState = kBase + 0x486ED4, kNetEvents = kBase + 0x486ED8;
constexpr std::uint32_t kIsHost = kBase + 0x486EE0;
constexpr std::uint32_t kPartnerName = kBase + 0x486F3A, kPartnerNameLength = kBase + 0x486F44;   // letters as native_menu_name has them
constexpr std::uint32_t kCircle = 0x2000;
constexpr std::uint32_t kQuestionFade = kBase + 0x486614;   // the box with a question and Yes / No: 0 when closed
constexpr std::uint32_t kPadPressed = kPad + 0x30, kConfirmButtons = kPad + 0x38;
constexpr std::uint32_t kPlaySound = kBase + 0x7E0F4, kSoundBank = kBase + 0x4450D0, kSystemSounds = kBase + 0x2C8398;
constexpr std::uint32_t kRefused = 3;                       // of the system sounds: as for a course still locked (0xD7604)
constexpr std::uint32_t kClientEntry = 2;                   // of the BOSS RUSH menu
constexpr std::uint32_t kReceived = kBase + 0x488030, kReceivedSize = kBase + 0x2C8320, kPacketHeader = 0x1C;
// Fields
constexpr std::uint32_t kIsLocal = 0x466;                   // of a player
constexpr std::uint32_t kPosition = 0x40, kPositionCopies[] = {0x40, 0x50, 0x60, 0x2C0};   // x, y, z, 1
constexpr std::uint32_t kPlayerSize = 0x690;
constexpr std::uint32_t kState = 0x30;                      // of TaskNet
constexpr std::uint32_t kCursor = 0x38, kConfirmed = 0x40;  // of TaskNet
constexpr std::uint32_t kExitCounter = 0x118;               // of TaskGame: ticks player 1 has been at the exit
constexpr std::uint32_t kFadeIn = 0x0A, kMenu = 0x14, kAskNetwork = 0x15, kToCourse = 0x17, kCourse = 0x64, kPickFirst = 0x6F, kPickLast = 0x70;
constexpr std::uint32_t kMaxHealth = 0x5C, kMaxHearts = 99;

Runtime::RecompiledFunction g_player_init, g_player_update, g_pick_up, g_pad_process, g_net_update;
bool g_session = false;         // started from the lobby below
bool g_in_stage = false;
bool g_swapped = false;         // player 2's things are in player 1's places
bool g_in_menu = false, g_initializing = false;
bool g_joined = false;          // player 2 has a device
std::uint32_t g_character1 = 0;
std::uint8_t g_subweapon2 = 0;
float g_x1 = 0, g_y1 = 0;       // where player 1 was a tick ago
std::uint32_t g_room = ~0u, g_room_player2 = 0;
bool g_to_place = false;        // a new room, and player 1 is not in their place yet
std::uint32_t g_held2 = 0, g_repeat_wait = 0;
std::array<std::uint8_t, kPadSize> g_pad2{};

std::uint32_t get32(const std::uint8_t *p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
void put32(std::uint8_t *p, std::uint32_t v) { std::memcpy(p, &v, 4); }

// ---------------- the partner's messages, as net_recv_word (0xD5610) finds them
class Messages {
public:
    explicit Messages(GuestMemory &m) : m_(m) {}
    void add(std::uint32_t type) { m_.store32(kReceived + at_, type); at_ += 4; }
    void add(std::uint32_t type, std::uint32_t value) { add(type); m_.store32(kReceived + at_, value); at_ += 4; }
    ~Messages() { m_.store32(kReceivedSize, at_); }
private:
    GuestMemory &m_;
    std::uint32_t at_ = kPacketHeader;
};

std::uint32_t task_game(GuestMemory &m) {
    std::uint32_t t = m.load32(kTaskManager);
    for (unsigned i = 0; i < 1024 && t && m.contains(t, 0x120u); i++, t = m.load32(t + 4u))
        if (m.load32(t) == kTaskGameVtable) return t;
    return 0;
}

// ---------------- player 2's pad, as kPadProcess leaves player 1's
void read_pad2(GuestMemory &m) {
    std::uint8_t lx = 128, ly = 128;
    input().sticks2(lx, ly);
    std::uint32_t held = input().buttons2();
    held |= stick_as_buttons(lx, ly);
    const std::uint32_t pressed = held & ~g_held2;
    g_held2 = held;
    m.copy_out(kPad, std::span<std::uint8_t>(g_pad2));      // player 1's button map and pairs
    std::uint8_t *p = g_pad2.data();
    // The repeat: the first after +0x20 ticks without a new press, then every +0x24.
    std::uint32_t repeat = pressed;
    if (pressed) g_repeat_wait = 0;
    else if (++g_repeat_wait >= get32(p + 0x20)) { repeat |= held; g_repeat_wait -= std::min(g_repeat_wait, get32(p + 0x24)); }
    put32(p + 0x04, held); p[8] = lx; p[9] = ly;
    put32(p + 0x28, g_repeat_wait);
    put32(p + 0x2C, held); put32(p + 0x30, pressed); put32(p + 0x34, repeat);
    for (std::uint32_t k = 0; k < 6; k++) {                 // held with +0x50[k], pressed with +0x68[k]
        const std::uint32_t with = get32(p + 0x50 + 4 * k), press = get32(p + 0x68 + 4 * k);
        const bool on = (with || press) && (!with || (held & with)) && (!press || (pressed & press));
        p[0x80 + 2 * k] = on ? 1 : 0; p[0x81 + 2 * k] = 0;
    }
    put32(p + 0x8C, 0); put32(p + 0x90, 0);                 // the stick itself: the players' code does not read it
}

// The cheats of the main game (main.cpp refills player 1's). Only once the health has
// stayed put: at a stage's end the game counts it down, a step every few ticks.
void cheats2(GuestMemory &m) {
    static std::uint32_t last = 0, steady = 0;
    const std::uint32_t health = m.load8(kHealth + 1u);
    steady = health == last ? steady + 1u : 0u;
    last = health;
    if (settings().infinite_health && health && health < kMaxHealth && steady >= 60u) m.store8(kHealth + 1u, std::uint8_t(kMaxHealth));
    if (settings().infinite_hearts && health && m.load8(kHearts + 1u) < kMaxHearts) m.store8(kHearts + 1u, std::uint8_t(kMaxHearts));
}

// The stages place the local player only (the partner's messages would say where the other
// one is). In a new room, once player 1 is somewhere no step could have taken them, player 2
// goes there too. Once a room: a boss can carry player 1 off just as fast.
void follow_placing(GuestMemory &m, std::uint32_t p2) {
    constexpr float kFarthestStep = 100.0f;                 // units a tick; walking is about 6
    const std::uint32_t p1 = m.load32(kPlayer1), room = m.load32(kArea);
    if (room != g_room || p2 != g_room_player2) { g_room = room; g_room_player2 = p2; g_to_place = true; }
    if (!p1 || !m.contains(p1, kPlayerSize)) return;
    const auto coordinate = [&](std::uint32_t at) { return std::bit_cast<float>(m.load32(at)); };
    const float x = coordinate(p1 + kPosition), y = coordinate(p1 + kPosition + 4u);
    const bool placed = std::abs(x - g_x1) > kFarthestStep || std::abs(y - g_y1) > kFarthestStep;
    g_x1 = x; g_y1 = y;
    if (!placed || !g_to_place) return;
    g_to_place = false;
    for (const std::uint32_t copy : kPositionCopies)
        for (std::uint32_t i = 0; i < 16; i += 4) m.store32(p2 + copy + i, m.load32(p1 + kPosition + i));
    std::fprintf(stderr, "[local2p] v%u area %u: both players at %.0f, %.0f\n", kernel().vcount(), room, x, y);
}

void pad_process(Runtime &rt, AllegrexContext &c) {
    if (g_session && !g_swapped && c.gpr[4] == kPad) {
        auto &m = rt.memory();
        if (m.load32(kTwoPlayers) == 0) {                   // back in the BOSS RUSH menu, or left it
            g_session = g_in_stage = false;
            input().coop(false);
            std::fprintf(stderr, "[local2p] v%u session over\n", kernel().vcount());
        } else {
            if (m.load32(kQuestionFade)) native_menu_coop_labels(rt, true);    // START: END COOP?
            const std::uint32_t game = task_game(m), p2 = m.load32(kPlayer2);
            const bool in_stage = game && p2 && m.contains(p2, kPlayerSize);
            if (in_stage != g_in_stage) {
                g_in_stage = in_stage;
                g_x1 = g_y1 = 0; g_room = ~0u;
                g_held2 = ~0u;                              // what is held already is not a press
                std::fprintf(stderr, "[local2p] v%u player 2 %s\n", kernel().vcount(), in_stage ? "is in the stage" : "has left the stage");
            }
            if (!game || m.load8(kHealth + 1u) == 0) g_subweapon2 = 0;      // a new rush begins without one
            if (game) {
                Messages out(m);
                out.add(5);                                 // ready
                out.add(6, m.load32(game + kExitCounter));  // at the exit as soon as player 1 is
            }
            if (in_stage) {
                follow_placing(m, p2);
                read_pad2(m);
                cheats2(m);
            }
        }
    }
    c.pc = kPadProcess;
    g_pad_process(rt, c);
}

// ---------------- player 2 in player 1's place
struct Kept {
    std::array<std::uint8_t, kPadSize> pad;
    std::uint32_t player1, player2, timer;
    std::uint8_t subweapon;
};
void swap_bytes(GuestMemory &m, std::uint32_t a) {
    const std::uint8_t one = m.load8(a), two = m.load8(a + 1u);
    m.store8(a, two); m.store8(a + 1u, one);
}

void as_player2(Runtime &rt, AllegrexContext &c, std::uint32_t function) {
    auto &m = rt.memory();
    Kept k;
    m.copy_out(kPad, std::span<std::uint8_t>(k.pad));
    k.player1 = m.load32(kPlayer1); k.player2 = m.load32(kPlayer2);
    k.timer = m.load32(kRunTimer);
    k.subweapon = m.load8(kSubweapon);
    m.copy_in(kPad, std::span<const std::uint8_t>(g_pad2));
    m.store32(kPlayer1, k.player2); m.store32(kPlayer2, k.player1);
    m.store8(kSubweapon, g_subweapon2);
    swap_bytes(m, kHealth); swap_bytes(m, kHearts);
    g_swapped = true;
    kernel().call_guest(c, function, {c.gpr[4], c.gpr[5], c.gpr[6], c.gpr[7]}, [&rt, k](AllegrexContext &ctx, std::uint32_t v) {
        auto &mm = rt.memory();
        g_swapped = false;
        swap_bytes(mm, kHealth); swap_bytes(mm, kHearts);
        g_subweapon2 = mm.load8(kSubweapon);
        mm.store8(kSubweapon, k.subweapon);
        mm.store32(kPlayer1, k.player1); mm.store32(kPlayer2, k.player2);
        mm.store32(kRunTimer, k.timer);                     // the local player's update counts it: once a tick is enough
        mm.copy_in(kPad, std::span<const std::uint8_t>(k.pad));
        Kernel::finish(ctx, v);
    });
}

bool is_player2(Runtime &rt, const AllegrexContext &c) {
    return g_in_stage && !g_swapped && c.gpr[4] != 0 && c.gpr[4] == rt.memory().load32(kPlayer2);
}
// Before player 2's weapons exist: each remembers at its creation whether its owner is
// local (+0x44, 0xAF1A8), and enemies ignore the hits of one that is not (0x750E4).
void player_init(Runtime &rt, AllegrexContext &c) {
    if (g_session && !g_initializing) {
        const std::uint32_t player = c.gpr[4];
        g_initializing = true;
        kernel().call_guest(c, kPlayerInit, {player, c.gpr[5], c.gpr[6], c.gpr[7]}, [&rt, player](AllegrexContext &ctx, std::uint32_t v) {
            g_initializing = false;
            if (v && player == rt.memory().load32(kPlayer2)) rt.memory().store8(player + kIsLocal, 1);
            Kernel::finish(ctx, v);
        });
        return;
    }
    c.pc = kPlayerInit;
    g_player_init(rt, c);
}
void player_update(Runtime &rt, AllegrexContext &c) {
    if (is_player2(rt, c)) { as_player2(rt, c, kPlayerUpdate); return; }
    c.pc = kPlayerUpdate;
    g_player_update(rt, c);
}
// An item on the ground always names player 1 (0x1D2390): the partner's game does the
// partner's. So whoever is nearer to it gets it; the item is in s0, its position at +0x30.
bool item_is_player2s(GuestMemory &m, const AllegrexContext &c) {
    if (!g_in_stage || g_swapped || c.gpr[4] != m.load32(kPlayer1)) return false;
    if (c.gpr[31] != kItemPicksUp && c.gpr[31] != kItemPicksUpAlone) return false;
    const std::uint32_t item = c.gpr[16];
    if (!m.contains(item, 0x40u)) return false;
    const auto distance = [&](std::uint32_t player) {
        const auto f = [&](std::uint32_t at) { return std::bit_cast<float>(m.load32(at)); };
        return std::hypot(f(player + kPosition) - f(item + 0x30u), f(player + kPosition + 4u) - f(item + 0x34u));
    };
    return distance(m.load32(kPlayer2)) < distance(m.load32(kPlayer1));
}
void pick_up(Runtime &rt, AllegrexContext &c) {
    if (item_is_player2s(rt.memory(), c)) c.gpr[4] = rt.memory().load32(kPlayer2);
    if (is_player2(rt, c)) { as_player2(rt, c, kPickUp); return; }
    c.pc = kPickUp;
    g_pick_up(rt, c);
}

// ---------------- the lobby
void start_session(GuestMemory &m, std::uint32_t net) {
    m.store32(kTwoPlayers, 1);
    m.store32(kIsHost, 1);
    m.store32(kNetError, 0); m.store32(kNetState, 0);
    m.store32(kNetEvents, m.load32(kNetEvents) & ~0xE10u);  // lost, refused...: what 0xD5AC8 looks for
    m.store32(net + kState, kToCourse);                     // as the entry for one player does
    g_session = true; g_in_stage = false;
    g_character1 = 0; g_subweapon2 = 0;
    g_held2 = ~0u; g_joined = false;
    input().coop(true);
    std::fprintf(stderr, "[local2p] v%u two players on this machine\n", kernel().vcount());
}

// Player 2 on the character screen: joined or not yet, and the name.
bool partner_joined(GuestMemory &m) {
    const std::uint32_t held = input().buttons2(), pressed = held & ~g_held2;
    const bool was_in = g_joined;
    g_held2 = held;
    if (was_in && (pressed & kCircle)) input().coop_leave();        // not with the press that joined
    g_joined = input().coop_joined();
    static const std::string name = native_menu_name("PLAYER 2"), join = native_menu_name("JOIN IN!");
    const std::string &shown = g_joined || (kernel().vcount() / 40u) % 2u ? name : join;
    for (std::uint32_t i = 0; i < shown.size(); i++) m.store8(kPartnerName + i, std::uint8_t(shown[i]));
    m.store32(kPartnerNameLength, std::uint32_t(shown.size()));
    return g_joined;
}

void net_update(Runtime &rt, AllegrexContext &c) {
    auto &m = rt.memory();
    const std::uint32_t net = c.gpr[4];
    if (!g_in_menu && m.contains(net, 0xA0u)) {
        const std::uint32_t state = m.load32(net + kState);
        if (state >= kFadeIn) native_menu_coop_labels(rt, state < kCourse || m.load32(kTwoPlayers) != 0);
        if (state == kMenu && m.load32(net + kCursor) == kClientEntry && (m.load32(kPadPressed) & m.load32(kConfirmButtons))) {
            // Joining another PSP's game: nothing here can do that.
            kernel().call_guest(c, kPlaySound, {kSoundBank, kSystemSounds, kRefused, 0}, [](AllegrexContext &ctx, std::uint32_t) { Kernel::finish(ctx, 0); });
            c.gpr[8] = c.gpr[9] = c.gpr[10] = 0xFFFFFFFFu; c.gpr[11] = 0;
            m.store32(c.gpr[29], 1);
            std::fprintf(stderr, "[local2p] v%u CLIENT refused\n", kernel().vcount());
            return;
        }
        if (state == kMenu) {                               // the question about the network never shows
            g_in_menu = true;
            kernel().call_guest(c, kTaskNetUpdate, {net, c.gpr[5], c.gpr[6], c.gpr[7]}, [&rt, net](AllegrexContext &ctx, std::uint32_t v) {
                g_in_menu = false;
                if (rt.memory().load32(net + kState) == kAskNetwork) start_session(rt.memory(), net);
                Kernel::finish(ctx, v);
            });
            return;
        }
        if (g_session && state >= kPickFirst && state < kPickLast + 5u) {
            g_character1 = m.load32(net + kCursor) & 1u;
            const bool joined = state > kPickLast || partner_joined(m);     // both confirmed: too late to leave
            Messages out(m);
            if (state <= kPickLast) {
                out.add(3, 1u - g_character1);
                out.add(4, joined ? 1u : 0u);
            }
        }
    }
    c.pc = kTaskNetUpdate;
    g_net_update(rt, c);
}

} // namespace

bool local_coop_enabled() {
    static const bool on = [] { const char *e = std::getenv("ALJIBAXC_LOCAL2P"); return e && std::strcmp(e, "0") != 0; }();
    return on;
}
bool local_coop_active() { return g_session; }
std::uint32_t local_coop_partner_character() { return 1u - g_character1; }

void local_coop_install(Runtime &rt) {
    g_session = g_in_stage = g_swapped = g_in_menu = g_initializing = false;      // BOOT.BIN may be started again (the extras, the text language)
    if (!local_coop_enabled()) return;
    input().coop(false);
    if (current_release().code != Release::Europe) {
        std::fprintf(stderr, "[local2p] the European disc only\n");
        return;
    }
    const struct { std::uint32_t at; Runtime::RecompiledFunction *original, wrapper; const char *name; } hooks[] = {
        {kPlayerInit, &g_player_init, &player_init, "local2p_player_init"},
        {kPlayerUpdate, &g_player_update, &player_update, "local2p_player_update"},
        {kPickUp, &g_pick_up, &pick_up, "local2p_pick_up"},
        {kPadProcess, &g_pad_process, &pad_process, "local2p_pad"},
        {kTaskNetUpdate, &g_net_update, &net_update, "local2p_lobby"},
    };
    for (const auto &h : hooks)
        if (!(*h.original = rt.lookup_function(h.at))) {
            std::fprintf(stderr, "[local2p] no code at %08X: off\n", h.at);
            return;
        }
    for (const auto &h : hooks) rt.register_function(h.at, h.wrapper, h.name);
    std::fprintf(stderr, "[local2p] on: BOSS RUSH, COOP\n");
}

} // namespace aljibaxc
