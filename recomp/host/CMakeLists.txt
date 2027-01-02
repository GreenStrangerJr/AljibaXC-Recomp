# AljibaXC - the recompilation host on PSPRecomp. Builds with MSVC (Windows) or GCC/Clang.
#   cmake -S . -B build -DPSPRECOMP_DIR=C:/src/PSPRecomp [-DALJIBAXC_AOT_DIR=path/to/psp_recomp/output]
cmake_minimum_required(VERSION 3.20)
project(AljibaXC C CXX)   # C: PPSSPP's libkirk (recomp/third_party/ppsspp)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PSPRECOMP_DIR "" CACHE PATH "PSPRecomp checkout (contains include/ and src/)")
set(ALJIBAXC_AOT_DIR "" CACHE PATH "psp_recomp --auto output for BOOT.BIN (optional; interpreter only if empty)")
if(NOT EXISTS "${PSPRECOMP_DIR}/include/psprecomp/runtime.hpp")
  message(FATAL_ERROR "Set PSPRECOMP_DIR to a PSPRecomp checkout")
endif()

# Production fast paths of the generated code (PSPRecomp's own options of these names,
# which this file does not read, as it compiles the framework itself): no per-store
# write-watch test in the AOT stores (guest_memory.hpp), no chain-observer or dispatch
# counter branches in chained calls (runtime.hpp). Off by default: with it on, the
# ALJIBAXC_TRACE_WRITE_* diagnostics (write_watch.cpp) do nothing. Defined for every
# target, so no two units see the framework headers differently. Every AOT unit rebuilds.
option(ALJIBAXC_AOT_PRODUCTION "Compile out the AOT write-watch test and chain diagnostics" OFF)
if(ALJIBAXC_AOT_PRODUCTION)
  add_compile_definitions(PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH=1 PSPRECOMP_AOT_PRODUCTION_FASTPATHS=1)
  message(STATUS "AljibaXC: AOT production fast paths on (no write-watch/chain diagnostics)")
endif()

set(FRAMEWORK decoder deflate elf32 guest_memory interpreter nid_registry runtime sha256)
list(TRANSFORM FRAMEWORK PREPEND "${PSPRECOMP_DIR}/src/")
list(TRANSFORM FRAMEWORK APPEND ".cpp")

set(ALJIBAXC_HOST_SOURCES main.cpp release.cpp kernel.cpp hle_kernel.cpp hle_io.cpp hle_av.cpp hle_system.cpp save_store.cpp vfpu_ext.cpp iso.cpp ge_soft.cpp sas.cpp audio_out.cpp atrac.cpp mpeg.cpp crash_win.cpp fps60.cpp debug_objects.cpp debug_warp.cpp debug_flags.cpp game_fixes.cpp local_coop.cpp rondo_fixes.cpp rondo_scenes.cpp native_menu.cpp frontend.cpp settings.cpp postfx.cpp cow_snapshot.cpp paths.cpp anim_trace.cpp write_probe.cpp quad_probe.cpp write_watch.cpp input_replay.cpp sotn_overlays.cpp sotn_options.cpp
    pk/save_data/aes128.cpp pk/save_data/savedata_crypto.cpp pk/save_data/param_sfo.cpp pk/crypto_keys_builtin.cpp
    ../third_party/tiny_aes/aes.c gpu_raster.cpp ${FRAMEWORK})
