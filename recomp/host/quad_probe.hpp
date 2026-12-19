// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <psprecomp/runtime.hpp>
namespace aljibaxc {
// Diagnostics (ALJIBAXC_TRACE_QUADS=1): who draws the flat textured quads (vertex
// type 0x19E: the frozen trees, particles, items) and with what, one frame in
// every ~2 s. See quad_probe.cpp.
void install_quad_probe(psprecomp::Runtime &rt);
}  // namespace aljibaxc
