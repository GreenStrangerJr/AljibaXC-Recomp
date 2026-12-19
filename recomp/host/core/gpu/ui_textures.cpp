// SPDX-License-Identifier: MIT
// Copyright (c) 2026 PSPRecomp contributors
// Copyright (c) 2026 Yakumo contributors
// Ported from Yakumo (https://github.com/TeamGDB/Yakumo), profiles/mhp3rd/host/gpu/ui_textures.cpp
// at commit b61852a (2026-10-28); full license text: licenses/Yakumo-MIT.txt.
// Adapted for AljibaXC (a recompilation of The Dracula X Chronicles): changes are marked "AljibaXC:".
#include "gpu/ui_textures.hpp"

#include "gpu/mmpx.hpp"
#include "gpu/texture_decode.hpp"

#include <algorithm>
#include <array>
#include <chrono>

namespace aljibaxc::core::gpu::ui {

Upscaler::~Upscaler() {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

bool Upscaler::submit(
    std::uint64_t key, const GuestMemory &memory, const TextureState &texture, std::uint32_t doublings) {
    auto job = std::make_shared<Job>();
    job->key = key;
    job->doublings = doublings;
    if (!snapshot_texture(memory, texture, job->snapshot)) return false;
    std::lock_guard<std::mutex> lock(mutex_);
    if (jobs_.count(key) != 0u) return true;
    // Copies made and never asked for again (a texture seen for a moment)
    // are dropped rather than kept.
    if (jobs_.size() >= 32u) std::erase_if(jobs_, [](const auto &entry) { return entry.second->done; });
    jobs_.emplace(key, job);
    queue_.push_back(std::move(job));
    if (!thread_.joinable()) thread_ = std::thread([this] { run(); });
    wake_.notify_one();
    return true;
}

bool Upscaler::pending(std::uint64_t key) const {
    std::lock_guard<std::mutex> lock(mutex_);
    return jobs_.count(key) != 0u;
}

std::size_t Upscaler::queued() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return queue_.size();
}

bool Upscaler::take(std::uint64_t key, std::vector<std::uint32_t> &pixels, std::uint32_t &width, std::uint32_t &height,
    double &milliseconds) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = jobs_.find(key);
    if (found == jobs_.end() || !found->second->done) return false;
    pixels = std::move(found->second->pixels);
    width = found->second->width;
    height = found->second->height;
    milliseconds = found->second->milliseconds;
    jobs_.erase(found);
    return true;
}

void Upscaler::run() {
    for (;;) {
        std::shared_ptr<Job> job;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            job = std::move(queue_.front());
            queue_.pop_front();
        }
        const auto start = std::chrono::steady_clock::now();
        std::vector<std::uint32_t> image, doubled;
        std::uint32_t width = job->snapshot.texture.width, height = job->snapshot.texture.height;
        if (decode_snapshot(job->snapshot, image) && !image.empty()) {
            for (std::uint32_t i = 0; i < job->doublings; ++i) {
                mmpx_2x(image.data(), width, height, doubled);
                image.swap(doubled);
                width *= 2u;
                height *= 2u;
            }
        } else {
            image.clear();
        }
        const double milliseconds =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::lock_guard<std::mutex> lock(mutex_);
        job->pixels = std::move(image);
        job->width = width;
        job->height = height;
        job->milliseconds = milliseconds;
        job->done = true;
    }
}

} // namespace aljibaxc::core::gpu::ui
