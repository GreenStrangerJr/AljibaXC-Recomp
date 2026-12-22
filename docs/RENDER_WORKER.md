# Render worker: design (draft, 2026-12-21, nothing built)

Goal: take the renderer's per-draw CPU work (`VulkanRenderer::submit`, ~13% of the slow phone's game thread in the heavy part of
Stage 0, ~27% with decode and culling) off the game thread, so the game thread has less than 33.3 ms of work per game frame
at 60 fps. Evidence and numbers: PERFORMANCE.md (slow phone sections of 2026-12-21), RESEARCH.md (option 6 and its updates).
Unverified until built: every gain below is an estimate.

## What the measurements allow
- Heavy part: ~2900 GE draws per new frame of ~7 vertices each (a draw costs ~2.5-3 us all-in), 0 block transfers, one
  forced wait per new frame (picture copy, ~0.1-0.5 ms of copy/store, GPU fence waits 0.04-0.08 ms in the perf-base run).
  A worker therefore almost never has to be drained mid-frame.
- Inside the draw path (perf-base, proportions only; the probe doubles absolute times): decode ~28%, renderer host work
  ~51%, texture lookup ~18%, Vulkan recording ~2%. Host work is bookkeeping (state compare, pipeline key, vertex conversion,
  merge into groups), not GPU commands.
- One thread does the work (1.03 cores busy). Other cores are idle, so a worker costs no extra core.
- A worker alone is not enough: moving ~13% takes ~43 ms to ~37 ms. With decode and culling (stage B, ~22%) ~33 ms, which
  leaves no margin; it is meant to be combined with batching and build-level work.

## Why a "front half / back half" split and not "run submit later"
`submit(call, memory)` reads guest RAM in three places: `find_framebuffer_texture(memory, ...)` (vulkan_renderer.cpp:7058),
`texture_descriptor(memory, ...)` (7339; hashes the texture and CLUT bytes, may start a background decode), and
`snapshot_guest_words(memory, ...)` (7425; once per target per frame). Everything else in it works on the DrawCall and on
renderer state. fps60 draws the extra frame on a RAM snapshot that is rolled back right after the list, and DXC's own sync
points are unknown (the GE sync calls are no-ops today), so reading RAM later is unsafe. Every RAM read therefore stays on
the game thread, at walk time, as now. The worker never touches guest memory.

