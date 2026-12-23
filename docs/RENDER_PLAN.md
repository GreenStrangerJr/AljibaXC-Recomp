# Renderer front end: where the slow phone's time goes and what to change (research, 2026-12-21)

Question: Stage 0's heavy part runs at 34-45 new frames/s on the slow phone (8 cores, Mali GPU); the target is 60.
The game thread is ~100% busy on one big core (idle ~1 ms per 16.7 ms), so the host work around the game must lose
about a quarter. Is a lighter renderer the answer, and what exactly should be lighter? Everything below is from data
already captured or from reading code; **estimates are marked, nothing here is a new measurement.**

## 1. What the data says

Game-thread shares (call-graph profile `heavy`, 32.8k samples; sample share / 0.80 = share of the game thread):

| Item | Share of game thread |
|---|---|
| `ge_run_timed` (both lists of a game frame) | 42% |
| of which `GeState::draw_primitive` (incl. its sink) | 28% |
| - sink -> `VulkanRenderer::submit` (self time alone is 6%) | 12% (sink wrapper 14%) |
| - `drop_triangles_outside` | 3.7% |
| - `decode_run` + `decode_vertices` | 5.7% |
| - `draw_primitive` self (state copy, index loop) | 2.4% |
| fps60 `hook_h1` / `hook_h2_extra` | 12% / 8% |
| guest code (the game itself) | ~15% |
| present (+ picture copy) | 5.6% |
| `@plt` stubs + `memcpy` (all callers) | 3.2% + 5.9% |
| `mprotect` (snapshots) | 3.1% |

Counters: ~2,900 GE draws per new frame (115k/s), ~7 vertices each, 0 block transfers/s, ~120 list runs/s.
The renderer merges those into only 46-519 Vulkan draws per frame (best case 2439 -> 51). Recording Vulkan commands is ~2%
of the draw path; the cost is the CPU bookkeeping around it (perf-base split: host work 51%, decode 28%, texture lookup 18%).
`res1` (a quarter of the pixels) did not change speed: the GPU is not what limits the heavy part at 40/s.
Per GE draw the game thread spends ~2.5-3 us, ~85% of it per draw rather than per vertex.

Things that were tried and measured to do nothing on the slow phone: hygiene (buffer reuse), GPU vertex decode (`gpu-raw`),
the AOT production switch, `res1`, and now the **render worker** (section 2).

## 2. What the worker taught us

Windows replay (stage0.rec, 1800 frames, 144 screenshots): the unsplit baseline, the split build and the worker build are
**byte-identical** (144 of 144 files each). So the split/worker mechanics are correct. On the slow phone the heavy part stayed at
34-41 new/s and the game thread's `GE lists` / `game` time per frame did not move, although the worker kept up (no full
ring, 4-13 ms/s of waiting). On the PC the same build showed GE-list time 15-20% lower (2.5/2.0/1.9 ms -> 2.0/1.7/1.7, one run each).
Reading: handing a ~1 KB `DrawCall` copy per draw to another core costs about what the offloaded half saves on the slow phone's small caches
and memory system, and the PC overstates any gain that moves data between cores. **A PC replay is a correctness gate and a rough
proxy, not a predictor of slow phone speed.**

## 3. Code findings: what one PRIM costs (read, not measured)

1. `GeState::draw_primitive` copies the **whole state into the DrawCall on every PRIM** (~30 fields: texture, blend, depth, lighting with
   4 lights, fog, four 4x4 matrices...), about 1 KB, although state changes on only ~2-25% of PRIMs (merge ratio above).
2. `decode_vertices` runs twice per PRIM (a probe call for the stride, then the real one), into 48-byte `Vertex`es; `submit` then
   converts every vertex again into a 48-byte `GpuVertex` in the mapped buffer.
3. `drop_triangles_outside` is a separate pass over the decoded vertices (depth clip off, 3.7%).
4. `submit_back` recomputes everything that depends only on state, per PRIM: `PipelineKey` (dozens of branches), `pipeline_for` (hash lookup,
   a mutex when prewarm is alive), viewport/scissor with `lround`, `multiply(view, world)` and the 4x4 transform for the push constants,
   the lit/fog uniform comparisons, the texture descriptor (memoized), `DrawState` assembly and `same_state` (memcmp of viewport, scissor, 128-byte push constants).
