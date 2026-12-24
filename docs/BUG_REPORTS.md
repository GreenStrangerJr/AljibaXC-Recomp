# Bug reports (F12)

With the Vulkan renderer (`ALJIBAXC_GPU=1`), press **F12** where something looks wrong (the F keys work only in debug mode: settings.ini `[debug] debug_mode=1`).
On a gamepad: press **both sticks in (L3 + R3)**. (Back with both shoulder
buttons is F11, a frame dump.) In Symphony of the Night press L3 first: R3 alone
opens the game's debug menu.

1. F12 starts a report: `build\captures\report_NNN\` (the console prints the
   folder). The **last 5 seconds before F12** are saved as `bNNN.png` (oldest
   first; `before.txt` says what each was), so there is no need to be ready for
   a problem: press F12 right after it. No frames from after the press are
   saved. The seconds before F12 come from small copies of every
   frame kept all along (`report_seconds` in settings.ini's `[debug]`: 0 to 10,
   0 switches it off; 5 s take about 160 MB of memory).
2. While it records (or afterwards), **click on the problem** in the game window:
   the tree that should sway, the emblem that should ripple, Richter when he
   judders. Several clicks are fine. Each is stored with its position and the
   number of frames since F12.
3. The report closes by itself after the 120 frames. If you clicked, it keeps
   running for the write watch (below): press **F12 again** when done, or wait
   30 s. Zip the folder and send it.

Clicks also start a **write watch** on the draws under them: for the rest of the
report (wait ~10 s after clicking), `watch.txt` records whether their data in
memory changes and which game code writes it. Click on something that should
move but does not, and on something similar that does.

Contents (for analysis):
- `bNNN.png`: the frames as shown before F12, 480x272.
- `before.txt`: per frame: kind (1 new game
  frame, 2 interpolated in-between, 0 repeat), interpolation on/off, extra game
  frame on/off, the vblank count (`vNNNN`) and
  whether the last display list drawn was the real or the extra frame's. The
  vblank count matches the frame trace below.
- `gedump_1..3.bin`: frame dumps of the first three game frames (same format as
  F11 in the software renderer: GE commands, VRAM and main RAM).
- `report.txt`: settings, renderer and the clicks (frames after F12, x, y).
- `watch.txt`: the write watch on the clicked draws' vertex data, one sample
  every ~2 s: "watching vertex data of texture ... from ...", per sample
  CHANGED / unchanged, and the writing code ("func_... wrote" inside a
  cross-unit call, or "written between ..." with ra/pc).

## Frame trace (60 fps diagnostics)

`ALJIBAXC_TRACE_FRAMES=<file>` (off when unset) writes what the 60 fps mode did
for every extra frame, keyed by the vblank count (`vNNNN`, as in before.txt):
- `vN real list ... runs` / `vN extra list ... runs`: which list was drawn when.
- `vN extra frame: real list P prims V vertices`: how much tick 1's real frame
  draws (a black screen draws next to nothing).
- `camK ...`: each camera vector (eye, target and their copies): moved in tick 2
  (kept, or a cut: the extra frame repeats the real one), or still in tick 2
  (placed half a step on, or a cut in tick 1: left), with the positions.
- One line per actor: `a` animated, `s` posed by other code (cutscenes), `p` put
  half way, `t` attached; address, flags, model, position, its heaviest motion
  (address, time, speed, weight, how many blend) and `ok` or why it was left out.
- `2d tex T share S; prev ... | real ... | extra ...`: 2D draws (text,
  portraits, fades, HUD; T 0 is untextured, as a black fade) that changed: per
  frame their count, box, mean position and mean alpha. S is how far the extra
  frame went along the step between the two real frames (0.5 even, 0 a repeat
  of the real frame: 30 fps).
- `extra list P prims V vertices; RAM restored; shows ...`: what the extra frame
  draws and which list is shown.

- `system calls during the extra frame: ...`: system calls made while the extra
  frame was built (with the calling thread). Their effects outlive the RAM
  snapshot that is thrown away.
- `LOCK BROKEN: <thread> blocked ...`: the extra frame's draw had to wait, other
  threads ran, so RAM could not be put back. The extra frame's own changes made
  before the draw (camera, clocks, positions, animation times) are undone
  (`ALJIBAXC_FPS60_UNDO_JOURNAL=0`: not); what the draw itself wrote stays.
- At 30 fps (F10): `vN 30 fps frame: cam0 ... cam1 ...`, the camera of each frame.
  `tools/fps60/compare_traces.py trace_30fps.txt trace_60fps.txt` lines the two
  runs up at camera cuts and shows where the 60 fps camera leaves the 30 fps one.

The file grows by about 1 MB a minute in a busy scene: start the game with it,
go to the problem, press F12 right after it, quit.

## Playthroughs: getting back to a one-time event

An input recording made from a copy of the saves reaches the same moment again,
as often as needed: the game is driven by the recorded controller reads, so a
replay from the same saves, settings and build plays out the same way (each
recorded change also stores Richter's position; a replay that drifts says so).

- Start a session with `--record SESSION\input.rec`, after copying the saves
  folder and settings.ini into SESSION (the starting point). Quit the game
  normally at the end. The file is written as you play, so it also survives a
  crash. Rondo of Blood and Symphony of the Night, started from the menu, record
  into files of their own next to it (`input-PCE.ELF-1.rec`, `input-PS.ELF-1.rec`).
- A **warp** from debug mode's F5 pause goes into the recording too (`warp READ AREA
  KEEP`: asked for before pad read READ), and a replay asks for the same warp at
  the same read, so a recording can start with a warp straight to a stage instead
  of playing there (2026-12-10; recordings made before then hold no warps and
  drift at the first one). Tests without the window: `ALJIBAXC_WARP_AT=READ:AREA`
  asks for the warp before that pad read (recorded the same way). Checked on
  Linux: a recording with a warp at read 3400 replayed with the game state
  matching at every change and identical pictures and draw captures.
- **F12** (a bug report, above) also puts a **mark** into the recording, and the
  log says `[mark] pad read N: report_NNN`.
- To get back there: with a copy of SESSION's saves and its settings,
  `--replay SESSION\input.rec --replay-until m1-5s --fast` plays the recording as
  fast as the game runs up to 5 seconds before the first mark (`m1` the mark
  itself, `m2` the second..., a pad read number, or `end`), then hands the
  controls to you in real time. With `--record`
  too, the new recording holds the replayed part and what you play after it.
- Keep the build a recording was made with: another build may play the same
  input differently. A replay stays with the main program (the remake); one
  that reaches Rondo of Blood or Symphony of the Night does not go on in them.

`tools/report_sheet.py REPORT_DIR out.png [every]` makes an overview: frames in
a grid, bars for the frame kind (green new, blue in-between, grey repeat), red
crosses at the clicks. Tests: `ALJIBAXC_REPORT_AT=<presented frame>` starts a report
automatically.

How it works: with the Vulkan renderer the software renderer runs as a
state-only shadow (SoftGe::set_state_only: registers, matrices, palettes; no
drawing, transfers or interpolation), fed every GE command by YakumoVideo, so
frame dumps can be written; SoftGe::finish_dump completes them when the frame
is presented.
