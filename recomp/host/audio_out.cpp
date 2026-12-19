// SPDX-License-Identifier: GPL-2.0-or-later
#include "audio_out.hpp"
#include <algorithm>
#include <filesystem>

namespace aljibaxc {

void to_stereo(const std::int16_t *in, std::uint32_t count, bool stereo, int vol_l, int vol_r, std::vector<std::int16_t> &out) {
    out.resize(std::size_t(count) * 2);
    for (std::uint32_t i = 0; i < count; i++) {
        int l = stereo ? in[2 * i] : in[i], r = stereo ? in[2 * i + 1] : in[i];
        out[2 * i] = std::int16_t(std::clamp(l * vol_l / 0x8000, -32768, 32767));
        out[2 * i + 1] = std::int16_t(std::clamp(r * vol_r / 0x8000, -32768, 32767));
    }
}

static void wav_header(std::ofstream &f, std::uint32_t frames) {
    auto u32 = [&](std::uint32_t v) { f.write(reinterpret_cast<const char *>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { f.write(reinterpret_cast<const char *>(&v), 2); };
    f.seekp(0);
    f.write("RIFF", 4); u32(36 + frames * 4); f.write("WAVEfmt ", 8);
    u32(16); u16(1); u16(2); u32(44100); u32(44100 * 4); u16(4); u16(16);
    f.write("data", 4); u32(frames * 4);
}

void WavDump::output(int ch, const std::int16_t *samples, std::uint32_t count, bool stereo, int vol_l, int vol_r) {
    if (ch < 0 || ch >= 8) return;
    if (!f_[ch].is_open()) {
        std::filesystem::create_directories(dir_);
        f_[ch].open(dir_ + "/ch" + std::to_string(ch) + ".wav", std::ios::binary);
        wav_header(f_[ch], 0);
    }
    std::vector<std::int16_t> st;
    to_stereo(samples, count, stereo, vol_l, vol_r, st);
    f_[ch].seekp(0, std::ios::end);
    f_[ch].write(reinterpret_cast<const char *>(st.data()), std::streamsize(st.size() * 2));
    frames_[ch] += count;
}

void WavDump::finish(int ch) {
    if (!f_[ch].is_open()) return;
    wav_header(f_[ch], std::uint32_t(frames_[ch]));
    f_[ch].close();
}

WavDump::~WavDump() { for (int i = 0; i < 8; i++) finish(i); }

}  // namespace aljibaxc
