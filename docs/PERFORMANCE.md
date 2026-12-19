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
strain on mid-range phones (Galaxy A55: Exynos 1480/Xclipse 530; Galaxy A51:
Exynos 9611/Mali-G72). Compare cost per frame and power at a capped rate.

## Baselines

| Date | Device | Workload | Result | Notes |
|---|---|---|---|---|
| 2026-11-26 | Steam Deck (RADV VANGOGH, Mesa 26.2-devel), Desktop Mode, Wayland, system Vulkan loader; package from d0a05bd | ~1 min of a stage, played (not a replay), 60 fps | 2X + ORIGINAL: 117-120 of 120 vblanks shown, idle 4-9 ms. 4X + ADJUSTED: 58-119 shown, present 6-8 ms, idle 0. CSV 4X + ORIGINAL (87 s): frame mean 16.68, p95 17.56, p99 19.56 ms; GPU mean 2.99, p99 5.21; CPU mean 9.12, p95 17.33; guest p95 11.85, p99 18.62 | GPU is not the limit at 4X. The 4X + ADJUSTED CSV (52 s) was mostly outside the stage (median 8 draws), not comparable. Next: dracula.rec replay at 4X, ORIGINAL vs ADJUSTED, real time |
| 2026-11-22 | cloud x86 (2 cores), llvmpipe | dracula.rec replay, 60 fps, --fast | game code ~2-9 ms/frame, list translation ~0.1-2.6 ms | CPU-side only; not representative of any device |
| pending | Odin 3 vs PPSSPP | same scene, 30 fps, 2x | - | steps given to the user 2026-11-22 |
| pending | Galaxy A55, A51 | same scene | - | - |