if(ANDROID)
  # Android: the program is libmain.so, which SDL's activity loads and calls
  # (SDL_main); recomp/android/build_android.ps1 packs it into an APK.
  add_library(AljibaXC SHARED ${ALJIBAXC_HOST_SOURCES})
  set_target_properties(AljibaXC PROPERTIES OUTPUT_NAME main)
  target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_ANDROID_APP=1)
  target_link_libraries(AljibaXC PRIVATE android log mediandk)   # mediandk: FFmpeg's MediaCodec support (libavcodec)
  # AljibaXC: calls between our own functions go straight to them
  # instead of through the PLT (@plt was 3.4% of the game thread on the slow phone). Host sources are
  # compiled with hidden visibility and the library binds its own functions at link time
  # (-Bsymbolic-functions; this also covers the generated AOT units without recompiling them).
  # What Android looks up by name stays exported: SDL_main (SDL_DECLSPEC) and the JNI entry points
  # (JNIEXPORT). Cost: the watchdog backtrace shows library+offset without our function names.
  # -DALJIBAXC_ANDROID_DIRECT_CALLS=OFF builds as before.
  option(ALJIBAXC_ANDROID_DIRECT_CALLS "Android: hidden visibility and -Bsymbolic-functions for libmain.so" ON)
  if(ALJIBAXC_ANDROID_DIRECT_CALLS)
    target_compile_options(AljibaXC PRIVATE -fvisibility=hidden -fvisibility-inlines-hidden)
    target_link_options(AljibaXC PRIVATE -Wl,-Bsymbolic-functions)
  endif()
  # AljibaXC: ThinLTO over the host and PSPRecomp framework sources,
  # so small functions in other files are inlined (GuestMemory::load32 was 2.1% of the game thread on the
  # slow phone as an out-of-line call). The generated AOT units and the vcpkg libraries stay ordinary
  # objects (each AOT unit already needs over 1 GB to compile).
  # Measured on the slow phone 2026-12-21: no change (GE lists 2.52 us/draw either way, load32 still out of line), so it
  # stays off by default; -DALJIBAXC_ANDROID_THINLTO_TRY=ON turns it on for experiments (e.g. with PGO).
  option(ALJIBAXC_ANDROID_THINLTO_TRY "Android: ThinLTO for the host and framework sources of libmain.so" OFF)
  if(ALJIBAXC_ANDROID_THINLTO_TRY)
    target_compile_options(AljibaXC PRIVATE -flto=thin)
    target_link_options(AljibaXC PRIVATE -flto=thin)
  endif()
  # AljibaXC: profile-guided optimisation of the host and framework
  # sources (not the AOT units). GENERATE builds the instrumented library (main.cpp writes
  # aljibaxc-pgo-*.profraw in the app's folder); USE builds with the merged profile
  # ALJIBAXC_ANDROID_PGO_DATA (made with llvm-profdata merge).
  # recomp/android/build_android.ps1 -Pgo Generate|Use sets both; a build without -Pgo is OFF.
  set(ALJIBAXC_ANDROID_PGO "OFF" CACHE STRING "Android PGO: OFF, GENERATE or USE")
  set_property(CACHE ALJIBAXC_ANDROID_PGO PROPERTY STRINGS OFF GENERATE USE)
  set(ALJIBAXC_ANDROID_PGO_DATA "" CACHE FILEPATH "Android PGO: the merged .profdata for USE")
  if(ALJIBAXC_ANDROID_PGO STREQUAL "GENERATE")
    target_compile_options(AljibaXC PRIVATE -fprofile-generate)
    target_link_options(AljibaXC PRIVATE -fprofile-generate)
    target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_PGO_GENERATE=1)
    message(STATUS "AljibaXC: PGO instrumented build (slow; for recording a profile only)")
  elseif(ALJIBAXC_ANDROID_PGO STREQUAL "USE")
    if(NOT EXISTS "${ALJIBAXC_ANDROID_PGO_DATA}")
      message(FATAL_ERROR "ALJIBAXC_ANDROID_PGO=USE needs ALJIBAXC_ANDROID_PGO_DATA (a merged .profdata): '${ALJIBAXC_ANDROID_PGO_DATA}'")
    endif()
    # Functions changed since the profile was recorded are simply compiled without it.
    target_compile_options(AljibaXC PRIVATE "-fprofile-use=${ALJIBAXC_ANDROID_PGO_DATA}"
        -Wno-profile-instr-unprofiled -Wno-profile-instr-out-of-date -Wno-profile-instr-missing -Wno-backend-plugin)
    target_link_options(AljibaXC PRIVATE "-fprofile-use=${ALJIBAXC_ANDROID_PGO_DATA}")
    set_property(SOURCE ${ALJIBAXC_HOST_SOURCES} APPEND PROPERTY OBJECT_DEPENDS "${ALJIBAXC_ANDROID_PGO_DATA}")
    message(STATUS "AljibaXC: PGO with ${ALJIBAXC_ANDROID_PGO_DATA}")
  elseif(NOT ALJIBAXC_ANDROID_PGO STREQUAL "OFF")
    message(FATAL_ERROR "ALJIBAXC_ANDROID_PGO must be OFF, GENERATE or USE")
  endif()
