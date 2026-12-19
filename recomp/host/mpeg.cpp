// SPDX-License-Identifier: GPL-2.0-or-later
#include "mpeg.hpp"
#include "atrac.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>

#ifdef ALJIBAXC_WITH_FFMPEG
extern "C" {
#include <libavcodec/avcodec.h>
}
#endif

namespace aljibaxc {

struct MovieDecoder::Impl {
#ifdef ALJIBAXC_WITH_FFMPEG
    AVCodecContext *vctx{}; AVCodecParserContext *parser{}; AVPacket *pkt{}; AVFrame *frm{};
#endif
    std::unique_ptr<AtracDecoder> audio;
    int audio_block{};
};

MovieDecoder::MovieDecoder() : impl_(std::make_unique<Impl>()) {
#ifdef ALJIBAXC_WITH_FFMPEG
    const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_H264);
    if (!c) return;
    impl_->vctx = avcodec_alloc_context3(c);
    impl_->parser = av_parser_init(AV_CODEC_ID_H264);
    impl_->pkt = av_packet_alloc(); impl_->frm = av_frame_alloc();
    ok_ = impl_->vctx && impl_->parser && impl_->pkt && impl_->frm && avcodec_open2(impl_->vctx, c, nullptr) >= 0;
#endif
}

MovieDecoder::~MovieDecoder() {
#ifdef ALJIBAXC_WITH_FFMPEG
    if (impl_->parser) av_parser_close(impl_->parser);
    avcodec_free_context(&impl_->vctx); av_packet_free(&impl_->pkt); av_frame_free(&impl_->frm);
#endif
}

void MovieDecoder::flush_all() {
    ps_.clear(); ps_pos_ = 0; ves_.clear(); ves_pts_.clear(); aes_.clear();
    video_.clear(); audio_.clear(); eof_ = false; last_vpts_ = last_apts_ = -1;
    fed_ = demuxed_ = 0; last_video_end_ = last_audio_end_ = 0;
#ifdef ALJIBAXC_WITH_FFMPEG
    if (impl_->vctx) avcodec_flush_buffers(impl_->vctx);
#endif
}

void MovieDecoder::feed(const std::uint8_t *d, std::size_t n) {
    if (ps_pos_ > (1u << 20)) { ps_.erase(ps_.begin(), ps_.begin() + std::ptrdiff_t(ps_pos_)); ps_pos_ = 0; }
    ps_.insert(ps_.end(), d, d + n);
    fed_ += n;
    demux();
}

static std::int64_t read_pts(const std::uint8_t *p) {
    return (std::int64_t(p[0] & 0x0E) << 29) | (std::int64_t(p[1]) << 22) | (std::int64_t(p[2] & 0xFE) << 14) |
           (std::int64_t(p[3]) << 7) | (p[4] >> 1);
}

void MovieDecoder::demux() {
    while (ps_.size() - ps_pos_ >= 6) {
        const std::uint8_t *p = ps_.data() + ps_pos_;
        std::size_t left = ps_.size() - ps_pos_;
        if (p[0] != 0 || p[1] != 0 || p[2] != 1) { ++ps_pos_; ++demuxed_; continue; }   // resync (skipped bytes are consumed too)
        std::uint8_t id = p[3];
        if (id == 0xBA) {                                     // pack header (MPEG-2: 14 bytes + stuffing)
            if (left < 14) return;
            ps_pos_ += 14 + (p[13] & 7); demuxed_ += 14 + (p[13] & 7);
            continue;
        }
        if (id == 0xB9) { ps_pos_ += 4; demuxed_ += 4; continue; }   // program end
        std::size_t len = std::size_t(p[4] << 8 | p[5]);
        if (left < 6 + len) return;                           // wait for the rest of the packet
        ++stats.packets;
        bool video = id >= 0xE0 && id <= 0xEF;
        if (video && video_id_ < 0) video_id_ = id;
        if ((video && id == video_id_) || id == 0xBD) {
            const std::uint8_t *h = p + 6;
            std::size_t hl = 3 + h[2];
            std::int64_t pts = (h[1] & 0x80) && len >= 8 ? read_pts(h + 3) : -1;
            const std::uint8_t *pay = h + hl;
            std::size_t pn = len > hl ? len - hl : 0;
            if (video) {
                if (pts >= 0) ves_pts_.push_back({ves_.size(), pts});
                ves_.insert(ves_.end(), pay, pay + pn);
            } else if (pn >= 4 && pay[0] == 0x00) {          // PSMF Atrac stream: 4-byte substream header
                if (pts >= 0 && aes_pts_ < 0) aes_pts_ = pts;
                aes_.insert(aes_.end(), pay + 4, pay + pn);
            }
        }
        ps_pos_ += 6 + len;
        demuxed_ += 6 + len;
    }
    split_video(false);
    split_audio();
}

