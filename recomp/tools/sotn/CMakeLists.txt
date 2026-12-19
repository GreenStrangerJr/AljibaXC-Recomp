# SPDX-License-Identifier: GPL-2.0-or-later
# The overlay preparation tool for Symphony of the Night's AOT code (built by the
# build scripts before psp_recomp runs; see sotn_overlays.cpp).
cmake_minimum_required(VERSION 3.20)
project(sotn_overlays CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
add_executable(sotn_overlays sotn_overlays.cpp)
