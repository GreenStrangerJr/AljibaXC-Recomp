// SPDX-License-Identifier: GPL-2.0-or-later
// Audio outputs: per-channel WAV dump (headless) and SDL3 playback.
#pragma once
#include "backends.hpp"
#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace aljibaxc {

// Converts one sceAudio output block to stereo s16 at the channel volume (0x8000 = full).
void to_stereo(const std::int16_t *in, std::uint32_t count, bool stereo, int vol_l, int vol_r, std::vector<std::int16_t> &out);

class WavDump : public AudioBackend {
public:
    explicit WavDump(std::string dir) : dir_(std::move(dir)) {}
    ~WavDump() override;
    void output(int ch, const std::int16_t *samples, std::uint32_t count, bool stereo, int vol_l, int vol_r) override;
    std::uint64_t frames(int ch) const { return ch >= 0 && ch < 8 ? frames_[ch] : 0; }
private:
    void finish(int ch);
    std::string dir_;
    std::ofstream f_[8];
    std::uint64_t frames_[8]{};
};

}  // namespace aljibaxc
