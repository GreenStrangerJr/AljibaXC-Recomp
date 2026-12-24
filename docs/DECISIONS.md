# Decisions

Why things are the way they are. Newest first; each with the alternative rejected.

- **2026-12 60 fps: a lagging bone matrix is learned, not guessed** (BONE_LEARNED): put
  half a step on only after its last two in-betweens were far off half way where that
  would have been much closer. Rejected: doing it for every bone that looks like it lags
  (tested offline on bone logs of all recordings: thousands of bones really do stop or
  turn back, so it was wrong almost always). Judged and placed at the centre of the
  vertices, never at the matrix's place words alone (report_030).
- **2026-12 60 fps: a tumbling body is held, not turned bone by bone** (BONE_BODY):
  rejected: per-bone turning, which pulled the ninja skeletons apart (report_029).
- **2026-12 Still one package for every release** (user): splitting EU and US (with
  Korea) was decided when the exe was 1.3 GB, and dropped the same day once the
  European code came to 98 MB (patches 06-08): about 200 MB for both is fine, and one
  package is simpler for players. `-Region EU|US` stays for one-region test builds (the
  US one a separate Android app). Korea runs the US code (docs/REGION_SUPPORT.md).
- **2026-12 4 KiB generated units** (patch 08): MSVC silently skips optimising a
  function as large as a 16 KiB unit, so the Windows build ran the game unoptimised
  (5x the code). Rejected: /d2OptimizeHugeFunctions (19x the compile time per unit,
  measured), 8 KiB units (optimised too, but 1.8x the compile time of 4 KiB). Cost: none
  measurable with GCC (equal within ~1% by instruction and cache-miss counts, RESEARCH.md;
  an earlier "~3%" was sampling noise). The Linux build keeps 16 KiB units (no reason to
  regenerate); Android reuses the Windows build's 4 KiB code.
- **2026-12 Generated code: only real entry points** (user chose a cleaner translation,
  for speed and size): every instruction word of BOOT.BIN was an entry into its
  generated unit, so the compiler could not optimise across instructions and each unit
  carried a 4096-way switch. Now (patch 07) only function starts, call continuations,
  the word after an unconditional jump, cross-unit targets and hooks are entries; an
  address the analysis missed is interpreted and logged, not a crash. Rejected: keeping
  every entry and only compiling for size (/O1: speed unknown, Android first), one build
  per release only (halves the size, no speed). Registration by loops (patch 06) first:
  same calls, a third of the size.
- **2026-12 60 fps look-ahead deprecated** (user): running the next tick on a copy
  of the state for the extra frame (exact in-between places for everything) was
  prototyped and measured (RESEARCH.md); it cost 3.7-4.9 ms a frame on the user's PC
  and slowed heavy scenes (stage 0 cinematic at about 70% speed). Not in the code.
  Instead: per-object fixes that call the game's own code (as the camera), and the
  game made faster first; performance may not get worse than it is.
- **2026-12 Claude setup out of the repository** (user): the repository is for the
  recompilation only. CLAUDE.md, .claude/ (settings, skills), docs/HANDOFF.md and
  tools/claude/ (index, test harness) are untracked and ignored; they stay on disk.
  regen_shaders.py, a build tool, moved to tools/. Earlier commits still hold them.
- **2026-12 Proper fixes only** (user, for all our recomp projects): a problem is
  fixed at its cause, so the result is right, not mostly right. A fix that only
  makes a problem smaller or rarer is not shipped as the fix. First case: the
  extra frame's camera overshoots ~2 px when the camera stops dead (it is put half
  a step on, as the game updates it in tick 1 only); fixed by working out where
  the game will put the camera next. Rejected: damping the step when the camera
  slows (helps only gentle stops), showing frames one picture late (adds latency).
  Parked items stay parked only when they are the game's own (as on a real PSP).
- **2026-11 PSN images: the host decrypts EBOOT.BIN** with PPSSPP's PrxDecrypter
  and libkirk, copied unchanged (recomp/third_party/ppsspp), when the disc's
  BOOT.BIN is blank. Tested: every EBOOT.BIN of the five images in
  docs/REGION_SUPPORT.md decrypts to its release's plain BOOT.BIN, no PSN licence
  key needed. Rejected: asking players for a decrypted BOOT.BIN (harder setup),
  and writing our own decrypter to stay GPL-2.0-or-later (more code to trust).
  Cost: libkirk is GPL-3.0-or-later, so the programs are distributed under GPL 3.0.