else()
  add_executable(AljibaXC ${ALJIBAXC_HOST_SOURCES})
endif()
# PSP save-data protection ported from PortableKit (MIT; CREDITS.md). tiny-AES
# (Unlicense) is compiled as C++, as PortableKit does: its header has no extern "C".
set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/../third_party/tiny_aes/aes.c" PROPERTIES LANGUAGE CXX)
target_include_directories(AljibaXC PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/pk" "${CMAKE_CURRENT_SOURCE_DIR}/../third_party")
target_include_directories(AljibaXC PRIVATE "${PSPRECOMP_DIR}/include" "${CMAKE_CURRENT_SOURCE_DIR}")

# PRX decryption from PPSSPP (GPL; CREDITS.md, recomp/third_party/ppsspp/README.md):
# EBOOT.BIN is decrypted when the disc image has no plain BOOT.BIN (PSN images).
set(ALJIBAXC_PPSSPP_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/ppsspp")
add_library(aljibaxc_prx STATIC
    "${ALJIBAXC_PPSSPP_DIR}/Core/ELF/PrxDecrypter.cpp"
    "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/AES.c" "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/SHA1.c"
    "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/amctrl.c" "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/bn.c"
    "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/ec.c" "${ALJIBAXC_PPSSPP_DIR}/ext/libkirk/kirk_engine.c")
target_include_directories(aljibaxc_prx PUBLIC "${ALJIBAXC_PPSSPP_DIR}")
if(ANDROID)
  set_target_properties(aljibaxc_prx PROPERTIES POSITION_INDEPENDENT_CODE ON)   # linked into libmain.so
endif()
target_link_libraries(AljibaXC PRIVATE aljibaxc_prx)

# Generated AOT code (psp_recomp --auto output). Each unit needs well over 1 GB
# of RAM to compile, so Ninja builds limit how many compile at once.
set(ALJIBAXC_AOT_OPT_LEVEL "2" CACHE STRING "Optimization level for generated units (0-3)")
set(ALJIBAXC_AOT_JOBS "2" CACHE STRING "Concurrent compiles of generated units (Ninja only)")
set_property(GLOBAL APPEND PROPERTY JOB_POOLS aljibaxc_aot_pool=${ALJIBAXC_AOT_JOBS})
if(ALJIBAXC_AOT_DIR)
  file(GLOB AOT_UNITS "${ALJIBAXC_AOT_DIR}/generated_unit_*.cpp")
  if(NOT AOT_UNITS)
    message(FATAL_ERROR "No generated_unit_*.cpp in ALJIBAXC_AOT_DIR=${ALJIBAXC_AOT_DIR}")
  endif()
  add_library(aljibaxc_aot OBJECT ${AOT_UNITS} "${ALJIBAXC_AOT_DIR}/generated_registry.cpp")
  target_include_directories(aljibaxc_aot PRIVATE "${PSPRECOMP_DIR}/include" "${ALJIBAXC_AOT_DIR}")
  set_property(TARGET aljibaxc_aot PROPERTY JOB_POOL_COMPILE aljibaxc_aot_pool)
  if(MSVC)
    if(ALJIBAXC_AOT_OPT_LEVEL STREQUAL "0")
      target_compile_options(aljibaxc_aot PRIVATE /Od /bigobj)
    else()
      target_compile_options(aljibaxc_aot PRIVATE /O2 /bigobj)
    endif()
  else()
    target_compile_options(aljibaxc_aot PRIVATE -O${ALJIBAXC_AOT_OPT_LEVEL})
  endif()
  target_sources(AljibaXC PRIVATE $<TARGET_OBJECTS:aljibaxc_aot>)
  target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_AOT=1)
  list(LENGTH AOT_UNITS AOT_COUNT)
  message(STATUS "AljibaXC: linking ${AOT_COUNT} generated AOT units from ${ALJIBAXC_AOT_DIR}")
endif()

# Extra programs started with sceKernelLoadExec (PCE.ELF = Rondo of Blood,
# PEKE.ELF), each generated with psp_recomp --prefix <name>: their own object
# library and ALJIBAXC_AOT_<NAME>; the host registers the set of the running program.
# Other releases of the game (tools/release_aot.py) add their
# own sets the same way: us (BOOT.BIN), us_pce, us_peke.
foreach(prog pce peke us us_pce us_peke)
  string(TOUPPER ${prog} PROG)
  set(ALJIBAXC_AOT_${PROG}_DIR "" CACHE PATH "psp_recomp --auto --prefix ${prog} output (optional)")
  if(ALJIBAXC_AOT_${PROG}_DIR)
    file(GLOB PROG_UNITS "${ALJIBAXC_AOT_${PROG}_DIR}/generated_unit_*.cpp")
    if(NOT PROG_UNITS)
      message(FATAL_ERROR "No generated_unit_*.cpp in ALJIBAXC_AOT_${PROG}_DIR=${ALJIBAXC_AOT_${PROG}_DIR}")
    endif()
    add_library(aljibaxc_aot_${prog} OBJECT ${PROG_UNITS} "${ALJIBAXC_AOT_${PROG}_DIR}/${prog}_registry.cpp")
    target_include_directories(aljibaxc_aot_${prog} PRIVATE "${PSPRECOMP_DIR}/include" "${ALJIBAXC_AOT_${PROG}_DIR}")
    set_property(TARGET aljibaxc_aot_${prog} PROPERTY JOB_POOL_COMPILE aljibaxc_aot_pool)
    if(MSVC)
      if(ALJIBAXC_AOT_OPT_LEVEL STREQUAL "0")
        target_compile_options(aljibaxc_aot_${prog} PRIVATE /Od /bigobj)
      else()
        target_compile_options(aljibaxc_aot_${prog} PRIVATE /O2 /bigobj)
      endif()
    else()
      target_compile_options(aljibaxc_aot_${prog} PRIVATE -O${ALJIBAXC_AOT_OPT_LEVEL})
    endif()
    target_sources(AljibaXC PRIVATE $<TARGET_OBJECTS:aljibaxc_aot_${prog}>)
    target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_AOT_${PROG}=1)
    list(LENGTH PROG_UNITS PROG_COUNT)
    message(STATUS "AljibaXC: linking ${PROG_COUNT} generated AOT units for ${prog} from ${ALJIBAXC_AOT_${PROG}_DIR}")
  endif()
