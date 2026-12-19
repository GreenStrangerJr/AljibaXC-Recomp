// SPDX-License-Identifier: GPL-2.0-or-later
#include "atrac.hpp"
#include <algorithm>
#include <cstring>

#ifdef ALJIBAXC_WITH_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/channel_layout.h>
}
#endif

namespace aljibaxc {
namespace {
std::uint32_t le32(const std::uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (std::uint32_t(p[3]) << 24); }
std::uint16_t le16(const std::uint8_t *p) { return std::uint16_t(p[0] | (p[1] << 8)); }
// KSDATAFORMAT_SUBTYPE for Atrac3plus: E923AABF-CB58-4471-A119-FFFA01E4CE62
const std::uint8_t kAt3pGuid[16] = {0xBF, 0xAA, 0x23, 0xE9, 0x58, 0xCB, 0x71, 0x44, 0xA1, 0x19, 0xFF, 0xFA, 0x01, 0xE4, 0xCE, 0x62};

struct SilentDecoder : AtracDecoder {
    int spf = 2048;
    bool open(const AtracInfo &i) override { spf = i.samples_per_frame(); return true; }
    int decode(const std::uint8_t *, std::size_t, std::int16_t *out, int max) override {
        int n = std::min(spf, max); std::memset(out, 0, std::size_t(n) * 4); return n;
    }
    void flush() override {}
};

#ifdef ALJIBAXC_WITH_FFMPEG
struct FfmpegDecoder : AtracDecoder {
    AVCodecContext *ctx{}; AVPacket *pkt{}; AVFrame *frm{};
    ~FfmpegDecoder() override { avcodec_free_context(&ctx); av_packet_free(&pkt); av_frame_free(&frm); }
    bool open(const AtracInfo &i) override {
        const AVCodec *c = avcodec_find_decoder(i.codec == 2 ? AV_CODEC_ID_ATRAC3P : AV_CODEC_ID_ATRAC3);
        if (!c || !(ctx = avcodec_alloc_context3(c))) return false;
        av_channel_layout_default(&ctx->ch_layout, i.channels);
        ctx->sample_rate = i.sample_rate;
        ctx->block_align = i.block_align;
        ctx->bit_rate = i.bitrate;
        if (!i.extradata.empty()) {
            ctx->extradata = static_cast<std::uint8_t *>(av_mallocz(i.extradata.size() + AV_INPUT_BUFFER_PADDING_SIZE));
            std::memcpy(ctx->extradata, i.extradata.data(), i.extradata.size());
            ctx->extradata_size = int(i.extradata.size());
        }
        if (avcodec_open2(ctx, c, nullptr) < 0) return false;
        pkt = av_packet_alloc(); frm = av_frame_alloc();
        return pkt && frm;
    }
    int decode(const std::uint8_t *frame, std::size_t len, std::int16_t *out, int max) override {
        if (av_new_packet(pkt, int(len)) < 0) return -1;
        std::memcpy(pkt->data, frame, len);
        int r = avcodec_send_packet(ctx, pkt);
        av_packet_unref(pkt);
        if (r < 0) return -1;
        if (avcodec_receive_frame(ctx, frm) < 0) return 0;
        int n = std::min(frm->nb_samples, max), ch = frm->ch_layout.nb_channels;
        for (int s = 0; s < n; s++)
            for (int c = 0; c < 2; c++) {
                int src = std::min(c, ch - 1);
                float v = frm->format == AV_SAMPLE_FMT_FLTP ? reinterpret_cast<float *>(frm->extended_data[src])[s]
                        : frm->format == AV_SAMPLE_FMT_FLT ? reinterpret_cast<float *>(frm->extended_data[0])[s * ch + src]
                        : float(reinterpret_cast<std::int16_t *>(frm->extended_data[0])[s * ch + src]) / 32768.f;
                out[2 * s + c] = std::int16_t(std::clamp(int(v * 32767.f), -32768, 32767));
            }
        av_frame_unref(frm);
        return n;
    }
    void flush() override { if (ctx) avcodec_flush_buffers(ctx); }
};
#endif
}  // namespace

std::unique_ptr<AtracDecoder> make_atrac_decoder() {
#ifdef ALJIBAXC_WITH_FFMPEG
    return std::make_unique<FfmpegDecoder>();
#else
    return std::make_unique<SilentDecoder>();
#endif
}
bool atrac_decoder_is_real() {
#ifdef ALJIBAXC_WITH_FFMPEG
    return true;
#else
    return false;
#endif
}

bool parse_atrac_riff(const std::uint8_t *d, std::size_t n, AtracInfo &o) {
    if (n < 12 || std::memcmp(d, "RIFF", 4) || std::memcmp(d + 8, "WAVE", 4)) return false;
    o = AtracInfo{};
    o.file_size = le32(d + 4) + 8;
    for (std::size_t p = 12; p + 8 <= n;) {
        const std::uint8_t *c = d + p;
        std::uint32_t sz = le32(c + 4);
        const std::uint8_t *b = c + 8;
        std::size_t avail = std::min<std::size_t>(sz, n - (p + 8));
        if (!std::memcmp(c, "fmt ", 4) && avail >= 16) {
            std::uint16_t tag = le16(b);
            o.channels = le16(b + 2); o.sample_rate = int(le32(b + 4));
            o.bitrate = int(le32(b + 8)) * 8; o.block_align = le16(b + 12);
            if (tag == 0x0270) o.codec = 1;
            else if (tag == 0xFFFE && avail >= 40 && !std::memcmp(b + 24, kAt3pGuid, 16)) o.codec = 2;
            if (avail > 18) o.extradata.assign(b + 18, b + std::min<std::size_t>(avail, 18 + le16(b + 16)));
        } else if (!std::memcmp(c, "fact", 4) && avail >= 8) {
            o.end_sample = int(le32(b)); o.sample_offset = int(le32(b + 4));
        } else if (!std::memcmp(c, "smpl", 4) && avail >= 36 + 24 && le32(b + 28) > 0) {
            o.loop_start = int(le32(b + 36 + 8)); o.loop_end = int(le32(b + 36 + 12));
        } else if (!std::memcmp(c, "data", 4)) {
            o.data_off = std::uint32_t(p + 8); o.data_size = sz;
            break;                                   // audio data follows; header complete
        }
        p += 8 + sz + (sz & 1);
    }
    o.lead = o.sample_offset + (o.codec == 2 ? 368 : 69);
    if (o.loop_end > o.loop_start && o.loop_start >= 0) {        // raw -> output samples
        o.loop_start = std::max(0, o.loop_start - o.lead);
        o.loop_end = std::max(0, o.loop_end - o.lead);
        if (o.end_sample > 0 && o.loop_end >= o.end_sample) o.loop_end = o.end_sample - 1;
        if (o.loop_end <= o.loop_start) o.loop_start = o.loop_end = -1;
    }
    return o.codec != 0 && o.block_align > 0 && o.data_off != 0;
}

std::uint32_t AtracTrack::set_data(const std::uint8_t *buf, std::uint32_t size, std::uint32_t guest_addr, std::unique_ptr<AtracDecoder> dec) {
    if (!parse_atrac_riff(buf, size, info_)) return kErrBadFile;
    file_.assign(std::max(info_.file_size, size), 0);
    have_ = std::min(size, info_.file_size);
    std::memcpy(file_.data(), buf, have_);
    guest_buf_ = guest_addr; guest_size_ = size;
    dec_ = std::move(dec);
    if (!dec_->open(info_)) return kErrBadFile;
    if (info_.end_sample < 0) info_.end_sample = int(info_.data_size / std::uint32_t(info_.block_align)) * info_.samples_per_frame();
    frame_ = 0; pos_ = 0; skip_ = info_.lead; done_ = false; pcm_.clear();
    frame_ = skip_ / info_.samples_per_frame(); skip_ %= info_.samples_per_frame();
    return 0;
}

int AtracTrack::remain_frames() const {
    if (have_ >= info_.file_size) {
        // A streamed track that loops: a PSP goes on streaming round the loop and
        // keeps reporting buffered frames (PPSSPP, ComputeRemainFrameLooped), never
        // "all on memory". The game reads a negative count as an empty music buffer
        // and holds back every voice line until it recovers, so -1 here locked
        // cutscenes (report_014: Shaft's line queued for good).
        if (guest_size_ < info_.file_size && loop_num_ != 0 && has_loop()) return int(guest_size_ / std::uint32_t(info_.block_align));
        return -1;                                                 // whole file is in memory
    }
    std::uint32_t next = info_.data_off + std::uint32_t(frame_) * std::uint32_t(info_.block_align);
    return have_ > next ? int((have_ - next) / std::uint32_t(info_.block_align)) : 0;
}

// Streaming as on the PSP: the game's buffer is a ring holding file offset f at
// buffer offset f % size. Data from the next frame to decode onward is still
// needed; the rest is free. Writable is that free space, contiguous up to the end
// of the buffer, and 0 while the ring is full (players prime the ring and treat a
// full buffer as "ready").
void AtracTrack::stream_info(std::uint32_t &write_ptr, std::uint32_t &writable, std::uint32_t &read_offset) const {
    read_offset = have_;
    const std::uint32_t B = guest_size_;
    if (!B || have_ >= info_.file_size) { write_ptr = guest_buf_; writable = 0; return; }
    const std::uint32_t needed_from = std::min(have_, info_.data_off + std::uint32_t(std::max(frame_, 0)) * std::uint32_t(info_.block_align));
    const std::uint32_t used = have_ - needed_from;                 // bytes in the ring not yet decoded
    const std::uint32_t free = used < B ? B - used : 0;
    const std::uint32_t off = (have_ - std::min(ring_origin_, have_)) % B;
    write_ptr = guest_buf_ + off;
    writable = std::min({free, B - off, info_.file_size - have_});
}

std::uint32_t AtracTrack::add_stream_data(const std::uint8_t *src, std::uint32_t n) {
    n = std::min(n, info_.file_size - std::min(have_, info_.file_size));
    std::memcpy(file_.data() + have_, src, n);
    have_ += n;
    return 0;
}

std::uint32_t AtracTrack::file_offset_of(int sample) const {
    int frame = (sample + info_.lead) / info_.samples_per_frame();
    if (frame > 0) --frame;                                         // the pre-roll frame (seek_sample)
    return info_.data_off + std::uint32_t(frame) * std::uint32_t(info_.block_align);
}

void AtracTrack::reset_buffer_info(int sample, std::uint32_t &write_ptr, std::uint32_t &writable, std::uint32_t &min_write, std::uint32_t &file_pos) const {
    write_ptr = guest_buf_; min_write = 0;
    if (have_ >= info_.file_size) { writable = 0; file_pos = 0; return; }   // whole file here: nothing to load
    file_pos = file_offset_of(sample);
    writable = std::min(guest_size_, info_.file_size - std::min(file_pos, info_.file_size));
    min_write = std::min<std::uint32_t>(writable, std::uint32_t(info_.block_align) * 2u);
}

std::uint32_t AtracTrack::reset_play_position(int sample, const std::uint8_t *data, std::uint32_t n) {
    if (sample < 0 || (info_.end_sample > 0 && sample >= info_.end_sample)) return 0x80630012;   // BAD_SAMPLE
    if (have_ < info_.file_size && n) {
        // The game loaded the file from the seek point into the start of its buffer.
        const std::uint32_t fp = file_offset_of(sample);
        n = std::min(n, info_.file_size - std::min(fp, info_.file_size));
        std::memcpy(file_.data() + fp, data, n);
        have_ = fp + n;
        ring_origin_ = fp;
    }
    seek_sample(sample);
    done_ = false;
    return 0;
}

bool AtracTrack::seek_sample(int s) {
    int spf = info_.samples_per_frame();
    int raw = s + info_.lead;
    frame_ = raw / spf;
    skip_ = raw % spf;
    // Pre-roll: Atrac overlaps each frame with the previous one, so the first
    // frame after a decoder reset is wrong. Decode one frame earlier and drop it.
    if (frame_ > 0) { --frame_; skip_ += spf; }
    pos_ = s;
    pcm_.clear();
    dec_->flush();
    return true;
}

std::uint32_t AtracTrack::decode(std::int16_t *out, int &samples, int &finished, int &remain) {
    samples = 0; finished = 0;
    if (done_) { remain = remain_frames(); finished = 1; return kErrAllDecoded; }
    const int spf = info_.samples_per_frame();
    bool looping = loop_num_ != 0 && info_.loop_end > info_.loop_start && info_.loop_start >= 0;
    int limit = looping ? info_.loop_end + 1 : info_.end_sample;
    // fill pcm_ with at least one frame of output (after dropping the encoder delay)
    while (int(pcm_.size() / 2) < spf && pos_ + int(pcm_.size() / 2) < limit) {
        std::uint32_t off = info_.data_off + std::uint32_t(frame_) * std::uint32_t(info_.block_align);
        if (off + std::uint32_t(info_.block_align) > info_.data_off + info_.data_size) break;
        if (off + std::uint32_t(info_.block_align) > have_) {
            if (pcm_.empty()) { remain = remain_frames(); return kErrNoData; }
            break;
        }
        std::vector<std::int16_t> tmp(std::size_t(spf) * 2);
        int n = dec_->decode(file_.data() + off, std::size_t(info_.block_align), tmp.data(), spf);
        ++frame_;
        if (n < 0) n = spf, std::fill(tmp.begin(), tmp.end(), 0);      // corrupt frame: silence
        int drop = std::min(skip_, n);
        skip_ -= drop;
        pcm_.insert(pcm_.end(), tmp.begin() + 2 * drop, tmp.begin() + 2 * n);
    }
    int n = std::min({spf, int(pcm_.size() / 2), limit - pos_});
    if (n > 0) {
        std::memcpy(out, pcm_.data(), std::size_t(n) * 4);
        pcm_.erase(pcm_.begin(), pcm_.begin() + 2 * n);
        pos_ += n;
    }
    samples = std::max(n, 0);
    if (pos_ >= limit) {
        if (looping) { if (loop_num_ > 0) --loop_num_; seek_sample(info_.loop_start); }
        else { done_ = true; finished = 1; }
    }
    remain = remain_frames();
    return 0;
}

}  // namespace aljibaxc