- **2026-11 One package for every release** (once other regions are supported),
  rather than one package per release: docs/REGION_SUPPORT.md item 4.

- **2026-11 The project is AljibaXC**, no longer DXC, which is the game's
  name. Everything that names the project was renamed (program, packages,
  namespaces: `dxc` -> `aljibaxc`, the Yakumo-ported layer `cdxc` ->
  `aljibaxc::core` in `recomp/host/core/`, variables `DXC_*`/`CDXC_*` ->
  `ALJIBAXC_*`, the Android app ID). Kept: "DXC" where it names the remake
  itself (VOICE LANGUAGE, comments on its graphics), the input recordings'
  header (`DXC input recording 1`, so existing replays load), released history
  (CHANGELOG entries, docs/releases/). The Android app ID changed too: a new
  app beside the old one (saves move by EXPORT/IMPORT). Rejected: keeping
  internal names (two names for one thing) and keeping the app ID.
- **2026-11 Linux uses the system's Vulkan loader**, as Yakumo's Linux
  releases do (its build_in_sdk.sh packs only the libraries it builds; its
  guide lists `libvulkan.so.1` as a requirement). The vcpkg loader we packed
  could not open a Vulkan window on Wayland (Steam Deck desktop), so the game
  fell back to the software renderer. Cost: a system without `libvulkan.so.1`
  cannot start the program (it has no Vulkan driver either). Rejected: our own
  loader built with Wayland support (it can fall behind the system's again).
- **2026-11 Toolkit split**: generic skills, agents and hooks live in a
  separate private plugin repository (psp-recomp-toolkit) for reuse in other PSP
  recompilations; AljibaXC keeps its project skill, docs and scripts. Generic skills
  refer to "the project skill" for commands instead of naming AljibaXC paths.
- **2026-11 Claude Code toolkit**: plugins via the official marketplace
  (superpowers, skill-creator) and Trail of Bits' (property-based-testing,
  audit-context-building, dwarf-expert, code-improver), declared in
  `.claude/settings.json`, not copied into the repo. Repositories without a
  licence (graycoldknight/claude-perf-skills, haikow/claude-reverse-skills) are
  not vendored.
- **2026-11 Android performance hints stay off** until measured: their 25 ms
  target suits 30 fps; at 60 fps it would let clocks drop below a frame's needs.
- **2026-11 Linux releases** build in the Steam Runtime 3 sniper SDK container
  (glibc 2.31) with the checkout mounted at `/src/aljibaxc` (build paths end up in
  FFmpeg and the Vulkan loader; a home-folder path names its owner). libstdc++
  linked statically; RPATH `$ORIGIN/lib` only.
- **2026-11 SDL3 on Linux** from vcpkg's port with its PipeWire/PulseAudio/
  udev/X11-extension switches removed (SDL loads them at run time), rather than
  the system SDL (not on every target) or vcpkg's default (no sound).
- **2026-11 LATENCY setting**: ORIGINAL (default) and ADJUSTED (fewer frames
  in flight, late input polling); run-ahead parked.
- **2026-11 Releases like Yakumo's**: binaries with the compiled game code, no
  game data; SemVer; every package checked for game data and build-machine
  traces; Android signed with one permanent release key.
- **60 fps**: an extra real draw per frame (H1/H2 hooks + RAM snapshot) rather
  than interpolation; the hybrid mode was retired (recomp/README.md).
- **2026-12 REANIM_AHEAD on by default**: models drawn one step ahead of their motion
  time are re-posed from the game's curves instead of extrapolated (Stage 1 cinematics
  tried as an opt-in first; Dullahan cinematic, report_016). Known cost: an extra motion
  evaluation per such model; Death's slash effect worse on its first extra frame.
