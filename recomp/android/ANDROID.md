# Android build

`build_android.ps1` makes an APK on Windows: the host and the game code are
compiled for 64-bit ARM (arm64-v8a, Android 10 / API 29 and newer) with the
NDK as `libmain.so`, which SDL's Java activity loads; SDL3 (`libSDL3.so`) and
FFmpeg come from vcpkg (triplet `triplets/arm64-android-aljibaxc.cmake`), and the
APK is packed without Gradle (javac, d8, aapt2, zipalign, apksigner).

## Setting up (once)

1. Install Android Studio and start it once (it downloads the SDK to
   `%LOCALAPPDATA%\Android\Sdk`).
2. *Tools > SDK Manager*: under *SDK Platforms* tick Android 15 (API 35);
   under *SDK Tools* tick *Android SDK Build-Tools*, *NDK (Side by side)* and
   *Android SDK Platform-Tools*. Apply.
3. Build for Windows with `-Aot` first (`recomp\windows\build_windows.ps1 -Aot
   -Iso <disc.iso>`): the Android build reuses its PSPRecomp, vcpkg and
   generated game code in `deps\`.

## Building

    powershell -ExecutionPolicy Bypass -File recomp\android\build_android.ps1 [-Install] [-NoAot]

- The first build compiles vcpkg's SDL3 and FFmpeg for Android and all the
  game code for ARM (as long as the Windows AOT build). Later builds recompile
  only what changed.
- The touch controls are Kotlin: the build downloads JetBrains' Kotlin compiler
  once (the `kotlin-compiler` package on npm, checked against its published
  SHA-512) into `deps\kotlin-compiler-<version>`; the APK carries Kotlin's
  standard library.
- `-Install` installs the APK with adb on the device connected over USB (USB
  debugging on, in the device's developer options).
- `-NoAot` leaves the game code out (interpreter only): a quick test of the app.
- The APK is signed with a key kept in `deps\android-aljibaxc.keystore`, so a new
  build installs over the old one and keeps the settings, saves and the copied
  disc image. Keep that file.
- The launcher icon is made from `recomp\icon\aljibaxc_icon.png` (the project's
  icon, in the repository), in every build.

## On the device

- First start: the system's file picker asks for the disc image; it is
  copied into the app (about 1 GB, a minute) and used from then on.
- Files: `Android/data/io.github.greenstrangerjr.aljibaxc/files` holds
  `settings.ini`, `saves/` (the memory stick), `game/game.iso` and `aljibaxc.log`
  (the last start's log; `aljibaxc-previous.log` the one before). A PC sees the
  folder over USB.
- Saves: OPTIONS → EXTRA → SAVE FILE → EXPORT asks for a folder with the system's
  picker (Downloads, a cloud drive, a USB stick...) and writes a
  `AljibaXC saves <date time>/PSP/SAVEDATA/...` folder into it; IMPORT asks for a
  folder and takes the save folders in it (those with a PARAM.SFO, up to four
  levels down: a save folder, SAVEDATA, PSP or a memory stick's root). The
  current saves are kept in `save-backups` first, as on the PC.
- Controls: a gamepad or a handheld's own controls (SDL's gamepad mapping), or
  the on-screen touch controls: the d-pad, L and SELECT on the left, the face
  buttons, R and START on the right (RadialGamePad, `third_party/radialgamepad`;
  `java/.../TouchControls.kt`). settings.ini `[input] touch_controls`: 0 off,
  1 always, 2 automatic (the default: hidden while a controller or the
  handheld's buttons are used, and from the start when a controller is
  connected, a handheld's buttons included; back when the screen is touched). OPTIONS >
  GAME SETTINGS > TOUCHSCREEN (Android only) sets VIBRATION (on/off,
  `touch_vibration`) and SIZE (-9..+9, `touch_size`: x 2^(n/9), half to double,
  about 8% a step); the controls are shown while that screen is open, so a new
  size can be seen at once. Back does not leave the game.
- A disc image that cannot be used (not a complete .iso, another version of the
  game, or none chosen) asks Choose .iso (its copy is removed and the picker
  opens again) or Close.
- Sound: the device is opened at the system output's own rate and buffer size
  (AudioManager), in Android's low-latency mode. settings.ini `[audio]`
  `android_low_latency` (1; 0 the power-saving mode, which delays the sound) and
  `android_audio_frames` (0 = the system's buffer size, or a size in frames) and
  `android_audio_min_frames` (512; with the line before at 0, the buffer is not smaller than this:
  crackling means raise it, delay means lower it; 0 = no floor, as in 1.01). The
  log's `[sdl] audio` lines say what the device was opened with.
- Switching between the game menu, Rondo of Blood and Symphony of the Night
  restarts the app's process (sceKernelLoadExec, as on the desktop): the
  next program's arguments wait in `aljibaxc_next_args.txt` and the activity starts
  afresh (`AljibaXCActivity.relaunch`).
- The game runs on a thread with a 64 MiB stack (SDL's own thread is far too
  small for the compiled code's call chains).

The Java activity (`java/.../AljibaXCActivity.java`) and the native JNI calls
(`recomp/host/core/platform/android_jni.cpp`) are ported from Yakumo's
Android app (MIT, licenses/Yakumo-MIT.txt).

## Release APK

The APK has every release the Windows build generated code for (with `-IsoUs`, the US
and Korean releases too). `-Region EU` or `-Region US` builds one region only, for
quicker tests; the US one is its own app (`io.github.greenstrangerjr.aljibaxc.us`,
"AljibaXC US"), installed beside the other.

`-Release` builds the APK to publish, `dist\release\AljibaXC-<version>-android-arm64.apk`,
signed with the release key (made once with `recomp\release\new_release_key.ps1`)
and checked for game data. See [docs/RELEASING.md](../../docs/RELEASING.md).
