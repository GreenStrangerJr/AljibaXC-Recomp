# Whole-project optimization plan (2026-12-21): Android first, all platforms

Starting point: Stage 0's heavy part runs at ~40 new frames/s on the slow phone (8 cores, Mali GPU) in the
60 fps mode; light parts and menus hold 60. The goal is 60 new frames/s, without a 30 fps fallback. This plan replaces
the one-change-at-a-time approach of RENDER_PLAN.md, whose slices (B1+B2, render worker) were correct but small on the
slow phone. Numbers below are measured unless marked *est.*

## 1. What a frame costs, and why single fixes looked like nothing

- In the 60 fps mode every displayed frame is a full guest draw and a full GE-list translation: per second the slow phone
  must do 60 list builds and 60 list translations, twice what the PSP and PPSSPP do (the game draws at 30). The extra
  draw is a real draw on a RAM snapshot by decision (DECISIONS.md "60 fps"; look-ahead and interpolation rejected).
- Heavy part: ~43 ms of game-thread work per game frame (two new frames) against 33.3 ms, i.e. ~21.5 ms per new
  frame against 16.7: **~22% must go**. The thread is one big core at ~100% (idle ~1 ms per vblank).
- The game waits for vblank, so a game frame takes 2, 3 or 4 vblanks: savings show only once the total crosses 33 ms.
  This is why 2-4% changes moved new frames/s by nothing measurable (PERFORMANCE.md, "`res1` result").
- Split per new frame (*est.* from the 1.01-era call graph shares x 21.5 ms; B1+B2 since took ~3-4% off GE lists):

| Part | Share of game thread | ms per new frame (*est.*) |
|---|---|---|
| GE-list translation (`ge_run_timed`; `draw_primitive` + sink 28%) | 42% | ~9.0 |
| fps60 host work (`hook_h1` restore, `hook_h2_extra` list walks, allocations) | ~20% | ~4.3 |
| The game's own recompiled code | ~15% | ~3.2 |
| Present + picture copy | ~6% | ~1.2 |
| Kernel, libc (`memcpy`, PLT stubs 3.2%), timers, rest | ~17% | ~3.7 |

- ~2,900 GE draws of ~7 vertices per new frame, ~2.8 us each on the slow phone. The cost is per draw, not per vertex.
- Hardware counters: IPC ~0.9, L1D miss 1.7%, average clock ~2.04 of 2.31 GHz: not memory-starved; partly clock-limited.
- Measured to do nothing on the slow phone: buffer hygiene, GPU vertex decode, AOT production switch, `res1`, B1+B2 (+3-4%),
  render worker on a LITTLE core and on a big core (RENDER_PLAN.md). **A PC replay is a correctness gate, not a slow-phone predictor**
  (B1+B2: -21% on the PC, -4% on the slow phone).
- What the worker result adds: with the drawing handed off, the game thread's own half cost *more* (3.23 us per draw)
  than the whole path without it (2.80 us). After B2, the back half (Vulkan state, recording) is small; the front half
  (`draw_primitive`: decode, cull, state handling, the sink wrapper) is what remains. That needs a fresh profile.

## 2. Levers across the project

Each lever is separate and revertible, and gets a refutable number before a slow-phone run.

### L0. Measure the current build (no build, one slow phone run)
The only slow phone profile is from 1.01. B1+B2 changed the draw path. `-Test heavy` on the build now installed (worker off)
gives the current call graph and clocks. Everything below is ranked by shares that are now out of date until this exists.

#### L0 result (slow phone, B1+B2 build, worker off, `-Test heavy`, 32,177 samples; shares of the game thread = `run_host` 81.5%)
Proportions are almost the same as in the 1.01 profile: B1+B2 did not change where the time goes.
- `ge_run_timed` 42.1%: `draw_primitive` 27.8% (sink -> `submit` 12.3%: `submit_back` 8.0% of which self 5.5%, `flush_group`,
  `triangle_indices`; `resolve_draw` 2.5%), `drop_triangles_outside` 4.9%, `decode_run` 4.9%, `decode_vertices` 2.4%, own 1.5%;
  `bone_mesh` 3.3%, `ge_command` 1.9%, walker own 2.8%.