5. Then it joins the open group. The merge test itself is cheap; the state that feeds it is what costs.
6. The sink wrapper adds `trace_tex_draw`, picks checks, `write_watch_texture`, `note_drew_3d` per draw (2.6% of the thread).

All of it is *per draw*; almost none of it needs to be.

## 4. Options

| Option | Est. saving (of game thread) | Risk | Verdict |
|---|---|---|---|
| A. Rewrite the Vulkan backend lighter | ~0 (recording is 2%) | very high: ~10k lines of fixes (Mali, Adreno, stencil, haze, fb textures) | **No** |
| B. Lean draw path: state-versioned caching + one decode pass | 12-18% | medium, gated by byte-identical replay + a check mode | **Yes, first** |
| C. fps60 host work: the second snapshot in `hook_h1`, passes and allocations | 3-5% | low-medium | Yes, second |
| D. Build flags: `-fno-plt`/hidden visibility (PLT 3.2%), ThinLTO, then PGO | 3-5% flags, 5-12% PGO (est.) | low (no behaviour change) | Yes, last (PGO needs the final code) |
| E. Render worker | 0 measured | done, correct | Keep off (env opt-in). Revisit only after B makes records tiny |
| F. Whole-GE async worker | would remove the 42% | very high: guest RAM is rewritten under it | No |
| G. 30 fps fallback | - | rejected by the maintainer | No |

B+C+D together: ~22-40% by my estimate against the 23% needed. None alone reaches it. This is why a single "optimization" kept failing.

## 5. Option B in detail (the "lighter renderer")

It is a redesign of the **interface** between `GeState` and `submit`, not of the Vulkan backend.

1. **State serial.** `GeState::handle_command` marks state dirty by default for every command except a whitelist that never changes draw
   state (PRIM, NOP, address advances, END/JUMP/CALL...). A whitelist fails safe: an unlisted command only costs speed, never correctness.
   `draw_primitive` copies the state into the DrawCall (and bumps `call.state_serial`) only when dirty.
2. **Renderer state cache.** `submit_back` splits into `prepare_state(call)` (pipeline key, pipeline, viewport, scissor, push constants,
   uniform blocks, texture descriptor, `DrawState`) run when `state_serial` changed, and a per-PRIM part (decode, append, join). Same-serial PRIMs skip
   items 4 and 5 above entirely and append to the open group with no comparison.
3. **One decode pass.** Drop the probe decode and decode straight into the final vertex layout; fuse the triangle-outside test into it.
   (Touches `decode_vertices`, shared with the raw/GPU path and the traces: do this last.)
4. **Trim the sink wrapper**: the trace/pick work behind one `bool` checked once per list.

Slices, each separate and revertible (a slice that fails its gate is dropped):
- B1: items 1 and 6 (GeState only; the renderer sees the same DrawCall). Gate: replay byte-identical; GE-list time on PC replay lower.
- B2: item 2. Gate: byte-identical; **a check mode** (`ALJIBAXC_CHECK_STATE_CACHE=1`: build the state both ways every PRIM and compare, like the existing `CHECK_DIRECT_VERTICES`)
  reports 0 mismatches over the replay.
- B3: item 3.
- Slow phone: **one** capture after B1+B2, then after B3. Pass = heavy part clearly above the 34-45 range; otherwise stop and read a profile first.

## 6. How we stop wasting slow phone runs

