// SPDX-License-Identifier: GPL-2.0-or-later
// SAS: the PSP's sound-effect mixer - VAG ADPCM voices with pitch, volume,
// ADSR envelopes, looping and noise. Our own implementation.
#pragma once
#include <array>
#include <cstdint>
#include <functional>

namespace aljibaxc {

// Decodes PSP VAG ADPCM (16-byte blocks: shift/filter, flags, 28 nibbles).
struct VagDecoder {
    std::uint32_t start{}, size{}, pos{};      // guest address, byte size, byte offset of the next block
    std::uint32_t loop_pos{};                  // block offset to jump back to
    bool loop_enabled{}, ended{}, loop_set{};
    int s1{}, s2{};                            // filter history
    std::array<std::int16_t, 28> block{};
    int idx{28};
    void reset(std::uint32_t addr, std::uint32_t bytes, bool loop);
    // `read` fetches guest bytes; returns false at end of data.
    bool next(std::int16_t &out, const std::function<std::uint8_t(std::uint32_t)> &read);
private:
    bool decode_block(const std::function<std::uint8_t(std::uint32_t)> &read);
};

struct SasVoice {
    VagDecoder vag;
    bool vag_set{}, on{}, paused{}, noise{};
    std::uint32_t pitch{0x1000};
    int vol_l{0x1000}, vol_r{0x1000};
    // envelope: height 0..kMax, phases attack -> decay -> sustain -> release
    enum Phase { Off, Attack, Decay, Sustain, Release } phase{Off};
    double height{};
    std::int64_t rate[4]{0x7FFFFFFF, 0, 0, 0x7FFFFFFF};   // A D S R
    int mode[4]{0, 4, 0, 4};                             // curve per phase
    double sustain_level{0x40000000};
    // resampling
    double frac{};
    std::int16_t cur{}, prev{};
    std::uint32_t noise_freq{}, noise_lfsr{0x1234};
};

class SasCore {
public:
    static constexpr int kVoices = 32;
    static constexpr double kMax = 0x40000000;

    void init(std::uint32_t grain, std::uint32_t voices, std::uint32_t outmode, std::uint32_t rate);
    std::uint32_t grain() const { return grain_; }
    void set_grain(std::uint32_t g) { grain_ = g; }
    std::uint32_t outmode() const { return outmode_; }
    void set_outmode(std::uint32_t m) { outmode_ = m; }

    SasVoice &voice(int v) { return v_[std::size_t(v & 31)]; }
    void set_voice(int v, std::uint32_t addr, std::uint32_t size, bool loop);
    void key_on(int v);
    void key_off(int v);
    void set_adsr(int v, std::uint32_t flag, std::int64_t a, std::int64_t d, std::int64_t s, std::int64_t r);
    void set_adsr_mode(int v, std::uint32_t flag, int a, int d, int s, int r);
    void set_simple_adsr(int v, std::uint32_t env1, std::uint32_t env2);
    std::uint32_t end_flags() const;
    std::uint32_t pause_flags() const;
    int envelope(int v) const { return int(v_[std::size_t(v & 31)].height); }

    // Mixes one grain of stereo s16 into `out` (overwrite, or add with volumes).
    void mix(std::int16_t *out, bool add, int add_l, int add_r, const std::function<std::uint8_t(std::uint32_t)> &read);

private:
    void step_envelope(SasVoice &v);
    std::array<SasVoice, kVoices> v_{};
    std::uint32_t grain_{256}, voices_{32}, outmode_{0}, rate_{44100};
};

SasCore &sas();

}  // namespace aljibaxc