- `hook_h1` 11.6%: the snapshot restore (`memcpy` with page faults 21%, `mprotect` 17%, `CowSnapshot::restore` 4%) is ~5% of the
  thread; then `smooth_meshes`, `list_2d`, `list_reads`, `free`, a sort. `hook_h2_extra` 9.1% (`list_draws` 42% of it, `journal`, `free`).
- Present 5.4%; `@plt` 3.4%; `GuestMemory::load32` out of line 2.0%; malloc/free ~4.7%; `clock_gettime` 2.3%;
  dynamic TLS descriptor (`tlsdesc_resolver_dynamic`) ~0.3%.
- `cores`: game thread on core 4 at **1.14 GHz** at the sample moment (the other big cores 2.21-2.31).

### L1. Android clocks: the performance hint that is already on (Android only)
- **Finding (code read, 2026-12-21):** `kernel.cpp` (`perf_hint`, ~line 384) opens its own ADPF session in every Android build
  (log: `[kernel] Android performance hint: on (16.7 ms frames, the emulation thread)`) and reports, per vblank, the thread's
  time minus idle against 16.7 ms. It was added so the fast handheld could run cooler. (The Yakumo-ported 25 ms session in
  `android_performance.cpp` is a different one and stays off.)
- The problem: a work time measured inside one vblank can never exceed the vblank. A game frame that needs 43 ms over three
  vblanks is reported as three ~15.5 ms frames, all "on target", so the system is told no boost is needed while the game
  runs at 40/s. The game thread was seen at 1.35 and 1.14 GHz in two `cores` samples; the counter run averaged ~2.04 GHz.
- Test without a build: `nohint` (`ALJIBAXC_NO_PERF_HINT=1`) against `clean` in the same session. Pass: heavy-part new frames/s
  median clearly above `clean`'s, game-thread core near 2.31 GHz in `cores`.
- If it passes, the fix is to report work per new frame (summed over the vblanks it took), so a late frame reports > 16.7 ms
  and asks for more clock; that keeps the fast handheld's cool running in light scenes. Risk: heat in heavy scenes; a longer run is part of the test.

#### L1 result (slow phone, same build, same session, same Stage 0 stretch, 2026-12-21, measured)
| Run | Heavy lines (>= 100k draws/s) | GE lists per draw | New frames/s median (mean) | `cores` clocks in the slow part |
|---|---|---|---|---|
| `nohint` (hint off; no hint line in the log) | 17 | 2.64 us | 43.3 (41.5) | game thread core 4 at 2.31 GHz; all big cores 2.31 |
| `clean` (hint on, as shipped) | 22 | 2.79 us | 40.0 (40.9) | game thread core 5 at 2.08 GHz; others 1.90-2.31 |
- With the hint off the draw path is ~5% faster per draw and the big cores sat at their top clock; new frames/s moved up by less
  than the run-to-run spread (~5/s). Reading: the per-vblank report does hold the clock ~10% low in the heavy part, as the code
  read predicted, but clock alone is worth ~5%, not the 22% needed. One run each.
