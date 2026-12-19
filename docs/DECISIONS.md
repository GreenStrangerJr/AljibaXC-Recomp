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
