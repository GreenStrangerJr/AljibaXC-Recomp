# RadialGamePad (vendored)

The Android app's on-screen touch controls are drawn by RadialGamePad, an
Android library for gamepad overlays by Filippo Scognamiglio (the controls of
the Lemuroid emulator).

- Source: https://github.com/Swordfish90/RadialGamePad, tag `2.0.0`
  (commit `aed3bc7`, 2022-12-20), `library/src/main/java` copied to `src/`.
- License: GPL-3.0-or-later (the file headers; full text in
  `licenses/GPL-3.0.txt`). The Android app is distributed under the GPL 3.0
  anyway (README.md: PPSSPP's KIRK code).
- Built by `recomp/android/build_android.ps1` with the Kotlin compiler (no
  Gradle), together with `recomp/android/java/.../TouchControls.kt`, which sets
  up the two pads and passes their buttons to the game.
- `recomp/android/res/drawable/psp_{circle,cross,square,triangle}.xml` are the
  sample app's `psx_*.xml` face-button icons (same license).

## Changes for AljibaXC

The app has no Gradle and no androidx or kotlinx libraries, so:

- `event/EventsSource.kt`, `RadialGamePad.kt`: events go to an `EventListener`
  (`setEventListener`) on the UI thread instead of a kotlinx.coroutines `Flow`;
  haptics run on one worker thread (`java.util.concurrent`) instead of a
  coroutine dispatcher; an exception there is caught (it would end the app).
- `RadialGamePad.kt`: the accessibility helper (androidx `ExploreByTouchHelper`)
  is left out; the dials still describe themselves (`accessibilityBoxes`).
- `dials/*.kt`: `AppCompatResources.getDrawable` -> `Context.getDrawable`.
- `haptics/actuators/VibrationEffectActuator.kt`, `utils/TouchUtils.kt`: the
  androidx `@RequiresApi` annotations and `ContextCompat.getSystemService` ->
  `Context.getSystemService` (the app needs Android 10, API 29, anyway).

Nothing else is changed.