endforeach()

# Symphony of the Night (PS.ELF and its overlays, res/ps/PSPBIN/*.bin): one
# directory with main/ (psp_recomp --prefix ps_main), ovl/<name>/ (--prefix
# ps_<name>, from tools/sotn/sotn_overlays' ELFs) and sotn_overlays.inc (the
# overlay table sotn_overlays.cpp switches with). The US release's: us_ps
# (ALJIBAXC_AOT_US_PS_DIR, prefixes us_ps_*, sotn_overlays_us.inc).
foreach(ps ps us_ps)
  string(TOUPPER ${ps} PS)
  if(ps STREQUAL "ps")
    set(PS_TABLE sotn_overlays.inc)
  else()
    string(REPLACE "_ps" "" PS_RELEASE ${ps})
    set(PS_TABLE sotn_overlays_${PS_RELEASE}.inc)
  endif()
  set(ALJIBAXC_AOT_${PS}_DIR "" CACHE PATH "Symphony of the Night AOT code (main/, ovl/*/, ${PS_TABLE})")
  if(ALJIBAXC_AOT_${PS}_DIR)
    set(PS_DIR "${ALJIBAXC_AOT_${PS}_DIR}")
    file(GLOB_RECURSE PS_UNITS "${PS_DIR}/generated_unit_*.cpp" "${PS_DIR}/*_registry.cpp")
    if(NOT PS_UNITS OR NOT EXISTS "${PS_DIR}/${PS_TABLE}")
      message(FATAL_ERROR "ALJIBAXC_AOT_${PS}_DIR=${PS_DIR} has no generated units or no ${PS_TABLE}")
    endif()
    add_library(aljibaxc_aot_${ps} OBJECT ${PS_UNITS})
    target_include_directories(aljibaxc_aot_${ps} PRIVATE "${PSPRECOMP_DIR}/include")
    set_property(TARGET aljibaxc_aot_${ps} PROPERTY JOB_POOL_COMPILE aljibaxc_aot_pool)
    if(MSVC)
      if(ALJIBAXC_AOT_OPT_LEVEL STREQUAL "0")
        target_compile_options(aljibaxc_aot_${ps} PRIVATE /Od /bigobj)
      else()
        target_compile_options(aljibaxc_aot_${ps} PRIVATE /O2 /bigobj)
      endif()
    else()
      target_compile_options(aljibaxc_aot_${ps} PRIVATE -O${ALJIBAXC_AOT_OPT_LEVEL})
    endif()
    target_sources(AljibaXC PRIVATE $<TARGET_OBJECTS:aljibaxc_aot_${ps}>)
    target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_AOT_${PS}=1)
    target_include_directories(AljibaXC PRIVATE "${PS_DIR}")
    list(LENGTH PS_UNITS PS_COUNT)
    message(STATUS "AljibaXC: linking ${PS_COUNT} generated AOT units for Symphony of the Night (${ps}) from ${PS_DIR}")
  endif()
