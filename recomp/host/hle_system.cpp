// SPDX-License-Identifier: GPL-2.0-or-later
// sceUtility (savedata, message and network dialogs, system params, modules),
// scePower, sceNet / sceNetAdhoc* (no network available).
#include <optional>
#include <iterator>
#include <cstring>
#include <chrono>
#include "save_data/savedata_crypto.hpp"
#include "save_data/param_sfo.hpp"
#include "hle.hpp"
#include "paths.hpp"
#include "save_store.hpp"
#include "release.hpp"
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>
#include <functional>
#include <memory>
#include "kernel.hpp"
#include "local_coop.hpp"

namespace fs = std::filesystem;
namespace aljibaxc {
namespace {

// PSP utility dialog status: 0 none, 1 init, 2 visible, 3 quit, 4 finished.
struct Dialog {
    int status = 0;
    void init() { status = 1; }
    int get() {
        int s = status;
        if (status == 1) status = 2;
        else if (status == 4) status = 0;
        return s;
    }
    void update() { if (status == 2) status = 3; }
    void shutdown() { status = 4; }
};
Dialog g_save_dlg, g_msg_dlg, g_net_dlg;

constexpr std::uint32_t kNoData = 0x80110307;

fs::path save_dir(Runtime &rt, std::uint32_t p) {
    std::string game = guest_str(rt, p + 0x3C, 13), save = guest_str(rt, p + 0x4C, 20);
    return fs::path(config().ms_dir) / "PSP" / "SAVEDATA" / (game + save);
}

void put_used_info(Runtime &rt, std::uint32_t p, std::uint64_t bytes) {
    std::uint32_t clusters = std::uint32_t((bytes + 0x7FFF) / 0x8000);
    std::uint32_t kb = clusters * 32;
    put32(rt, p, clusters); put32(rt, p + 4, kb);
    put_str(rt, p + 8, std::to_string(kb) + " KB", 8);
    put32(rt, p + 16, kb); put_str(rt, p + 20, std::to_string(kb) + " KB", 8);
}


// PARAM.SFO as the PSP writes it for a save: sorted keys, utf8 (0x0204), int
// (0x0404) and binary (0x0004) values. Our saves are not encrypted, so the file
// hashes in SAVEDATA_FILE_LIST and SAVEDATA_PARAMS stay zero.
std::vector<std::uint8_t> make_param_sfo(Runtime &rt, std::uint32_t p, const std::string &dir_name, const std::string &file_name) {
    struct Ent { std::string key; std::uint16_t fmt; std::vector<std::uint8_t> val; std::uint32_t max; };
    auto utf8 = [](const std::string &v, std::uint32_t max) {
        std::vector<std::uint8_t> b(v.begin(), v.end()); if (b.size() >= max) b.resize(max - 1); b.push_back(0); return b;
    };
    const std::string title = guest_str(rt, p + 0x80, 0x80), stitle = guest_str(rt, p + 0x100, 0x80),
                      detail = guest_str(rt, p + 0x180, 0x400);
    // Korea runs the USA's code, which stores 5 here; Korea's own code stores 7
    // (li v0, 7 before sb v0, 0x580: docs/REGION_SUPPORT.md).
    const std::uint32_t parental =
        aljibaxc::current_release().id == aljibaxc::Release::Korea ? 7u : rt.memory().load8(p + 0x580);
    std::vector<std::uint8_t> files(3168, 0);                     // 99 entries: name[13], hash[16], pad[3]
    std::copy(file_name.begin(), file_name.begin() + std::min<std::size_t>(file_name.size(), 12), files.begin());
    std::vector<Ent> e = {
        {"CATEGORY", 0x0204, utf8("MS", 4), 4},
        {"PARENTAL_LEVEL", 0x0404, {std::uint8_t(parental), 0, 0, 0}, 4},
        {"SAVEDATA_DETAIL", 0x0204, utf8(detail, 1024), 1024},
        {"SAVEDATA_DIRECTORY", 0x0204, utf8(dir_name, 64), 64},
        {"SAVEDATA_FILE_LIST", 0x0004, files, 3168},
        {"SAVEDATA_PARAMS", 0x0004, std::vector<std::uint8_t>(128, 0), 128},
        {"SAVEDATA_TITLE", 0x0204, utf8(stitle, 128), 128},
        {"TITLE", 0x0204, utf8(title, 128), 128},
    };
    std::vector<std::uint8_t> keys, data, index;
    auto le16 = [](std::vector<std::uint8_t> &v, std::uint32_t x) { v.push_back(std::uint8_t(x)); v.push_back(std::uint8_t(x >> 8)); };
    auto le32 = [&](std::vector<std::uint8_t> &v, std::uint32_t x) { le16(v, x & 0xFFFF); le16(v, x >> 16); };
    for (auto &x : e) {
        le16(index, std::uint32_t(keys.size())); le16(index, x.fmt);
        le32(index, std::uint32_t(x.val.size())); le32(index, x.max); le32(index, std::uint32_t(data.size()));
        keys.insert(keys.end(), x.key.begin(), x.key.end()); keys.push_back(0);
        data.insert(data.end(), x.val.begin(), x.val.end()); data.resize(data.size() + (x.max - x.val.size()), 0);
    }
    while (keys.size() % 4) keys.push_back(0);
    std::vector<std::uint8_t> out;
    const std::uint32_t key_start = 20 + std::uint32_t(index.size()), data_start = key_start + std::uint32_t(keys.size());
    le32(out, 0x46535000u); le32(out, 0x00000101u); le32(out, key_start); le32(out, data_start); le32(out, std::uint32_t(e.size()));
    out.insert(out.end(), index.begin(), index.end());
    out.insert(out.end(), keys.begin(), keys.end());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

// The icon, background and sound files the game passes in (PSP file names).
void write_save_extras(Runtime &rt, std::uint32_t p, const fs::path &dir) {
    static const char *names[] = {"ICON0.PNG", "ICON1.PMF", "PIC1.PNG", "SND0.AT3"};
    for (int i = 0; i < 4; i++) {
        std::uint32_t q = p + 0x584 + std::uint32_t(i) * 16;
        std::uint32_t buf = rt.memory().load32(q), size = rt.memory().load32(q + 8);
        if (!buf || !size || size > 0x200000 || !rt.memory().contains(buf, size)) continue;
        std::vector<std::uint8_t> d(size);
        rt.memory().copy_out(buf, std::span<std::uint8_t>(d.data(), size));
        std::string error;
        if (save_store::read_file(dir / names[i]) != d && !save_store::replace_file(dir / names[i], d, false, error))
            std::fprintf(stderr, "[save] %s: %s\n", names[i], error.c_str());
    }
}

// ---- PSP save-data protection (encryption with the game's key, PARAM.SFO
// hashes), as the PSP and PPSSPP write it; the crypto is ported from
// PortableKit (pk/, MIT; CREDITS.md).
namespace sd = portablekit::savedata;

// The game's key (SceUtilitySavedataParam.key, 0x5DC) and secure version
// (0x5EC), when the request is large enough to carry them.
std::optional<sd::Block> game_key(Runtime &rt, std::uint32_t p) {
    auto &m = rt.memory();
    if (m.load32(p) < 0x5F0u) return std::nullopt;               // common.size
    sd::Block key{};
    for (std::uint32_t i = 0; i < 16u; ++i) key[i] = m.load8(p + 0x5DCu + i);
    if (sd::is_zero(key)) return std::nullopt;
    return key;
}

// The firmware's mode for a keyed save, as PPSSPP decides it: secure version
// 1/2/3 -> mode 1/3/5; otherwise by the SDK the game was built with (4 and
// later: mode 5, older: mode 3).
sd::CryptMode save_mode(Runtime &rt, std::uint32_t p) {
    const std::uint32_t secure = rt.memory().load32(p) >= 0x5F0u ? rt.memory().load32(p + 0x5ECu) : 0u;
    if (secure == 1u) return sd::CryptMode::Mode1;
    if (secure == 2u) return sd::CryptMode::Mode3;
    if (secure == 3u) return sd::CryptMode::Mode5;
    return (g_compiled_sdk_version >> 24) >= 4u ? sd::CryptMode::Mode5 : sd::CryptMode::Mode3;
}

// save-backups, next to the game; with another memory stick folder (--ms), inside that one.
fs::path backup_root() {
    const std::string &ms = config().ms_dir;
    return (ms == (app_dir() / "saves").string() ? app_dir() : fs::path(ms)) / "save-backups";
}

// A save's data file as plaintext: decrypted when PARAM.SFO says it is
// encrypted and its stored hash matches (a PSP or PPSSPP save), or when it is
// 16 bytes longer than the game's buffer (an encrypted save with odd hashes);
// otherwise as it is (DXC's older saves, saves decrypted with a PC tool, which
// often keep the encrypted flag).
std::vector<std::uint8_t> load_save_file(const fs::path &dir, const fs::path &file, std::uint32_t bufsize,
                                         const std::optional<sd::Block> &key) {
    std::vector<std::uint8_t> data = save_store::read_file(file);
    if (!key || data.size() <= sd::kEncryptedHeaderSize) return data;
    const save_store::Check known = save_store::check(data, save_store::read_file(dir / "PARAM.SFO"), file.filename().string(), key);
    const std::optional<sd::CryptMode> mode = known.mode;
    const bool hash_ok = known.hash_ok;
    const bool sized = bufsize && data.size() == std::size_t(bufsize) + sd::kEncryptedHeaderSize;
    if (!hash_ok && !sized) return data;                          // plaintext
    const sd::CryptMode use = mode.value_or(sd::CryptMode::Mode5);
    auto plain = sd::decrypt_data(data, use, &*key);
    if (!plain) return data;
    std::fprintf(stderr, "[save] %s: encrypted save (mode %d, %s), decrypted\n", file.string().c_str(), int(use),
                 hash_ok ? "hash matches" : "by size");
    return *plain;
}

// Per-game voice language (VOICE LANGUAGE: DXC / ROB / SOTN). The three programs
// share one save, and Rondo of Blood and Symphony of the Night take their voices
// from DXC's VOICE LANGUAGE byte in it (+0x25: 1 English, 0 Japanese): while one of
// them runs, the save it loads carries its own choice there, and what it saves
// gets DXC's back.
constexpr std::size_t kSaveVoice = 0x25;
int g_save_voice = -1;
int g_dxc_voice = -1;
unsigned g_saves_written = 0;
constexpr BootAddr kMainGameSave = 0x08B7411Cu;   // the save as BOOT.BIN holds and writes it (0x37011C)

void savedata(Runtime &rt, std::uint32_t p) {
    auto &m = rt.memory();
    std::uint32_t mode = m.load32(p + 0x30);
    fs::path dir = save_dir(rt, p);
    fs::path file = dir / guest_str(rt, p + 0x64, 13);
    std::uint32_t buf = m.load32(p + 0x74), bufsize = m.load32(p + 0x78), size = m.load32(p + 0x7C);
    std::uint32_t result = 0;
    std::error_code ec;
    switch (mode) {
    case 0: case 2: {                                   // (auto)load
        const auto key = game_key(rt, p);
        const std::string name = file.filename().string();
        save_store::repair(dir, name, key, backup_root());
        if (!fs::is_regular_file(file, ec) || fs::file_size(file, ec) == 0) { result = kNoData; break; }   // empty: as the sizes request says
        // PSP/PPSSPP saves (encrypted with the game's key), decrypted saves and
        // DXC's older plaintext saves all load (see load_save_file).
        const std::vector<std::uint8_t> d = load_save_file(dir, file, bufsize, key);
        save_store::keep_copy(dir, name, key, backup_root());
        if (buf && bufsize) {
            const std::size_t n = std::min<std::size_t>(d.size(), bufsize);
            m.copy_in(buf, std::span<const std::uint8_t>(d.data(), n));
            if (g_save_voice >= 0 && n > kSaveVoice) {
                g_dxc_voice = d[kSaveVoice];
                m.store8(buf + std::uint32_t(kSaveVoice), std::uint8_t(g_save_voice));
                std::fprintf(stderr, "[save] voices: %s for this game (DXC: %s)\n", g_save_voice ? "English" : "Japanese",
                             g_dxc_voice ? "English" : "Japanese");
            }
            put32(rt, p + 0x7C, std::uint32_t(n));
        }
        break;
    }
    case 1: case 3: {                                   // (auto)save
        std::vector<std::uint8_t> d(size);
        m.copy_out(buf, std::span<std::uint8_t>(d.data(), size));
        if (g_save_voice >= 0 && g_dxc_voice >= 0 && d.size() > kSaveVoice) d[kSaveVoice] = std::uint8_t(g_dxc_voice);
        if (buf == std::uint32_t(kMainGameSave) && d.size() >= kSaveExtras + kSaveExtraCount)   // UNLOCK GAMES is not kept
            for (std::uint32_t i = 0; i < kSaveExtraCount; ++i)
                if (d[kSaveExtras + i] == kUnlockedByCheat) d[kSaveExtras + i] = 0;
        // As the PSP and PPSSPP write it: with the game's key, the data file is
        // encrypted and PARAM.SFO carries its hash and its own (signed) hashes,
        // so the save works there too. ALJIBAXC_SAVE_PLAIN=1: plaintext, as before.
        static const bool plain_saves = std::getenv("ALJIBAXC_SAVE_PLAIN") != nullptr;
        const auto key = game_key(rt, p);
        const sd::CryptMode mode = save_mode(rt, p);
        std::vector<std::uint8_t> stored = d;
        if (key && !plain_saves) {
            sd::Block random{};
            const std::uint64_t t = std::uint64_t(std::chrono::steady_clock::now().time_since_epoch().count());
            for (int i = 0; i < 16; ++i) random[std::size_t(i)] = std::uint8_t((t >> ((i % 8) * 8)) ^ std::uint64_t(i * 0x9E));
            stored = sd::encrypt_data(d, mode, &*key, random);
            std::fprintf(stderr, "[save] %s: encrypted (mode %d) and signed, as the PSP and PPSSPP write it\n",
                         file.string().c_str(), int(mode));
        }
        // The rest of a PSP save folder: PARAM.SFO plus the game's icon/background/sound.
        auto sfo = make_param_sfo(rt, p, dir.filename().string(), file.filename().string());
        if (key && !plain_saves) {
            if (auto parsed = sd::ParamSfo::parse(sfo)) {
                std::vector<std::uint8_t> list = *parsed->binary("SAVEDATA_FILE_LIST");
                const sd::Block hash = sd::data_file_hash(stored, mode, &*key);
                std::copy(hash.begin(), hash.end(), list.begin() + 13);      // entry 0: name[13], hash[16]
                parsed->set_binary("SAVEDATA_FILE_LIST", list, std::uint32_t(list.size()));
                sfo = parsed->serialize();
                if (const auto offset = parsed->data_offset("SAVEDATA_PARAMS")) sd::sign_param_sfo(sfo, *offset, mode);
            }
        }
        const std::string name = file.filename().string();
        save_store::keep_copy(dir, name, key, backup_root());        // the one it replaces, if it is not kept yet
        std::string error;
        if (!save_store::write_save(dir, name, stored, sfo, error)) {
            std::fprintf(stderr, "[save] %s: not saved (%s); the previous save is untouched\n", file.string().c_str(), error.c_str());
            result = 0x80110385;
            break;
        }
        ++g_saves_written;
        write_save_extras(rt, p, dir);
        save_store::keep_copy(dir, name, key, backup_root(), &d);
        break;
    }
    case 7:                                             // delete
        fs::remove_all(dir, ec);
        break;
    case 8: {                                           // sizes
        std::uint32_t msfree = m.load32(p + 0x5D0), msdata = m.load32(p + 0x5D4), util = m.load32(p + 0x5D8);
        if (msfree) {
            put32(rt, msfree, 0x8000); put32(rt, msfree + 4, 0x8000); put32(rt, msfree + 8, 0x100000);
            put_str(rt, msfree + 12, "1 GB", 8);
        }
        if (msdata) {
            save_store::repair(dir, file.filename().string(), game_key(rt, p), backup_root());   // an empty save counts as none below
            std::uint64_t used = fs::exists(file, ec) ? fs::file_size(file, ec) : 0;
            put_used_info(rt, msdata + 0x24, used);
            if (!used) result = kNoData;
        }
        if (util) put_used_info(rt, util, 0x20AD0 + 0x48000);   // data + icons/background
        break;
    }
    default:
        if (config().verbose) std::fprintf(stderr, "[save] unhandled mode %u\n", mode);
    }
    put32(rt, p + 0x1C, result);
    if (config().verbose) std::fprintf(stderr, "[save] mode %u %s -> %08X\n", mode, file.string().c_str(), result);
}

}  // namespace

unsigned saves_written() { return g_saves_written; }
void set_save_voice(int english) { g_save_voice = english; g_dxc_voice = -1; }

void register_system(Binder &b) {
    b.bind("sceUtility", "sceUtilityGetSystemParamInt", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t id = arg(c, 0), v = 0;
        if (id == 8) v = std::uint32_t(config().language);
        else if (id == 9) v = std::uint32_t(config().button_swap);
        put32(rt, arg(c, 1), v);
        ret(c, 0);
    });
    b.bind("sceUtility", "sceUtilityLoadModule", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceUtility", "sceUtilityUnloadModule", [](Runtime &, AllegrexContext &c) { ret(c, 0); });

    b.bind("sceUtility", "sceUtilitySavedataInitStart", [](Runtime &rt, AllegrexContext &c) {
        savedata(rt, arg(c, 0)); g_save_dlg.init(); ret(c, 0);
    });
    b.bind("sceUtility", "sceUtilitySavedataGetStatus", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(g_save_dlg.get())); });
    b.bind("sceUtility", "sceUtilitySavedataUpdate", [](Runtime &, AllegrexContext &c) { g_save_dlg.update(); ret(c, 0); });
    b.bind("sceUtility", "sceUtilitySavedataShutdownStart", [](Runtime &, AllegrexContext &c) { g_save_dlg.shutdown(); ret(c, 0); });

