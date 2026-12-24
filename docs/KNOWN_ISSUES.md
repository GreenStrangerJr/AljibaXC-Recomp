# Known issues

Open problems and gaps, with what is known. Move an entry to REGRESSIONS.md or
RESEARCH.md when it is fixed or explained.

## Open

| Issue | Platforms | What is known |
|---|---|---|
| Main game: scenery and HUD only, no Richter, enemies or Death's carriage (GitHub issue 9) | Android 10, Xperia XZ3 (Adreno 630), 1.03 | 2026-12-24: reported without a log. Hypothesis, not confirmed: the driver gets ge.vert's loop over the lights wrong (characters are the draws with a light on, RESEARCH 2026-12). Loop unrolled: stages 0 and 1 look right on two other Android devices, not tried on the phone. Switches for aljibaxc_env.txt, one at a time: `ALJIBAXC_NO_LIGHTING=1`, `ALJIBAXC_NO_DEPTH=1`, `ALJIBAXC_GPU_COMPAT=on` |
| Lag after clicking another window and back (GitHub issue 4) | Windows 10, 4K, highest resolution, while streaming | 2026-12-23: the player's video shows seconds at about 15-20 pictures a second, then full recovery. Not reproduced by the user on Windows at 8X with FIFO (program built before the `[present]` log; about a minute of `[perf]` lines, never under 59.8 fps, present 2.4 ms at most): needs the player's hardware, window mode and log. Hypothesis (code only): FIFO presents hold the game's thread (acquire without a limit, a present every vblank); Android uses mailbox for a like reason. Also possible: swapchain rebuilds, a busy GPU. Test: `ALJIBAXC_PRESENT_MODE=mailbox` against `fifo`, `[present]` log lines (recomp/README.md) |
| Slow motion when the display takes fewer than 60 pictures a second | Linux (Steam Deck) and Windows (NVIDIA, in a window), both seen | 2026-12-23: with the Deck's screen at 50 Hz the game (1.03) ran in slow motion (seen by eye, not measured). FIFO presents hold the game's thread at every vblank. Possible cause of the slowdown reports on Linux (Stages 0 and 1) and in GitHub issue 8, not shown for either: the same Deck in Desktop Mode at 2X held 60 fps in both stages. 1.03 in Game Mode at 50 Hz with Mesa's `MESA_VK_WSI_PRESENT_MODE=mailbox`: still slow, but that says nothing about mailbox: by its source (gamescope master, VkLayer_FROG_gamescope_wsi.cpp, 2026-12-23) Game Mode's Vulkan layer always gives the driver mailbox, does FIFO itself, and forces FIFO on every program while its frame limiter is on. So a mailbox default may not be enough there. Fix written 2026-12-23: on Windows and Linux submit_and_present waits at most 3 ms for an image and skips that picture when none is free, as present_between does. `ALJIBAXC_PRESENT_WAIT=1` is the old behaviour. User, Deck in Game Mode at 50 Hz (Linux test build): full speed without stutters with the fix, slow motion with the switch; at 60 Hz smooth with the fix. Logs (Stage 0, medians of ~2 s windows with over 20k draws/s): 50 Hz without the fix 50 presents/s but only 24 new pictures/s (33 in 1.03), present 15.4 ms, idle 0; with it 59.9 new/s, present 2.0 ms, idle 6.1 ms, 8-10 pictures skipped a second; 60 Hz 59.9 new/s, 6 pictures skipped in all, in 3 seconds of the run. So a display a little too slow costs far more than its share: the game drops to about half speed. Windows, 50 Hz, NVIDIA, with the fix: full speed in borderless fullscreen (59.9 new/s, no waits), still slow motion in a window (about 19-37 new/s in play). There the image comes at once (0 ms, nothing skipped) and the wait is in the frame fences ("GPU" about 850-950 of every 1000 ms): the work submitted waits for the image, so the 3 ms limit never applies. FIFO, 2 images. The same window with `ALJIBAXC_PRESENT_MODE=mailbox`: full speed (59.9 new/s, no waits), so mailbox is now the Windows default (`ALJIBAXC_PRESENT_MODE=fifo` is the old way). Built and played at the monitor's normal rate, window and fullscreen: smooth, 59.9 new/s throughout. Open: a driver that does not offer mailbox falls back to FIFO and may still slow down in a window; Linux on NVIDIA not tried. A PC too slow for a scene still slows down with any present mode |
| BOSS RUSH for two on one machine (ALJIBAXC_LOCAL2P=1): prototype | all | 2026-12-24: works on Windows; the user played it, with the join-in change too. Linux and Android not tried. The CLIENT entry is refused with the game's error sound (kept for an online mode, not planned). By design: the camera follows player 1, so player 2 can leave the screen; either death ends the rush; `--record` keeps player 1's input only; European disc only. Grabs that hit player 2 outside its own update measure "last hit" against player 1's health |
| No controller in Desktop Mode, keyboard only | Linux (Steam Deck) | Deck's controls act as keyboard/mouse in Desktop Mode unless Steam starts the program; external controllers did not work either (not investigated). Game Mode works |
| LATENCY ADJUSTED at 4X choppy | Linux (Steam Deck Desktop Mode, Wayland) | 2026-11-26: 58-119 of 120 vblanks shown, present 6-8 ms, yet GPU 3-5 ms and CPU ~9 ms per frame; cause unconfirmed. Needs a replay comparison (docs/PERFORMANCE.md) |
| Windows: icon not embedded (old) | Windows | 2026-11-27: the old icon.png build left the exe without an icon (ExtractIconEx: 0). 2026-12-19: icon now recomp/icon/aljibaxc_icon.png in every build; check the built exe with ExtractIconEx before closing |
| About 4 s at 30 fps after the save screen loads | Linux (Steam Deck); others unchecked | `gap 2/2` in every Deck run, outside gameplay; not investigated |
| Some enemies move at 30 fps in 60 fps mode | all | Draw-driven motion; not investigated per enemy |
| Android performance hints off | Android | Need a frame-rate-dependent target and device measurements |
| Android: crackling sound | Android 1.00, 1.01 | 2026-12-20 user report, both releases. Hypothesis (code only): the device buffer is the system burst (192-256 frames), two buffers ahead = 8-11 ms margin in SDL's mixing thread; 1.02 sets a floor (`android_audio_min_frames`, unverified). New `ran dry` log lines separate game-side starvation. 2026-12-21: parked, not reproducible: the user heard no crackle on a mid-range phone or a fast handheld (1.01 release, buffer test runs); cause unknown, the floor stays the plan if it returns |
| Android: poor DXC speed on a Mali handheld | Android 1.00, 1.01 | 2026-12-20 user reports. A slow phone (Mali GPU) measured 2026-12-20: Stage 0's heavy parts run 13-21 fps, CPU-bound on the game thread; 62% of it was `steady_clock::now()` called per GE command (a system call there). 1.02 test builds time the list work once per list run instead: the heavy part's new frames went from about 6-8 a second to about 12-18 (derived from `[gpu] status`; the fps figure counts presents and was misleading): still slow. 1.02 test build (repeat presents skipped on Android): Stage 0 heavy part 28-40 new frames/s on the slow phone (menus 60), smoother but not full speed; ~23 ms of CPU per new frame against 16.7 needed. Next: profile that build, 30 fps mode comparison. Other stages, other devices and other 1.01 slow spots not measured. That handheld not measured: capture procedure in docs/PERFORMANCE.md; other suspects (GPU compat on Mali, per-flip write-back, pass load/store) not supported by the slow phone data |
| PSPRecomp, vcpkg and the sniper SDK image not pinned | build | Cloned at their default branch, SDK image `:latest` (Yakumo pins it by digest): two builds of one commit may differ |
| `recomp/README.md` "Known gaps" section is historical | docs | Many items listed there are done; trust code and this file |
| Stage 5 cutscene where Death appears: a flying skull clips into the camera for a few pictures | Linux replay, user's report_021 | The torn shape is in the real frames too, so the in-betweens do not make it; not compared with a PSP or PPSSPP |
| 60 fps: red skeleton death, one limb spread a little in the first in-between (report_028) | Linux replay | Minor; not traced |

