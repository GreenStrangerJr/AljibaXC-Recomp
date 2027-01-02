# Changelog

All notable changes to this project. Versions up to 0.10.1 followed
[Semantic Versioning](https://semver.org/). 1.00 is the first public release;
from there each larger update raises the number by 0.01 (1.01, 1.02, ...).

## [1.05] - 2027-01-02

**NEW:**

- Experimental two-player BOSS RUSH now also works on the USA and Korean versions.
- OPTIONS > EXTRA > TEXTURE PACK: turn the HD pack on or off, and COMPATIBILITY keeps the recomp's own textures ahead of it.
- With an HD pack and COMPATIBILITY on, the title menu keeps the game's own letters, so END GAME shows.
- HD texture packs go in the new `textures` folder beside the program, named after the disc ID (the old `gpu/textures` still works).

**FIXED (Recomp):**

- With several disc images in the `game` folder, the game opens the last one used.
- 60 fps: the Item Crash camera moves smoothly, without repeated pictures.
- 60 fps: the game over and stage select screens now run at 60 fps.
- 60 fps: the status display no longer vanishes for a picture when the game stops.
- 60 fps: Maria's Cardinal Item Crash has steady fireballs and no jump when the Phoenix lets go.
- 60 fps: Death's scythe trail no longer stands still in some pictures.
- 60 fps: the green knight's chain stays in his hand when he throws the iron ball.
- 60 fps: a dying crow's feathers fly smoothly from the first picture.
- 60 fps: effect particles move by the game's own speeds, and stand still while the game is paused.
- Android: no more dark marks at the start of Stage 8 on Snapdragon devices.

## [1.04] - 2026-12-26

**NEW:**

- Automatic backups of your last five saves. A damaged save is replaced by the newest good one.
- Experimental: improved two-player BOSS RUSH on one PC, with its own COOP entry.
- Debug mode, Symphony of the Night: the developers' hidden debug menu.
- RecompLauncher support on Windows and Linux.

**FIXED (Original):**

Symphony of the Night:

- The door sound on the title screen no longer plays twice.

**FIXED (Recomp):**

- Android: missing characters and scenery in the main game on some Adreno graphics chips.
- Windows and Linux: slow motion on screens below 60 Hz.
- Windows: the game did not start from folders with accented letters.
- A crash or a full disk while saving no longer ruins your save.
- Symphony of the Night: movies now follow the 4:3 setting.
- Windows and Linux: a fatal error now shows a message.

## [1.03] - 2026-12-23

See [docs/releases/v1.03.md](docs/releases/v1.03.md).

**NEW:**

- Cheat to unlock all original games (Rondo of Blood, Symphony of the Night and Peke),
  located in EXTRA -> CHEATS -> UNLOCK GAMES. When set to OFF, the game goes by your
  original save file.
- Experimental, European disc only: BOSS RUSH for two players on one PC, sharing the
  screen. It is off by default: set the environment variable `ALJIBAXC_LOCAL2P=1` before
  starting the game, then choose either ad hoc entry in the BOSS RUSH menu.
- Debug mode, Rondo of Blood: press F5 in a stage to play any cutscene. This changes the
  stage reached in your save.

**FIXED (Original):**

Rondo of Blood:

- Music now fades out smoothly instead of cutting out and coming back at full volume.
- Changing rooms now shows a short black screen, as on the PC Engine, instead of the old
  room in the wrong colours.
- The prologue and the other cutscenes no longer run ahead of their music.

**FIXED (Recomp):**

- Fish from Stage 2 no longer swim into the giant skeleton's arena.
- 60 fps, Maria: she no longer flickers in the cinematic before Dracula. Her double jump
  sparkles, her Dragon and Shaft's green orbs now move smoothly.
- 60 fps, Richter: the whip's hit effect no longer jumps back just before it disappears.
- 60 fps, enemies: the giant skeleton's whirlwind of bones and the skeleton snake's
  lunge now move smoothly.
- 60 fps: characters no longer twitch when the game pauses, or when you pick up a boss
  orb or a collectible.
- 60 fps: the health bars, yours and the boss's, now drain and refill smoothly.
- Symphony of the Night no longer keeps a processor core busy while it waits for the next
  frame.
- Android: the status bar no longer stays on screen after switching games.

## [1.02] - 2026-12-22 (pre-release)

See [docs/releases/v1.02.md](docs/releases/v1.02.md).

- Android: the main game is much faster on slower devices. On a slower phone the
  heavy part of Stage 0 went from about 6-8 new pictures a second to about 40
  (60 is full speed in the 60 fps mode, so it still runs slow there). The frame
  statistics no longer read the clock at every graphics command, an unchanged
  picture is not presented again, and the 60 fps mode's memory snapshot takes
  far fewer page faults.
- Android: the sound buffer is not smaller than 512 frames, against crackling
  (settings.ini `[audio] android_audio_min_frames`; 0 = as in 1.01). Not
  confirmed as the cause of the reported crackle.
- All platforms: less work per draw in the renderer and in the 60 fps mode.
- OPTIONS > DISPLAY > ASPECT RATIO is ORIGINAL (the PSP's shape, with black
  bars) by default, no longer STRETCH. A settings.ini you already have keeps its
  choice.
- Debug mode: the sub-weapon picker gives Maria her own sub-weapons.
- `--record` no longer makes the music crackle on Windows (it still skips a
  little while recording).
- 60 fps, Maria: the Turtle's shell pieces (thrown, and in the Item
  Crash) move in every picture, stop where they should, and the whole shell no
  longer flashes up as the Item Crash starts. The Musical Notes of the Item
  Crash no longer shake while the screen scrolls. The Phoenix flies in and out
  in every picture, and Maria no longer jumps up for one as it lifts her.
