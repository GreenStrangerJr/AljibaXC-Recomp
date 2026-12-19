// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/ui_textures.hpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#pragma once

#include "ge_state.hpp"

#include "texture_decode.hpp"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

// Sharper 2D textures at a high internal resolution: the CPU side of
// what the renderer draws instead of the game's own 2D textures. Nothing here
// changes what the game reads; only the pictures the renderer samples.
namespace aljibaxc::core::gpu::ui {

// MMPX copies are made on a thread of their own, so a texture seen for the
// first time (a menu opening) never holds up a frame: the original is drawn
// until its copy is ready. submit() takes a copy of what decoding reads;
// take() hands over a finished image once.
class Upscaler {
public:
    Upscaler() = default;
    Upscaler(const Upscaler &) = delete;
    Upscaler &operator=(const Upscaler &) = delete;
    ~Upscaler();
    // False when the texture cannot be copied for another thread.
    bool submit(std::uint64_t key, const GuestMemory &memory, const TextureState &texture, std::uint32_t doublings);
    [[nodiscard]] bool pending(std::uint64_t key) const;
    // True once, with the image, when the copy for `key` is done; an empty
    // image when it could not be made.
    bool take(std::uint64_t key, std::vector<std::uint32_t> &pixels, std::uint32_t &width, std::uint32_t &height,
        double &milliseconds);
    [[nodiscard]] std::size_t queued() const;

private:
    struct Job {
        std::uint64_t key{};
        TextureSnapshot snapshot;
        std::uint32_t doublings{};
        std::vector<std::uint32_t> pixels;
        std::uint32_t width{};
        std::uint32_t height{};
        double milliseconds{};
        bool done{};
    };
    void run();
    mutable std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::shared_ptr<Job>> queue_;
    std::unordered_map<std::uint64_t, std::shared_ptr<Job>> jobs_;
    std::thread thread_;
    bool stop_{};
};

} // namespace aljibaxc::core::gpu::ui