## 60 fps, per stage (user's play-through, 2026-12-03)

A ' after the stage number is the game's own mark for an alternate stage. Each entry
still needs reproducing (a recording replayed on Claude's side)
before anything is said about its cause.

| Stage | Issue |
|---|---|
| 2' | Sword skeleton: head comes off while it jumps; its sword effect looks broken |
| 2' | Big shield knight: the same broken sword effect |
| 2', 5' | Peeping eye: its tail moves at 30 fps |
| 3' | First miniboss: broken death animation |
| 3' | Stage boss: its cutscene is wonky, with 60 fps problems |
| 4' | Water ride animated at 30 fps |
| 4' | Carmilla: her darkness effect flickers |
| 5' | Red enemy with the spike ball: death animation at 30 fps |
| 5' | Flying skeleton moves at 30 fps |
| 5' | Hydra heads: need a closer look |

Parked as the game's own: stage 0 horses' hind legs twist (also at 30 fps); Death's
green spawn glow dimmer in extra frames (tick-2 state; not critical); stage 6, the door
before Shaft's room shows a short pale bar through the wall near its top (the same on
original hardware, user 2026-12-13).

Open, minor (60 fps): a thing placed only by real frames that stops while moving can be
drawn past its stop for one in-between picture. Where the second tick was moving it until
then, it is now left in place (the bridge's chain and ball, below).

Open (60 fps, user 2026-12-13, second play-through):
- Shaft's two green orbs (report_023, report_032; stage 10 area 89): fixed, seen by the
  user on a PC 2026-12-14 (SHAFT_ORBS).
- Crow feathers (report_015): fixed, seen by the user on a PC 2026-12-14. Still uneven:
  the first in-between picture after they appear, and a sharp change of direction right
  after the kill (nothing in the history foretells it).
- Holy Water flames crawling in jerks (report_019): fixed, seen by the user 2026-12-14.
- Possible: Death's scythe bones are read at task+0x320; the game can keep a task's data
  apart from the task (see RESEARCH, sub-weapon data). Not seen to fail.

- Stage 2 bridge cinematic, the chain and ball past their landing for one picture
  (report_000 f116): fixed, seen by the user on a PC 2026-12-14. It was the in-between
  picture, not a real one as noted before (ALJIBAXC_FPS60_TICK2_STOP).

Open (60 fps, user 2026-12-14, Stage 7 = game stage 11; Stage 8 showed nothing). Recordings
rec-test-085052, 085207 (rooms 96, 97) and 085326 (room 99):
- report_025, bridge (area 90): two moons (logic op NOOP, RESEARCH). Fixed, seen by the
  user on a PC 2026-12-14.
- report_034, bridge: the moon shaking while the camera moves. Placed on screen in the
  in-between (ALJIBAXC_FPS60_BACKDROP). Fixed, seen by the user on a PC 2026-12-14.
- report_027: the big knight's sword missing for one in-between (NEW_MODELS). Fixed, seen
  by the user on a PC 2026-12-14 (ALJIBAXC_FPS60_KEEP_NEW_MODEL, all of stage 11).

Open (60 fps, user 2026-12-14, alternate stages):
- Stage 4' boss summoning (game stage 5 area 47, report_001, report_002): glyphs gone
  from single in-betweens and jumping past the gathering point; then, on the user's PC
  build (report_005), standing still in every in-between of the rush. Fixed, seen by the
  user on a PC 2026-12-14 (ALJIBAXC_FPS60_GLYPHS).
- Stage 3' stream splash (area 25, report_000): soft mist puffs and a wider splash for one
  picture. Fixed, seen by the user on a PC 2026-12-14 (ALJIBAXC_FPS60_LAST_AGE). The same
  particles are used elsewhere; the rule is limited to this area so far.
- Stage 4' Iris cutscene (game stage 7 area 65, report_007 b286): the first picture of the
  new shot has the old shot's lighting. The old shot is now kept for that picture
  (ALJIBAXC_FPS60_SHOT_HOLD); confirmed on Windows, not yet tried on Android or Linux.
- Stage 4' raft ride (game stage 7 areas 66 and 68, reports 008 and 010): choppy, the
  scenery in uneven short/long steps. Cause: the predicted next camera (one run of the
  game's camera update) is capped near 25 units where the camera moves 30-60 a frame,
  so the extra frame sat about 0.65 of the way. Fixed for those areas by carrying the
  last real step on (ALJIBAXC_FPS60_RIDE_CAM=0 for the old way); to be tested on a PC.
  Still choppy after that (user, 2026-12-15): the 3D views' rotation was already the next
  frame's in the extra frame (the orbit turns in tick 2 only), 8-18 px off; RIDE_CAM now
  also puts those views half a real step on (matrix pass). To be tested on a PC. Pickups
  and foam quads (world-space vertices) may still lag in the extra frame.
- Stage 3 area 26 (report_012), fix built, to test on PC: the spearman's (19 nodes, 13
  motions; also in other stages) upward thrust had uneven in-between frames. It is now drawn
  one real frame late by the bone pass (ALJIBAXC_FPS60_SPEAR_LATE=0 for the game's pose);
  see RESEARCH 2026-12 Item Crash flames and the spearman.

## Parked (decided not now)

- BOSS DEMO: the recorded fights go wrong, at 30 and 60 fps (user: parked 2026-12-23, not critical). Cause found: the
  demos need the PSP's own random numbers. A patch makes 11 of the 15 fights with a boss bar play out (30 fps, Linux); four
  still drift. RESEARCH "Boss demos"; patch in `..\archive\boss-demos-20261223`.
- Stage 4' raft ride, Maria's Cardinal Item Crash: the fireballs come down in uneven patterns
  (user, 2026-12-22, Windows, 60 fps, with the Phoenix corrections in). Undetermined whether it is ours
  or the original game's; parked by the user. Not investigated: not compared at 30 fps, on PPSSPP or on a PSP.
- Stage 7, Annette's bats as they are sent up (report_029, area 99; user parked
  2026-12-14): undetermined whether the recompilation or the game's own. Not reproduced:
  in the replay of rec-test-085326 their bones are half way and the report's frame pacing
  is steady. Not compared with PPSSPP.
- Stage 6 start, the level showing for one picture between two black NOW LOADING pictures
  (report_039 b127, a real frame, vblank 1002 to 1005; also report_012, RESEARCH; user
  parked 2026-12-14, it may happen in another stage). In the same run Richter's line in
  Shaft's cinematic would not advance; neither happened again. No cause found.

- 60 fps, Stage 7 skeleton hound and golden skeleton deaths (report_026, 028; user parked
  2026-12-14, unknown whether they are real faults). The hound's spinning pieces are only
  approximately half way in the in-between (RESEARCH).

- Shaft's fireball and trail (report_013, report_021), parked by the user 2026-12-14:
  better with BALL_CORE, still not right; hard to put into words. The user has footage of
  it on PPSSPP to compare with. Flames that jump to new places each real frame stay at
  30 fps.
- Breaking a candle post (report_015 b277, rec-test-212650, v1933), dropped by the user
  2026-12-13: one picture has the post gone, the flame falling and no pieces yet; a
  --fps30 replay and a PSP do not show it. It is the in-between picture (the whip in it
  is half way), not the real one as noted before. The hit is processed on a first tick
  (+0xA8 of the post's task turns 60); likely the post's draw data is changed before the
  in-between list runs (not confirmed). Repeating the real picture when the task breaks
  was tried and did not trigger on the right frame; removed.
- Stage 2 bridge cinematic, the game's own (user checked on a PSP frame by frame,
  2026-12-13): Richter shows for one frame before the bridge, and the bridge darts up for
  one frame (report_000 f097-f098, real frames). To fix or improve once the 60 fps bugs
  are done.
- 60 fps, Stage 3 falling candle: the flame tail is accepted (user, 2026-12-12: very like
  30 fps) but may be improved much later; a few particles can still be off half way (see
  RESEARCH, "A falling candle's flame").
- Run-ahead (latency); HD textures on Android; US and Korean releases: less tested than Europe (60 fps scene corrections, Korean text).
- Matching C decompilation of BOOT.BIN (scaffold in decomp/, assembly-only
  today; needs MWCC PSP 2.4.1.01): could later replace hot or modded functions
  with native C. lemiur/Game-Decompilation-Skill-For-Claude (CC BY 4.0) fits
  that work as a separate skill set.
- Maria at 60 fps, open: the skeleton ninja's somersault looks odd (report_028; the in-between poses are half way between the
  real ones, to be compared at 30 fps); Maria is 10 px off for one picture as the Phoenix lets go of her (Cardinal Item Crash).
  Her Turtle, Musical Notes and Phoenix corrections run in every stage; seen working by the user on Windows (2026-12-22).
- Music crackle on Windows during `--record` only (cause found and fixed 2026-12-22: recording queued no audio ahead; the music
  still skips a little while recording, parked;
  RESEARCH "The Windows crackle again"; normal play is clean). First note, before the cause was known:
- Music crackle in the load-save menu on Windows (seen once, 2026-12-21, during a `--record` run on the 1.01 build; not
  reproduced in a plain run, cause unknown; the log shows no late audio feeds). Test plan in RESEARCH,
  "Crackling music on Windows". The Android crackle (fixed on the slow phone by the 512-frame floor) may be related.
