// SPDX-License-Identifier: GPL-2.0-or-later
// IoFileMgrForUser, StdioForUser, sceUmdUser: files on host directories.
#include "hle.hpp"
#include "iso.hpp"
#include "settings.hpp"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <vector>

namespace fs = std::filesystem;
namespace aljibaxc {
namespace {

constexpr std::uint32_t kEnoent = 0x80010002, kEbadf = 0x80010009;

// A file is either a host file or a byte range of the ISO image.
struct File {
    std::FILE *f{};
    bool iso{}, block{};                 // block: umd0: device, offsets and sizes in sectors
    std::uint64_t base{}, size{}, pos{};
    std::int64_t async_result{}; bool async_pending{};
    std::uint64_t async_ready_us{};     // when the pending async operation completes (kernel clock)
    std::string path;
};
struct Dir {
    std::vector<fs::directory_entry> entries;      // host directory
    std::vector<IsoImage::Entry> iso_entries;      // ISO directory
    bool iso{};
    std::size_t pos{};
};
std::map<int, File> g_files;
std::map<int, Dir> g_dirs;
int g_next_fd = 3;
SceUID g_umd_cb = -1;

std::string lower(std::string s) { for (auto &ch : s) ch = char(std::tolower((unsigned char)ch)); return s; }



bool is_disc_device(const std::string &psp) {
    auto colon = psp.find(':');
    std::string dev = lower(colon == std::string::npos ? "" : psp.substr(0, colon));
    return dev == "disc0" || dev == "umd0" || dev == "umd1" || dev == "umd";
}
std::string after_device(const std::string &psp) {
    auto colon = psp.find(':');
    std::string r = colon == std::string::npos ? psp : psp.substr(colon + 1);
    while (!r.empty() && (r[0] == '/' || r[0] == '\\')) r.erase(0, 1);
    return r;
}

// Map a PSP path to a host path, matching each component case-insensitively.
fs::path host_path(const std::string &psp, bool for_create = false) {
    auto colon = psp.find(':');
    std::string dev = lower(colon == std::string::npos ? "" : psp.substr(0, colon));
    std::string rest = colon == std::string::npos ? psp : psp.substr(colon + 1);
    fs::path root;
    if (dev == "ms0" || dev == "fatms0") root = config().ms_dir;   // the disc comes only from the ISO
    else return {};
    fs::path cur = root;
    std::size_t p = 0;
    while (p <= rest.size()) {
        std::size_t q = rest.find_first_of("/\\", p);
        std::string part = rest.substr(p, q == std::string::npos ? std::string::npos : q - p);
        p = q == std::string::npos ? rest.size() + 1 : q + 1;
        if (part.empty() || part == ".") continue;
        fs::path direct = cur / part;
        std::error_code ec;
        if (!fs::exists(direct, ec) && fs::is_directory(cur, ec)) {
            for (auto &e : fs::directory_iterator(cur, ec))
                if (lower(e.path().filename().string()) == lower(part)) { direct = e.path(); break; }
        }
        cur = direct;
    }
    (void)for_create;
    return cur;
}

int open_iso(const std::string &psp) {
    std::string rest = after_device(psp);
    File f; f.iso = true; f.path = psp;
    if (rest.empty()) {                                        // raw block device
        f.block = true; f.base = 0; f.size = std::uint64_t(iso().sectors()) * IsoImage::kSector;
    } else if (lower(rest).rfind("sce_lbn", 0) == 0) {          // sce_lbn0x<lba>_size0x<bytes>
        std::string l = lower(rest);
        std::uint64_t lba = std::strtoull(l.c_str() + 7, nullptr, 16);
        auto sp = l.find("_size");
        std::uint64_t size = sp == std::string::npos ? 0 : std::strtoull(l.c_str() + sp + 5, nullptr, 16);
        f.base = lba * IsoImage::kSector; f.size = size;
    } else {
        auto e = iso().lookup(rest);
        if (!e || e->dir) return int(kEnoent);
        f.base = std::uint64_t(e->lba) * IsoImage::kSector; f.size = e->size;
    }
    int fd = g_next_fd++;
    g_files[fd] = f;
    return fd;
}

// WALLPAPER TYPE 7 (black) in Rondo of Blood and Symphony of the Night. Their
// own code knows six wallpapers (res/<game>/WALLPAPER/16|32/wp01-06.tm2): with
// TYPE 7 each of those files is read with its picture black (the TIM2's colours,
// or its pixels when they hold their colours, set to black, alpha kept), so
// whichever one the game loads, the screen around its picture is black.
struct BlackWallpaper { std::uint64_t begin{}, end{}; std::vector<std::uint8_t> data; };
std::vector<BlackWallpaper> g_black_wallpapers;
bool g_black_wallpapers_listed = false;

void blacken_colours(std::uint8_t *p, std::size_t bytes, int kind) {   // 1: 16 bit, 2: 24, 3: 32
    if (kind == 1) for (std::size_t i = 0; i + 1 < bytes; i += 2) { p[i] = 0; p[i + 1] &= 0x80; }
    else if (kind == 2) std::fill(p, p + bytes, std::uint8_t(0));
    else if (kind == 3) for (std::size_t i = 0; i + 3 < bytes; i += 4) p[i] = p[i + 1] = p[i + 2] = 0;
}

bool blacken_tim2(std::vector<std::uint8_t> &d) {
    if (d.size() < 16 || std::memcmp(d.data(), "TIM2", 4) != 0) return false;
    const auto u16 = [&](std::size_t o) { return std::uint32_t(d[o] | d[o + 1] << 8); };
    const auto u32 = [&](std::size_t o) { return u16(o) | u16(o + 2) << 16; };
    std::size_t at = 16;
    for (std::uint32_t n = u16(6), i = 0; i < n && at + 48 <= d.size(); i++) {
        const std::uint32_t total = u32(at), clut = u32(at + 4), image = u32(at + 8), header = u16(at + 12);
        const int clut_kind = d[at + 18] & 0x3F, image_kind = d[at + 19];
        const std::size_t pixels = at + header, colours = pixels + image;
        if (total == 0 || colours + clut > d.size()) return false;
        if (clut && clut_kind >= 1 && clut_kind <= 3) blacken_colours(d.data() + colours, clut, clut_kind);
        if (image_kind >= 1 && image_kind <= 3) blacken_colours(d.data() + pixels, image, image_kind);
        at += total;
    }
    return true;
}

void list_black_wallpapers() {
    g_black_wallpapers_listed = true;
    for (const char *game : {"pce", "ps", "peke"})
        for (const char *depth : {"16", "32"})
            for (int k = 1; k <= 6; k++) {
                char path[96];
                std::snprintf(path, sizeof path, "PSP_GAME/USRDIR/res/%s/WALLPAPER/%s/wp0%d.tm2", game, depth, k);
                const auto e = iso().lookup(path);
                if (!e || e->dir || e->size == 0 || e->size > (4u << 20)) continue;
                BlackWallpaper w;
                w.begin = std::uint64_t(e->lba) * IsoImage::kSector;
                w.end = w.begin + e->size;
                w.data.resize(e->size);
                if (iso().read(w.begin, w.data.data(), w.data.size()) != w.data.size() || !blacken_tim2(w.data)) continue;
                g_black_wallpapers.push_back(std::move(w));
            }
    std::fprintf(stderr, "[io] wallpaper TYPE 7: %zu wallpapers read black\n", g_black_wallpapers.size());
}

// Bytes of the disc read at `offset`: those of a wallpaper replaced with its black copy.
void black_wallpaper_overlay(std::uint64_t offset, std::uint8_t *buf, std::size_t n) {
    if (settings().wallpaper != 7 || n == 0) return;
    if (!g_black_wallpapers_listed) list_black_wallpapers();
    for (const BlackWallpaper &w : g_black_wallpapers) {
        const std::uint64_t lo = std::max(offset, w.begin), hi = std::min(offset + n, w.end);
        if (lo < hi) std::memcpy(buf + (lo - offset), w.data.data() + (lo - w.begin), std::size_t(hi - lo));
    }
}

int open_file(Runtime &rt, std::uint32_t path_ptr, std::uint32_t flags) {
    std::string psp = guest_str(rt, path_ptr);
    if (iso().is_open() && is_disc_device(psp)) {
        int fd = open_iso(psp);
        if (config().verbose || fd < 0) std::fprintf(stderr, "[io] open %s (iso) -> %s\n", psp.c_str(), fd >= 0 ? "ok" : "not found");
        return fd;
    }
    fs::path hp = host_path(psp, flags & 0x200);
    const char *mode = "rb";
    bool wr = (flags & 2) != 0, rdwr = (flags & 3) == 3;
    std::error_code ec;
    if (wr) {
        if (flags & 0x100) mode = rdwr ? "a+b" : "ab";
        else if ((flags & 0x400) || !fs::exists(hp, ec)) mode = rdwr ? "w+b" : "wb";
        else mode = "r+b";
        if (flags & 0x200) fs::create_directories(hp.parent_path(), ec);
    }
    std::FILE *f = hp.empty() ? nullptr : std::fopen(hp.string().c_str(), mode);
    if (config().verbose || !f) std::fprintf(stderr, "[io] open %s -> %s\n", psp.c_str(), f ? "ok" : "not found");
    if (!f) return int(kEnoent);
    int fd = g_next_fd++;
    File nf; nf.f = f; nf.path = psp;
    g_files[fd] = nf;
    return fd;
}

void fill_stat(Runtime &rt, std::uint32_t st, const fs::directory_entry &e) {
    auto &m = rt.memory();
    m.zero(st, 0x58);
    std::error_code ec;
    bool dir = e.is_directory(ec);
    m.store32(st + 0x00, (dir ? 0x1000u : 0x2000u) | 0x1FFu);
    m.store32(st + 0x04, dir ? 0x10u : 0x20u);
    std::uint64_t size = dir ? 0 : e.file_size(ec);
    m.store32(st + 0x08, std::uint32_t(size)); m.store32(st + 0x0C, std::uint32_t(size >> 32));
    for (std::uint32_t t : {0x10u, 0x20u, 0x30u}) { m.store16(st + t, 2008); m.store16(st + t + 2, 1); m.store16(st + t + 4, 1); }
}

void fill_iso_stat(Runtime &rt, std::uint32_t st, const IsoImage::Entry &e) {
    auto &m = rt.memory();
    m.zero(st, 0x58);
    m.store32(st + 0x00, (e.dir ? 0x1000u : 0x2000u) | 0x16Du);   // read-only, as on a UMD
    m.store32(st + 0x04, e.dir ? 0x10u : 0x20u);
    m.store32(st + 0x08, e.size);
    for (std::uint32_t t : {0x10u, 0x20u, 0x30u}) { m.store16(st + t, 2008); m.store16(st + t + 2, 1); m.store16(st + t + 4, 1); }
    m.store32(st + 0x40, e.lba);                                    // st_private[0]: first sector
}

// Which file's start was last read into a guest address: sceAtracSetData* gets
// only a buffer, and Symphony of the Night's music is told apart from its voices
// by the file name (hle_av.cpp).
std::map<std::uint32_t, std::string> g_head_reads;
void note_head_read(std::uint32_t addr, const std::string &path) {
    g_head_reads[addr] = path;
    if (g_head_reads.size() > 256) g_head_reads.clear();
}
}  // namespace

std::string io_file_read_into(std::uint32_t addr) {
    auto it = g_head_reads.find(addr);
    return it == g_head_reads.end() ? std::string() : it->second;
}

// Async operations take time: an operation completes some time after it is
// issued, and sceIoPollAsync reports it busy until then. Default: 0.5 ms an
// operation plus the read at 32 MB/s. With UMD timing (Rondo of Blood): 10 ms an
// operation plus the read at the UMD's 1.4 MB/s. Rondo's CD-DA player switches
// tracks through a state machine (open, seek, read 256 KB, then "playing"); the
// emulator's "play and wait" sees the old track still playing, waits a vblank,
// and returns only if the new track is not yet playing by then. Faster than a
// frame, the switch was done in time and the emulator waited for the whole new
// track (music over a frozen picture). ALJIBAXC_IO_ASYNC_INSTANT=1: instant, as before;
// ALJIBAXC_IO_ASYNC_UMD=1/0 forces UMD timing on/off.
static bool g_umd_timing = false;
void set_async_umd_timing(bool on) {
    const char *e = std::getenv("ALJIBAXC_IO_ASYNC_UMD");
    g_umd_timing = e ? std::atoi(e) != 0 : on;
}

// An async call on a file whose last async operation has not completed yet
// fails with SCE_KERNEL_ERROR_ASYNC_BUSY and leaves that operation as it is
// (PSP, PPSSPP).
constexpr std::uint32_t kAsyncBusy = 0x80020329u;
bool async_busy(const File &f) { return f.async_pending && kernel().now_us() < f.async_ready_us; }

void start_async(File &f, std::int64_t result, std::uint64_t bytes, bool now = false) {
    const bool instant = now || std::getenv("ALJIBAXC_IO_ASYNC_INSTANT") != nullptr;
    f.async_result = result;
    f.async_pending = true;
    const std::uint64_t cost = g_umd_timing ? 10000u + bytes * 10u / 14u    // 1.4 bytes a microsecond
                                            : 500u + bytes / 32u;           // 32 bytes a microsecond
    f.async_ready_us = instant ? 0 : kernel().now_us() + cost;
}

void register_io(Binder &b) {
    b.bind("StdioForUser", "sceKernelStdin",  [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("StdioForUser", "sceKernelStdout", [](Runtime &, AllegrexContext &c) { ret(c, 1); });
    b.bind("StdioForUser", "sceKernelStderr", [](Runtime &, AllegrexContext &c) { ret(c, 2); });

    b.bind("IoFileMgrForUser", "sceIoOpen", [](Runtime &rt, AllegrexContext &c) { ret(c, std::uint32_t(open_file(rt, arg(c, 0), arg(c, 1)))); });
    b.bind("IoFileMgrForUser", "sceIoOpenAsync", [](Runtime &rt, AllegrexContext &c) {
        int fd = open_file(rt, arg(c, 0), arg(c, 1));
        if (fd >= 0) start_async(g_files[fd], fd, 0);
        ret(c, std::uint32_t(fd));
    });
    b.bind("IoFileMgrForUser", "sceIoClose", [](Runtime &, AllegrexContext &c) {
        auto it = g_files.find(sarg(c, 0));
        if (it == g_files.end()) { ret(c, kEbadf); return; }
        if (it->second.f) std::fclose(it->second.f);
        g_files.erase(it); ret(c, 0);
    });
    auto do_read = [](Runtime &rt, int fd, std::uint32_t buf, std::uint32_t size) -> std::int64_t {
        auto it = g_files.find(fd);
        if (it == g_files.end()) return std::int32_t(kEbadf);
        File &f = it->second;
        if (f.iso ? f.pos == 0 : (f.f && std::ftell(f.f) == 0)) note_head_read(buf, f.path);
        if (f.iso) {
            std::uint64_t bytes = f.block ? std::uint64_t(size) * IsoImage::kSector : size;
            std::uint64_t left = f.pos < f.size ? f.size - f.pos : 0;
            bytes = std::min(bytes, left);
            std::vector<std::uint8_t> tmp(bytes);
            std::size_t n = iso().read(f.base + f.pos, tmp.data(), tmp.size());
            black_wallpaper_overlay(f.base + f.pos, tmp.data(), n);
            rt.memory().copy_in(buf, std::span<const std::uint8_t>(tmp.data(), n));
            f.pos += n;
            return f.block ? std::int64_t(n / IsoImage::kSector) : std::int64_t(n);
        }
        std::vector<std::uint8_t> tmp(size);
        std::size_t n = std::fread(tmp.data(), 1, size, f.f);
        rt.memory().copy_in(buf, std::span<const std::uint8_t>(tmp.data(), n));
        return std::int64_t(n);
    };
    b.bind("IoFileMgrForUser", "sceIoRead", [do_read](Runtime &rt, AllegrexContext &c) {
        ret(c, std::uint32_t(do_read(rt, sarg(c, 0), arg(c, 1), arg(c, 2))));
    });
    b.bind("IoFileMgrForUser", "sceIoReadAsync", [do_read](Runtime &rt, AllegrexContext &c) {
        int fd = sarg(c, 0);
        if (auto it = g_files.find(fd); it != g_files.end() && async_busy(it->second)) { ret(c, kAsyncBusy); return; }
        std::int64_t r = do_read(rt, fd, arg(c, 1), arg(c, 2));
        if (g_files.count(fd)) { start_async(g_files[fd], r, r > 0 ? std::uint64_t(r) * (g_files[fd].block ? IsoImage::kSector : 1u) : 0u); ret(c, 0); }
        else ret(c, kEbadf);
    });
    b.bind("IoFileMgrForUser", "sceIoWrite", [](Runtime &rt, AllegrexContext &c) {
        int fd = sarg(c, 0); std::uint32_t buf = arg(c, 1), size = arg(c, 2);
        std::vector<std::uint8_t> tmp(size);
        rt.memory().copy_out(buf, std::span<std::uint8_t>(tmp.data(), size));
        if (fd == 1 || fd == 2) {
            if (config().verbose) std::fwrite(tmp.data(), 1, size, stderr);
            ret(c, size); return;
        }
        auto it = g_files.find(fd);
        if (it == g_files.end() || it->second.iso) { ret(c, kEbadf); return; }
        ret(c, std::uint32_t(std::fwrite(tmp.data(), 1, size, it->second.f)));
    });
    auto do_seek = [](int fd, std::int64_t off, int whence) -> std::int64_t {
        auto it = g_files.find(fd);
        if (it == g_files.end()) return std::int32_t(kEbadf);
        File &f = it->second;
        if (f.iso) {
            std::int64_t unit = f.block ? IsoImage::kSector : 1;
            std::int64_t cur = std::int64_t(f.pos), end = std::int64_t(f.size);
            std::int64_t np = (whence == 1 ? cur : whence == 2 ? end : 0) + off * unit;
            f.pos = std::uint64_t(std::clamp<std::int64_t>(np, 0, end));
            return std::int64_t(f.pos) / unit;
        }
        std::fseek(f.f, long(off), whence == 1 ? SEEK_CUR : whence == 2 ? SEEK_END : SEEK_SET);
        return std::ftell(f.f);
    };
    // 64-bit offset arrives in a2:a3, whence in t0.
    b.bind("IoFileMgrForUser", "sceIoLseek", [do_seek](Runtime &, AllegrexContext &c) {
        std::int64_t off = std::int64_t(std::uint64_t(arg(c, 2)) | (std::uint64_t(arg(c, 3)) << 32));
        Kernel::finish64(c, std::uint64_t(do_seek(sarg(c, 0), off, sarg(c, 4))));
    });
    b.bind("IoFileMgrForUser", "sceIoLseekAsync", [do_seek](Runtime &, AllegrexContext &c) {
        int fd = sarg(c, 0);
        if (auto it = g_files.find(fd); it != g_files.end() && async_busy(it->second)) { ret(c, kAsyncBusy); return; }
        std::int64_t off = std::int64_t(std::uint64_t(arg(c, 2)) | (std::uint64_t(arg(c, 3)) << 32));
        std::int64_t r = do_seek(fd, off, sarg(c, 4));
        // Done at once: the game polls in the same frame and, finding it busy,
        // seeks again the next frame (stage 8's voices: every frame, for ever).
        if (g_files.count(fd)) { start_async(g_files[fd], r, 0, true); ret(c, 0); }
        else ret(c, kEbadf);
    });
    b.bind("IoFileMgrForUser", "sceIoPollAsync", [](Runtime &rt, AllegrexContext &c) {
        auto it = g_files.find(sarg(c, 0));
        if (it == g_files.end()) { ret(c, kEbadf); return; }
        if (it->second.async_pending && kernel().now_us() < it->second.async_ready_us) { ret(c, 1); return; }   // busy
        put64(rt, arg(c, 1), std::uint64_t(it->second.async_result));
        it->second.async_pending = false;
        ret(c, 0);
    });
    auto wait_async = [](Runtime &rt, AllegrexContext &c, bool cb) {
        auto it = g_files.find(sarg(c, 0));
        if (it == g_files.end()) { ret(c, kEbadf); return; }
        File &f = it->second;
        put64(rt, arg(c, 1), std::uint64_t(f.async_result));
        const bool was_pending = f.async_pending;
        f.async_pending = false;
        const std::uint64_t now = kernel().now_us();
        if (was_pending && now < f.async_ready_us) { kernel().block(c, WaitType::Delay, cb, f.async_ready_us - now); return; }
        ret(c, 0);
    };
    b.bind("IoFileMgrForUser", "sceIoWaitAsync", [wait_async](Runtime &rt, AllegrexContext &c) { wait_async(rt, c, false); });

    b.bind("IoFileMgrForUser", "sceIoDopen", [](Runtime &rt, AllegrexContext &c) {
        std::string psp = guest_str(rt, arg(c, 0));
        if (iso().is_open() && is_disc_device(psp)) {
            auto e = iso().lookup(after_device(psp));
            if (config().verbose) std::fprintf(stderr, "[io] dopen %s (iso) -> %s\n", psp.c_str(), e && e->dir ? "ok" : "not found");
            if (!e || !e->dir) { ret(c, kEnoent); return; }
            Dir d; d.iso = true; d.iso_entries = iso().list(*e);
            int fd = g_next_fd++;
            g_dirs[fd] = std::move(d);
            ret(c, std::uint32_t(fd));
            return;
        }
        fs::path hp = host_path(psp);
        std::error_code ec;
        static unsigned calls = 0;
        bool ok = !hp.empty() && fs::is_directory(hp, ec);
        if (config().verbose && ++calls <= 20) std::fprintf(stderr, "[io] dopen %s -> %s\n", psp.c_str(), ok ? "ok" : "not found");
        if (!ok) { ret(c, kEnoent); return; }
        Dir d;
        for (auto &e : fs::directory_iterator(hp, ec)) d.entries.push_back(e);
        int fd = g_next_fd++;
        g_dirs[fd] = std::move(d);
        ret(c, std::uint32_t(fd));
    });
    b.bind("IoFileMgrForUser", "sceIoDread", [](Runtime &rt, AllegrexContext &c) {
        auto it = g_dirs.find(sarg(c, 0));
        if (it == g_dirs.end()) { ret(c, kEbadf); return; }
        Dir &d = it->second;
        if (d.iso) {
            if (d.pos >= d.iso_entries.size()) { ret(c, 0); return; }
            const auto &e = d.iso_entries[d.pos++];
            fill_iso_stat(rt, arg(c, 1), e);
            put_str(rt, arg(c, 1) + 0x58, e.name, 256);
            ret(c, 1);
            return;
        }
        if (d.pos >= d.entries.size()) { ret(c, 0); return; }
        auto &e = d.entries[d.pos++];
        std::uint32_t ent = arg(c, 1);
        fill_stat(rt, ent, e);
        put_str(rt, ent + 0x58, e.path().filename().string(), 256);
        ret(c, 1);
    });
    b.bind("IoFileMgrForUser", "sceIoDclose", [](Runtime &, AllegrexContext &c) { ret(c, g_dirs.erase(sarg(c, 0)) ? 0 : kEbadf); });
    b.bind("IoFileMgrForUser", "sceIoRename", [](Runtime &rt, AllegrexContext &c) {
        std::error_code ec;
        fs::rename(host_path(guest_str(rt, arg(c, 0))), host_path(guest_str(rt, arg(c, 1)), true), ec);
        ret(c, ec ? kEnoent : 0);
    });
    b.bind("IoFileMgrForUser", "sceIoDevctl", [](Runtime &rt, AllegrexContext &c) {
        std::string dev = guest_str(rt, arg(c, 0));
        std::uint32_t cmd = arg(c, 1), in = arg(c, 2), out = arg(c, 4);
        switch (cmd) {
        case 0x02415821:                           // register MS insert/eject callback (newer code)
        case 0x02015804:                           // register MS insert/eject callback
            if (in) kernel().notify_callback(SceUID(rt.memory().load32(in)), 1);
            ret(c, 0); return;
        case 0x02015805: case 0x02415822: ret(c, 0); return;   // unregister
        case 0x02025806: put32(rt, out, 1); ret(c, 0); return;   // inserted
        case 0x02025801: put32(rt, out, 4); ret(c, 0); return;   // ready
        case 0x02425818: {                         // free space: *in -> {maxClusters, free, maxSectors, sectorSize, sectorsPerCluster}
            std::uint32_t p = in ? rt.memory().load32(in) : 0;
            put32(rt, p, 0x80000); put32(rt, p + 4, 0x40000); put32(rt, p + 8, 0x40000);
            put32(rt, p + 12, 0x200); put32(rt, p + 16, 0x40);
            ret(c, 0); return;
        }
        default:
            if (config().verbose) std::fprintf(stderr, "[io] devctl %s %08X\n", dev.c_str(), cmd);
            ret(c, 0);
        }
    });

    // ---------------- UMD: always present and readable
    constexpr std::uint32_t kReady = 0x32;
    b.bind("sceUmdUser", "sceUmdCheckMedium", [](Runtime &, AllegrexContext &c) { ret(c, 1); });
    b.bind("sceUmdUser", "sceUmdActivate", [](Runtime &, AllegrexContext &c) {
        if (g_umd_cb >= 0) kernel().notify_callback(g_umd_cb, kReady);
        ret(c, 0);
    });
    b.bind("sceUmdUser", "sceUmdDeactivate", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceUmdUser", "sceUmdRegisterUMDCallBack", [](Runtime &, AllegrexContext &c) {
        g_umd_cb = sarg(c, 0); kernel().notify_callback(g_umd_cb, kReady); ret(c, 0);
    });
    b.bind("sceUmdUser", "sceUmdUnRegisterUMDCallBack", [](Runtime &, AllegrexContext &c) { g_umd_cb = -1; ret(c, 0); });
    b.bind("sceUmdUser", "sceUmdWaitDriveStat", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceUmdUser", "sceUmdWaitDriveStatCB", [](Runtime &, AllegrexContext &c) { ret(c, 0); kernel().run_callbacks(c); });
    b.bind("sceUmdUser", "sceUmdGetErrorStat", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("sceUmdUser", "sceUmdGetDriveStat", [](Runtime &, AllegrexContext &c) { ret(c, 0x32); });   // present, ready, readable
    b.bind("sceUmdUser", "sceUmdCancelWaitDriveStat", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
    b.bind("IoFileMgrForUser", "sceIoGetstat", [](Runtime &rt, AllegrexContext &c) {
        const std::string psp = guest_str(rt, arg(c, 0));
        if (iso().is_open() && is_disc_device(psp)) {
            auto e = iso().lookup(after_device(psp));
            if (!e) { ret(c, kEnoent); return; }
            fill_iso_stat(rt, arg(c, 1), *e);
            ret(c, 0);
            return;
        }
        std::error_code ec;
        const fs::path hp = host_path(psp);
        if (hp.empty() || !fs::exists(hp, ec)) { ret(c, kEnoent); return; }
        fill_stat(rt, arg(c, 1), fs::directory_entry(hp, ec));
        ret(c, 0);
    });
    b.bind("sceUmdUser", "sceUmdReplaceProhibit", [](Runtime &, AllegrexContext &c) { ret(c, 0); });
}

}  // namespace aljibaxc