## Split
Game thread (front half, called from `YakumoVideo`'s draw sink, in list order):
1. `begin_frame()` if no frame is recording (may wait for the slot's fence, as today).
2. Classify the draw. SLOW PATH (drain the worker, run today's `submit` inline, unchanged) when: it samples a render target
   (`find_framebuffer_texture` finds one), `clear_mode`, the GPU raw-vertex path (`raw`), any trace/pick env is on
   (`ALJIBAXC_TRACE_*`, F12 picks, `trace_tex_draw`), `interpolating`/`cycle_active` (frame replay), or a target must be
   created. The slow path keeps exactness for the rare cases; the fast path is the plain textured or untextured draw.
3. Resolve the texture to a descriptor handle (`texture_descriptor`), the per-target guest-words snapshot, and the target
   identity. Texture images, the DecodePool jobs and the upload command buffer stay game-thread owned as today.
4. Copy the draw into a record: the DrawCall's scalars, plus its decoded vertices and indices copied into a bump arena
   (stage A), then publish.

Worker (back half; owns the frame's command buffer and all recording state):
`impl.scratch`/direct indices, vertex conversion to `GpuVertex` into the mapped vertex buffer, sprite expansion,
`clamp_through_quad`, `write_uniform` for lighting/environment blocks, `pipeline_for`, `begin_pass`/`end_pass`, `record_state`,
the merge group (`impl.group`, `same_state`), index buffer writes, `vkCmd*`, `vertex_offset`/`index_offset`, draw counters.

Present/flip/readback stay on the game thread after a drain; `vkQueueSubmit`/`vkQueuePresent` are never called by the worker,
so queue external synchronisation needs no new rule.

## Drain points (game thread waits until the worker's queue is empty)
`present`, `present_due`, `present_until`, `present_ui`, `upload_frame`, `write_back_frame`, `write_back_drawn_targets`,
`read_back_framebuffer`/`read_back_target`, `capture_*`/`read_frame`, `begin_display_list` is NOT one (front-half state),
`guest_memory_changed` (front half), every `set_*` (settings, window, texture pack, present mode), `handle_event` resize,
`shutdown`, and before a texture or target is destroyed/evicted (existing `evict` path). Mid-frame drains are expected
only at those points; counters (below) say how often.

## Queue and memory
Single producer, single consumer ring of records (4096 entries), vertex/index payload in a bump arena (8 MiB, reset at each
drain). The producer publishes the write index every 64 records, at the end of each list run and at every drain; the worker
spins briefly then sleeps on a condition variable (a wake costs ~50 us on Android, so never per draw). A full queue
blocks the game thread (back-pressure) and is counted. The worker thread runs on a big core by scheduler choice (no
affinity); add it to the ADPF session if hints are ever enabled.

## Staging and gates (each stage separately revertible, setting/env OFF by default)
- Stage 0 (done): counters in the `[perf]` line and perf-base split.
- Stage 1: queue plus worker running the whole back half; `ALJIBAXC_RENDER_THREAD=1` (Android, tests only). Gate: Windows
  replays produce identical frame hashes with the worker on and off (same Vulkan commands in the same order); Vulkan
  validation clean; slow phone `clean` heavy part improves by more than the ~3 new frames/s noise.
- Stage 2: also copy raw vertex bytes (plus bone matrices and the layout) at walk time and run `decode_vertices`,
  `drop_triangles_outside` and the bone blend on the worker. `bone_hook_` (fps60 pose smoothing) still runs on the game
  thread because it reads fps60 state. Needs `g_morph_weights` and `decode_indices_` made per record.
- Stage 3 (separate): state-delta records instead of copying ~1 KB of DrawCall per draw (120k draws/s * 984 B ~ 118 MB/s).
- Not planned: a worker for present/flip, or asynchronous GE execution (see RESEARCH.md option 6).

## Counters to add first (diagnostic only)
Per second: records handed over, records slow-pathed and why (target source, clear, raw, trace, replay), drains by reason with
the time the game thread waited, queue high-water mark, full-queue waits, worker busy ms. They decide whether the fast path
covers >99% of draws and whether drains are cheap, before any threading code exists.

## Code read (2026-12-21, second pass) and what it changes
Read: `submit` 6564-7617 in full, `find_framebuffer_texture`, `snapshot_guest_words`, `begin_pass`/`end_pass`,
`pipeline_for`, `flush_group`, `record_state`, `write_uniform`, `texture_for`/`texture_descriptor`, `begin_frame`, perf
split/counters. Not read: `framebuffer_descriptor` body (5067+, only reached on the slow path), `target_for`,
`record_draw_for_replay` body (inactive, see 1), `ui_copy` rest, `apply_texture_pack`.

1. **Frame replay is off in our 60 fps mode.** `fps60_mode` is always 1 (settings.cpp:24), so `interpolation_wanted()`
   never turns on and `skinned`, `record_draw_for_replay`, `poll_presents` in `submit` are dead code for us. Keep them on
   the slow path (`impl.interpolating || impl.cycle_active` -> drain and run the old `submit`). Big simplification.
2. **The back half touches no guest RAM.** Vertex conversion (`to_gpu`), `fitted` (`impl.shows`, `interface_fit`: reads
   display addresses and window shape, both changed only through drain points), merge/`same_state`, `write_uniform`,
   `record_state`, `flush_group`, `pipeline_for` (maps + pipeline cache + prewarm mutex, already thread-aware), `begin_pass`
   and its `vkCmd*` all use only renderer state and the DrawCall. Per-draw lighting/environment/object/raw uniform writes
   go into the mapped vertex buffer through `vertex_offset`, so they stay with the worker and keep their order.
3. **Per-draw RAM reads are fewer than feared**: `find_framebuffer_texture` (hashes nothing; compares a cached
   `words_bad` prefix table, rebuilt once per `memory_epoch`), `texture_for` (a `last_texture` memo makes repeat textures a
   pointer compare; the hash of the texture bytes runs only on a miss), `snapshot_guest_words` (once per target per frame).
   So the front half is cheap in the common case; its cost is the record copy, not RAM reads.
4. **Shared `Target` state is the real hazard.** `find_framebuffer_texture` (front) walks `targets` and reads
   `initialized`, `guest_words`, `words_*`, `stride`, `format`, `draw_serial`; the draw (back) writes `stride`, `format`,
   `draw_serial`, `last_drawn_frame`, `dirty`, `frame_drawn`, and `begin_pass` creates targets and sets `initialized`.
   Fix: a small front-half "shadow" table per target address {stride, format, guest_words, words_bad, words_epoch,
   draw_serial, last_drawn_frame}; the front half does `snapshot_guest_words` and bumps `draw_serial` when it enqueues a
   draw; the worker keeps `dirty`/`frame_drawn`/`initialized`/Vulkan objects. A hit in the shadow table (draw samples a
   render target) takes the slow path, so `framebuffer_descriptor`/`copy_now` never run on the worker concurrently.
5. **Texture cache stays front-half**, as `textures`, `list_texture_keys`, `last_texture`, `pending_textures`,
   `DecodePool` are game-thread state today. It creates Vulkan images and descriptors only (no command-buffer recording;
   uploads are recorded in `finish_pending_textures` at submit, after a drain). Eviction (`texture_for` 4362-4379) uses
   `slots[slot].retired_textures` when `async_uploads()` is on, which is destroyed only after that slot's fence, so a
   queued draw naming an evicted descriptor is safe; if `async_uploads()` is off, eviction does `vkQueueWaitIdle` and
   `destroy_texture`, which is NOT safe with queued draws: drain before it (or require `async_uploads()` for the worker).
6. **`begin_frame()`** (fence wait, command buffer reset/begin, `forget_bindings`, `recording = true`) runs on the game
   thread with the worker idle (a present always drained first), then publishes the command buffer; the worker is the only
   writer of `command_buffer` state until the next drain.
7. **Perf counters are plain integers** (`count_draw`, `count_recorded_draws`, `add_split`); calling them from both
   threads is a formal data race (harmless to the game, wrong to sanitizers). Give the worker its own counters merged at
   each drain, or make them relaxed atomics.
8. **Memory hazards in the mapped buffers**: `vertex_mapped`/`index_mapped` are written only by the worker; the game thread
   must not call `write_uniform` (present/UI paths that do are drain points). `report_frame_space_full` (buffer full) must
   run on the worker and flag the frame so the game thread sees it at the next drain.

Revised order of work: (a) counters for fast/slow classification; (b) shadow target table and front/back split of `submit`
with the worker thread still running the back half inline (same thread, queue in between): this proves the split is
behaviour-identical on Windows replay hashes before any thread exists; (c) move the back half to a thread.

## Risks
- A missed shared field is a data race that shows only on some device: stage 1 needs a ThreadSanitizer run of the Linux
  host (Vulkan on the CPU or the software path) and the frame-hash comparison on Windows before any Android build.
- Texture/target destruction while a queued record still names it (drain before every destroy).
- Wake-up latency and priority on Android (scheduler may put the worker on a LITTLE core; measure with simpleperf).
- The 60 fps mode's extra draw runs the same sink; it is covered by design (all RAM reads happen before rollback) but needs
  its own replay check.
- Windows and Linux keep the synchronous path by default; the worker is Android-first until its replays pass.

## Status: step (b) part 1 done in code, 2026-12-21 (compiled with the NDK clang only; NOT built, run or replayed)
`VulkanRenderer::submit` is now `resolve_draw` (game thread: render-target lookup, texture lookup, the target's layout
and guest-word snapshot, `last_drawn_frame`) followed by `submit_back` (everything else), both still called one after the
other on the game thread (vulkan_renderer.cpp, search `DrawResolved`). `submit_back` reads guest memory only through
`resolved.memory` on the slow path (a render target was sampled but unusable) and in the ALJIBAXC_TRACE_FB_TEXTURES trace.
Behaviour differences by construction, all for draws that the old code dropped midway (no triangles, buffer full, no
pipeline): the texture is looked up, and the target's snapshot and `last_drawn_frame` are taken, anyway. Output pixels
are expected identical; check by replay frame hashes before relying on it.

Still to do before a queue and thread exist (part 2):
- `draw_serial` is bumped in `submit_back` (it must follow `framebuffer_descriptor`, which compares it, so it cannot simply
  move earlier); with a queue the front half must bump it at enqueue, after any slow-path draw has run.
- `targets` map: the front half now inserts (via `target_for`) while the worker will look up: add a mutex, or hand the
  worker the `Target*` in the record.
- `Target::initialized` is set by the worker (`begin_pass`) and read by `find_framebuffer_texture` (front).
- An owned `DrawRecord` (copy of `DrawCall`) and the slow-path drain; then the perf counters; then the thread.

## Status: part 2 coded, 2026-12-21 (NDK clang -fsyntax-only clean; NOT built, run, replayed or sanitized)
Off by default; on with `ALJIBAXC_RENDER_THREAD=1` (Android: the capture script's `worker` test writes it to aljibaxc_env.txt).
What exists (vulkan_renderer.cpp, search `RenderWorker`):
- A ring of 2048 owned draw records (`DrawCall` copy + `DrawResolved`), handed over in batches of 32 (and at every drain);
  one worker thread runs `submit_back` on them in order; it spins ~8000 `yield`s (ALJIBAXC_RENDER_SPIN) before it sleeps.
- A draw is deferred when it samples no render target, has no raw vertices, no frame replay (`interpolating`/`cycle_active`),
  no texture pack, `async_uploads()` is on and no trace or check env var is set (list in `render_thread_allowed`).
  Anything else drains the worker and records inline, as before (counted as `inline` in the [perf] line).
- `drain_worker()` is the first line of every public entry point that touches the renderer's state or the GPU (present,
  write-back, read-back, capture, UI, every set_*, shutdown ...); `shutdown()` also joins the thread.
- Ownership: the game thread keeps the texture cache, the targets map (`target_for`), `Target::{stride, format, guest_words,
  words_*, last_drawn_frame, draw_serial, front_used}` and `target_draw_counter`; the worker keeps the command buffer, the
  mapped vertex/index buffers, the group/merge state, pipelines, `Target::{dirty, frame_drawn, initialized}`. The worker
  gets its `Target*` in the record (`begin_pass(..., known)`), so it never reads the map the game thread inserts into.
  `find_framebuffer_texture` checks `front_used` instead of `initialized` (same meaning once drained).
- `[perf]` line, per second: `worker per s: N queued, A+B inline, D drains (X ms), F full, behind max H`.

Known soft spots, to check or fix after a first run:
- Not run under a sanitizer; the perf counters (`perf::count_*`, `add_split`) and `report_frame_space_full` are plain
  integers touched from both threads (diagnostic only). `settings::current()` is read by the worker while the menu could
  change it (only a menu change in the middle of a frame).
- The fast path copies ~1 KB per draw into the ring (stage 3 would send state deltas).
- Slow-path draws (a render target sampled) drain the whole ring first: the `inline` and `drains` counters say how often.
- `Split::Draw`/`Texture` timers on the game thread now measure only the front half.
- The worker thread has no priority or affinity setting yet (the scheduler picks the core).
Test plan: (1) Windows replay with and without the env var, screenshots compared with the baseline (identical expected);
(2) slow phone `-Test clean` against `-Test worker`: new frames/s in the heavy part and the worker line.

## First slow phone result, 2026-12-21 (EU build, same Stage 0 route, `clean` against `worker`, one run each)
- It runs: no hang, no crash, no `[slow-frame]` lines. The picture was not compared (the Windows replay check was not reported).
- **Speed: no measurable gain.** Heavy part, new frames/s: `clean` 33.9 / 40.0 / 38.6 / 39.1 / 43.0 / 41.5; `worker` 33.8 / 35.1 / 38.6 / 39.9 / 40.9 / 39.9
  (the routes are not identical, so compare the ranges only). Game thread per 60 Hz frame: `GE lists` 5.3-6.9 ms in both, `game` 5.9-6.9 in both,
  `idle` 0.3-1.4 ms in both. The game thread is still the limit and it did not get shorter.
- The worker kept up: `full` 0, game-thread waits (drains) 4-13 ms/s except 131 ms/s in the one second with 26,000 render-target draws,
  highest backlog 1751 of 2048 records. About 2,900 draws per picture went through the ring; 0 inline in most seconds; 22% inline (render
  target sampled) in the heaviest second.
- **Reading (unmeasured):** the estimate "13% of the game thread" was wrong or is eaten up by the hand-over. The cost of the ring is the main suspect:
  every draw copies a `DrawCall` (two vectors, four 4x4 matrices, ~15 state structs, probably ~1 KB) plus a `DrawResolved` into a 2048-slot ring
  (~2.4 MB, larger than the slow phone's L2), so each write misses the cache; 115,000 draws/s x ~1-1.5 us = 11-17% of a second, which would cancel the
  13% saved. Other suspects: the cores the two threads land on (4 x A73 + 4 x A53), and a lower clock when two cores run.
- Next (to separate these before changing anything): with `worker` prepared and the game in the heavy part, `-Test cores` (CPU % and core of every thread,
  clocks) and `-Test profile` (simpleperf by thread and function: memcpy/copy-assignment share on the game thread, what the worker thread costs).
  Possible changes after that: a ring that fits the cache (256 slots), sending only the state that changed (stage 3), pinning the worker to a big core.

## Correctness result and what came next, 2026-12-21
Windows replay of stage0.rec (144 screenshots): split build and worker build are byte-identical to the 1.01 baseline (0 of 144 differ in each).
The worker is correct but gave no slow phone speed-up; the analysis of why and the plan that replaces "more threads" are in docs/RENDER_PLAN.md.
