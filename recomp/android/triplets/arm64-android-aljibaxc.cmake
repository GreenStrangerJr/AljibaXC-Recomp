# vcpkg triplet for the Android build (build_android.ps1): 64-bit ARM, Android 10
# (API 29) and newer, static libraries except SDL3, which SDL's Java activity
# loads as libSDL3.so of its own, and FFmpeg: it is LGPL, and as shared libraries
# (libavcodec.so, libavutil.so in the APK) a player can replace them.
set(VCPKG_TARGET_ARCHITECTURE arm64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
if(PORT STREQUAL "sdl3" OR PORT STREQUAL "ffmpeg")
  set(VCPKG_LIBRARY_LINKAGE dynamic)
endif()
set(VCPKG_CMAKE_SYSTEM_NAME Android)
set(VCPKG_CMAKE_SYSTEM_VERSION 29)
set(VCPKG_MAKE_BUILD_TRIPLET "--host=aarch64-linux-android")
set(VCPKG_CMAKE_CONFIGURE_OPTIONS -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29)