- Decision proposed: keep the hint (the fast handheld's reason stands) but report work per new frame, summed over the vblanks it took,
  so a late frame reports > 16.7 ms; expected to match `nohint` in heavy scenes and the current behaviour in light ones.
- **Coded 2026-12-21 (NDK syntax-checked, not built):** `kernel.cpp` `perf_hint::frame` sums the work since the last new
  picture and reports it divided by the vblanks a picture should take (1 at 60 fps, 2 at 30); `YakumoVideo::present` calls
  `Kernel::note_flip` when the game flips. No new picture for 4 vblanks: the per-vblank average, as before (loading, the
  software renderer). `ALJIBAXC_PERF_HINT_PER_VBLANK=1` (test `hint-vblank`) gives the old report. The log line now ends
  "work per new picture". Untested: the fast handheld's temperatures (the reason the hint exists), 30 fps mode.

### L2. Build flags (no behaviour change; all platforms, Android first)
Current: Android host `-O2`, AOT units `-O2`, shared library with default visibility (calls between our own files go
through the PLT: `@plt` 3.2% of the thread), no LTO, no PGO; Windows `/O2`, no `/GL`.
1. `-fvisibility=hidden` + `-fno-plt` (+ `-fno-semantic-interposition`) for libmain.so; export only `SDL_main` and JNI
   entry points. *est.* 2-4%.
2. ThinLTO for the host sources (not the AOT units first: each unit already needs >1 GB to compile). Inlines
   `GuestMemory` accessors and small renderer helpers across files. *est.* 2-5%.
3. PGO: an instrumented slow phone build plays the Stage 0 stretch, `llvm-profdata merge`, rebuild with the profile.
   Branchy code like `draw_primitive`, the GE walker and the guest code gains most. *est.* 5-15%; needs a script and a
   profile kept outside the repo (it is built from the user's play, not game data, but stays local).
Gate: Windows/Linux replay byte-identical (same code, so the risk is in the build, not the picture); one slow phone `clean` run per step.
- **L2.1 coded 2026-12-21 (not built):** `recomp/host/CMakeLists.txt`, Android only, option `ALJIBAXC_ANDROID_DIRECT_CALLS`
  (ON): host sources `-fvisibility=hidden -fvisibility-inlines-hidden`, link `-Wl,-Bsymbolic-functions` (binds the AOT units'
  calls too, without recompiling them). Exported by attribute: `SDL_main` (SDL_DECLSPEC on Android) and the JNI entry point
  (JNIEXPORT). Cost: Android watchdog backtraces show library+offset without our names. Windows/Linux unchanged.
  Pass: `@plt` gone from the profile; GE lists per draw below the 2.79 us of the same-day `clean`.
- **L1 fix + L2.1 result (slow phone, one build, one session, 2026-12-21, measured; heavy lines >= 100k draws/s):**

| Run | Lines | GE lists per draw | New frames/s median (mean) | Game-thread core in `cores` |
|---|---|---|---|---|
| `hint-vblank` (new flags, old hint) | 23 | 2.52 us | 43.4 (43.0) | core 4 at 2.31 GHz |
| `clean` (new flags, hint per new picture) | 15 | 2.53 us | 41.6 (41.2) | core 4 at 2.31 GHz |
| earlier `clean` (old flags, old hint; other session) | 22 | 2.79 us | 40.0 (40.9) | core 5 at 2.08 GHz |
| earlier `nohint` (old flags, no hint; other session) | 17 | 2.64 us | 43.3 (41.5) | core 4 at 2.31 GHz |
  - L2.1 passes: `@plt` is gone from the profile (was 2.7% self) and the per-draw time fell ~10% against the same-day `clean`
    (2.79 -> 2.52 us); new frames/s rose ~1-3/s, within the spread. The game starts and plays (SDL_main and JNI exports work).
  - The per-picture hint made no measurable difference in this session (both runs held 2.31 GHz). Kept: it reports what the hint
    API means and cannot ask for less clock than the old report in heavy scenes. Still untested: fast handheld temperatures, 30 fps mode.
  - Shares in the new profile (game thread = 79.4%): `ge_run_timed` 41%, `draw_primitive` 27%, `hook_h1` 13%, `hook_h2_extra` 8%,
    present 6%; `GuestMemory::load32` still out of line (2.1%: defined in a framework .cpp, needs LTO to inline).
  - Where it stands: ~42-43 new frames/s in the heavy part; 60 needs about 40% less work per frame. L2.2 (ThinLTO) and L2.3 (PGO) next.
- **L2.2 coded 2026-12-21 (not built):** option `ALJIBAXC_ANDROID_THINLTO` (ON): `-flto=thin` on the host and framework sources
  of libmain.so; AOT units and vcpkg libraries stay ordinary objects. A toy NDK check (hidden + ThinLTO + -Bsymbolic-functions, one
  non-LTO object) linked, inlined across files and exported only the default-visibility symbols. Pass: `GuestMemory::load32` no longer
  a separate entry in the profile; GE lists per draw below 2.52 us; new frames/s median above 43 (same stretch).
- **L2.2 result 2026-12-21 (slow phone, `clean` + `heavy`): fails, now off by default.** Built and played without problems.
  Over the 21 heavy [perf] lines (>=100k draws/s): GE lists 2.52 us/draw median (same as without), new frames/s median 41.2
  (mean 41.6; earlier runs 41.6 / 43.4). `GuestMemory::load32` still a separate entry (1.5% of samples, ~2% of the game thread):
  its callers are our own 60 fps code (`bone_mesh`, `journal`, `add_reanimation` in fps60.cpp), which ThinLTO chose not to inline.
  Present time was higher in this run (4-5 ms in many lines vs 2-3), so the run is noisy, but nothing points at a gain.
  The option is renamed `ALJIBAXC_ANDROID_THINLTO_TRY` (default OFF; the rename also drops the old ON from existing build caches).
  Follow-up worth more: have those fps60 readers use the header's inline fast read (`aot_load32` style) or read the bytes
  directly, instead of the out-of-line `load32`.
- **L2.3 PGO set up 2026-12-21 (not built):** CMake `ALJIBAXC_ANDROID_PGO` = OFF / GENERATE / USE (+ `ALJIBAXC_ANDROID_PGO_DATA`),
  host and framework sources only (the AOT units stay as they are). `build_android.ps1 -Pgo Generate|Use [-PgoData path]`;
  a build without `-Pgo` is OFF, and `-Release` refuses the instrumented build. The instrumented build writes
  `aljibaxc-pgo-%m.profraw` in the app's folder (main.cpp: every 20 s with a counter reset, before a restart, at the end;
  %m merges runs and restarts). `tools/android_capture.ps1 -Test pgo` prepares (clean settings, old counts removed) and
  fetches (pull + NDK `llvm-profdata merge`) into `..\builds\pgo\aljibaxc.profdata` beside the project folder (outside
  the repository). Checked: toy NDK link of an instrumented, hidden-visibility shared library; main.cpp syntax with the
  define on and off. Pass for USE: GE lists per draw below 2.52 us and new frames/s median above 43 on the same stretch.
  The profile must be re-recorded after larger host changes (changed functions are compiled without it).
- **L2.3 result 2026-12-21 (slow phone, `-Pgo Use`, `clean` + `heavy`): no real gain; stays opt-in (default OFF).** Profile from one
  recorded session (6,379 functions; hottest: `hook_h1`, `drop_triangles_outside`, `hook_h2_extra`, vertex decode, `load32`).
  Over the 18 heavy [perf] lines: GE lists 2.50 us/draw median (2.52 without), new frames/s median 43.3 (mean 42.9; earlier
  41.2-43.4). Both inside run-to-run noise. Game thread 79.4% of samples: `ge_run_timed` 29.7%, `GeState::command` 20.4%,
  `hook_h1` 10.1% (2.35% self), `hook_h2_extra` 7.2%, `submit` 8.9%, `__memcpy` 4.8%, `load32` 1.75%. Present time again
  4-6 ms in the late heavy lines with idle near 0, together with "picture copies" at 200-260 ms per second (vs ~40-110 earlier
  in the same run). Not worth the two-build workflow for releases.
  Leads from the PGO counts: a loop in `hook_h1` with the largest block count of the whole program (~950 M over the session);
  `native_menu` `TexTarget::sync` at ~114 M (menu code that may run every frame during play); the picture-copy cost above.
- **L4 finding 2026-12-21 (slow phone PGO-build profile, read on the PC; nothing changed):** the `hook_h1` "hot loop" is the
  object-heap scan in `update_projectiles` (fps60.cpp, 16 MB in 16-byte steps every 4th real frame, also finding the
  score pops): ~1M iterations a scan matches the PGO count, and the sampled self time of `hook_h1` (2.35% of all samples)
  is almost all on that loop's lines. It is memory-bandwidth bound: ~2.7% of the game thread on average, as a ~2-3 ms
  burst every 4th real frame. Where the fps60 host time goes (hook_h1 10.1% + hook_h2_extra 7.2% of samples, ~22% of
  the game thread): `list_draws` with vertices (mesh pass; mostly the real list, from hook_h2_extra) 3.6%, copies and
  `mprotect` of the snapshot/restore ~3.8%, the heap scan ~2.1%, `list_2d` 0.9%, `list_reads` 0.5%, `list_prims` 0.5%,
  `mesh_index` 0.3%, sorting the read ranges 0.3%, malloc/free from per-draw vertex vectors. Each list is walked 4-5
  times a frame by separate walkers. Candidate changes (each measurable on its own): score pops from the task list
  (name at task + 0x20, debug_objects.cpp) and the projectile scan spread over 4 real frames (same coverage, no burst);
  `list_draws` vertices in one flat buffer instead of a vector per draw; one walk per list feeding all the analyses.
- **L4.1 coded 2026-12-21 (not built): lighter mesh-pass walk.** Within `list_draws`, by source line, the biggest cost
  was the "centre of the first 32 vertices" loop (0.48% of all samples, more than collecting the vertices, 0.20%): it ran
  for every draw, skinned ones included. In play `list_draws` is only called with vertices (the mesh pass), whose readers
  never read the centre and skip draws without vertices. Now, with vertices: no centre; draws without vertices are not
  kept (a separate count keeps the 20000-draw limit on the same draws); the kept draw is moved, not copied (one vertex
  allocation less per draw). The frame-trace callers (without vertices) are unchanged. Expected: the same pictures
  (same draws, same vertices, same order into `mesh_index`); about 1% of the game thread saved. Pass: replay screenshots
  identical (Windows); slow phone heavy part `list_draws` share down from 3.6% of samples, us/draw and new frames/s not worse.
  **Result 2026-12-21: kept.** Windows replay 144/144 identical, 0 check lines. Slow phone (build without PGO): `list_draws`
  3.61% -> 1.94% of samples (self 2.52% -> 1.43%), `hook_h2_extra` 7.16% -> 5.92%. Heavy part (16 lines): GE lists
  2.58 us/draw median, new frames/s 42.6 median (mean 42.9), within the run-to-run range of earlier runs (2.50-2.53 us;
  41.2-43.4 new/s): the saving (~2% of the game thread) is too small to show in frames per second on its own.

### Decision point 2026-12-21: is the slow phone able to do 60, and is a draw-path rewrite worth it?
Realistic reading: the slow phone is ~4x slower per core than the PC (GE lists 2.6 vs 0.68 us/draw), consistent with an A73 at
2.3 GHz, so no Android-only slowness is left. The 60 fps mode runs the game's draw and the GE translation twice per real
frame (~150k draws/s in the heavy part); ~30% less work per frame is needed. Game thread: GE translation ~42%, guest code
and HLE ~33%, fps60 host ~20%, present ~6%. A targeted rewrite of the draw path (reuse of decoded geometry, vertex decode on
the GPU) plus one walk per list might give 25-30%: just enough, no margin. Measure first:
- `android_capture.ps1 -Test reuse` (ALJIBAXC_GE_REUSE_STATS=1, ge_state.cpp `[reuse]` lines every 120 frames): the share
  of draws/vertices whose vertex data (and bones/morph) equals a draw of the last two presented frames, split into
  CPU-decoded and skinned. Its hashing costs time: only the [reuse] lines count.
- `-Test fps30` (our 30 fps mode) and PPSSPP on the slow phone on the same stretch: the headroom of the native workload, and a
  hint whether the GPU is near its limit as well (present 4-6 ms with picture copies ~200 ms/s in heavy lines).

### L3. Draw path front half (all platforms)
From the L0 profile; candidates already identified (RENDER_PLAN.md section 3, RESEARCH.md 2026-12-21):
- B3: one vertex decode pass instead of the probe + real call, fused with `drop_triangles_outside`.
- Batching consecutive PRIMs that share a setup (PPSSPP's deferred draws, RESEARCH.md option 3b): decode, cull and the
  sink once per batch instead of per PRIM. *est.* up to ~15% of the thread; design limits listed in RESEARCH.md.
- Texture lookup per draw (18% of the draw path in perf-base): memoize by texture state serial.
- Sink wrapper's trace/pick/write-watch checks behind one flag read per list.
Gate: replay byte-identical + check modes; then slow phone.

### L4. fps60 host work (all platforms)
`hook_h1`'s snapshot restore (`memcpy`, `mprotect`) and `hook_h2_extra`'s several list walks and allocations:
one shared walk, reused buffers (slice C, RENDER_PLAN.md section 10). *est.* 2-5%.

### L5. Present (all platforms)
`write_back_frame` waits ~2.4 ms per new frame in the heavy part, most of it for the previous frame's GPU fence
(PERFORMANCE.md). Read the copy one frame later instead of waiting, if no game code reads the picture from VRAM that
same frame (to be checked: `perf-nofb` exists and has not been run). *est.* 0-2 ms per new frame. If the wait only
moves to present, the GPU is co-limiting at 60 and a GPU-side look (Mali counters, render-pass load/store) follows.

### L6. Structural, only if L1-L5 leave a gap
Translate the extra list E(n) on a second core while the guest runs the next tick: coarse grain (one hand-over per
list, not per draw). Hazards are listed in RENDER_PLAN.md section 11 (the walker calls fps60 code and reads guest
objects). Weeks of work with replay gates; not started before L0-L5 are measured.

### Not pursued (with reasons)
Vulkan backend rewrite (recording is ~2% of the draw path); per-draw render worker (measured twice, no gain); a 30 fps
fallback (maintainer); look-ahead or renderer interpolation for the extra frame (DECISIONS.md).

## 3. Order, gates and the arithmetic

| Step | Platforms | Needs | Pass (written before the run) |
|---|---|---|---|
| L0 `heavy` profile | slow phone | nothing (installed build) | a ranked current split |
| L1 `nohint` vs `clean` | Android | nothing (env test) | heavy-part new frames/s median clearly above `clean`; clock near max |
| L2.1 visibility/-fno-plt | all | build flags | replay identical; `@plt` gone from the profile |
| L2.2 ThinLTO, L2.3 PGO | all (Android first) | build scripts | replay identical; slow phone GE-list us/draw and new frames/s up |
| L3, L4, L5 | all | code, by profile rank | replay identical + check modes; slow phone per-draw time down |
| L6 | all | design | only if 60 is still out of reach |

L1+L2 together *est.* 10-25% with no code or picture risk, which alone could reach the ~22% needed; L3-L5 *est.* a
further 10-20%. Every estimate is checked on the slow phone before the next step.

## 4. Other platforms

Windows and Linux (Steam Deck) speed in Stage 0 was not measured for this plan; every lever above except L1 also
applies there and makes the PC builds cheaper to run (the Steam Deck is the PC target closest to a phone). Untested here: other Android devices (Snapdragon/Adreno, Mali-G52 class),
long-session thermals, Windows PGO.