void MovieDecoder::split_video(bool final) {
#ifdef ALJIBAXC_WITH_FFMPEG
    if (!ok_) return;
    std::size_t pos = 0;
    while (pos < ves_.size() || final) {
        std::uint8_t *out = nullptr; int outn = 0;
        int used = av_parser_parse2(impl_->parser, impl_->vctx, &out, &outn,
                                    pos < ves_.size() ? ves_.data() + pos : nullptr, int(ves_.size() - pos),
                                    AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
        if (outn > 0) {
            AccessUnit au; au.data.assign(out, out + outn);
            // PTS of the PES that holds the start of this unit, else extrapolate (29.97 fps)
            std::size_t start = pos + std::size_t(std::max(used, 0)) >= std::size_t(outn) ? pos + std::size_t(std::max(used, 0)) - std::size_t(outn) : 0;
            std::int64_t pts = -1;
            while (!ves_pts_.empty() && ves_pts_.front().first <= start) { pts = ves_pts_.front().second; ves_pts_.pop_front(); }
            au.pts = pts >= 0 ? pts : (last_vpts_ >= 0 ? last_vpts_ + 3003 : 0);
            au.stream_end = demuxed_;
            last_vpts_ = au.pts;
            video_.push_back(std::move(au));
            ++stats.video_aus;
        }
        if (used <= 0) { if (final || pos >= ves_.size()) break; }
        pos += std::size_t(std::max(used, 0));
        if (final && pos >= ves_.size() && outn == 0) break;
    }
    ves_.erase(ves_.begin(), ves_.begin() + std::ptrdiff_t(std::min(pos, ves_.size())));
    for (auto &e : ves_pts_) e.first = e.first >= pos ? e.first - pos : 0;
#else
    (void)final;
#endif
}

void MovieDecoder::split_audio() {
    std::size_t p = 0;
    while (p + 8 <= aes_.size()) {
        if (aes_[p] != 0x0F || aes_[p + 1] != 0xD0) { ++p; continue; }
        std::size_t frame = std::size_t(((aes_[p + 2] & 0x03) << 8) | aes_[p + 3]) * 8 + 8;
        if (p + 8 + frame > aes_.size()) break;
        AccessUnit au; au.data.assign(aes_.begin() + std::ptrdiff_t(p), aes_.begin() + std::ptrdiff_t(p + 8 + frame));
        au.pts = aes_pts_ >= 0 ? aes_pts_ : (last_apts_ >= 0 ? last_apts_ + 4180 : 0);   // 2048 samples @ 44.1 kHz in 90 kHz ticks
        aes_pts_ = -1; last_apts_ = au.pts;
        au.stream_end = demuxed_;
        audio_.push_back(std::move(au));
        ++stats.audio_aus;
        p += 8 + frame;
    }
    aes_.erase(aes_.begin(), aes_.begin() + std::ptrdiff_t(p));
}

bool MovieDecoder::pop_video(AccessUnit &au) {
    if (video_.empty() && eof_) split_video(true);
    if (video_.empty()) return false;
    au = std::move(video_.front()); video_.pop_front();
    last_video_end_ = std::max(last_video_end_, au.stream_end);
    if (video_.empty() && eof_) last_video_end_ = fed_;   // last frame: the ring drains
    return true;
}
bool MovieDecoder::pop_audio(AccessUnit &au) {
    if (audio_.empty()) return false;
    au = std::move(audio_.front()); audio_.pop_front();
    last_audio_end_ = std::max(last_audio_end_, au.stream_end);
    return true;
}

// Ring occupancy: on the PSP, sceMpeg copies packets out of the ring into
// per-stream buffers as it reads, so a ring packet is free once the reader has
// passed it, whichever stream it was read for: consumed up to the furthest stream
// position. A stream with nothing queued counts as consumed up to everything
// demuxed, so at the end of the file the ring drains completely (players wait
// for a fully free ring to end the movie) without relying on an EOF signal.
std::uint64_t MovieDecoder::occupancy() const {
    const std::uint64_t cv = video_.empty() ? std::max(last_video_end_, demuxed_) : last_video_end_;
    const std::uint64_t ca = audio_.empty() ? std::max(last_audio_end_, demuxed_) : last_audio_end_;
    const std::uint64_t consumed = std::max(cv, ca);
    return fed_ > consumed ? fed_ - consumed : 0;
}

bool MovieDecoder::decode_video(const AccessUnit *au, std::vector<std::uint8_t> &out, int stride, int fmt, int &w, int &h) {
#ifdef ALJIBAXC_WITH_FFMPEG
    if (!ok_) return false;
    if (au) {
        if (av_new_packet(impl_->pkt, int(au->data.size())) < 0) return false;
        std::memcpy(impl_->pkt->data, au->data.data(), au->data.size());
        impl_->pkt->pts = au->pts;
        int r = avcodec_send_packet(impl_->vctx, impl_->pkt);
        av_packet_unref(impl_->pkt);
        if (r < 0 && r != AVERROR(EAGAIN)) return false;
    } else {
        avcodec_send_packet(impl_->vctx, nullptr);           // flush
    }
    if (avcodec_receive_frame(impl_->vctx, impl_->frm) < 0) return false;
    AVFrame *f = impl_->frm;
    w = std::min(f->width, stride); h = std::min(f->height, 272);
    int bpp = fmt == 3 ? 4 : 2;
    out.assign(std::size_t(stride) * std::size_t(h) * std::size_t(bpp), 0);
    for (int y = 0; y < h; y++) {
        const std::uint8_t *Y = f->data[0] + y * f->linesize[0];
        const std::uint8_t *U = f->data[1] + (y / 2) * f->linesize[1];
        const std::uint8_t *V = f->data[2] + (y / 2) * f->linesize[2];
        for (int x = 0; x < w; x++) {
            int c = Y[x] - 16, d = U[x / 2] - 128, e = V[x / 2] - 128;          // BT.601 limited range
            int r = std::clamp((298 * c + 409 * e + 128) >> 8, 0, 255);
            int g = std::clamp((298 * c - 100 * d - 208 * e + 128) >> 8, 0, 255);
            int b = std::clamp((298 * c + 516 * d + 128) >> 8, 0, 255);
            std::uint8_t *px = out.data() + (std::size_t(y) * std::size_t(stride) + std::size_t(x)) * std::size_t(bpp);
            if (bpp == 4) { px[0] = std::uint8_t(r); px[1] = std::uint8_t(g); px[2] = std::uint8_t(b); px[3] = 255; continue; }
            std::uint16_t v = fmt == 0 ? std::uint16_t((r >> 3) | ((g >> 2) << 5) | ((b >> 3) << 11))
                            : fmt == 1 ? std::uint16_t((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10) | 0x8000)
                            : std::uint16_t((r >> 4) | ((g >> 4) << 4) | ((b >> 4) << 8) | 0xF000);
            px[0] = std::uint8_t(v); px[1] = std::uint8_t(v >> 8);
        }
    }
    av_frame_unref(f);
    ++stats.pictures;
    return true;
#else
    (void)au; (void)out; (void)stride; (void)fmt; (void)w; (void)h;
    return false;
#endif
}

int MovieDecoder::decode_audio(const AccessUnit &au, std::int16_t *out) {
    if (au.data.size() < 8) return 0;
    int block = int(au.data.size()) - 8;
    if (!impl_->audio || impl_->audio_block != block) {
        AtracInfo info;
        info.codec = 2; info.channels = std::max(1, (au.data[2] >> 2) & 7); info.sample_rate = 44100;
        info.block_align = block; info.bitrate = block * 8 * 44100 / 2048;
        impl_->audio = make_atrac_decoder();
        if (!impl_->audio->open(info)) { impl_->audio.reset(); return 0; }
        impl_->audio_block = block;
    }
    int n = impl_->audio->decode(au.data.data() + 8, std::size_t(block), out, 2048);
    if (n > 0) ++stats.audio_frames;
    return std::max(n, 0);
}

}  // namespace aljibaxc