- OPTIONS > LANGUAGE > TEXT (European disc): the text language, English, French,
  German, Italian or Spanish. The game saves and restarts by itself, back on the
  title menu, when OPTIONS is left.
- Menu labels in German, Italian, Spanish and French: letters that stood a pixel
  too high or low, or were of another size, now stand level (SALIR and TERMINA on
  the title menu, words in OPTIONS, a CONTROL METHOD line, the save messages).

## [1.01] - 2026-12-20

Hotfix for 1.00. See [docs/releases/v1.01.md](docs/releases/v1.01.md).

- Symphony of the Night, Dracula fight in the prologue: the room no longer
  breaks into black blocks and a dotted cyan hatch after his first form, and
  the picture no longer turns into a hatched plane after his defeat. The
  game's screen copy read back the wrong framebuffer (a narrower one that lies
  over the PlayStation screen buffers), so it copied stale memory; and the
  rows of a framebuffer that the game never draws held undefined data. The
  right buffer is now read, and new framebuffers start as transparent black.
- Diagnostics (ALJIBAXC_TRACE_FB_TEXTURES=1) also report which framebuffer a
  block transfer reads back and which are stored into guest memory.

## [1.00] - 2026-12-19

First public release. See [docs/releases/v1.00.md](docs/releases/v1.00.md).

- 60 fps: the Item Crash flame follows Richter's hand; Annette's dash in the
  Stage 7 boss fight no longer moves only half her body; Richter's life bar no
  longer overshoots when it slides in (and the same for other panels that slide
  into place).
- The project's icon (recomp/icon/aljibaxc_icon.png) is in every build: the
  Windows program's icon and window icon, the Linux window icon (the picture is
  also in the Linux package) and the Android launcher icon. Release builds no
  longer need -UseIcon or -NoIcon.

## [0.10.1] - 2026-12-16

See [docs/releases/v0.10.1.md](docs/releases/v0.10.1.md).

- 60 fps: the Stage 3 spear soldier (and any enemy with its skeleton) animates
  smoothly in its attacks; the Iris cutscene lighting and the Stage 3 water raft
  ride camera are corrected.
