// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC: stands in for PPSSPP's Common/Swap.h. Every platform AljibaXC builds for
// (x86-64, ARM64) is little-endian, as the PSP is, so the _le types are the plain ones.
#pragma once
#include <bit>
#include "Common/CommonTypes.h"

static_assert(std::endian::native == std::endian::little, "AljibaXC's PrxDecrypter shim assumes a little-endian host");
typedef u16 u16_le;
typedef u32 u32_le;
typedef u64 u64_le;
typedef s16 s16_le;
typedef s32 s32_le;
typedef s64 s64_le;