- **2026-12 60 fps corrections in three layers** (user's proposal): shared ones from the
  game's own data, shared estimates, and corrections limited to the stage and area they
  were made for (`recomp/host/fps60_scenes.hpp`). A new correction starts limited and is
  shared once a second scene needs it and a full replay check agrees. Rejected: a whole
  set of fixes for each stage (the same code draws every stage, so shared faults would be
  fixed thirteen times), and re-sorting the existing shared fixes (verified as they are).
- **2026-12 Left-behind effect pieces are held, not guessed** (report_036): where the
  extra frame drags a fireball's puffs along with the ball, they are drawn where the real
  frame drew them. Only textures shown to be left behind, and only offsets the ball itself
  moved by; a rule keyed on any common offset moved real flames wrongly.
- **2026-12 PSPRecomp is pinned** (`recomp/patches/PSPRECOMP_COMMIT`): the scripts took the
  newest version, and a later one (in an old Linux copy) no longer took patch 07. vcpkg and
  its ports are still not pinned.
- **Licensing**: project GPL-2.0-or-later; ported Yakumo/PortableKit files and
  recompiler patches MIT (patches can go upstream).
- **2026-12 Android sound device buffer has a floor** (1.02, unverified): `[audio]
  android_audio_min_frames` (default 512): with `android_audio_frames` 0 the device
  buffer is max(system burst, 512). 1.00's latency fix opened the device at the system
  burst (often 192-256 frames); SDL's AAudio backend keeps two such buffers ahead, so
  the mixing thread has ~8-11 ms; hypothesis: that is the crackle. 0 restores 1.01's
  behaviour. Chosen as a compromise with the delay the 1.00 fix removed; to be tuned
  by listening on the devices (512 / 1024 / 2048 matrix in PERFORMANCE.md).
- **2026-12 GE list work is timed per list run, not per GE command** (1.02): the
  statistics (`[perf]` GE lists, CSV render ms) read the clock in
  `YakumoVideo::ge_command`, once per GE command word (thousands per frame): 3
  `steady_clock::now()` reads each. (Figures below in fps are presents per second, repeats included, not the
  game's own new frames: about 2x in new frames, see PERFORMANCE.md, "CORRECTION".) On a slow phone (EU, 1.01) every read
  is a system call; simpleperf call graph in Stage 0's slow part: `steady_clock::now()`
  62% of the game thread (`ge_command` 70.5%). First change (a counter read,
  `cntvct_el0`, two per command): heavy parts 13-21 fps -> 35-57 fps, but the profile
  still put 14.5% in `ge_command` itself and 14.6% in one kernel address entered from
  it (1612 vs 1630 samples): that read also appears to trap on this device (inferred
  from the matching sample counts; not isolated). Now `VideoBackend::ge_run_begin/
  ge_run_end` (hle_av.cpp `ge_run_timed`, the two `ge_run` call sites) time a whole list
  run: two `steady_clock` reads per run, none per command. Side effects: the list run's
  own walking (about 1% of the thread) now counts as render, not guest, and the "GE
  lists" ms are lower than 1.01's on slow clocks (compare fps, not that column).
  Rejected: keeping a counter read per command (still ~29% on the slow phone); sampling every
  Nth command (biases the figure for nothing gained). Not changed: the native menu's
  RAM scan (`TexTarget::find_copies`: 12% with the trace timers on, 59 -> 3 runs of
  "labels in save00" per session once frames got shorter, below 2% in clean profiles)
  and the renderer (GPU ~17 ms/frame, not the limit).


## 2026-12: the 60 fps extra draw's RAM snapshot learns its dirty pages (Android)

Decision: `CowSnapshot` saves the pages written in the last 8 snapshots at `begin()` (plain copy, left writable) and
write-protects only the rest; `restore()` skips pre-saved pages that did not change (memcmp). Why: on a slow phone
a first-write fault costs a SIGSEGV round trip and the same ~100+ pages fault every extra draw (profile: `store32`,
`sigreturn`, `memcpy`, kernel). Correctness is unchanged (every page the draw may write is saved before it runs,
unknown pages still fault); a failed `mprotect` falls back to the full copy. Default on for Android, off elsewhere
(ALJIBAXC_COW_LEARN=1 turns it on, =0 off) until replay-checked on Windows/Linux. Rejected: userfaultfd write
protect (kernel 4.14 on the slow phone), soft-dirty bits (not readable on Android), a smaller protected range (the draw's
write set is not known statically), skipping the snapshot (the extra draw must have no side effects).
Verification: syntax-checked x86 and arm64; not built, not run.


## 2026-12: automatic 30 fps when 60 does not fit: REJECTED as a default (test aid only)

The maintainer's ruling: the project is about 60 fps, the game is never switched to 30 for the player. What remains is an
env-only test aid (ALJIBAXC_FPS60_AUTO=1, test `auto-on`); the settings key and the Android default were removed. The
text below describes the aid; the real answer is to cut the CPU work per game frame under 33 ms.

(Original entry:)

Problem: where the 60 fps work (2 ticks + 2 draws + snapshot + two lists) exceeds 33 ms a game frame, the game, which
waits for the vblank, slips to 3+ vblanks: the screen shows 40 flips/s but the game runs at 20 game fps, in slow
motion (slow phone, Stage 0: ~43 ms). 30 fps mode would run at full speed. Decision: `hook_h1` asks
`fps60_auto_allows_60()` each game frame; the work per game frame (H1 to H1 minus the kernel's idle time, EMA over
~7 frames, loads/pauses >150 ms ignored) above 31 ms for 12+ frames drops the extra draw; 60 returns when the work
measured at 30 times the 60/30 ratio seen at the switch is under 27 ms and at least 8 s have passed (doubling to
60 s if 60 fails again within 10 s). Settings `fps60_auto` (Android default 1, else 0) or env ALJIBAXC_FPS60_AUTO=0/1.
Log lines `[fps60-auto]`; the `[perf]` line shows "60 fps dropped to 30 (auto)". Rejected: a fixed per-device
choice (devices differ, scenes differ), blindly lowering the resolution (res1 did not help: not GPU
bound), cutting the extra draw's lists (fidelity), keeping 60 always (slow motion is worse than 30 fps).
Risk: 30<->60 switches between game frames (the retired hybrid mode did this per frame; the hold-present state
resolves by flips or 4 vblanks). Not yet run: whether 30 fps in Stage 0's heavy part reaches full speed (work at 30 is
unmeasured), whether switching is visible/harmful. Windows/Linux default off, unverified. Syntax-checked only.

## 2026-12-22 Text language: chosen in OPTIONS, applied by a restart of BOOT.BIN
LANGUAGE > TEXT (settings `language`, European disc only) sets the system language the games see. Not switched live: the
game reads it once and keeps textures and texts loaded from then on, so a live switch would mean reloading them behind some
50 readers. Instead, on leaving OPTIONS with another choice, the game's own autosave is made to run (one byte of the save's
copy changed), and once the host has written a save, BOOT.BIN is started again the way the extras return (window kept on
the desktop, title menu, no logos). No save written: no restart, the language comes with the next start. After SAVE FILE's
import or erase: restart without saving, so the old save does not come back. No new AOT hooks. `--language` still wins for
tests until the menu changes it; RESTORE DEFAULTS keeps the language. "FRANCAIS": the menu font has no C with a cedilla.

