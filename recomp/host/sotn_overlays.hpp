// SPDX-License-Identifier: GPL-2.0-or-later
// Symphony of the Night's compiled (AOT) code: PS.ELF and its ~180 overlays
// (res/ps/PSPBIN/*.bin). See sotn_overlays.cpp.
#pragma once
#include <cstdint>
#include "psprecomp/runtime.hpp"

namespace aljibaxc {
// Registers PS.ELF's compiled code and arms overlay switching. Returns false
// when the host was built without SotN's AOT code (ALJIBAXC_AOT_PS).
bool install_sotn_aot(psprecomp::Runtime &rt);
// The game finished loading code (sceKernelIcacheInvalidate*): installs the
// compiled code of whatever overlay is now in memory, or leaves its slot to the
// interpreter. A no-op unless install_sotn_aot armed it.
void sotn_code_loaded(psprecomp::Runtime &rt);
}  // namespace aljibaxc