    b.bind("sceUtility", "sceUtilityMsgDialogInitStart", [](Runtime &rt, AllegrexContext &c) {
        std::uint32_t p = arg(c, 0);
        if (config().verbose) std::fprintf(stderr, "[msg] %s\n", guest_str(rt, p + 0x3C, 512).c_str());
        put32(rt, p + 0x1C, 0);
        put32(rt, p + 0x240, 1);                       // buttonPressed = YES
        g_msg_dlg.init(); ret(c, 0);
    });
    b.bind("sceUtility", "sceUtilityMsgDialogGetStatus", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(g_msg_dlg.get())); });
    b.bind("sceUtility", "sceUtilityMsgDialogUpdate", [](Runtime &, AllegrexContext &c) { g_msg_dlg.update(); ret(c, 0); });
    b.bind("sceUtility", "sceUtilityMsgDialogShutdownStart", [](Runtime &, AllegrexContext &c) { g_msg_dlg.shutdown(); ret(c, 0); });

    b.bind("sceUtility", "sceUtilityNetconfInitStart", [](Runtime &rt, AllegrexContext &c) {
        put32(rt, arg(c, 0) + 0x1C, 1);                // cancelled: no network
        g_net_dlg.init(); ret(c, 0);
    });
    b.bind("sceUtility", "sceUtilityNetconfGetStatus", [](Runtime &, AllegrexContext &c) { ret(c, std::uint32_t(g_net_dlg.get())); });
    b.bind("sceUtility", "sceUtilityNetconfUpdate", [](Runtime &, AllegrexContext &c) { g_net_dlg.update(); ret(c, 0); });
    b.bind("sceUtility", "sceUtilityNetconfShutdownStart", [](Runtime &, AllegrexContext &c) { g_net_dlg.shutdown(); ret(c, 0); });

    b.bind("scePower", "scePowerRegisterCallback", [](Runtime &, AllegrexContext &c) { ret(c, 0); });

    // ---------------- network: initialises, but no peer can ever be found
    constexpr std::uint32_t kNetErr = 0x80410701;
    for (const char *n : {"sceNetInit"}) b.bind("sceNet", n, [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceNet", "sceNetGetLocalEtherAddr", [](Runtime &rt, AllegrexContext &c) {
        const std::uint8_t mac[6] = {0x00, 0x1D, 0xD9, 0x00, 0x00, 0x01};
        for (int i = 0; i < 6; i++) rt.memory().store8(arg(c, 0) + i, mac[i]);
        ret(c, 0);
    });
    b.bind("sceNet", "sceNetEtherNtostr", [](Runtime &rt, AllegrexContext &c) {
        char s[18]; std::uint32_t p = arg(c, 0); auto &m = rt.memory();
        std::snprintf(s, sizeof s, "%02x:%02x:%02x:%02x:%02x:%02x", m.load8(p), m.load8(p + 1), m.load8(p + 2),
                      m.load8(p + 3), m.load8(p + 4), m.load8(p + 5));
        put_str(rt, arg(c, 1), s, 18); ret(c, 0);
    });
    for (const char *n : {"sceNetAdhocInit"}) b.bind("sceNetAdhoc", n, [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceNetAdhocctl", "sceNetAdhocctlInit", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    // Handlers get the control's events (handler(event, error, arg)). Disconnect
    // reports DISCONNECT (2) even when not connected, as the PSP does: BOSS RUSH
    // MODE disconnects first and waits for that event (it hung on a green screen).
    struct AdhocHandler { std::uint32_t id, func, arg; };
    static std::vector<AdhocHandler> adhoc_handlers;
    static std::uint32_t adhoc_next_id = 0;
    b.bind("sceNetAdhocctl", "sceNetAdhocctlAddHandler", [](Runtime &, AllegrexContext &c) {
        if (arg(c, 0) == 0u) { ret(c, 0x80410B04u); return; }       // invalid argument
        adhoc_handlers.push_back({adhoc_next_id, arg(c, 0), arg(c, 1)});
        ret(c, adhoc_next_id++);
    });
    b.bind("sceNetAdhocctl", "sceNetAdhocctlDelHandler", [](Runtime &, AllegrexContext &c) {
        std::erase_if(adhoc_handlers, [&](const AdhocHandler &h) { return h.id == arg(c, 0); });
        ret(c, 0);
    });
    b.bind("sceNetAdhocctl", "sceNetAdhocctlDisconnect", [](Runtime &, AllegrexContext &c) {
        auto handlers = std::make_shared<std::vector<AdhocHandler>>(adhoc_handlers);
        auto next = std::make_shared<std::function<void(AllegrexContext &, std::size_t)>>();
        *next = [handlers, next](AllegrexContext &cx, std::size_t i) {
            if (i == handlers->size()) { Kernel::finish(cx, 0); return; }
            kernel().call_guest(cx, (*handlers)[i].func, {2u, 0u, (*handlers)[i].arg, 0u},
                                [next, i](AllegrexContext &cy, std::uint32_t) { (*next)(cy, i + 1); });
        };
        (*next)(c, 0);
    });
    for (const char *n : {"sceNetAdhocPdpCreate", "sceNetAdhocPdpDelete", "sceNetAdhocPdpSend", "sceNetAdhocPdpRecv",
                          "sceNetAdhocPtpOpen", "sceNetAdhocPtpClose",
                          "sceNetAdhocPtpAccept", "sceNetAdhocPtpListen", "sceNetAdhocPtpConnect"})
        b.bind("sceNetAdhoc", n, [kNetErr](Runtime &, AllegrexContext &c) { ret(c, kNetErr); });
    // BOSS RUSH for two on this machine (local_coop.cpp): the blocks the two PSPs exchange. What is
    // sent (course, order, character) is taken; the only one the host waits for is the partner's character.
    for (const char *n : {"sceNetAdhocPtpSend", "sceNetAdhocPtpFlush"})
        b.bind("sceNetAdhoc", n, [kNetErr](Runtime &, AllegrexContext &c) { ret(c, local_coop_active() ? 0u : kNetErr); });
    b.bind("sceNetAdhoc", "sceNetAdhocPtpRecv", [kNetErr](Runtime &rt, AllegrexContext &c) {
        auto &m = rt.memory();
        if (!local_coop_active() || !m.contains(arg(c, 2), 4)) { ret(c, kNetErr); return; }
        const std::uint32_t to = arg(c, 1), size = m.load32(arg(c, 2));
        if (size < 4u || !m.contains(to, size)) { ret(c, kNetErr); return; }
        m.zero(to, size);
        m.store32(to, local_coop_partner_character());
        ret(c, 0);
    });
    b.bind("sceNetAdhocMatching", "sceNetAdhocMatchingInit", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceNetAdhocMatching", "sceNetAdhocMatchingTerm", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    for (const char *n : {"sceNetAdhocMatchingCreate", "sceNetAdhocMatchingStart", "sceNetAdhocMatchingStop",
                          "sceNetAdhocMatchingDelete", "sceNetAdhocMatchingSelectTarget", "sceNetAdhocMatchingCancelTarget",
                          "sceNetAdhocMatchingSetHelloOpt"})
        b.bind("sceNetAdhocMatching", n, [kNetErr](Runtime &, AllegrexContext &c) { ret(c, kNetErr); });
}

}  // namespace aljibaxc
