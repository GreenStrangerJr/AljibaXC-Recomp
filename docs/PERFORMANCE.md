# Performance

Method: skill `psp-recomp:performance-profiling`. Every entry: date, build (commit),
device, settings, workload, numbers, and the change it measures.

## Tools in the repository

- Per-frame CSV: `[debug] perf_csv=1` in settings.ini or `ALJIBAXC_PERF_CSV=file`
  (frame, guest, render, wait, pacing, GPU, process CPU, draws per present);
  summary with `python tools/perf_summary.py run.csv [other.csv]`.
- On-screen overlay: `[debug] perf_overlay=1` (compact) or `2` (full).
- Android, the same workload on every build: `powershell -ExecutionPolicy Bypass -File
  tools\android_bench.ps1 -Bench <folder> -Label <name>` replays an input recording on the
  connected device from saves and settings of its own (the device's are not touched),
  fetches the per-frame CSV and the log, and summarises them. The folder holds the
  recording (*.rec), its settings.ini and saves\ (kept outside the repository).
- Android cost of any app, e.g. this vs PPSSPP:
  `powershell -ExecutionPolicy Bypass -File tools\android_cost.ps1 -App aljibaxc|ppsspp -Seconds 60`.

## Targets

Match or beat PPSSPP's cost in the same scene and settings; playable without
strain on mid-range and slower
phones. Compare cost per frame and power at a capped rate.

## Baselines

| Date | Device | Workload | Result | Notes |
|---|---|---|---|---|
| 2026-11-26 | Steam Deck (RADV VANGOGH, Mesa 26.2-devel), Desktop Mode, Wayland, system Vulkan loader; package from d0a05bd | ~1 min of a stage, played (not a replay), 60 fps | 2X + ORIGINAL: 117-120 of 120 vblanks shown, idle 4-9 ms. 4X + ADJUSTED: 58-119 shown, present 6-8 ms, idle 0. CSV 4X + ORIGINAL (87 s): frame mean 16.68, p95 17.56, p99 19.56 ms; GPU mean 2.99, p99 5.21; CPU mean 9.12, p95 17.33; guest p95 11.85, p99 18.62 | GPU is not the limit at 4X. The 4X + ADJUSTED CSV (52 s) was mostly outside the stage (median 8 draws), not comparable. Next: dracula.rec replay at 4X, ORIGINAL vs ADJUSTED, real time |
| 2026-11-22 | cloud x86 (2 cores), llvmpipe | dracula.rec replay, 60 fps, --fast | game code ~2-9 ms/frame, list translation ~0.1-2.6 ms | CPU-side only; not representative of any device |
| pending | fast handheld vs PPSSPP | same scene, 30 fps, 2x | - | steps given to the user 2026-11-22 |
| pending | mid-range and slow phone | same scene | - | - |

## Android capture (1.02 investigation, 2026-12-20)

Nothing here has been run yet: the 1.00/1.01 Android problems (crackling, poor DXC speed on a
Mali handheld) were analysed from the code only; no device data existed. Hypotheses and
code evidence: HANDOFF (2026-12-20 checkpoint) and the DECISIONS / KNOWN_ISSUES entries.

Set-up (once per device; the app closed first, `adb` connected, same scene and cheats on every run):

```powershell
$pkg = "io.github.greenstrangerjr.aljibaxc"; $dir = "/sdcard/Android/data/$pkg/files"; $t = "$env:TEMP\aljibaxc_cap"
New-Item -ItemType Directory -Force $t | Out-Null
adb shell am force-stop $pkg
adb pull "$dir/settings.ini" "$t\settings.ini"
```

Variant = an `aljibaxc_env.txt` (one `NAME=value` per line, read at start from the app's folder) and/or
settings.ini lines. Always include the first two lines (the log then carries `[perf]` and `[stalls]` lines):

```powershell
# base: ALJIBAXC_PERF=log, ALJIBAXC_TRACE_STALLS=1. Extra lines for one variant at a time:
#   (none)                          base
#   ALJIBAXC_NO_FB_TEXTURES=1       frame write-back off (measuring only; some effects may break)
#   ALJIBAXC_GPU_COMPAT=off         forces compat mode off (and "on" for comparison)
#   ALJIBAXC_PERFORMANCE_HINT=1     Android performance hints on
# settings.ini variants (edit [video]/[graphics] lines): gpu_res=1 ; framerate=30
"ALJIBAXC_PERF=log`r`nALJIBAXC_TRACE_STALLS=1" | Set-Content -Encoding ascii "$t\aljibaxc_env.txt"
(Get-Content "$t\settings.ini") -replace '^perf_csv=.*','perf_csv=1' | Set-Content -Encoding ascii "$t\settings.ini"
adb push "$t\aljibaxc_env.txt" "$dir/aljibaxc_env.txt"
adb push "$t\settings.ini" "$dir/settings.ini"
```

Play 2 minutes of a main-game stage (the same one each run; let the device cool between runs and keep the
charger state the same), quit with the game's own exit, then fetch and summarise (label = device + variant):

```powershell
$label = "phone-base"
adb pull "$dir/aljibaxc.log" "$t\$label.log"
adb shell ls "$dir/captures"
adb pull "$dir/captures" "$t\$label-captures"
python tools\perf_summary.py (Get-ChildItem "$t\$label-captures\perf_*.csv" | Sort-Object LastWriteTime | Select-Object -Last 1).FullName
Select-String -Path "$t\$label.log" -Pattern "gpu-compat|\[render\] (device|swapchain)|\[perf\]|\[stalls\]|\[sdl\] audio|ran dry" | Select-Object -First 80
```

What to look at: the `[gpu-compat]` line first (compat on = one frame in flight, no skipped loads; the
likeliest Mali cost); then guest vs render vs wait vs GPU in the CSV summary (p50/p95/p99); `passes` and
`copies` per frame; `[stalls]` fence / copy / store; `surface transform` (rotation pass).

Audio (crackle) test, one change at a time in settings.ini `[audio]`, restart the app each time:
`android_audio_min_frames` 0 (as 1.01) / 512 (1.02 default) / 1024 / 2048, then `android_audio_frames=1024`
and `android_low_latency=0` as controls. Count `ran dry` lines in the log (the game fed a channel late); crackle
without any means the device side (buffer size) rather than the game.
Optional: `adb shell dumpsys media.audio_flinger | Select-String -Pattern "underrun" -Context 0,1`.

## Android, slow phone (8 cores, Mali GPU), EU, 1.01 build (2026-12-20)

960x544, 60 fps mode, GPU compat off, MAILBOX swapchain with a quarter-turn pre-rotation.
Captured with tools\android_capture.ps1; `clean` = no traces.

| Part of the run (clean) | fps | game ms | GE lists ms | present ms |
|---|---|---|---|---|
| Title menu | 60 | 4-5 | 0.6-1.5 | 2 |
| Stage 0, light parts | 60 | 4-5 | 6.5-7.5 | 2 |
| Stage 0, heavy parts (up to ~1400 draws/frame) | 13-21 | 26-48 | 13-23 | 8-10 |

CPU-bound: the game thread (one core, 92% of cycles in a flat 20 s profile, on a big
core) is the limit; GPU ~17 ms/frame, `idle` 0. The ALJIBAXC_TRACE_RENDER/STALLS timers cost
~14% of the thread by themselves (clock reads); the clean runs are the baseline.
simpleperf call graph (12 s, heavy part, clean): `clock_gettime`/`steady_clock::now()` 62%
inclusive, almost all under `ge_command` (called per GE command, 3 reads each); `__kernel_clock_gettime`
goes into the kernel on this device.

After the first fix (per-command counter read instead of steady_clock, clean, same stage): light
parts 60 fps as before; heavy parts 35-57 fps (mostly 40-50), `idle` 0, game 8-12 ms, GE lists
4-8 ms, present 6-8 ms. A new call graph still had `ge_command` self 14.5% and one kernel address
14.6%, entered from it (the counter read appears to trap too). Second fix (list run timed once,
see DECISIONS), same Stage 0 stretch, clean: 47-63 fps (mostly 48-62, lowest 46.8 at the heaviest
spots; light parts 60), game 5-9 ms, GE lists 2-5 ms, present 6-9 ms, idle ~0. Summary on the slow phone:
13-21 presents/s (1.01) -> 35-57 (counter read per command) -> 47-63 (one timing per list run).

CORRECTION (same day): `[perf] ... fps` counts presents, which happen at every vblank and repeat the last
picture when the game has nothing new, so 47-63 was not the game's speed. The game's own new frames: the `[gpu]
status` lines (flips per 120 presents) give about 12-18 new frames/s in the heavy part after the second fix
(28-44 flips per 120 presents at ~50 presents/s) against about 6-8 in 1.01 (52-55 per 120 at 13-17/s): about
twice as fast, still far from the game's 30 (or 60 in 2D) and what the player calls "very slow". Each repeat
present re-drew and re-submitted the same picture (the `present` column, 6-9 ms avg per present in the heavy
part, ~35% of wall time). 1.02 test builds print `new frames N/s` and the share of presents skipped in the
`[perf]` line, and skip repeat presents on Android (ALJIBAXC_REPEAT_PRESENT=1 keeps them for an A/B).

Measured (slow phone, EU, 60 fps mode, `clean` test, 1.02 test build with the repeat-present skip, 2026-12-20): menus and
light parts 60 new frames/s; Stage 0 heavy part 28-40 new frames/s (typical 35-39; 33-63% of presents skipped),
per vblank game 8-9 ms + GE lists 4-6 ms + present 1-4 ms + idle ~1 ms (the thread is full). Per new frame that
is ~23 ms (about 14 ms game code, 8 ms list work); 60 new frames/s needs <=16.7 ms, i.e. about 30% less. Player:
"much smoother, still not full speed". Not yet isolated: the skip alone (`repeat-old` A/B), 30 fps mode (`fps30`).
Other devices untested. New call
graph: `ge_command` gone from the profile; `ge_run_timed` 20.7% inclusive, `draw_primitive` 14.5%,
`process_timers` 10.9% (vblank hooks incl. present 8.7%), `GuestMemory::store32` 6.1% with
`__kernel_rt_sigreturn` 6.8% (a signal-based write path), `VulkanRenderer::submit` 6.5%, `memcpy` 4.7%,
`ioctl` 4.2%; kernel time reachable from the game thread ~19%. Other heavy-part costs seen: `VulkanRenderer::present` 5%,
`draw_primitive` 12% inclusive, `ioctl` 3%, kernel ~38% of the process's cycles in total
(callers not yet attributed).
Tools: `android_capture.ps1 -Test cores | profile | profile-cg` (needs the manifest's profileable flag, 1.02 builds).


## Android 1.02: what the remaining Stage 0 cost is (research, slow phone, 2026-12-20)

Evidence so far (clean runs, 60 fps mode, EU): menus 60 new frames/s; Stage 0 heavy part 28-40 new frames/s.
In the 60 fps mode one *game* frame is two ticks, two draws and a RAM snapshot (fps60.cpp), so 35 new frames/s is
17.5 game frames/s against the 30 the PSP runs: ~58% speed (slow motion), thread saturated (idle ~1 ms/vblank).
Per game frame ~47 ms of CPU against 33 ms available.

Cost centres, from the 1.01 / second-fix simpleperf profiles (share of the game thread; kernel callers unattributed):
`steady_clock` reads per GE command 62% (fixed), GE lists 20.7% (`draw_primitive` 14.5%, `VulkanRenderer::submit`
6.5%), vblank hooks/presents 10.9% (repeats now skipped), and the extra draw's RAM snapshot: `store32` 6.1% +
`__kernel_rt_sigreturn` 6.8% + part of `memcpy` 4.65% + part of the ~19% kernel time = roughly 15-25% (estimate;
the fault count was never measured).

Finding: `CowSnapshot::begin` (cow_snapshot.cpp) write-protects ALL of user RAM (24 MiB, ~6100 pages) for each extra
draw; every page the draw writes for the first time takes a SIGSEGV (signal frame, 4 KiB copy, mprotect that splits the
VMA, sigreturn). The same pages (display lists, stack, effect pools) are written every frame, so these faults repeat
~identically 30 times a second. Change (1.02, Android by default, ALJIBAXC_COW_LEARN=1/0 elsewhere/off): pages written
in the last 8 snapshots are copied up front and left writable; restore() copies back only those that really changed.
Unmeasured: faults per draw (the `[perf]` line now shows `snapshot pages: N faulted + M saved up front`, and
`snapshot X ms/frame`), and the gain. `cow-old` (ALJIBAXC_COW_LEARN=0) is the A/B partner of `clean`.

Open (not yet measured): clock of the game thread (~1.35 of 2.31 GHz at one snapshot; `heavy` test prints all core
clocks), `fps30` (does 30 fps mode reach full 30?), GE list translation and Vulkan submit (14%+6%) for the two
lists per game frame.


### Result of the snapshot change and the first heavy profile (slow phone, `clean` + `heavy`, 2026-12-20)

Snapshot learning works as intended: 3-4 pages fault per extra draw (was unmeasured, all ~95-130 touched pages
before), ~95 are saved up front, begin+restore cost 0.4-0.5 ms a frame. Heavy part: `game` 8.5-9 -> 6.2 ms/vblank,
new frames 36-39 -> 40-44/s (about +12%, one run each, no A/B run of the old snapshot). Core clocks in the heavy part:
the game thread's big core at 1.90 of 2.31 GHz (82%): the clock is not the problem. Thread `Thread-3` is 84% of all
samples; the rest is mali, audio, binder (small).

Flat profile of the heavy part (share of ALL samples, Thread-3 = 84%): `VulkanRenderer::submit` 5.5, `memcpy` 3.8,
`decode_run` 2.9+0.6 (+ `decode_vertices` 1.5), `drop_triangles_outside` 2.7, `draw_primitive` 2.0,
`triangle_indices` 1.0, `multiply` 0.5 (renderer front end ~20% of the thread); fps60 list analysis (`hook_h1` 2.5,
`list_draws` 2.2, `bone_mesh` 1.8, `list_2d` 0.7, `layout_of` 0.6, `hook_h2_extra` 0.8) ~9%; `GuestMemory::load32` 1.9
and `@plt` 1.7 as real calls (not inlined across units / through the PLT); the rest is a long tail of ~60 recompiled
guest units at 0.5-2.7% each. No single function above 6%.

GPU: in the 1.01 CSV (heavy part, gpu_ms from GPU timestamps) p50 18.7 ms, p95 23 ms per frame; menu frames ~4 ms
(960x544 picture scaled to the 2400x1080 swapchain, MAILBOX, 4 images). At 60 new frames/s the GPU would need
<=16.7 ms: it is co-limiting with the CPU (~18.6 ms CPU per new frame). The old `[stalls]` lines show `present`
(vkQueuePresent) blocking 1.7-3 ms a frame on average, max ~15.8 ms (a full refresh).
Test: `res1` (480x272 render) vs `clean` in the heavy part; unmeasured for the current build.


### `res1` result: the GPU is not the wall (slow phone, 2026-12-20)

480x272 instead of 960x544 (`res1`, otherwise `clean`): heavy part still 36-43 new frames/s (clean: 40-44);
`present` fell from ~3.5 to ~1.4 ms/vblank and `idle` rose ~1 -> 2 ms, so the GPU back-pressure went away
but the speed did not move: the game thread's CPU work is the limit.

Why gains look small: the game waits for the vblank, so a game frame whose work exceeds 33.3 ms takes 3 vblanks
(20 game fps = 40 flips/s, what the heavy part shows), 4 vblanks (15 fps = 30 flips/s) and so on. Per vblank
game 6.5 + lists 6.0 + snapshot 0.5 + present 1.4 + idle 2 = ~16.5 ms, i.e. ~43 ms of work per game frame
(3 vblanks): 23% over the 33 ms a game frame needs to run at 30 (60 flips/s). Every CPU saving counts only once
the total crosses 33 ms, which is why -2 ms/vblank bought +12% and not +50%.


### Where the Stage 0 heavy part's CPU goes (slow phone, flat profile by area, share of all samples; game thread = 84%)

renderer `core::gpu` 21.5%, fps60 host code (list analysis `hook_h1` 2.5, `list_draws` 2.2, `bone_mesh` 1.8, `ge_run_timed` 1.7,
`hook_h2_extra`, `list_2d`, `layout_of`, ...) 14.6%, recompiled guest code (the game itself) 12.8%, libc/alloc/PLT 10.4%
(`memcpy` 3.8, PLT stubs 1.7, `memcmp` 0.95, `free` 0.5, `memset` 0.5), kernel 6.9% (callers unattributed), psprecomp
runtime 3.6%. The game's own code is the minority: ~47% is host work around it, ~85% of that is spent per list
(two lists per game frame at 60). To reach 33 ms per game frame from ~43 ms the host side must lose about a quarter.

Done (uncommitted): `ge_run` reads list words through `FastMem` (a pointer) instead of the out-of-line, PLT-called
`GuestMemory::load32` (~3% of samples were `load32` + PLT; same values). Not measured.
Next, needs the call graph: who calls `memcpy`/`free`/`malloc` and what the kernel time is (test `heavy`, frame-pointer
unwinding; the earlier `-g` capture was DWARF and kept 45 samples). Candidates: one pass over the list instead of six
(`list_draws`, `list_reads`, `list_state`, `list_prims`, `list_2d`, `bone_mesh`), fewer vector allocations per draw in the
renderer front end, `-fvisibility=hidden`/LTO for the Android host library (PLT calls and non-inlined accessors).


### Call graph of the Stage 0 heavy part (slow phone, `heavy`, frame-pointer unwinding, 32.8k samples; shares of the game thread)

Clocks: all big cores 2.08-2.31 GHz (max), the game thread on core 4 at 2.31 GHz: not clock-limited. Speed after the
`ge_run` FastMem change was unchanged: 40-45 new frames/s (not isolated).

- `ge_run_timed` (both lists of a game frame) **42%** of the thread. Inside: `draw_primitive` 28% (the draw sink ->
  `VulkanRenderer::submit` 14%; `drop_triangles_outside` 3.6%; `decode_run` 3.5%; `decode_vertices` 2%), `bone_mesh` 3.4%
  (called per list from the walker), `YakumoVideo::ge_command` 1.5%, the walker's own 2.4%.
- fps60 host code: `hook_h1` **11%** (its `memcpy` 20%, `mprotect` 17.5%: the extra draw's snapshot **restore**, done in H1; correction 2026-12-21:
  the tick-animation redraw's second snapshot only runs with ALJIBAXC_FPS60_TICK_ANIM set, off by default), `hook_h2_extra` **8%** (`list_draws` 41% of it, allocations),
  `Kernel::on_callback_return` + `chain` (tick animation) ~3%.
- Presenting: `process_timers` -> `YakumoVideo::present` 5.6% (`write_back_frame` copies 11% of all `memcpy`),
  `vkQueuePresent` 2.3%.
- Allocation: `operator new` called mostly from `list_draws` (32%) and two `unordered_map` inserts (36%);
  `je_free` from `hook_h2_extra` 14%, `hook_h1` 11%, `hold_off_path_models` 6%. ~4% of the thread in total.
- `mprotect` 3% of the thread (snapshots), now with nearby pre-saved runs merged (gaps up to 8 pages are copied).
- Game's own recompiled code: ~15% of the thread; kernel 8% (mostly the snapshots' mprotect, `ioctl` to the GPU driver).

Ranked options for the ~10 ms a game frame still to save (estimates, none measured): (1) the fps60 analysis walks the
lists several times and allocates (hook_h1 + hook_h2_extra + bone_mesh = ~22% of the thread): one shared pass and
reused vectors; (2) the second snapshot in the tick-animation redraw: share it with the extra draw's or do it only when
needed; (3) renderer front end: `drop_triangles_outside`, `decode_run`, per-draw `submit` costs (~14% + 9%): batching
draws with the same state; (4) `write_back_frame` copy at every new frame (does the game read the framebuffer?).


### fps60 host work: what the call graph allows (2026-12-21)

The fps60 list walkers (`list_draws`, `list_2d`, `list_prims`, `list_state`, `list_reads`) are only ~4.7% of samples;
the rest of the 22% is `hook_h1`/`hook_h2_extra` self time, snapshots (`mprotect`, `memcpy`), allocation (~4% of the
thread in total; the allocator's decay to the kernel only 0.3%) and the guest draw block being run again for the
tick animation. No single large item: done so far (not built): the 256 KiB `keep` and the `ref_bytes` buffers are reused
instead of allocated each frame, `list_draws` reserves the size of the last list, nearby snapshot page runs are merged.
Expected together: ~1-2 ms per game frame. The larger known lever is the renderer's existing GPU vertex decode
(`ALJIBAXC_GPU_RAW=1` + `ALJIBAXC_GPU_DECODE=1`, test `gpu-raw`): it skips `decode_run`, `decode_vertices` and
`drop_triangles_outside` for transformed triangles, ~9% of the thread in the profile (~4 ms per game frame). Risk: the
code says it hung a Steam Deck's GPU once and is untested for this game and for Mali; so env opt-in only until checked.


### Slow phone result: buffer reuse + GPU vertex decode (2026-12-21, measured)

Same Stage 0 stretch, `clean` (buffer reuse, list capacity hint, merged snapshot runs) and `gpu-raw`
(`ALJIBAXC_GPU_RAW=1` + `ALJIBAXC_GPU_DECODE=1`). Heavy part new frames/s: `clean` 33-49 (mostly 36-41, rising to 49 at
the end), `gpu-raw` 37-47 (mostly 38-44). Per presented vblank in the heavy part: game 6.4-7.3 ms, GE lists 5-7 ms (`gpu-raw`
4.5-5.9), present 2-5 ms, idle 0-2 ms, snapshot 0.5 ms. Light parts stay at 60.0. Conclusions:
- The hygiene changes are not visible above the noise (the run-to-run spread is ~5 new frames/s): still ~40/s.
- `gpu-raw`: GE-list time may be ~0.5 ms lower, but new frames/s is the same within the spread. The log does not say whether
  the GPU decode path was actually taken (`gpu_decode_available` needs maxStorageBufferRange >= the 108 MiB vertex buffer);
  the picture was not reported. Not worth the Steam Deck hang risk for no measured gain: stays opt-in, test only.
- So no single small item remains. The thread is ~100% busy in the heavy part (idle ~1 ms) and the work is spread: game code
  ~15%, GE list processing ~42%, fps60 host work ~22%, present ~6%, kernel ~8%.
- The next real lever is architectural: the slow phone has 8 cores and the game thread uses one. The renderer front end
  (`draw_primitive` -> `VulkanRenderer::submit`, ~28% of the thread) would have to move to a worker thread.

### Slow phone result: AOT production switch (2026-12-21, measured)
Build with `build_android.ps1 -Region EU -AotProduction` (PSPRECOMP_AOT_ASSUME_NO_WRITE_WATCH + PSPRECOMP_AOT_PRODUCTION_FASTPATHS),
`-Test clean`, 60 fps, gpu_res 2. Stage 0 heavy part, new frames/s over eleven ~2 s windows: 37.3, 33.7, 38.5, 37.3, 40.0,
43.1, 42.3, 43.2, 41.5, 39.4, 46.2 (mean 40.2). Baseline (same test, same stretch, switch off): 33-49, mostly 36-45. No
measurable change. Light parts stay 59.9-60. "Game" time per present 5-6.7 ms, "GE lists" 5-7 ms in the heavy part, as before.
The log does not say the switch was on (only the build command does). The switch stays opt-in (off by default); it is not
a fix. Conclusion: the game's own AOT code is not where the time is; remaining candidates are the host work (GE lists,
present, fps60) and parallelism.

### Slow phone result: GE-worker counters (2026-12-21, measured, `-Test clean`, Stage 0)
New `[perf]` segment "per s: draws, lists, transfers, picture copies". Twelve heavy-part windows (30-51 new frames/s):
- Block transfers: 0.0 per second in every window (all 21 windows of the run). Nothing forces a GPU readback into RAM.
- Picture copies (write_back_frame, one per new frame): 16-186 ms per second, mean 94 ms/s (~9% of wall time), ~2.4 ms each,
  against 0.6-1.7 ms each in the light parts. It includes the wait for the previous frame's fence, so it is a GPU-latency
  wait the game thread already has once per new frame.
- List runs: ~120/s (about 3 per new frame); GE draws (sink calls): 70k-146k/s, ~2900 per new frame (1700-4600), against
  ~9 per frame in menus and light parts. GE list time 5-6 ms per present (~300-360 ms/s) over 120k draws = ~2.5-3 us per draw.
- Old perf-base log (same Stage 0 area, other build): GE draws per frame 2000-2450, merged by the renderer into 46-519 Vulkan
  draws (2439 -> 51 at best), vertex space 0.7 MiB/frame = ~17k vertices at 40 B, ~7 vertices per GE draw (estimate).
Reading: the heavy part is thousands of tiny draws (mostly quads); the per-draw fixed cost, not vertex work, is what is spent.

### Slow phone result: perf-base on the counters build (2026-12-21, measured; overlay log on, so slower than `clean`)
Per-frame CSV: 4363 frames, 73 s, 59.6 presents/s, cores busy 1.03 (one thread does the work). The overlay's per-draw split ticks
roughly double GE list time (11-12 ms per present against 5-6 in `clean`) and the heavy part ran at 24-30 new frames/s against
~40: absolute times below are inflated, only proportions are usable.
- [stalls] in the heavy windows, ms per frame: fence 0.04-0.08, acquire 0.04, submit 0.07, present 0.33-0.5, copy 0.10, store
  0.07-0.08. The GPU-side waits and the picture copy's own copy/store are negligible here. My "picture copies" counter reads
  0.45 ms each in this run against 2.4 ms in `clean` (40 new frames/s): the wait grows as the game gets faster, i.e. the previous
  frame's GPU work starts to be waited for. Not proven; see the GPU question below.
- [render-split], ms per present, heavy part: decode 1.9 + draw 4.85 (host 3.45, texture 1.22, record 0.16), present 0.5,
  writeback 0.07. Inside the draw path: host (submit's CPU work apart from texture lookup and Vulkan recording) ~51%, decode
  ~28%, texture lookup ~18%, recording ~2%. Recording Vulkan commands is not the cost; the renderer's host-side bookkeeping is.
- GPU time (CSV gpu_ms) is ~18 ms in EVERY 3D frame whatever the draw count (21-200 draws: 18.0, over 1000: 18.9; menus 4.3).
  A constant independent of load, and above the 16.7 ms interval at steady 60 presents/s, so it is latency including waits, not
  busy time. It cannot show whether the GPU would limit 60 new frames/s once the CPU is faster. Open question; `perf-res1`
  (gpu_ms at 480x272) would show whether it is resolution-bound work.

## Android, 2020 high-end chip handheld (Snapdragon 865, Adreno 650), 1.01 against 1.03 (2026-12-23, measured)

EU, 960x544, 60 fps mode, release APKs, same performance and fan settings, one played run each (not a replay). `[perf]` and `[gpu] status`
lines, ~2 s windows. Work = game + GE lists + present, ms per vblank (16.7 available), median (highest window).

| Stretch | 1.01 work | 1.03 work | 1.01 fewest flips of 120 | 1.03 fewest flips of 120 |
|---|---|---|---|---|
| Stage 0, from frame 1200 (prologue on) | 13.8 (15.3) | 8.9 (11.4) | 61 | 119 |
| Stage 1 area 1 | 14.0 (14.4) | 10.1 (10.9) | 93 | 119 |
| Stage 1 area 3 | 14.2 (14.4) | 10.1 (10.9) | 104 | 119 |

About 28-35% less work, idle never under 5.0 ms in 1.03. Averages: single late pictures would not show. The performance hint is
"not available" on this device. Not measured: later stages, bosses, higher GRAPHICS settings, heat over a long session.

## Android, slow phone, 1.03 code (test-signed build, 2026-12-23, measured)

EU, 480x272, 60 fps mode, one played Stage 0 run, no traces. 21 heavy ~2 s windows (>= 60k draws/s): 31.5-58.0 new frames/s, median 44.0;
GE lists 2.68 us/draw median; work ~14 ms per vblank, idle 1-2.5 ms. The 2026-12-21 build's last log (another route, 6 windows): median 39.5.
Not comparable enough to call a gain: earlier runs of that code gave 41-43. About 38.7 ms of work per game frame (14.2 ms x 60 / 22 game frames/s)
against 33.3. The phone stayed cool (battery 27.6 C after the run).

## Symphony of the Night: the wait for each frame (2026-12-23, Linux PC and a fast Android handheld, measured)

Its main loop waited for each vblank with `sceKernelDelayThread(1)` over and over, and a second thread napped 100 us for ever. The host took
both literally: ~16,000 waits a vblank (the main game in Stage 0: ~6), and on the real-time clock waits under 250 us are spun, not slept.
Fix: `Kernel::nap` (kernel.cpp), on for Symphony only; `ALJIBAXC_NAPS=0` is the old behaviour. Cause: RESEARCH, same title.

| Real time, EU, Vulkan on llvmpipe, 960x544, title to name entry | NAPS=0 | fix |
|---|---|---|
| Waits per vblank | ~16,000 | 4.9 |
| Main thread, share of a core over 20 s | 33 % | 9 % |
| `[perf]` game, ms per frame | 2.9 | 0.3 |

One run each, two runs side by side on a busy PC: the size of the difference is far above the noise, the exact figures are not. ~12 ms of
each frame here is the software GPU, which the thread sleeps through; before the fix it was busy for nearly all the rest. Not run on Windows.

| Android handheld (Adreno 830), EU, prologue, Richter standing by the stairs, 2 x 60 s each | 1.03 | fix |
|---|---|---|
| CPU of the whole app, cores | 0.99 / 0.99 | 0.12 / 0.12 |
| Main thread, share of a core | 98.6 / 98.5 % | 11.2 / 11.2 % |
| `[perf]` game, ms per frame | 3.5 | 0.6-0.7 |
| `[perf]` fps; GE lists; present, ms | 59.9; 0.37; 0.5 | 59.9; 0.39; 0.5 |
| GPU busy | 9 % | 10 % |

Same settings.ini, same scene, ~23,000 draws a second in both. The fixed build also held other uncommitted work of that day. Charging over
USB, so no power figure; not measured: heat over a long session, a slow phone.

Still open, the GPU side: Symphony always draws at the window's size (a decision, yakumo_video.cpp `apply_settings`), so on a 2340x1080 screen
stretched each target is 2400x1360 (6.3x the main game's default 960x544), with 3 passes and 5 full-surface copies a frame (counted, `[perf]`).
Passes and copies always cover the whole target, though play is drawn in a 256x240 corner. It does not limit the fast handheld above (GPU 10 % busy); a slow phone is unmeasured: a mid-range phone
had ~9 ms idle a frame (2026-12-07), so measure on a device before touching it.