- PC gate per slice: replay `stage0.rec` byte-identical (the folder `base`) and, for speed, the same replay **without** screenshots
  (they dominate the replay's time), `GE lists` ms from the `[perf]` lines, three runs, best of.
- Slow phone only when a slice passed on the PC, with the success number written down beforehand (heavy-part new frames/s).
- No test without a hypothesis that a number can refute.

## 7. Unknowns

- Whether B reaches the size estimated: 12-18% is from the profile shares, not a measurement; the ring-copy surprise shows the slow phone can differ from the arithmetic.
- Whether the GPU limits at 60 new/s once the CPU is faster (the picture copy's fence wait grew from 0.45 to 2.4 ms as the game sped up, and `gpu_ms` is
  latency-contaminated). Only a faster CPU path will show it.
- One phone (Mali GPU) only; other devices untested. Thermals over a long session are unmeasured.
- Estimates for C and D come from shares and from general experience with PGO, not from this code.

## 8. Slice B1 status (2026-12-21): coded, not built, not run

A checkpoint of the whole working tree before B1 (copies + a patch, outside git) is in `checkpoint_pre_B1_20261221` next to the repo; git's own
fallback is the tag `v1.01` (commit 35226b5).
- `GeState` (ge_state.hpp/.cpp): `kDirtyTable` says, per GE command, which of seven groups of the DrawCall's state fields it can change
  (texture, world, view, projection, texture matrix, lighting+fog+versions, everything else). `handle_command` ORs the bits; `draw_primitive`
  calls `refresh_call_state` only for dirty groups and bumps `DrawCall::state_serial`. A command no group lists changes none. The renderer is untouched.
- Check mode `ALJIBAXC_CHECK_GE_STATE=1`: every draw, each state field of the DrawCall is compared with the live state byte for byte; mismatches are
  printed (`[ge-state-check]`) and flagged in the `[perf]` line. `ALJIBAXC_GE_STATE_COPY_ALL=1` copies everything every draw (the old behaviour) for A/B.
- `[perf]` line: `N state copies/s` next to the draw counts: how many draws had to copy any state group (the figure that says how much B1 can save).
- Syntax-checked with the NDK clang only. Unverified: MSVC, Linux, any run. Test: `tools\replay_ab.ps1` (untracked).

### B1 result (Windows replay of stage0.rec, 2026-12-21, measured)
- Pictures: 144 of 144 byte-identical to the 1.01 baseline. Check mode (`ALJIBAXC_CHECK_GE_STATE=1`): 0 mismatches over the whole replay; it finished normally.
- **State changes on a small minority of draws.** `[perf]` windows of the replay (in --fast, 120 vblanks/s): 21.6k draws/s -> 8.6k state copies (40%); 25.1k -> 8.1k (32%);
  heavy windows 434k draws/s -> 42.5k copies (**9.8%**) and 219k -> 12.1k (**5.5%**). So 90-95% of the draws in the heavy part need no state work at all.
- Speed on the PC: GE-list time per vblank 2.7 vs 2.8 ms and 2.1 vs 2.0 ms (new vs copy-all): inside the noise and the 0.1 ms print resolution. B1 alone is
  not a measurable PC gain (a 1 KB copy is cheap on a desktop CPU); on the slow phone it is untested. Its purpose is the serial and the dirty tracking B2 builds on.
- Consequence for B2: the per-draw state work in `submit_back` (pipeline key, pipeline lookup, viewport/scissor, 4x4 products, push constants, uniform comparisons,
  `DrawState`) is needed for 5-10% of the draws; B2 should remove it from the other 90-95%.

## 9. Slice B2 status (2026-12-21): coded, not built, not run

What it is: the renderer keeps, for the draw before, everything its state alone decides; the next draw with the same `DrawCall::state_serial`
(and the same texture, target size and switches) reuses it instead of recomputing it.
- Cached per state: the `PipelineKey` (before the opaque-blend adjustment), the 128-byte push constants (incl. the two 4x4 matrix products), the texture
  descriptor, the viewport, scissor and blend constants, and the pipeline for each of the two "all vertex alphas are 255" variants.
- Only for transformed (not through) triangles on the direct path, no render target sampled, no replay/trace, and no per-draw texture-edge clamp
  (that one reads the draw's own texture coordinates). Everything else computes as before (`n/a` in the counter).
- Not cached (still per draw): vertex conversion and writing, the index list, the lit/fog uniform blocks, the group join, `begin_pass`, the target's dirty rectangle.
  `pipeline_for` already memoized the last key, so the pipeline lookup was cheap before; the saving is mostly the two matrix products, the key and push
  assembly and the viewport/scissor maths. **Estimate: ~4% of the game thread, not measured**; B3 (decode) and the sink wrapper are the other ~6%.
- Switches: `ALJIBAXC_NO_STATE_CACHE=1` off; `ALJIBAXC_CHECK_STATE_CACHE=1` computes everything as before at every would-be hit and compares key, push, texture,
  viewport, scissor, blend constants and pipeline with the cached values (`[state-cache-check]` lines, `CHECK FAILED` in the `[perf]` line).
- `[perf]` line: `state cache N hit, N miss, N n/a per s`; `GE lists` now prints two decimals.
- Not done yet (B2b): skipping `resolve_draw` (framebuffer/texture lookup, ~18% of the draw path in the old split) for a same-state draw. It needs care: an async
  texture upload that finishes mid-list would be picked up a draw later than today.
- Gate: `tools\replay_ab.ps1` (five replays: pictures vs base, both check modes, speed with B2 on/off and with B1+B2 off). Syntax-checked with the NDK clang only.

### B2 result (Windows replay of stage0.rec, 2026-12-21, measured; two heavy windows, so medians of two)
- Pictures 144/144 byte-identical to the 1.01 baseline; both check modes (GE state and state cache): 0 mismatches; the replay finished normally.
- State cache: 191,225 hits, 5,593 misses, 5,849 not eligible per second (94% hits, 2.9% n/a) in the heavy windows.
- GE-list time per draw (PC, heavy windows): B1+B2 off 0.897 us; B1 on 0.808 us (-10%); B1+B2 on 0.710 us (**-21% against both off**, B2 alone -12%).
  GE lists per vblank 2.60 -> 2.11 -> 1.80 ms. Two windows and one run each: indicative, not precise.
- What it would mean on the slow phone if it transferred fully: GE lists are ~42% of the game thread, so -21% of that is ~9% of the thread, about 40 -> 43-44 new frames/s.
  The render worker showed a PC gain (15-20%) that did not reach the slow phone, so the slow phone run is the check of how much of a per-draw CPU saving transfers.
  Pass criterion written beforehand (slow phone `clean`, Stage 0 heavy part): median new frames/s clearly above the 38-41 of 1.01, and `GE lists` per vblank below the 5.3-6.9 ms seen.

### B1+B2 on the slow phone (same build, same route, 2026-12-21, measured): the PC gain did not transfer
Heavy part of Stage 0 (windows with 90k+ draws/s); `clean` = B1+B2 on (10 windows), `lean-off` = `ALJIBAXC_NO_STATE_CACHE=1 ALJIBAXC_GE_STATE_COPY_ALL=1` (7 windows).

| | B1+B2 on | B1+B2 off |
|---|---|---|
| new frames/s, median (mean) | 40.9 (40.9) | 39.3 (40.0) |
| GE lists ms per vblank, median | 5.99 | 6.25 |
| GE lists us per draw, median | 2.82 | 2.90 |
| state copies/s | 2.6k-14k | 127k-155k |
| state cache | 93-96% hits (first window 66%) | off |

- The counters work as designed on the slow phone (state copies down ~95%, cache hit rate as on the PC) and the pictures stay identical on the PC, but the speed gain is
  about 3-4% (inside the window-to-window spread of 5.5-7.0 ms), not the 21% of the PC. Pass criterion ("clearly above 38-41 new frames/s") **not met**.
- Second time a PC-measured CPU saving did not reach the slow phone (the render worker was the first). Per-draw bookkeeping is therefore not what the slow phone game thread waits for.
  At 2.31 GHz (not clock-limited) 2.8 us per draw is ~6500 cycles against ~3000 on the PC, i.e. the slow phone spends about twice the cycles on the same work.
- Hypothesis, **not measured**: the slow phone's time per draw is dominated by memory stalls (cache refills from guest RAM and the decode, writes into the Vulkan vertex buffer),
  so removing instructions that run from L1 saves little. A hardware-counter run (`android_capture.ps1 -Test counters`: instructions per cycle, L1D/L2 refills, backend stalls)
  decides between "fewer instructions" (B3, sink trim, PGO) and "less memory traffic" (smaller vertex formats, fewer copies).
- Stop rule: no further draw-path slice (B3, sink trim) before the counters say instructions are the limit. B1+B2 stay (correct, check-mode clean, small gain, no regression).
- fps60's `hook_h1`/`hook_h2_extra` are ~20% of the game thread on the slow phone (mprotect and snapshot copies, kernel work the PC replay does not show): slice C is the next candidate if the counters do not point at the draw path.

### Slow phone hardware counters (2026-12-21, B1+B2 build, Stage 0 slow part, whole game process, 3 x 6 s, measured)
- ~2.04 G cycles/s (about one big core at 2.0-2.05 GHz), ~1.8-1.9 G instructions/s: **IPC 0.87-0.91** (CPI 1.10-1.15).
- L1D: 4.86 G accesses, 1.67% miss. L2: 240 M accesses, 25% refill = 60.5 M refills in 6 s, **~5.3 L2 misses per 1000 instructions**. Bus accesses 29 M/s.
- Branch misses 3.3 per 1000 instructions (~3% of cycles at ~11 cycles each).
- `raw-stall-backend/frontend` count 0 (not implemented on this core); generic stall events are not supported.
- Reading: an IPC near 0.9 on a Cortex-A73 (2-wide, peak 2) is ordinary for game code, not memory-starved (memory-bound code sits near 0.3-0.5). The hypothesis
  "the slow phone mostly waits for memory" is **not supported**; instruction count still matters.
- So why did B1+B2 give 21% on the PC and ~3-4% on the slow phone? Most likely the removed work (whole-DrawCall copies, key/push assembly) is cheap in the clang -O2
  Android build and expensive in the MSVC build; unmeasured. Consequence: **PC replay speed is not a proxy for the slow phone**, not even roughly; only slow phone profiles decide.
- Next by size, from the slow phone profile: fps60 `hook_h1` + `hook_h2_extra` ~20% of the game thread (snapshot memcpy, mprotect, page faults: kernel work), slice C.

## 10. Slice C (fps60 hooks) analysed, 2026-12-21: small, and a larger lever found

From the existing slow phone call graph (`heavy`, 1.01-era build; percentages of all samples, the game thread is ~80% of them):
- `hook_h1` 11.3% inclusive: self 3.2%, `memcpy` 2.2% (a fifth of it page faults in the kernel), `mprotect` 2.0%, the rest (<1.5% each)
  the per-frame analysis (`list_prims`, `list_2d`, `smooth_*`, `list_reads`, the 256 KiB `keep` copy). `hook_h2_extra` 7.9%: `list_draws` 3.2%
  (a fifth of that allocation), the rest small.
- Correction: `hook_h1`'s `mprotect`/`memcpy` are the **restore** of the extra draw's snapshot. The "second snapshot" of the tick-animation redraw only
  runs with `ALJIBAXC_FPS60_TICK_ANIM` (off by default); PERFORMANCE.md is corrected.
- What the snapshot costs: `begin()` and `restore()` each change the protection of all 24 MiB of user RAM (~6100 page-table entries, TLB flush) every
  extra draw; the `[perf]` line measures both at ~0.5 ms per vblank (~1 ms of ~43 ms per game frame). Likely hidden extra, **unmeasured**: on the slow phone's
  kernel, making pages writable again with `mprotect` leaves them write-protected until first written, so each page the game writes afterwards takes a
  minor fault (the kernel share of `memcpy`, and `store32` in an older profile). No user-space way around it with page protection; userfaultfd write
  protection needs a newer kernel (already rejected in DECISIONS.md).
- Conclusion: slice C is worth ~2-5% of the thread in several small pieces (snapshot, allocation, analysis passes), the same size class as B1+B2, which
  gave ~3-4%. Small slices cannot add up to the ~23% needed at the rate they transfer to the slow phone.

### The larger lever: run GE lists asynchronously, as the PSP does (proposal, not designed or measured)
- Today `sceGeListEnQueue` runs the whole list on the game thread (`ge_run_timed` in hle_av.cpp): ~42% of the game thread. On a PSP the GE runs
  in parallel with the CPU, and the game only waits at `sceGuSync`/`sceGeDrawSync`. The slow phone game thread uses ~1.2 of 8 cores (4 big).
- Idea: the game thread hands the list (address, stall) to one GE thread that owns `YakumoVideo`/the renderer, and waits only where the PSP would wait
  (draw sync, list sync, reuse of the list buffer, present). Unlike the render worker (which copied ~1 KB per draw), nothing per draw crosses threads.
- Potential: if the game thread's ~43 ms per game frame loses most of the ~18 ms of list work, both threads fit in 33 ms (60 new frames/s).
  Estimate only; the GPU co-limit at 60/s is unknown.
- What must be established first (read-only research, no build): (1) in our fps60 chain, `kGuSync` follows `kGuCallList` immediately (fps60.cpp, H1):
  where can the wait move without the game noticing; (2) what guest RAM the list reads outside itself while the game keeps running (tick 2, the
  extra draw on the snapshot, whose restore rewrites RAM) — `list_reads` already finds these ranges for the extra list; (3) every game-thread call into
  the renderer (present, framebuffer write-back, texture reads from RAM, picks/write watch, `renderer_drew_3d_since_last_query`, fps60 list analysis);
  (4) GE finish/signal callbacks, which run guest code and must stay on the game thread.
- Risks: races with guest writes (wrong pictures, rare and hard to reproduce), timing of GE callbacks, more code paths. Gate as before: PC replay
  byte-identical, plus a check mode that runs lists synchronously.

## 11. Asynchronous GE: research result (2026-12-21, code read only)

Correction to section 10: this is RESEARCH.md option 6, analysed before the render worker. Its earlier correction still holds and is confirmed
here: only part of `ge_run` can leave the game thread, not the whole 42%.

**Where the original game waits for the GE.** The game's `sceGuSync` wrapper (`gu_sync`, BOOT.BIN +0x3778) is called from `game_frame` at
+0x29DE0 and +0x29DEC, after tick 2 and before the end-of-frame swap (also from +0x29598/+0x295A4, +0x24888 and an overlay). So on a PSP the list
submitted at the frame start runs in parallel with tick 1, the build of the next list and tick 2; the game's own data must stay valid for that
whole time. Our fps60 chain instead calls `kGuSync` right after `kGuCallList` (fps60.cpp, H1), and `sceGeListEnQueue` runs the list on the spot.

**Why the list walk cannot move (confirmed).** `ge_run` (hle_av.cpp) is part of the fps60 machinery: per command word it calls
`fps60_matrix_block`, `fps60_bone_block`, `fps60_uv_offset`, `fps60_shaft_orb`, `fps60_backdrop`, the extra-list detection
(`fps60_take_extra_list`, `fps60_is_extra_list_call`, set by the hooks), and `fps60_extra_list_done`, which **writes guest RAM** (`restore_shared`).
These read hook state (`g_late_real/extra`, `g_frame_at_60`), use `kernel().vcount()` as history keys, and read game objects (`at_player`). Moving
the walk to another thread would change what the corrections see. SIGNAL/FINISH raise guest interrupts. The walker stays on the game thread.

**What could move.** Everything after `g_video->ge_command(here, cmd, data)`: GeState, decode, culling, renderer (~22% of the thread per the
earlier estimate). Two forms: (a) per-draw records (the render worker: built, measured, no gain); (b) the rewritten command stream, ~12 bytes per
command word instead of ~1 KB per draw, with the guest-RAM reads (vertices, textures) done on the other thread. (b) needs the PSP guarantee above
plus our own hazards: the extra draw's snapshot/restore, `restore_shared`, block transfers into RAM (`set_transfer_sink`, rare in Stage 0),
`write_back_frame` (VRAM only, outside the snapshot range), `present`/`flip` from the vblank hook, debug readbacks.

**What the render worker run actually showed (re-read of the slow phone log, heavy windows).** The worker fell up to **1751 of 2048** records behind,
and the game thread's GE-list time per draw *rose* from ~2.8 us (clean) to ~3.5 us. The worker thread was never given a big core: the ADPF session
(kernel.cpp) covers only the emulation thread, and nothing sets affinity. On this phone a new thread can stay on a Cortex-A53 (LITTLE), which
would explain the lag but not the slower front (candidates: per-record copy, cache-line sharing between the two threads; unmeasured).
**So the worker run did not test "a second big core helps"**; it is inconclusive about threading on the slow phone.

**Next step (one slow phone run, the existing build, no code change).** Prepare the `worker` test, reach the slow part, run `-Test cores` (prints
each thread's core, CPU use and clocks), then fetch. If the worker sits on cores 0-3 (LITTLE), placement is the first fix (add its thread to the
ADPF session or pin it to cores 4-7 for a test), and the worker is re-measured before any larger threading design. If it already ran on a big
core, threading the draw path is not worth more work on this device and the remaining options are compiler-level (D: PGO/LTO) and smaller cuts.

### Worker placement check on the slow phone (2026-12-21, measured, one `cores` sample in the slow part)
- Two threads named `Thread-3` (the worker inherits the game thread's name): one on core 4 (big, 2.31 GHz), one on **core 2 (LITTLE, 1.64 GHz)**,
  using ~38% of the other's CPU time (the script's absolute percentages are inflated by its own loop time; the ratio holds).
- Heavy-part GE lists per draw with the worker: ~2.8-3.3 us (median ~3.0) against ~2.8 without; worker up to 1573 records behind; new frames 38-41/s:
  no gain, as before. Consistent with the worker running on a LITTLE core (unproven from one sample).
- Change (test aid, worker stays opt-in): the worker names itself `AljibaXC-render` and limits itself to every core except the slowest cluster
  (`cpuinfo_max_freq`; cores 4-7 on the slow phone; on one-cluster CPUs nothing changes). `ALJIBAXC_RENDER_THREAD_ANYCORE=1` turns that off.
  A shipped version should rather join the ADPF session (RESEARCH.md option 5) than pin.
- Pass criterion for the re-run (written before it): heavy-part GE-list time per draw clearly below clean's 2.82 us, "behind max" far below 1500,
  and new frames/s median above clean's 40.9.

### Worker on the fast cores: result (slow phone, 2026-12-21, measured): fails; the draw path stays on one thread
- Placement worked: log `[render-thread] limited to the 4 faster cores (above 1742000 kHz): ok`; `cores` sample in the slow part shows
  `AljibaXC-render` on core 5 (2.31 GHz) at about a third of the game thread's CPU time.
- Heavy part (lines with >= 100k draws/s; GE lists ms x fps / draws): worker 3.23 us per draw median (3.07-3.79, 19 lines) against the clean
  run's 2.80 (2.58-3.55, 10 lines; same method on the `clean` log); new frames median 39.9 against 40.0; worker never full, behind max 794.
- Criterion: per-draw time worse (fail), behind max below 1500 (pass), new frames not above 40.9 (fail). The worker keeps up, but the game
  thread's half (decode + record copy + hand-over) costs more than the half it hands off; a fast second core does not help.
- Decision: no further work on threading the draw path for the slow phone. The worker stays opt-in (`ALJIBAXC_RENDER_THREAD=1`) as a test aid;
  next lever is the compiler side (option D: PGO/ThinLTO, `-fno-plt`, hidden visibility), then the small cuts (slice C, B3, sink trim).

## 12. Second core, command stream: design and first test (2026-12-23, code read only, nothing built)

The render worker moved only the back half of a draw and copied ~1 KB per draw. Form (b) of section 11 was never built: the cut goes at
`g_video->ge_command(pc, cmd, data)` (hle_av.cpp, `ge_run`), after every fps60 rewrite. Three words per command cross over; `GeState`, decode,
culling and `VulkanRenderer::submit` all run on the second thread. The walker, fps60 and the GE interrupts stay on the game thread.

**Arithmetic (slow phone; shares from the L0 profile, today's 38.7 ms per game frame).** What moves is 22% (section 11) to 30% (`draw_primitive` 27.8 +
`ge_command` 1.9) of the thread: 8.5-11.6 ms. Left: 27-30 ms, plus the hand-over (guess 1-2 ms) and waits at the barriers (guess 0-2 ms):
**about 28-34 ms against 33.3. It may just reach 60; it is not certain.**

**Order of events (fps60.cpp).** E = extra list, R = real list:
frame start runs E -> tick 1 -> draw block -> H1: vblank, swap, runs R -> tick 2 -> H2: RAM snapshot, extra draw -> H1: E kept, RAM restored.

**Barriers (the second thread must be empty) in the first version:** before the draw block after tick 1 (may rewrite what E reads), before the H2 snapshot
(the extra draw may rewrite what R reads), before RAM is restored or copied back (`g_cow.restore`, `copy_in`, `restore_shared`), before present / flip /
`write_back_frame` / readbacks / settings changes, at a block transfer. So E overlaps its own walk + tick 1, R its own walk + tick 2. The ticks are
short (the game's code is ~15% of the thread), so the waits decide the gain: the main unknown.

**Shared state to carry in the stream or settle first:** the frame role (`set_frame_role` -> `smooth_pose`/`even_pose`), `note_drew_3d` (read by H1),
`begin_display_list` / `list_done` / `new_frame_`, `guest_memory_changed` on a resumed list, `stats` and perf counters, diagnostics (picks, traces,
drawcap: synchronous when on). Unproven assumption: ticks 1 and 2 do not write vertices, indices, palettes or textures the running list reads.

**Step 1, no second thread (`ALJIBAXC_GE_STREAM=1`, off by default):** `ge_run` fills a buffer; the same thread plays it at the end of the run, or, with
`=2`, only at the next barrier. Gives: (1) the true split, walk against play; (2) the time between a list's end and its barrier; (3) with `=2`, proof
that late reads are safe: the Windows replay must stay byte-identical (144 of 144).
Go on only if, on the slow phone, walk + the rest + max(0, play - overlap) stays below 31 ms per game frame, and the replay is identical.
**Step 2:** the second thread (off the slowest cluster, as the render worker), check mode = step 1. Pass: new frames/s median clearly above 44 on the
same route; replays identical; no hang at pause, sleep/wake, game switch.
**If step 1 fails on waits:** copy the vertex ranges out, so the barriers can move later (~0.7 MiB per frame, estimate in PERFORMANCE.md).

**Step 1 status (2026-12-23): coded, off by default, compiled with the NDK clang only; not built, run or replayed.** `YakumoVideo::stream_play`
(yakumo_video.cpp), `ge_barrier` (backends.hpp), barriers in fps60.cpp, a `stream` part in the `[perf]` line. As built:
- `=2` holds commands back only in frames with the 60 fps extra frame; elsewhere, and after a block transfer, they run at the end of the run.
- There is no hook between tick 1 and the draw block (a new one needs the game code generated again), so E is played at H1, *after* that draw block:
  later than the design's barrier. If that shows changed reads, the hook is needed and E's gap is shorter than measured.
- Shared words (`restore_shared`) are a barrier inside the run when there are any.
- `ALJIBAXC_GE_STREAM_CHECK=1` (with 2) copies user RAM after each run and names every held draw whose vertices, indices, texture or palette changed.
  Indexed draws: the span is estimated from the decoded vertex count. Draws culled before the sink are not checked.
- `wait` in the log is a projection: play that fits neither in the walk nor in the gap. Hand-over cost and cache effects of a real thread are not in it.
  Main thread per game frame with a second core = today's work - play + wait + hand-over.
- The state-only shadow renderer (frame dumps) still runs for every command on the walk side.
Run: `tools\replay_stream.ps1 -Rec <stage0.rec>` (Windows), then `android_capture.ps1 -Test stream2` against `clean`.

**First Windows replay (2026-12-23, stage 0 recording, 1800 frames): not a pass yet.** `=1` and `=2`: 144 of 144 pictures identical, game state matched.
But the pictures were every 10th frame, and real and extra frames alternate, so probably only one kind was compared (the script now demands an odd step).
The check found 4 changed reads in 2 frames (v1125, v1180): texture 0972A340 and its palette 09729E80, rewritten before the late draw. None in the heavy part.
What rewrites them is not established. Heavy part, five 2-second windows of `=2`, three replays running at once: walk 1.1-1.3, play 3.0-5.6, gap 0.9-1.4,
wait 0.8-3.0 ms per game frame, so 47-72% of play fits beside the game thread. PC ratios, not the phone's.

**Second Windows replays and first run on the slow phone (2026-12-23): pictures pass, speed gate not met at 2x.** Windows: every frame f1000-f1060 (61) and every 11th of
f300-f1730 (131) identical in both modes, so both kinds of frame were compared; same 4 changed reads. Picture number = vblank - about 70, so v1125 was inside
the every-frame range, v1180 was not. The writer of that texture is still unknown; a real thread needs a barrier there.
Phone, `=2`, gpu_res 2, 17 heavy windows, medians per game frame: busy 42.6 ms (all time not idle, GPU waits included), walk 3.5, play 11.5, gap 4.0, wait 3.4.
Projected with a second core (busy - play + wait, no hand-over cost): 34.9 ms (32.2-40.4), under 31 ms in 0 of 17 windows, under 33.3 in 2.
With no waiting at all: 31.7 ms. So about 45 -> at most 57 new pictures/s at the median, not 60.
Confounded by resolution: the earlier run without the stream at gpu_res 1 had busy 39.3 and present 4.1 against 8.1 ms (other route). `stream2-res1` repeats this at 1x.

**Parked (2026-12-23): 1.03 comes first. The step 1 code and `replay_stream.ps1` were taken out of the tree
(kept outside it as a patch); the file names above refer to that patch. Next step when resumed: the `stream2-res1` run, then decide.**
