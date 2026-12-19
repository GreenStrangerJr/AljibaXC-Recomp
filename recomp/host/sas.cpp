// SPDX-License-Identifier: GPL-2.0-or-later
// SAS mixer: VAG ADPCM voices with pitch, volume, ADSR envelopes, looping, noise.
#include "sas.hpp"
#include <algorithm>
#include <cmath>
#include <vector>

namespace aljibaxc {

SasCore &sas() { static SasCore s; return s; }

// ---------------------------------------------------------------- VAG
static const int kFilter[5][2] = {{0, 0}, {60, 0}, {115, -52}, {98, -55}, {122, -60}};

void VagDecoder::reset(std::uint32_t addr, std::uint32_t bytes, bool loop) {
    start = addr; size = bytes; pos = 0; loop_pos = 0; loop_enabled = loop; ended = false; loop_set = false;
    s1 = s2 = 0; idx = 28;
}

bool VagDecoder::decode_block(const std::function<std::uint8_t(std::uint32_t)> &read) {
    if (pos + 16 > size) { ended = true; return false; }
    std::uint8_t hdr = read(start + pos), flags = read(start + pos + 1);
    int shift = hdr & 15, filter = std::min(4, hdr >> 4);
    if (flags & 4) { loop_pos = pos; loop_set = true; }          // loop start
    for (int i = 0; i < 14; i++) {
        std::uint8_t b = read(start + pos + 2 + std::uint32_t(i));
        for (int n = 0; n < 2; n++) {
            int nib = (n ? b >> 4 : b) & 15;
            int s = std::int16_t(std::uint16_t(nib << 12)) >> shift;
            s += (s1 * kFilter[filter][0] + s2 * kFilter[filter][1]) >> 6;
            s = std::clamp(s, -32768, 32767);
            s2 = s1; s1 = s;
            block[std::size_t(i * 2 + n)] = std::int16_t(s);
        }
    }
    idx = 0;
    pos += 16;
    if (flags & 1) {                                              // end of sample data
        if ((flags & 2) && loop_enabled && loop_set) pos = loop_pos;   // loop end: jump back
        else if (flags & 2 && loop_enabled) pos = 0;
        else size = pos;                                          // play this block, then stop
    }
    if (flags == 7) { ended = true; return false; }               // explicit stop block
    return true;
}

bool VagDecoder::next(std::int16_t &out, const std::function<std::uint8_t(std::uint32_t)> &read) {
    if (ended) return false;
    if (idx >= 28 && !decode_block(read)) return false;
    out = block[std::size_t(idx++)];
    return true;
}

// ---------------------------------------------------------------- envelopes
void SasCore::init(std::uint32_t grain, std::uint32_t voices, std::uint32_t outmode, std::uint32_t rate) {
    grain_ = grain ? grain : 256; voices_ = std::min<std::uint32_t>(voices ? voices : 32, 32);
    outmode_ = outmode; rate_ = rate ? rate : 44100;
    v_ = {};
}

void SasCore::set_voice(int v, std::uint32_t addr, std::uint32_t size, bool loop) {
    SasVoice &s = voice(v);
    s.vag.reset(addr, size, loop);
    s.vag_set = true; s.noise = false;
}

void SasCore::key_on(int v) {
    SasVoice &s = voice(v);
    if (s.vag_set) s.vag.reset(s.vag.start, s.vag.size, s.vag.loop_enabled);
    s.on = true; s.phase = SasVoice::Attack; s.height = 0; s.frac = 0; s.cur = s.prev = 0;
}

void SasCore::key_off(int v) {
    SasVoice &s = voice(v);
    if (s.on) s.phase = SasVoice::Release;
}

void SasCore::set_adsr(int v, std::uint32_t flag, std::int64_t a, std::int64_t d, std::int64_t s, std::int64_t r) {
    SasVoice &x = voice(v);
    if (flag & 1) x.rate[0] = a;
    if (flag & 2) x.rate[1] = d;
    if (flag & 4) x.rate[2] = s;
    if (flag & 8) x.rate[3] = r;
}

void SasCore::set_adsr_mode(int v, std::uint32_t flag, int a, int d, int s, int r) {
    SasVoice &x = voice(v);
    if (flag & 1) x.mode[0] = a;
    if (flag & 2) x.mode[1] = d;
    if (flag & 4) x.mode[2] = s;
    if (flag & 8) x.mode[3] = r;
}

// SPU-style packed envelope (ADSR1 / ADSR2). Rate r (0..127) gives a step of
// (7 - (r & 3)) << (11 - r/4) per sample, on a 0x7FFF scale (finer rates step
// every 2^(r/4 - 11) samples); scaled here to the 0x40000000 height range.
static std::int64_t spu_rate(int r, bool decrease) {
    int shift = (r >> 2) - 11;
    double step = double(decrease ? (-8 + (r & 3)) : (7 - (r & 3)));
    double per_sample = shift < 0 ? step * double(1 << -shift) : step / double(1 << shift);
    return std::int64_t(std::fabs(per_sample) * 32768.0);
}

void SasCore::set_simple_adsr(int v, std::uint32_t e1, std::uint32_t e2) {
    SasVoice &x = voice(v);
    x.rate[0] = spu_rate(int((e1 >> 8) & 0x7F), false); x.mode[0] = (e1 & 0x8000) ? 2 : 0;
    x.rate[1] = spu_rate(int(((e1 >> 4) & 0xF) * 4), true); x.mode[1] = 4;
    x.sustain_level = double((e1 & 0xF) + 1) * (kMax / 16.0);
    bool sdec = (e2 >> 14) & 1;
    x.rate[2] = spu_rate(int((e2 >> 6) & 0x7F), sdec);
    x.mode[2] = sdec ? ((e2 & 0x8000) ? 4 : 1) : ((e2 & 0x8000) ? 2 : 0);
    x.rate[3] = spu_rate(int((e2 & 0x1F) * 4), true); x.mode[3] = (e2 & 0x20) ? 4 : 1;
}

// Curve modes: 0 linear up, 1 linear down, 2 bent up (fast then slow above 3/4),
// 3 reverse-exponential down, 4 exponential down, 5 exponential up.
static double apply(double h, std::int64_t rate, int mode) {
    double r = double(rate);
    switch (mode) {
    case 0: return h + r;
    case 1: return h - r;
    case 2: return h + (h < SasCore::kMax * 0.75 ? r : r / 4);
    case 3: return h - r * (1.0 - h / SasCore::kMax + 0.05);
    case 4: return h - r * (h / SasCore::kMax + 1e-4);
    default: return h + r * (h / SasCore::kMax + 1e-4);
    }
}

void SasCore::step_envelope(SasVoice &v) {
    switch (v.phase) {
    case SasVoice::Attack:
        v.height = apply(v.height, v.rate[0], v.mode[0]);
        if (v.height >= kMax) { v.height = kMax; v.phase = SasVoice::Decay; }
        break;
    case SasVoice::Decay:
        v.height = apply(v.height, v.rate[1], v.mode[1]);
        if (v.height <= v.sustain_level) { v.height = v.sustain_level; v.phase = SasVoice::Sustain; }
        break;
    case SasVoice::Sustain:
        v.height = std::clamp(apply(v.height, v.rate[2], v.mode[2]), 0.0, kMax);
        break;
    case SasVoice::Release:
        v.height = apply(v.height, v.rate[3], v.mode[3]);
        if (v.height <= 0) { v.height = 0; v.phase = SasVoice::Off; v.on = false; }
        break;
    default: break;
    }
}

std::uint32_t SasCore::end_flags() const {
    std::uint32_t f = 0;
    for (std::uint32_t i = 0; i < voices_; i++) if (!v_[i].on) f |= 1u << i;
    return f;
}
std::uint32_t SasCore::pause_flags() const {
    std::uint32_t f = 0;
    for (std::uint32_t i = 0; i < voices_; i++) if (v_[i].paused) f |= 1u << i;
    return f;
}

// ---------------------------------------------------------------- mixing
void SasCore::mix(std::int16_t *out, bool add, int add_l, int add_r, const std::function<std::uint8_t(std::uint32_t)> &read) {
    std::vector<std::int32_t> l(grain_), r(grain_);
    for (std::uint32_t vi = 0; vi < voices_; vi++) {
        SasVoice &v = v_[vi];
        if (!v.on || v.paused) continue;
        const double step = double(v.pitch) / 4096.0;
        for (std::uint32_t i = 0; i < grain_ && v.on; i++) {
            double s;
            if (v.noise) {
                v.noise_lfsr = v.noise_lfsr * 1103515245u + 12345u;
                s = double(std::int16_t(v.noise_lfsr >> 16));
            } else {
                v.frac += step;
                while (v.frac >= 1.0) {
                    v.frac -= 1.0;
                    v.prev = v.cur;
                    std::int16_t n;
                    if (!v.vag.next(n, read)) { v.on = false; v.phase = SasVoice::Off; break; }
                    v.cur = n;
                }
                if (!v.on) break;
                s = double(v.prev) + (double(v.cur) - double(v.prev)) * v.frac;     // linear interpolation
            }
            step_envelope(v);
            double env = v.height / kMax;
            l[i] += std::int32_t(s * env * v.vol_l / 4096.0);
            r[i] += std::int32_t(s * env * v.vol_r / 4096.0);
        }
    }
    for (std::uint32_t i = 0; i < grain_; i++) {
        if (add) {
            l[i] = l[i] * add_l / 0x8000 + out[2 * i];
            r[i] = r[i] * add_r / 0x8000 + out[2 * i + 1];
        }
        out[2 * i] = std::int16_t(std::clamp(l[i], -32768, 32767));
        out[2 * i + 1] = std::int16_t(std::clamp(r[i], -32768, 32767));
    }
}

}  // namespace aljibaxc
