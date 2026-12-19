// SPDX-License-Identifier: GPL-2.0-or-later
// PSMF movie playback: MPEG-PS demuxing, H.264 video and Atrac3plus audio
// through FFmpeg (built with ALJIBAXC_WITH_FFMPEG; otherwise movies are skipped).
#pragma once
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

namespace aljibaxc {

struct AccessUnit {
    std::vector<std::uint8_t> data; std::int64_t pts{-1};
    std::uint64_t stream_end{};   // stream bytes demuxed when this unit was complete
};

class MovieDecoder {
public:
    MovieDecoder();
    ~MovieDecoder();
    bool ok() const { return ok_; }
    // Program-stream bytes as the game supplies them (after the PSMF header).
    void feed(const std::uint8_t *d, std::size_t n);
    void set_eof() { eof_ = true; }
    bool eof() const { return eof_; }
    std::size_t pending_bytes() const { return ps_.size() - ps_pos_; }
    std::uint64_t fed() const { return fed_; }
    std::uint64_t demuxed() const { return demuxed_; }
    const std::uint8_t *pending_data() const { return ps_.data() + ps_pos_; }
    // Bytes still "in the ring": fed but not yet consumed by popping access units.
    // The PSP frees ring space only as frames are taken, so the game's fill loop
    // must see this, not just the undemuxed remainder.
    std::uint64_t occupancy() const;              // ring bytes not yet released (see mpeg.cpp)
    void flush_all();
    // Select video stream n (PES id 0xE0 + n); by default the first one seen.
    void select_video(int n) { video_id_ = 0xE0 + (n & 15); }

    bool pop_video(AccessUnit &au);         // next H.264 access unit
    bool pop_audio(AccessUnit &au);         // next Atrac3plus frame (with its 8-byte header)
    std::size_t video_queued() const { return video_.size(); }
    std::size_t audio_queued() const { return audio_.size(); }

    // Decodes one access unit (or flushes when au == nullptr). On a picture,
    // writes it to `out` in PSP pixel format `fmt` (0 565, 1 5551, 2 4444,
    // 3 8888) with `stride` pixels per row and returns true.
    bool decode_video(const AccessUnit *au, std::vector<std::uint8_t> &out, int stride, int fmt, int &w, int &h);
    // Decodes one audio frame to 2048 stereo s16 samples; returns samples, 0 on failure.
    int decode_audio(const AccessUnit &au, std::int16_t *out);

    struct Stats { std::uint64_t packets{}, video_aus{}, audio_aus{}, pictures{}, audio_frames{}; } stats;

private:
    void demux();
    void split_video(bool final);
    void split_audio();
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool ok_{}, eof_{};
    std::vector<std::uint8_t> ps_; std::size_t ps_pos_{};
    std::vector<std::uint8_t> ves_; std::deque<std::pair<std::size_t, std::int64_t>> ves_pts_;  // ES offset -> PTS
    std::vector<std::uint8_t> aes_; std::int64_t aes_pts_{-1};
    std::deque<AccessUnit> video_, audio_;
    std::int64_t last_vpts_{-1}, last_apts_{-1};
    int video_id_{-1};
    std::uint64_t fed_{}, demuxed_{}, last_video_end_{}, last_audio_end_{};                      // PES id of the selected video stream (0xE0-0xEF)
};

}  // namespace aljibaxc
