// SPDX-License-Identifier: GPL-2.0-or-later
// Atrac3 / Atrac3plus playback state (sceAtrac3plus): RIFF parsing, streaming,
// looping and end handling. Decoding goes through AtracDecoder (FFmpeg when
// built with ALJIBAXC_WITH_FFMPEG, otherwise silence).
#pragma once
#include <cstdint>
#include <memory>
#include <vector>

namespace aljibaxc {

struct AtracInfo {
    int codec{};                 // 1 = Atrac3, 2 = Atrac3plus
    int channels{}, sample_rate{}, block_align{}, bitrate{};
    std::uint32_t data_off{}, data_size{}, file_size{};
    int end_sample{-1}, sample_offset{};
    // Raw position of output sample 0: fact sample offset + the codec's fixed delay
    // (368 for Atrac3plus, 69 for Atrac3). smpl loop points are raw positions;
    // they are converted to output samples when parsed.
    int lead{};
    int loop_start{-1}, loop_end{-1};
    std::vector<std::uint8_t> extradata;   // fmt extension (Atrac3 needs it)
    int samples_per_frame() const { return codec == 2 ? 2048 : 1024; }
};
// Parses the RIFF/WAVE header; needs the first few hundred bytes of the file.
bool parse_atrac_riff(const std::uint8_t *d, std::size_t n, AtracInfo &out);

struct AtracDecoder {
    virtual ~AtracDecoder() = default;
    virtual bool open(const AtracInfo &info) = 0;
    // Decodes one frame into interleaved stereo s16; returns samples per channel, <0 on error.
    virtual int decode(const std::uint8_t *frame, std::size_t len, std::int16_t *stereo_out, int max_samples) = 0;
    virtual void flush() = 0;
};
std::unique_ptr<AtracDecoder> make_atrac_decoder();     // FFmpeg or silent
bool atrac_decoder_is_real();

class AtracTrack {
public:
    // Error codes as reported to the game.
    // kErrNoData is SCE_ERROR_ATRAC_BUFFER_IS_EMPTY (the stream ran dry, more data
    // will follow). It was 0x80630014 (BAD_ALIGNMENT), a hard error: Rondo of
    // Blood's player treats every error but this one and ALL_DATA_DECODED as
    // fatal and stops the music for good.
    static constexpr std::uint32_t kErrAllDecoded = 0x80630024, kErrNoData = 0x80630023, kErrBadFile = 0x80630002;

    std::uint32_t set_data(const std::uint8_t *buf, std::uint32_t size, std::uint32_t guest_addr, std::unique_ptr<AtracDecoder> dec);
    // One DecodeData call: writes up to one frame of stereo s16 to `out`.
    std::uint32_t decode(std::int16_t *out, int &samples, int &finished, int &remain);
    int remain_frames() const;
    void stream_info(std::uint32_t &write_ptr, std::uint32_t &writable, std::uint32_t &read_offset) const;
    std::uint32_t add_stream_data(const std::uint8_t *src, std::uint32_t n);
    void set_loop_num(int n) { loop_num_ = n; }
    // sceAtracGetBufferInfoForResetting / sceAtracResetPlayPosition: where the game
    // must put the file data to play from `sample`, and the seek itself.
    void reset_buffer_info(int sample, std::uint32_t &write_ptr, std::uint32_t &writable, std::uint32_t &min_write, std::uint32_t &file_pos) const;
    std::uint32_t reset_play_position(int sample, const std::uint8_t *data, std::uint32_t n);
    std::uint32_t buffer_addr() const { return guest_buf_; }
    bool has_loop() const { return info_.loop_end > info_.loop_start && info_.loop_start >= 0; }
    const AtracInfo &info() const { return info_; }
    int position() const { return pos_; }

private:
    bool seek_sample(int s);
    AtracInfo info_;
    std::vector<std::uint8_t> file_;
    std::uint32_t have_{};               // bytes of the file received, from offset 0
    std::uint32_t guest_buf_{}, guest_size_{};
    std::uint32_t ring_origin_{};        // file offset held at the start of the game's buffer (moves on a reset)
    std::uint32_t file_offset_of(int sample) const;
    std::unique_ptr<AtracDecoder> dec_;
    int frame_{};                        // next frame to decode
    int pos_{};                          // output position in samples (after the encoder delay)
    int skip_{};                         // samples still to drop from decoder output
    int loop_num_{};
    bool done_{};
    std::vector<std::int16_t> pcm_;      // decoded samples not yet handed out
};

}  // namespace aljibaxc
