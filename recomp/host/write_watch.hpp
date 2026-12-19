// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <psprecomp/runtime.hpp>
#include <cstdint>
#include <cstdio>
namespace aljibaxc {
// Diagnostics: which game functions write a memory range (see write_watch.cpp).
void install_write_watch(psprecomp::Runtime &rt);
// The Vulkan backend reports draws of the watched textures (ALJIBAXC_TRACE_WRITE_TEX).
bool write_watch_texture(std::uint32_t texture);
void write_watch_note(std::uint32_t texture, std::uint32_t address, std::uint32_t bytes);
// F12 reports: start watching at run time (no environment variables) and copy
// the watch's lines into a file (the report's watch.txt); nullptr stops copying.
void write_watch_start(psprecomp::Runtime &rt);
void write_watch_log_to(std::FILE *file);
void write_watch_clear();   // stop watching all ranges
}  // namespace aljibaxc
