// SPDX-License-Identifier: GPL-2.0-or-later
// AljibaXC: stands in for PPSSPP's Common/Log.h. Errors, warnings and notes go to
// stderr (the host's log), prefixed [prx]; debug lines are dropped.
#pragma once
#include <cstdio>

namespace Log { enum Category { Loader }; }

#define ALJIBAXC_PRX_LOG(...) (std::fprintf(stderr, "[prx] " __VA_ARGS__), std::fputc('\n', stderr))
#define ERROR_LOG(category, ...) ALJIBAXC_PRX_LOG(__VA_ARGS__)
#define WARN_LOG(category, ...) ALJIBAXC_PRX_LOG(__VA_ARGS__)
#define INFO_LOG(category, ...) ALJIBAXC_PRX_LOG(__VA_ARGS__)
#define DEBUG_LOG(category, ...) ((void)0)