- The F keys (menu, debug overlay, pause, burst, dump, bug report and
  screenshot) work only in debug mode (settings.ini `[debug] debug_mode=1`);
  the 30/60 fps key is gone (the game's settings have it). Alt+Enter still
  switches window mode.
- Debug mode: the overlay draws the game's hit boxes (attack red, hurt blue).

## [0.10.0] - 2026-12-14

See [docs/releases/v0.10.0.md](docs/releases/v0.10.0.md).

- The US release (ULUS10277 v1.02, disc and PSN) and the Korean release
  (ULKS46155 v2.00) run, in the same program as the European one.
- Android: touch controls (RadialGamePad) and GAME SETTINGS > TOUCHSCREEN.
- Sound on Android without the former delay; Symphony of the Night at full
  speed on a mid-range phone (comparable to a CMF Phone 1).
- Much smaller generated code (the Windows program from 945 MB to under
  200 MB) and faster host code.
- 60 fps: many corrections for cinematics, bosses, enemies, weapons and
  effects; newer ones apply only in the stages and areas they were made for.
- Fixed: a cutscene softlock, a second moon on the Stage 7 bridge, a wall over
  the Minotaur cinematic (triangles behind the camera are dropped, as the PSP
  does).
- Debug mode: frame stepping, warp, saved flags, sub-weapon picker.
- The build scripts download a fixed version of PSPRecomp.
- OPTIONS reworked: GAME SETTINGS (was KEY CONFIG / BUTTON CONFIG), DISPLAY
  (DISPLAY SIZE, SOTN SIZE, window mode, frame rate, aspect ratio), GRAPHICS
  (WALLPAPER, resolution, scaling, 2D and 3D textures), LANGUAGE (DXC VOICE,
  ROB VOICE, SOTN VOICE) and EXTRA (was RECOMP SETTINGS: cheats, save file,
  restore defaults). DISPLAY SIZE and WALLPAPER still show the game's preview.
  Saves stay as the game writes them: DISPLAY SIZE, WALLPAPER (types 1-6) and
  DXC VOICE are the game's own options.
- PSN images of the European release (ULES00841 v1.03) now work: their
  BOOT.BIN is blank, so the program decrypts their EBOOT.BIN instead (PPSSPP's
  PrxDecrypter and libkirk). Because libkirk is GPL 3.0 or later, the programs
  are now distributed under the GPL 3.0; the source stays GPL 2.0 or later.
- The project is now called **AljibaXC** (it was named after the game, DXC).
  The program is `AljibaXC.exe` (`AljibaXC` on Linux), the packages
  `AljibaXC-<version>-...`, the log `aljibaxc.log`, the diagnostic and build
  variables `ALJIBAXC_*` (were `DXC_*`). The game's VOICE LANGUAGE row still
  says DXC: there it names the remake, beside ROB and SOTN.
- Android: a new app ID (`io.github.greenstrangerjr.aljibaxc`), so AljibaXC
  installs beside the old DXC app instead of updating it. To move your saves,
  export them in the old app (RECOMP SETTINGS -> SAVE FILE -> EXPORT) and
  import them in the new one.

## [0.9.1] - 2026-11-27

The first public release: Windows (portable zip), Android (APK) and, new, Linux
(portable tarball, also for the Steam Deck). See
[docs/releases/v0.9.1.md](docs/releases/v0.9.1.md).

- Linux release: recomp/linux/release_linux.sh builds in the Steam Runtime
  "sniper" SDK container, as Yakumo does, so it runs on the Steam Deck. It uses
  the system's Vulkan loader, so the Vulkan renderer also starts on Wayland
  desktops (the Steam Deck's Desktop Mode).
- OPTIONS → DISPLAY SIZE no longer freezes the game when a wallpaper other than
  TYPE 7 is chosen.
- Android: no dark dots along sprite edges in Symphony of the Night (Dracula's
  cape in the prologue, the health bars) and Rondo of Blood.
- Gamepad: both sticks pressed = frame dump (F11); Back + L + R = bug report
  (F12), for handhelds without a keyboard.
- 60 fps: the score that floats up from a money bag rises at 60 fps.
- RECOMP SETTINGS: SAVES renamed SAVE FILE.
- WALLPAPER TYPE 7 (black) behind Rondo of Blood and Symphony of the Night
  (was white in SotN and the previous wallpaper in Rondo).
- The start-up save notice shows its new text from the first frame.
- Android: an adaptive launcher icon (fills the launcher's shape). Windows: the
  program's icon from recomp/android/icon.png when there is one.
- Android: SAVES → IMPORT and EXPORT work, through the system's folder picker.
- GRAPHICS: LATENCY, ORIGINAL (default) or ADJUSTED (one frame in flight and
  the controller read when the game asks, for less input delay).

## [0.1.0] - 2026-11-21

The first release: prebuilt Windows (portable zip) and Android (APK) packages.
See [docs/releases/v0.1.0.md](docs/releases/v0.1.0.md).

- The program checks the disc image at start and accepts only ULES00841
  version 1.03 (the version its code was recompiled from).
- Android: FFmpeg is packed as shared libraries (LGPL).
- 60 fps: skipping a dialogue no longer flashes one frame of the gameplay view.
- 60 fps: Dracula's fireballs and orbs move smoothly; Dracula's second form
  animates at 60 fps.
- Cheats (renamed from GAME SETTINGS): infinite health, infinite hearts.
- Rondo of Blood: sharp pixels, and no slowdown from texture uploads.