## 2026-12-22 Rondo of Blood: the port's own faults are fixed, on by default
Music fades, the black screen between rooms, and scenes that ran ahead of their music (RESEARCH.md, same date) differ from the
PC Engine because of the PSP port. They are put right through the game's own variables in a vblank hook (rondo_fixes.cpp):
no change to generated code, no new hooks, the same for both renderers. The black time is a fixed 10 vblanks (0.17 s),
the user's choice: 60 was too long in play; a video of the console shows about 14 at the first cut of stage 1. Fade lengths stay the port's (36 vblanks, about 0.6 s; the console's
System Card fade is longer). Black applies to cuts inside a stage only: not to doors that scroll, stage starts or deaths.
Off switches: ALJIBAXC_RONDO_FADE=0, ALJIBAXC_RONDO_ROOM_BLACK=0 (or another number of vblanks), ALJIBAXC_RONDO_CD_WAIT=0,
ALJIBAXC_RONDO_SCENE_LOADS=0. The loading times are tables measured in PC Engine videos, one per scene (all ten
cutscenes since 2026-12-23): no guessed delay. In Terah's scenes the port's music is early, so part of the loads is left out there:
in step with the music matters more than the length of each black moment.

## 2026-12-23 BOSS RUSH for two on one machine: the game's own ad hoc mode with a stand-in partner (prototype, off by default)
One game, one screen, instead of two instances joined by an emulated ad hoc link: the wish is a shared screen, and the game already spawns
both characters, scales the enemies' choice of target and keeps two health bars. The host is the "host" PSP; the partner's few messages
are written into the receive buffer, and player 2 is made a second local player by putting its globals in player 1's place while its code
runs (local_coop.cpp). No new AOT hooks: five functions are wrapped by address, reached because their callers are in other units.
Rejected: building real packets for the PDP calls (sequence numbers and checksums for nothing). ALJIBAXC_LOCAL2P=1 turns it on; without
it nothing is wrapped. European disc only: the addresses have no US counterpart yet.
2026-12-24, who has which device (coop_seats.hpp): player 1 keeps the one that chose COOP, player 2 is the next other one (keyboard and touch
count) that presses a button; the character screen waits for it, as the game waits for a partner. No list of controllers in OPTIONS: it would
have to tell equal pads apart and be right before anyone plays; pressing a button says it without a menu. Before, it went by the order of plugging in.