endforeach()

# Window/input via SDL3 when available (headless otherwise).
option(ALJIBAXC_WITH_SDL "Build the SDL3 window and input layer" ON)
if(ALJIBAXC_WITH_SDL)
  find_package(SDL3 CONFIG QUIET)
  if(SDL3_FOUND)
    target_sources(AljibaXC PRIVATE platform_sdl.cpp)
    target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_SDL=1 ALJIBAXC_GPU_RASTER=1)   # SDL window + GPU rasteriser (SDL GPU API)
    target_link_libraries(AljibaXC PRIVATE SDL3::SDL3)
    # Vulkan renderer ported from Yakumo (MIT; CREDITS.md, licenses/Yakumo-MIT.txt),
    # selected at run time with ALJIBAXC_GPU=1. Needs Vulkan (vcpkg: vulkan-headers, vulkan-loader).
    find_package(Vulkan QUIET)
    if(ANDROID AND NOT TARGET Vulkan::Vulkan)
      # The NDK has the headers and the system's libvulkan.so stub.
      find_library(ALJIBAXC_ANDROID_VULKAN vulkan)
      if(ALJIBAXC_ANDROID_VULKAN)
        add_library(Vulkan::Vulkan INTERFACE IMPORTED)
        set_target_properties(Vulkan::Vulkan PROPERTIES INTERFACE_LINK_LIBRARIES "${ALJIBAXC_ANDROID_VULKAN}")
      endif()
    endif()
    if(TARGET Vulkan::Vulkan)
      file(GLOB_RECURSE ALJIBAXC_PORTED_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/core/*.cpp")
      # Android-only platform files (only in the Android app).
      if(NOT ANDROID)
        list(FILTER ALJIBAXC_PORTED_SOURCES EXCLUDE REGEX "/core/platform/android_[^/]*\\.cpp$")
      endif()
      set(ALJIBAXC_IMGUI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/imgui")
      target_sources(AljibaXC PRIVATE yakumo_video.cpp menu.cpp saves.cpp ${ALJIBAXC_PORTED_SOURCES}
        "${ALJIBAXC_IMGUI_DIR}/imgui.cpp" "${ALJIBAXC_IMGUI_DIR}/imgui_draw.cpp" "${ALJIBAXC_IMGUI_DIR}/imgui_tables.cpp"
        "${ALJIBAXC_IMGUI_DIR}/imgui_widgets.cpp" "${ALJIBAXC_IMGUI_DIR}/backends/imgui_impl_vulkan.cpp"
        "${ALJIBAXC_IMGUI_DIR}/backends/imgui_impl_sdl3.cpp")
      target_include_directories(AljibaXC PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/core" "${CMAKE_CURRENT_SOURCE_DIR}/core/gpu"
        "${CMAKE_CURRENT_SOURCE_DIR}/../third_party" "${ALJIBAXC_IMGUI_DIR}")
      target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_YAKUMO_RENDERER=1 ALJIBAXC_HAS_SDL=1)
      target_link_libraries(AljibaXC PRIVATE Vulkan::Vulkan)
      # The compatibility texture pack (core/gpu/embedded_pack.hpp): recomp/texture_compat's
      # textures.ini and images, built into the program so every platform has it (no
      # files to ship beside it; Android has no folder beside the program).
      set(ALJIBAXC_COMPAT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../texture_compat")
      file(GLOB_RECURSE ALJIBAXC_COMPAT_FILES CONFIGURE_DEPENDS "${ALJIBAXC_COMPAT_DIR}/textures.ini" "${ALJIBAXC_COMPAT_DIR}/*.png")
      set(ALJIBAXC_COMPAT_ARRAYS "")
      set(ALJIBAXC_COMPAT_TABLE "")
      set(ALJIBAXC_COMPAT_COUNT 0)
      foreach(ALJIBAXC_COMPAT_FILE IN LISTS ALJIBAXC_COMPAT_FILES)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ALJIBAXC_COMPAT_FILE}")
        file(RELATIVE_PATH ALJIBAXC_COMPAT_NAME "${ALJIBAXC_COMPAT_DIR}" "${ALJIBAXC_COMPAT_FILE}")
        file(READ "${ALJIBAXC_COMPAT_FILE}" ALJIBAXC_COMPAT_HEX HEX)
        string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," ALJIBAXC_COMPAT_BYTES "${ALJIBAXC_COMPAT_HEX}")
        string(APPEND ALJIBAXC_COMPAT_ARRAYS "static const unsigned char f${ALJIBAXC_COMPAT_COUNT}[] = {${ALJIBAXC_COMPAT_BYTES}0x00};\n")
        string(APPEND ALJIBAXC_COMPAT_TABLE "    {\"${ALJIBAXC_COMPAT_NAME}\", f${ALJIBAXC_COMPAT_COUNT}, sizeof(f${ALJIBAXC_COMPAT_COUNT}) - 1},\n")
        math(EXPR ALJIBAXC_COMPAT_COUNT "${ALJIBAXC_COMPAT_COUNT} + 1")
      endforeach()
      if(ALJIBAXC_COMPAT_COUNT EQUAL 0)
        set(ALJIBAXC_COMPAT_TABLE "    {nullptr, nullptr, 0},\n")
      endif()
      set(ALJIBAXC_COMPAT_SOURCE "// Generated by CMake from recomp/texture_compat.\n#include \"core/gpu/embedded_pack.hpp\"\nnamespace aljibaxc::core::gpu {\nnamespace {\n${ALJIBAXC_COMPAT_ARRAYS}}\nextern const EmbeddedFile kCompatPackFiles[] = {\n${ALJIBAXC_COMPAT_TABLE}};\nextern const unsigned long kCompatPackFileCount = ${ALJIBAXC_COMPAT_COUNT};\n}\n")
      set(ALJIBAXC_COMPAT_OUT "${CMAKE_CURRENT_BINARY_DIR}/compat_pack_data.cpp")
      set(ALJIBAXC_COMPAT_OLD "")
      if(EXISTS "${ALJIBAXC_COMPAT_OUT}")
        file(READ "${ALJIBAXC_COMPAT_OUT}" ALJIBAXC_COMPAT_OLD)
      endif()
      if(NOT ALJIBAXC_COMPAT_OLD STREQUAL ALJIBAXC_COMPAT_SOURCE)
        file(WRITE "${ALJIBAXC_COMPAT_OUT}" "${ALJIBAXC_COMPAT_SOURCE}")
      endif()
      target_sources(AljibaXC PRIVATE "${ALJIBAXC_COMPAT_OUT}")
      message(STATUS "AljibaXC: compatibility texture pack: ${ALJIBAXC_COMPAT_COUNT} file(s)")
      if(MSVC)
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/core/gpu/vulkan_renderer.cpp" PROPERTIES COMPILE_OPTIONS "/bigobj")
      endif()
      # The graphics test for a player's device (core/gpu/graphics_test.hpp): that one file only,
      # so that switching it does not compile the game code again.
      option(ALJIBAXC_GRAPHICS_TEST "Run the graphics test (never in a release)" OFF)
      if(ALJIBAXC_GRAPHICS_TEST)
        set_source_files_properties("${CMAKE_CURRENT_SOURCE_DIR}/core/gpu/graphics_test.cpp" PROPERTIES COMPILE_DEFINITIONS "ALJIBAXC_GRAPHICS_TEST_BUILD=1")
      endif()
      message(STATUS "AljibaXC: Vulkan renderer (ported from Yakumo) enabled (the default; ALJIBAXC_GPU=0: software renderer)")
    else()
      message(STATUS "AljibaXC: Vulkan not found: Vulkan renderer disabled")
    endif()
    message(STATUS "AljibaXC: SDL3 window enabled")
  else()
    message(WARNING "SDL3 not found (set SDL3_DIR or CMAKE_PREFIX_PATH); building headless")
  endif()
endif()

# Atrac3/Atrac3plus music and (later) movies via FFmpeg's libavcodec (LGPL).
option(ALJIBAXC_WITH_FFMPEG "Decode Atrac music with FFmpeg" ON)
set(FFMPEG_ROOT "" CACHE PATH "FFmpeg dev package (include/ and lib/), e.g. on Windows")
# With vcpkg (manifest mode, see vcpkg.json) FFmpeg is in the vcpkg install tree.
if(NOT FFMPEG_ROOT AND DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_TARGET_TRIPLET
   AND EXISTS "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include/libavcodec/avcodec.h")
  set(FFMPEG_ROOT "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}")
endif()
if(ALJIBAXC_WITH_FFMPEG)
  if(FFMPEG_ROOT)
    target_include_directories(AljibaXC PRIVATE "${FFMPEG_ROOT}/include")
    foreach(lib AVCODEC_LIB AVUTIL_LIB)              # a cached library that is gone (FFmpeg changed static -> shared)
      if(${lib} AND NOT EXISTS "${${lib}}")
        unset(${lib} CACHE)
      endif()
    endforeach()
    find_library(AVCODEC_LIB avcodec PATHS "${FFMPEG_ROOT}/lib" REQUIRED)
    find_library(AVUTIL_LIB avutil PATHS "${FFMPEG_ROOT}/lib" REQUIRED)
    target_link_libraries(AljibaXC PRIVATE ${AVCODEC_LIB} ${AVUTIL_LIB})
    target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_WITH_FFMPEG=1)
    message(STATUS "AljibaXC: FFmpeg from ${FFMPEG_ROOT}")
  else()
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
      pkg_check_modules(LIBAV IMPORTED_TARGET libavcodec libavutil)
    endif()
    if(LIBAV_FOUND)
      target_link_libraries(AljibaXC PRIVATE PkgConfig::LIBAV)
      target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_WITH_FFMPEG=1)
      message(STATUS "AljibaXC: FFmpeg via pkg-config")
    else()
      message(WARNING "FFmpeg not found (set FFMPEG_ROOT); music will be silent")
    endif()
  endif()
endif()

# Portable Linux builds: SDL3/FFmpeg libraries in lib/ next to the executable.
if(UNIX AND NOT APPLE AND NOT ANDROID)
  set_target_properties(AljibaXC PROPERTIES BUILD_RPATH "$ORIGIN/lib" INSTALL_RPATH "$ORIGIN/lib")
  # Releases: only $ORIGIN/lib, without the build machine's library folders
  # (recomp/linux/release_linux.sh; the program then starts from its portable folder only).
  option(ALJIBAXC_CLEAN_RPATH "RPATH \$ORIGIN/lib only" OFF)
  if(ALJIBAXC_CLEAN_RPATH)
    set_target_properties(AljibaXC PROPERTIES BUILD_WITH_INSTALL_RPATH TRUE)
  endif()
endif()

# Generated code calls between units natively, so deep guest call chains need a
# big native stack (PSPRecomp's own host uses 64 MiB; the Windows default is 1 MiB).
if(WIN32)
  target_link_libraries(AljibaXC PRIVATE winmm) # timeBeginPeriod (frame pacing)
endif()
# The program's icon is recomp/icon/aljibaxc_icon.png, in every build.
# Windows: the .exe's icon; ALJIBAXC_ICON names an .ico that build_windows.ps1 makes
# from the picture.
if(WIN32)
  if(NOT ALJIBAXC_ICON OR NOT EXISTS "${ALJIBAXC_ICON}")
    message(FATAL_ERROR "AljibaXC: no .ico (-DALJIBAXC_ICON=...): build with recomp/windows/build_windows.ps1, which makes it from recomp/icon/aljibaxc_icon.png")
  endif()
  file(TO_CMAKE_PATH "${ALJIBAXC_ICON}" ALJIBAXC_ICON_PATH)
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/aljibaxc_icon.rc" "1 ICON \"${ALJIBAXC_ICON_PATH}\"\n")
  target_sources(AljibaXC PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/aljibaxc_icon.rc")
  message(STATUS "AljibaXC: icon ${ALJIBAXC_ICON}")
endif()
# Windows and Linux: the same picture inside the program, as the window's icon (title
# bar, taskbar, Alt+Tab; a Linux executable has no icon of its own). Android's launcher
# icon is made from it by build_android.ps1 instead.
if(NOT ANDROID)
  set(ALJIBAXC_ICON_PNG "${CMAKE_CURRENT_SOURCE_DIR}/../icon/aljibaxc_icon.png")
  if(NOT EXISTS "${ALJIBAXC_ICON_PNG}")
    message(FATAL_ERROR "AljibaXC: ${ALJIBAXC_ICON_PNG} is missing")
  endif()
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ALJIBAXC_ICON_PNG}")
  file(READ "${ALJIBAXC_ICON_PNG}" ALJIBAXC_ICON_HEX HEX)
  string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," ALJIBAXC_ICON_BYTES "${ALJIBAXC_ICON_HEX}")
  file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/window_icon_data.cpp"
       "// Generated by CMake from recomp/icon/aljibaxc_icon.png.\nextern const unsigned char kAljibaXCWindowIcon[] = {${ALJIBAXC_ICON_BYTES}};\nextern const unsigned long kAljibaXCWindowIconSize = sizeof(kAljibaXCWindowIcon);\n")
  target_sources(AljibaXC PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/window_icon_data.cpp")
  target_compile_definitions(AljibaXC PRIVATE ALJIBAXC_WINDOW_ICON=1)
endif()
if(MSVC)
  target_link_options(AljibaXC PRIVATE /STACK:67108864)
  # A windowed program: no console window on a double-click (main() is still the
  # entry point; the log goes to a redirected stderr or aljibaxc.log, see main.cpp).
  set_target_properties(AljibaXC PROPERTIES WIN32_EXECUTABLE TRUE)
  target_link_options(AljibaXC PRIVATE /ENTRY:mainCRTStartup)
  target_sources(AljibaXC PRIVATE aljibaxc.manifest)   # UTF-8 paths and text; merged with the linker's own manifest
elseif(APPLE)
  target_link_options(AljibaXC PRIVATE "LINKER:-stack_size,0x4000000")
endif()

if(MSVC)
  target_compile_options(AljibaXC PRIVATE /bigobj /utf-8 /W3 /permissive-)
  target_compile_definitions(AljibaXC PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(AljibaXC PRIVATE -Wall -Wno-unused-parameter)
  find_package(Threads REQUIRED)
  # CMAKE_DL_LIBS: dladdr (kernel.cpp) is in libdl before glibc 2.34 (the Steam Runtime's 2.31).
  target_link_libraries(AljibaXC PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()
