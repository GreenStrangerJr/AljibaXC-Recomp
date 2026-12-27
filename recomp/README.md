# Static recompilation of DXC with PSPRecomp — feasibility test

Goal: a native Windows build of Castlevania: The Dracula X Chronicles
(ULES00841 v1.03) through static recompilation, using the MIT-licensed
PSPRecomp framework (analyzer, code generator, CPU runtime and interpreter).

Nothing here contains game code. Generated C++ is produced locally from your
own BOOT.BIN and must never be committed.

## Results (Linux, g++ 13)

| Step | Result |
|---|---|
| Framework build + its 3 test suites | pass |
| `psp_analyze BOOT.BIN` | loads the relocatable PRX at 0x08804000, applies **79,122/79,122 relocations** (0 invalid/unsupported), binds 212 imports, finds 8,641 functions |
| `psp_recomp BOOT.BIN --auto gen` | **140 C++ units, ~140 MB, 26 s**, 212 import wrappers |
| Compile a generated unit (`-O1`) | compiles cleanly (smallest unit 12 s) |
| Boot under the framework interpreter (an early smoke-test harness, since removed) | runs crt0 → `main` → all of `game_init` → **the `game_frame` loop**, then idles (see below) |

### What the smoke test shows
With ~15 hand-written kernel calls and every other import a logging stub:
1. `module_start` creates/starts `user_main` (prio 0x20, 256 KB stack), as decompiled.
2. `game_init`: GE/graphics init, controller, `SE Thread` and `ATRAC3 play thread`
   created, UMD activation (needs the UMD callback delivered with stat READY),
   ad hoc network init, memory-stick directory scan, `msCallBack`.
3. `game_frame` runs: Dcache writeback, controller read, SAS status, the 1/30 s
   CPU-load meter (`sceDisplayGetVcount` with the 33333.3 constant), dialog
   status polling, vblank wait.
4. ~3 million frames then pass with no new syscall and **no file open**: the
   opening task waits on work done by threads/callbacks the single-threaded
   harness never runs (SE/ATRAC threads, GE finish callbacks).

## What the AljibaXC host must provide (PSPRecomp leaves this to the profile)
1. **Kernel**: threads + scheduler, semaphores, event flags, callbacks
   (UMD, power, memory stick, exit), alarms/timers, vblank.
2. **HLE for all 212 imports** (23 libraries): file I/O incl. async and ISO
   reading, UMD, display, controller, GE → renderer, audio output,
   sceSasCore mixer, Atrac3plus, MPEG/PSMF movies, sceUtility dialogs and
   savedata, power, ad hoc networking (optional).
3. **Multi-executable LoadExec**: BOOT.BIN, PS.ELF, PCE.ELF and PEKE.ELF are
   separate executables, each recompiled on its own; the host swaps them on
   `sceKernelLoadExec`, passing the `"PSPDRAQ\0<code>\0"` block (decomp/launcher.c).
4. **Save data**: sceUtilitySavedata modes 0/1/2/3/7/8 for game `ULES00841`,
   file `DRACULA.BIN` (0x20AD0 bytes). Real PSP saves are encrypted with the
   key the game passes in the parameter block (+0x5DC); a host that only needs
   its own saves can store the buffer as-is, one that imports PSP saves must
   implement savedata decryption. The game polls GetStatus every frame and
   expects the 0 → 1 → 2 → 3 → 0 dialog lifecycle and result codes such as
   0x80110307 (no data) and 0x80110383 (no space).
5. **Game data** from your own disc image.
6. **Windows**: PSPRecomp builds with MSVC; generated units need >1 GB RAM
   each at full optimisation.

## The AljibaXC host (`host/`)

Our own PSP kernel and HLE layer on top of the PSPRecomp framework. Headless
for now: video, audio and input go through backend interfaces
(`backends.hpp`) with null/scripted implementations.

| File | Contents |
|---|---|
| `kernel.cpp/hpp` | threads with priorities and preemption, ready queue, virtual or real-time clock, vblank, semaphores, event flags, callbacks (delivered during `*CB` waits), an interrupt thread for GE callbacks, memory partitions |
| `hle_kernel.cpp` | ThreadMan, SysMem, Utils, LoadExec (records path and argument block, then stops), ModuleMgr, interrupts |
| `hle_io.cpp` | file I/O on host directories (`disc0:`/`umd0:` → disc dir, `ms0:` → memstick dir), case-insensitive lookup, async calls, directory listing, memory-stick devctls, UMD |
| `hle_av.cpp` | display, GE display-list walker (jump/call/ret, stall address, FINISH/SIGNAL → callbacks), controller (scripted input), audio channels with paced blocking output, SAS/Atrac (silent), MPEG (movies skipped) |
| `hle_system.cpp` | savedata on host files (load, save, delete, size query), message/netconf dialog lifecycle, system params, power, network (initialises, never connects) |
| `iso.cpp/hpp` | ISO 9660 reader for UMD images: case-insensitive paths, directory listing, reads by byte offset; used for `disc0:`/`umd0:` when `--iso` is given |
| `ge_soft.cpp/hpp` | software GE renderer: draws into guest VRAM like the real GPU (details below) |
| `platform_sdl.cpp/hpp` | SDL3 window, frame presentation, keyboard and gamepad input, F12 screenshots |
| `sas.cpp/hpp` | SAS sound-effect mixer: VAG ADPCM decoder, 32 voices, pitch resampling, volume, ADSR envelopes (rates, curve modes, packed "simple" ADSR), looping, noise, pause/end flags |
| `atrac.cpp/hpp` | Atrac3/Atrac3plus music: RIFF/WAVE parsing (fmt, fact, smpl, data), streaming as the game loads the file in chunks, encoder-delay skip, looping, end handling; decoding through FFmpeg's `atrac3plus`/`atrac3` (silent without FFmpeg) |
| `mpeg.cpp/hpp` | PSMF movies: MPEG-2 program-stream demuxer, H.264 decoding through FFmpeg (parser + decoder), YUV→RGBA/565/5551/4444 conversion, Atrac3plus movie audio frames |
| `audio_out.cpp/hpp` | per-channel WAV dump (`--dump-audio DIR`) and channel volume/stereo conversion |
| `png.hpp` | minimal PNG writer (screenshots, tests) |
| `vfpu_ext.cpp` | VFPU ops the interpreter's decoder leaves out (group ops 0x20-0x3F): random numbers (`vrnds`, `vrndi`, `vrndf1`, `vrndf2`), half floats (`vf2h`, `vh2f`), integer widening/narrowing (`vuc2i`, `vc2i`, `vus2i`, `vs2i`, `vi2uc`, `vi2c`, `vi2us`, `vi2s`); installed through the unsupported-instruction hook |
| `main.cpp` | loader and runner: binds all imports, starts the main thread, reports the thread table and LoadExec requests |

210 of the 212 imports are implemented; the two left are unidentified NIDs
(`sceMpeg_4571CC64`, one Atrac function) and return 0.

### Required framework patches (`patches/`, apply in order)
1. `01-psprecomp-scratchpad.patch`: maps the PSP **scratchpad** (16 KiB at
   0x00010000) in `GuestMemory`. The game builds its disc file index there.
2. `02-psprecomp-aot-import-stubs.patch`: **code generator fix**. Calls to an
   import stub that shares a generated unit with the caller were compiled as
   direct jumps into the stub's unpatched `jr $ra; nop`, so they silently did
   nothing. In this game `module_start` and `_main` share unit 139 with the stub
   section: the AOT build created no threads and deadlocked. Now every call to
   a stub hands off to the dispatcher (6 call sites in unit 139).
3. `03-psprecomp-aot-extensions.patch`: an **extension-instruction hook**.
   Generated code offers instructions it cannot lower (the VFPU ops in
   `vfpu_ext.cpp`) to the host and continues inline, instead of a dispatcher
   round trip per execution (the game's random-number routine ran ~600,000
   round trips per frame).

Apply with `git apply --ignore-whitespace <patch>` (the Windows script does this).

### Building
**Windows: see `windows/WINDOWS.md`** (script: `windows/build_windows.ps1`).

Windows (MSVC) or Linux. For the window, install SDL3 (e.g. `vcpkg install sdl3`,
or the official SDL3 development release) and point CMake at it:

    cmake -S recomp/host -B build -DPSPRECOMP_DIR=C:/src/PSPRecomp -DSDL3_DIR=C:/libs/SDL3/cmake
    cmake --build build --config Release

Without SDL3 the host builds headless (`-DALJIBAXC_WITH_SDL=OFF` forces it).

For music, add FFmpeg's libavcodec (LGPL): on Linux it is found through
pkg-config; on Windows use `vcpkg install ffmpeg` or point
`-DFFMPEG_ROOT=C:/libs/ffmpeg` at a dev package with `include/` and `lib/`.
Without FFmpeg (`-DALJIBAXC_WITH_FFMPEG=OFF`) music plays as silence.

Add `-DALJIBAXC_AOT_DIR=<psp_recomp --auto output>` to link the generated C++
instead of interpreting (much faster; each unit needs >1 GB RAM to compile).

### Running

    AljibaXC BOOT.BIN --iso <your disc image.iso> --ms <memstick dir>
             [--frames N] [--press FROM-TO:CROSS+START] [--language N]
             [--realtime] [--verbose] [--dump-index]
             [--headless] [--scale N] [--screenshot FILE FRAME]

With SDL3 the game opens in a window (2× scale, resizable, letterboxed) and the
real-time clock is used. Controls:

| PSP | Keyboard | Gamepad |
|---|---|---|
| D-pad | W / A / S / D | d-pad |
| Cross / Circle / Square / Triangle | K / L / J / I | South / East / West / North |
| L / R | U / O | shoulder buttons |
| Start / Select | Enter / Space | Start / Back |
| analog nub | arrow keys (full tilt) | left stick |

Sound plays through SDL3 audio with the window (`--no-audio` disables it);
headless runs can write each PSP audio channel to `DIR/chN.wav` with
`--dump-audio DIR`.

F12 saves `screenshot_NNN.png`, Esc quits. `--screenshot FILE FRAME` saves one
frame without a window.

Disc source: `--iso FILE` only (the game opens most data by disc sector,
which needs the real image). BOOT.BIN is taken from the disc if not given.
With an ISO the host supports, like a PSP:
- normal paths (`disc0:/PSP_GAME/...`), matched case-insensitively;
- directory listings whose entries carry the file's first sector in
  `st_private[0]` (the game stores these in its scratchpad resource index);
- sector-addressed opens (`disc0:/sce_lbn0x<sector>_size0x<bytes>`);
- the raw block device (`umd0:` with no path; reads and seeks in sectors).

Use a plain `.iso` (not CSO/compressed). `--dump-index` prints the game's
resource index at exit. Saves are written unencrypted to
`<ms>/PSP/SAVEDATA/ULES00841…/DRACULA.BIN`.

### Test results (interpreter only, no AOT)
1. Boots through `module_start` and `main()`; `user_main`, `SE Thread` and
   `ATRAC3 play thread` run as real scheduled threads (audio paced by blocking
   output).
2. Scans `disc0:/PSP_GAME/USRDIR/res/psp/` and builds its file index **in the
   scratchpad**; the index stores each file's size and `st_private[0]`
   (its disc sector on a UMD).
3. Runs the frame loop steadily (≈17 frames/s interpreted), drawing every frame.
4. Requests its first asset, **`res/psp/en/gl_pack.res`** (language folder
   from the system language) - the point where the full disc contents are needed.
5. With the renderer: 600 frames, every one drawn (a full-screen fill each
   frame while it waits for that pack), no errors, no unsupported textures.

### Runs with real game data
With `res/psp/en/gl_pack.res` added to a test image:
1. **Sector access confirmed:** the game opens the pack by sector,
   `disc0:/sce_lbn0xc7f_size0x1de000`, using the index it built.
2. **VFPU gap:** it then needed `vi2uc` (first missing conversion op); the whole
   0x20-0x3F VFPU group is now emulated.
3. **First screen:** 30 s of a 2D screen without errors (≈2.5 draws per frame),
   waiting for input.
4. **After Start:** a save-data size query (correctly "no data" on a fresh
   memory stick), then a request for `res/psp/en/opening.res`.
5. **Front-end packs:** with the `res/psp/en/` folder, `opening.res` loads by
   sector and the game requests the subtitles `en/moviestr/eu_opst.res`, then
   the movie `res/psp/movie/eu_op.pmf` (`title2.res` is also read from
   `res/psp/` itself).
6. **Opening movie plays.** First attempt: 1 frame, then the game deleted the
   movie, because the ring buffer always reported itself empty, so the game read
   the whole file and treated the movie as over. Fix: ring occupancy now counts
   data until the frames containing it are taken, as on the PSP. After the fix:
   - **video:** every unit decodes to a picture, timestamps +3003;
   - **audio:** every Atrac3plus frame gives 2048 samples, timestamps +4180;
     44.2 s of movie audio;
   - **quality (statistics only):** zero H.264 or Atrac decoder errors; audio
     levels and stereo correlation (0.83) consistent with real music.

   `--verbose` traces the first calls of each movie function (`[mpeg] ...`).

### First Windows run (VS 2026, full ISO)
Runs: boots from the disc's BOOT.BIN, indexes 250 resource files, plays the
opening movie. Reported problems: very low framerate, missing textures and
broken backgrounds, crackling sound. Changes after it:
- **Texture cache:** decoded textures are cached by parameters + raw bytes +
  palette (3 decodes instead of one per draw); textures in VRAM (movie frames,
  render targets) are re-read every draw, and the cache is invalidated on
  render-target changes - stale VRAM textures were a likely cause of missing
  or broken images.
- **Pixel loop:** per-draw state is hoisted out of the loop: about 40% faster
  with byte-identical output (frame 300 and the synthetic scene compared).
- **Diagnostics:** the exit report lists draws (2D/3D), primitive and texture
  formats, VRAM textures, unimplemented features and render/texture timing.
- **Frame dumps:** `--gedump FRAME FILE` or F11 in the window (the file holds the GE
  commands, VRAM and main RAM of one frame).
- **Audio:** playback starts with ~0.1 s buffered and pauses cleanly when the
  game falls behind, instead of crackling.
- The remaining framerate problem is the interpreter: use the AOT build.

### AOT build (after patches 02 and 03)
Same run as the interpreter build: boots, loads packs by sector, plays the
opening movie, identical draw counts (4585 over 3000 frames). 3000 frames in
19 s with the generated units at -O0, of which 14.8 s is the software renderer:
graphics, not the game code, is now the bottleneck.

### First playable Windows AOT run
Main menu, opening movie with subtitles, the in-engine intro and stage 1
gameplay all run. Reported: very low speed, missing textures, crackling sound.
Of 8 F11 dumps, 7 were empty: the game draws every other vblank and the old
capture spanned one vblank. Dumps now start at the first graphics command after
F11 (state + VRAM then, RAM when the frame is presented; format GEDUMP02,
verified to replay identically). The window title shows fps and renderer cost.

### Renderer performance pass (from 7 real frame dumps)
Measured on this (single-core, slow) machine, replaying the dumps:

| Frame | Before | After |
|---|---|---|
| 2D main menu, 332 sprites, 1.18 M pixels | 71 ms | 45 ms |
| 3D intro, 3643 3D draws + 541 framebuffer-sampling draws | 414 ms | 55 ms |
| 3D gameplay, ~2800 draws | 43 ms | 25-32 ms |

- **Framebuffer feedback:** 540 draws sampled the render target they draw into;
  each decoded the whole 512x512 framebuffer. VRAM colour textures now refresh
  only the texel box the draw samples (texture time 308 ms -> 4 ms).
- **Triangles:** attribute plane equations and analytic per-row spans instead of
  testing every bounding-box pixel.
- **Pixels:** integer bilinear filtering, exact integer floor, dedicated paths
  for the two blend modes the game uses (alpha; additive with fixed factor).
- **Threads:** large draws (>= 8192 px) are split by rows across up to 8 render
  threads (`ALJIBAXC_RENDER_THREADS` overrides).

Output is byte-identical on all game frames (also with 4 threads); the
synthetic test differs by at most 1 level on 8046 pixels (interpolation
rounding).

### Black backgrounds and "inverted" characters (from 8 more dumps)
- **Culling was backwards.** Stage backdrops (e.g. the 12 panels of the Stage 1
  sky and town) are triangle strips with CULL mode 0; the renderer culled their
  front faces and kept back faces, so backgrounds vanished and character models
  showed their insides. The orientation test is inverted now: Stage 1, the
  town and character close-ups render completely.
- **Stencil test implemented** (alpha test -> stencil -> depth -> blend; ops
  keep/zero/replace/invert/incr/decr; stencil in the framebuffer alpha bits,
  8888/4444/5551). A full-screen 50% black overlay with stencil test (draw
  #1386 of one frame) darkened the whole screen without it. With the stencil
  test off, draws leave the stencil (alpha) bits unchanged.
- Replay tool: `ge_replay dump out.png [max_draws] [framebuffer]` stops early
  and shows any buffer (the displayed buffer is often the previous frame);
  diagnostics `ALJIBAXC_NO_CULL=1`, `ALJIBAXC_NO_ZTEST=1`.

### Deferred band-parallel rendering
Gameplay frames are ~14,000 small triangles in ~3,500 draws, which the earlier
"split only large draws" threading could not help. Draws are now queued as jobs
(projected vertices + a snapshot of the GE registers and texture) and flushed
with every render thread processing the whole queue for its own interleaved
rows, in submission order. Flushes happen before texture decodes (which may
rewrite or evict textures queued jobs use, and must see earlier drawing for
VRAM textures), block transfers, at the end of each display list and before
presenting. Verified byte-identical to the previous renderer: 48 comparisons
(both buffers of 12 dumps, 1 and 4 threads). Single-thread cost unchanged;
the gain scales with cores on the target PC.

### Movie audio fixed: NULL blocking outputs
The movie's sound thread (`snd_func_00025E4C`) makes two blocking outputs per
buffer: first with a NULL buffer (wait until the channel can accept data),
then with the real buffer. The host treated NULL like a real output: it queued
2048 samples of silence and blocked a full buffer's duration. Audio played at
half rate, the player's audio clock (timestamp at the audio ring's read index)
ran at half speed, its A/V sync (`func_0002343C`, +/-6000 ticks) showed video
at ~15 fps, and decoding starved. Now a NULL output queues nothing and only
waits for room. Result: 30 video and 21-22 audio frames per second (movie
rates), zero gaps in the real-time device recording (245 before). The music
player threads also issue NULL outputs (0x7EF6C, 0x8068C), so this may also
affect music transitions/loops.

### Atrac streaming as a ring buffer
`sceAtracGetStreamDataInfo` used to report the game's whole buffer as writable
(at its start) until the entire file had arrived, so a buffer never became
"full". On the PSP the buffer is a ring: file offset f at buffer offset
f % size, data from the next frame to decode onward still needed, writable =
the free space up to the buffer end, and nearly 0 right after the ring is
filled. Players prime the ring and treat a full buffer as "ready"; Rondo of
Blood's opening (music first, then the animation with the emulator blocked)
fits a wait for that. Tests: ring position, full ring, gapless streaming.
Unconfirmed on the real opening (needs the game's PCE data).

Tracing for any build: `ALJIBAXC_TRACE_HLE=sceAtrac,sceAudio` (comma-separated
library/function substrings, or 1 for all) logs time, thread, call, arguments
and result for matching system calls (Binder::bind; works with AOT).

### Portable builds (Windows, Linux)
Target platforms: Windows and Linux as portable programs, and Android (recomp/android/ANDROID.md).
Everything the program writes lives next to its executable (`paths.cpp`,
`app_dir()`): `settings.ini`, `saves/` (the memory stick; an older `memstick/`
folder is renamed to it once), `captures/` (screenshots, frame dumps). Started
with no arguments (a double-click), the disc image is the first `.iso` in the
`game/` folder (any name), else the path remembered in settings.ini (`iso=`),
else a `.iso` next to the executable; without one, a message box says where to
put it. `--iso` and `--ms` still override. On Windows the program is a windowed
(GUI) program, so a double-click opens no console: the log goes to a redirected
stderr (`cmd /c "AljibaXC.exe ... 2> log.txt"`) or else to `aljibaxc.log` next to
the executable (appended to by the programs sceKernelLoadExec starts). Before,
a start without arguments printed the usage and quit (a console flashed and
closed). `build_windows.ps1` assembles `build\dist\AljibaXC` (exe, SDL3/FFmpeg
DLLs, Visual C++ runtime DLLs, empty `game\` and `saves\` folders); `linux/build_linux.sh` builds the
same on Linux (`dist/AljibaXC` with `lib/`, RUNPATH `$ORIGIN/lib`; disc programs
extracted with `tools/iso_extract.py`). Tested: a moved folder run from `/`
finds its ISO, writes only inside itself and loads SDL3 from its own `lib/`.

### Yakumo renderer port (in progress, recomp/host/gpu/)
The GPU renderer is being replaced by a port of Yakumo's Vulkan renderer
(MIT, see CREDITS.md and licenses/Yakumo-MIT.txt; every ported file carries
the MIT header with its origin and marks AljibaXC changes with "AljibaXC:").
Why (comparison done on the MHP3rd profile, commit b61852a): GPU vertex work
(object-space draws, optional GPU decode and skinning), one GPU draw per PSP
draw, GPU-resident framebuffers written back once per frame and on block
transfers, render-target copies only when the target changed, and frame
interpolation as a GPU replay of perspective draws into the displayed
framebuffer only. The first GPU path below did all vertex work on the CPU,
synchronised VRAM around every list, copied render targets per draw and
replayed interpolation on the CPU across effect passes (slow; blur and
afterimages).
Status:
1. Done: GE state / draw-call layer (ge_state), frame_interpolation,
   texture_decode and helpers ported; compile unchanged against PSPRecomp's
   headers (perf hooks via a no-op stand-in, gpu/perf/frame_stats.hpp).
   GeState::command() (AljibaXC) feeds resolved command streams. On 5 frame dumps
   (gameplay, stage intro, flames, glow menu, 2D menu) GeState produces exactly
   the software renderer's draws (e.g. 2430 = 17 2D + 2413 3D).
   Stored but not acted on in DXC's streams: 0x50 shade mode, 0x24/0xDC/0xDD
   stencil, 0x28 logic op (to implement for DXC); 0x36, 0xC0/0xC1 (to check);
   0x15/0x16, 0x20, 0xFF (ignorable).
2. Done: the renderer and its support modules are ported whole under
   recomp/host/core/ (Yakumo's host layout: gpu/, input/, settings/, install/,
   perf/, platform/, audio/, app_paths; 74 files with MIT headers), bundled
   third-party code under recomp/third_party/ (ImGui, stb, xxhash, own
   licenses). Cut off: Yakumo's kernel, ad hoc play, HLE, fonts, texts (DXC
   has its own): stand-ins core/kernel/fast_forward.hpp (settings enum) and
   core/fonts/game_font.hpp (atlas absent); Android-only files left out. Shaders
   pre-compiled into core/gpu/ge_shaders.inc (no glslang needed to build).
   Everything compiles and links with no missing symbol (SDL3, Vulkan).
   tests/core_render_dump.cpp renders a frame dump: GeState -> VulkanRenderer,
   on lavapipe (Vulkan 1.4, SDL offscreen window; Yakumo's GPU self-test
   passes). New targets start undefined in Yakumo (in play they persist), so
   the test seeds the framebuffers from the dump's VRAM (upload_frame, one per
   frame). Gameplay dump: 2430 draws, the frame matches the software renderer
   (4.5 % of sampled pixels differ, mostly edges at 2x internal resolution);
   missing: the "100" score popup (2D) - to investigate.
3. Done: host integration. yakumo_video.cpp is a VideoBackend: GE commands ->
   GeState::command() -> VulkanRenderer::submit(); block transfers read GPU-drawn
   sources back (read_back_framebuffer) then copy; present() writes the shown
   frame back to VRAM once (write_back_frame) and presents through the
   renderer's own window/swapchain. SdlPlatform::attach() uses that window for
   title, input and hotkeys (no SDL renderer). ALJIBAXC_GPU=1 selects it (the first
   GPU attempt moved to ALJIBAXC_GPU_OLD); without Vulkan: software renderer.
   Built with ALJIBAXC_YAKUMO_RENDERER. Boot -> opening -> title on lavapipe: no
   errors, 59.9 fps, game 0.3 ms, GE lists 0.1 ms per frame.
4. AljibaXC adaptations so far (marked "AljibaXC:" in the ported files):
   - GeState::command() (resolved command streams) and load_registers()
     (tests: dumps start mid-stream; matrix uploads 0x2A/0x2B, 0x3A-0x41 are
     skipped, 0x42-0x47 viewport registers applied).
   - Texture clamp: Yakumo parsed TEXWRAP but always repeated; through-mode
     tiles now clamp per axis when the GE says so (title screen subtitle drawn
     twice).
   - Shared depth buffers: the GE's depth buffer is guest memory shared by all
     colour buffers pointing at it (DXC's scene and composite share 0x4110000);
     depth images are now kept per depth address with a framebuffer per
     (colour, depth) pair.
   - Framebuffer alpha = stencil: ordinary draws no longer write alpha (DXC's
     heat-haze composite samples the scene copy with it; layers were darker).
   Dump comparison vs the software renderer (strongly differing pixels, 2x
   internal resolution sampled): gameplay 1.8-3.8 %, title 7.1 %, 2D menu
   10.2 %, fl/gedump_001 11.2 %, stage intro 26.5 %, glow menu 26.1 %,
   f3/gedump_004 31.2 %.
   - Depth clamp: the GE clamps depth instead of clipping at near/far; the
     GE pipelines now enable depthClamp (device feature, logged).
   - Tests: load_registers applies base/offset before address registers.
   - Stencil (DXC's character shadows use stencil shadow volumes): GeState
     parses 0x24/0xDC/0xDD into DrawCall::stencil; depth images use a format
     with stencil (D32S8, D24S8 first); the GE render pass loads/stores the
     stencil; the pipeline key has a packed stencil word (enable, function,
     ops, reference, mask; no dynamic state needed); clears with the
     alpha/stencil flag write the clear alpha; no stencil test on 565 buffers.
     PSP semantics as in ge_soft.cpp: (ref & mask) op (stencil & mask),
     saturating increment/decrement.
   Dumps vs software renderer: 9 of 11 at 1.8-3.8 % (the stage intro and the
   glow menu were darkened by the shadow overlay drawn without stencil: 26 % ->
   3.7 % / 3.5 %); title 7.1 %, 2D menu 10.2 % (text detail).
   Open: fl/gedump_001 (11 %) and f3/gedump_004 (31 %): the game parks the HUD
   off-screen with 16-bit through-mode coordinates (e.g. y -15872..4736); the
   software renderer draws nothing there (likely because the sprite's corners
   arrive in reversed order), the Vulkan renderer draws pieces of it in the
   top-left corner. Which one matches the PSP (a HUD sliding in?) needs a
   reference (real PSP or PPSSPP).
6. Windows/Linux build: vcpkg.json adds vulkan-headers and vulkan-loader;
   CMake (when SDL3 and Vulkan are found) adds yakumo_video.cpp, core/**/*.cpp
   and the ImGui sources, include paths, ALJIBAXC_YAKUMO_RENDERER and
   ALJIBAXC_HAS_SDL, links Vulkan::Vulkan, /bigobj for vulkan_renderer.cpp
   (MSVC). Configure verified on Linux ("Vulkan renderer ... enabled").
   core/platform/android_*.cpp are excluded from the desktop sources (Android only;
   Yakumo builds them only for its Android app; desktop calls are guarded by
   ALJIBAXC_ANDROID_APP / __ANDROID__). The first Windows build failed on
   android_display.cpp (dlfcn.h).
7. First Windows test (desktop GPU): runs at a steady 59.9 fps, game 5-6 ms,
   GE lists 2-3 ms per frame in stages (old GPU path: 13-17 ms of render).
   Crash fixed: fps60 re-animation (research, parked) is now opt-in
   (ALJIBAXC_FPS60_REANIM=1); it called func_00039240 on actors recorded earlier in
   the frame and crashed reading address 0x28 when an actor had gone (with the
   Vulkan renderer every 60 fps frame uses the extra-frame path, so it ran
   constantly). Title logo: the flash (frames ~1692-1728 in the test run) matches
   the software renderer; the shine (~1757-1770) is draw 5 of its frame: a
   sprite over y 39-175 sampling texture 0x0940B580 (512x512, CLUT8, buffer
   width 480) with alpha test GREATER 0 and blend SRC_ALPHA + FIX(FFFFFF); the
   software renderer confines it to the letters. Cause found: the logo shine
   is masked by depth - draw 5 (black, alpha test > 0, depth write, func
   always) writes depth where the letters are, draw 6 (the white 256x128
   glint, z 65535) tests GREATER against it - and Yakumo never depth-tested
   through-mode draws (key.depth_test = test_enabled && !through). Fixed
   (AljibaXC): through-mode draws are depth-tested as on the GE; the shine frame
   now matches, no other dump changed. (The texture's 480 row stride was a
   wrong lead: Yakumo's decoder honours buffer_width.)
   Regression fixed: with interpolation on at all times, 2D screens (extra
   game frame: a new frame every refresh, each presented with its flip time)
   were scheduled rather than shown - menus broken until a 3D stage. Now
   interpolation runs only while the game itself runs at 30
   (fps60_extra_frames_active() false) and only then is a flip presented with
   its time. Test screenshots from the Vulkan backend are written opaque (the
   framebuffer alpha is the stencil, usually 0, which image viewers showed as
   white).
   Characters' poses interpolated: YakumoVideo now calls
   GeState::set_skinning_replay(renderer.skinning_replay()) per display list,
   as Yakumo's own host does (hle_media.cpp); without it skinned draws were not
   replayed, so Richter and enemies changed pose 30 times a second while the
   scene moved smoothly. GPU vertex decoding (set_raw_vertices) is opt-in with
   ALJIBAXC_GPU_RAW=1 (untested for DXC).
   Morphing (AljibaXC): Yakumo decoded only the first morph target and ignored the
   morph weights (0x2C-0x33), so morphed geometry - the swaying burning trees
   later in Stage 1 - froze. GeState now keeps the eight weights and
   decode_vertices blends texcoords, colour, normal and position of every
   target by them before skinning. No dump changed (none has morphing).
   First F12 reports (user, Stage 1): all three ran with fps60_mode 1 (extra
   frame only; F8 toggles and saves it), so interpolation was never on - the
   judder. The recorder slowed the game (GPU read-back + PNG per frame on the
   main thread: new frames in bursts, 60-76 ms gaps); images are now kept in
   memory and written after the 120th. Trees: the captures have no morphing;
   both renderers draw the three consecutive frames alike (tree area changes
   101 / 4 px in both), so the game's own data must differ live - needs a
   software-renderer capture at the same spot. Ripple: in Vulkan the first
   100 strips change nothing (software: 172 px in the emblem area); not the
   copy refresh (per draw), draw merging, opaque draws, buffer reuse or the
   sprite clamp (switches change nothing). Fixed on the way (AljibaXC, ge.frag):
   the GE's TCC bit (alpha from the vertex only; Yakumo always used the
   texture's alpha) and the "add" texture function (Yakumo drew it as
   replace). Open question: decal with TCC RGB (software renderer keeps the
   vertex colour, ge.frag takes the texture colour).
   Reports 003-006 (hybrid on): trees and ripple correct; interpolation ran
   (new / in-between alternating) but the in-between images were never shown
   (identical to the frame before; the user saw 30 fps). Yakumo's renderer
   expects present_due() while the game runs and present_until(wake) while
   the system waits for real time; DXC called present_due() once per vblank,
   so the in-between frame was rarely due yet and got skipped. Now the kernel
   calls an idle hook (Kernel::set_idle_hook) with the wake-up time before its
   precise real-time wait, and YakumoVideo::idle_until passes it to
   present_until() while interpolating. (Report images come from read_frame,
   the last rendered frame, so in-between frames show there as repeats.)
   Interpolation trace (ALJIBAXC_TRACE_INTERPOLATION=1, user log): presents 60/s
   but 0 blended, "matched 0.0% of 0 draws per frame; cuts nothing to blend".
   Yakumo interpolates perspective draws into the displayed framebuffer only
   (mark_eligible: target == displayed; replay() replays only those groups).
   In the rain stage DXC draws the whole frame into the hidden buffer
   (0x4000000) while 0x4088000 is shown, then flips; YakumoVideo presented a
   new frame when its lists ended - before the flip - so each frame was
   recorded against the buffer still on display: nothing eligible. Now, while
   interpolating, a new frame is presented at the flip (display address
   change), as Yakumo's host does at sceDisplaySetFrameBuf; a frame waiting
   more than two vblanks is shown anyway. Open: Stage 1's heat-haze frames
   draw the scene into 0x4000000 and composite it into the displayed buffer
   with strips sampling a copy, so the scene draws are still not eligible
   there; supporting that needs a replay across the buffer chain.
   Second trace (after the flip change): still 0 eligible. DXC's projection
   is a plain perspective matrix (row 3 = 0,0,-1,0) and frames alternate
   0x4000000 / 0x4088000 (double buffering, no transfers), so eligibility
   itself was fine; the backend's own log showed interpolation switched off
   after the second present and never on again, while the renderer
   interpolated - i.e. frames were still presented before the flip.
   Interpolation now follows the observed flip rate (on while the game flips
   every second vblank or slower; framerate 60 and hybrid mode), no longer
   the hybrid mode's 3D detection; "[gpu] status" every 2 s logs flips, flip
   gap, new frames, in-between presents, interpolation and the hybrid extra-
   frame flag.
   Third trace: the backend now interpolated consistently (flips every 2nd
   vblank, 60 in-between presents per 2 s) and still 0 eligible draws: the
   game flips (sceDisplaySetFrameBuf) and then draws the next frame into the
   other buffer before the next vblank, so a present at the vblank found the
   record holding draws into the hidden buffer. Now, while interpolating,
   the frame is presented at the flip itself: sceDisplaySetFrameBuf calls
   VideoBackend::flip() when the address changes (no-op for the software
   renderer), and YakumoVideo::flip presents with the flip's time; the vblank
   then only calls present_due().
   Result (user trace): 60 of 60 presents blended, 95-99.7 % of draws
   matched, nothing skipped, late at most ~2 ms, ~0.3 ms per in-between
   frame - 3D gameplay at true 60. Remaining: 2D sprites (hearts,
   subweapons) at 30: Yakumo blends matrices only, 2D draws carry their
   screen positions in their vertices. AljibaXC addition: DrawSummary records a
   textured through draw's screen rectangle and texture corner; each replay
   pairs the older frame's 2D sprites with the nearest look-alike of the
   newer one (texture, size, texture rectangle, vertex count; <= 48 px) and
   draws a group whose sprites all moved alike t times that motion further,
   through the transform's translation, which ge.vert now adds to through
   positions (through draws get an identity transform; Yakumo passed the
   3D matrix, unused). Dumps unchanged. User test: counter digits jumped (a
   glyph paired with the same glyph at the next place), hearts and subweapons
   still at 30 - now opt-in (ALJIBAXC_INTERP_SPRITES=1) until analysed with a capture.
   Trajectories (user reports 003-006): moving objects (hearts, subweapons,
   score numbers, particles) are 3D quads with an identity world matrix and
   their world positions written into fresh vertices each frame (a new
   vertex address every frame), so Yakumo's identity key (vertex address)
   finds no partner and there is no matrix motion to blend: drawn where the
   older frame had them - 30 fps trajectories. AljibaXC addition: DrawSummary
   keeps a transformed draw's world-space centroid; each replay pairs the
   older frame's unpaired 3D draws with the nearest unpaired look-alike of
   the newer frame (texture, vertex type, count; <= 64 units) and adds t
   times the centroid's motion to the world translation (with the camera
   blend). ALJIBAXC_INTERP_NO_WORLD_MOVES=1 turns it off.
   Black outlines on cut-out textures (wall plants): Yakumo filters all game
   textures linearly whatever the GE asks (min/mag filter parsed, unused),
   so transparent black texels bleed into alpha-tested edges.
   ALJIBAXC_GPU_TEXTURE_FILTER=nearest uses its sharp sampler for all textures;
   following the game's filter per draw (a descriptor per texture and
   sampler) is to do. Open: trees partly not swaying (single frames match
   the software renderer); F12 clicks are not recorded on Windows.
   Display (Vulkan renderer): settings.ini gpu_res = render resolution,
   480x272 x gpu_res (default 2), 0 = the window's own size (native in
   fullscreen); applied at once (VulkanRenderer::set_internal_scale).
   window_mode 0 windowed / 1 borderless / 2 exclusive and window_scale now
   apply to the Vulkan renderer's window too (SdlPlatform::attach applies the
   display settings); Alt+Enter toggles windowed <-> borderless and saves it.
   Trees (user reports, captures_4): in three consecutive captures no tree
   draw changes at all (vertices, matrices, screen position); what moves is
   characters, enemies and the leaf particles. The trees swayed when the
   game ran with extra frames; suspected: game logic in the native 30 fps
   path - A/B test (F8, F10, software renderer) pending.
   Trees, continued (user captures_5): two kinds of tree. Swaying canopies
   (texture 0x095348C0) animate their texture coordinates/colours; the frozen
   ones are flat 4-vertex quads (texture 0x0959D2C0, vertex type 0x19E) whose
   data never changes - game logic, both renderers. Vertex type 0x19E is set
   in one place (func_00030D3C, a wrapper jumping to gfx_func_00003CB4),
   called from 13 functions, 7 times from func_0003536C (3D sprite routine
   in the model library; vcrsp/vtfm4 but no vsin/vcos: the wave comes from
   its callers or the math helpers func_00011FC0/11D34/11D6C).
   Test environment: the local test disc is a 42 MB cut-down image (boot,
   opening, title only); every stage load fails and the game retries
   sceIoOpenAsync forever ("NOW LOADING"), so in-game issues must be traced with
   a full disc image. A runtime interpreter comparison does not work:
   unregister_functions drops dispatcher entries only, while generated code
   calls generated code directly; excluding ranges would need a code
   generator option. PSPRECOMP_HLE_HISTOGRAM_ALL=1 prints every import count.
   ALJIBAXC_TRACE_QUADS=1 (quad_probe.cpp): one frame every ~2 s, each call of the
   flat-quad wrapper func_00030D3C (caller, arguments, first two vertices
   as stored) and of its 13 callers (arguments). All callers are in other
   generated units than the wrapper (unit 0012), so every wrapper call goes
   through the dispatcher and is seen. To do when needed: a code generator
   option that leaves chosen ranges uncompiled (interpreted), for
   recompiled-vs-interpreted comparisons of game-logic bugs.
   Quad trace result (user, quads_sway/quads_frozen): ~320 flat-quad draws
   per frame, all from per-frame scratch buffers 0x08AF..-0x08B4.. (callers
   0x35E6C in func_0003536C, 0xC59CC in func_000C525C: particles, items);
   none touches the tree quads' vertices (0x096F..), which are built once and
   drawn from a pre-built display list - so the sway must come from code
   rewriting those buffers in place (or changing their state), which does
   not run here. (The wrapper's vertex pointer is a0, not a2.)
   Write watch (write_watch.cpp): ALJIBAXC_TRACE_WRITE_RANGE=lo:hi or
   ALJIBAXC_TRACE_WRITE_TEX=tex,tex (the Vulkan backend reports those textures'
   vertex ranges). One frame every ~2 s, PSPRecomp's chained-call and
   dispatch hooks checksum the ranges at every cross-unit call and return:
   a write is located between two such events (with ra/pc), or inside one
   call; each sample also says whether a range changed at all. Tested on
   the display list buffer (located in the main loop near 0x0882DE1C).
   F12 + clicks now start the write watch on the draws under each click
   (YakumoVideo::pick_at projects the next frame's draws; full-screen draws
   skipped) and log it to the report's watch.txt - no environment variables.
   First click-watch report (captures_6): the frozen tree quads' vertex data
   (texture 0x0959D2C0) is never written; the few "CHANGED"/"written" lines
   were range growth (now resets the baselines). New suspect: the tree
   images are rewritten per frame (animated sheet) and Yakumo's sampled
   texture change detection misses it - clicks now also watch the clicked
   draws' texture image and palette. Pending: does the software renderer
   sway the trees?
   Trees - PARKED (user will compare with the real PSP and UMD): the "sway"
   is the heat-haze composite (120 world-space strips at a fixed depth,
   depth test GREATER, sampling a copy of the scene at 0x4154000). The strips
   carry the wave everywhere, but only cover pixels whose stored depth is
   farther than the haze sheet: measured in report_000 (captures 2026-11-13)
   with the software renderer, the sheet is at depth 57; the far mountains
   at 9 (haze passes: waves at the top), the lower trees/buildings
   (textures 0x095AB2C0, 0x095A3EC0) at 79-646 (in front: no waves). All
   depth registers identical (full range), so it is the objects' world
   placement. PPSSPP (the user's reference video) shows the same, so the
   original probably does too. Tools: F12 click write watch, depth-writer
   probe (zwriters, a software-renderer replay of a capture).
   Dark fringes on cut-out textures: the game asks for linear filtering
   everywhere (min 7 / mag 1), so following its filter would change nothing;
   Yakumo builds no mipmaps. The fringes come from bilinear filtering mixing
   transparent texels' colour (black) into the edges, more visible at higher
   internal resolutions. AljibaXC: upload_texture stores textures with
   premultiplied alpha (alpha-0 texels keep their colour, for colour-only
   use), the texture function gets +16 for uploaded textures (not framebuffer
   copies) and ge.frag divides the alpha back out where alpha comes from the
   texture. now opt-in, see below; ALJIBAXC_GPU_TEXTURE_FILTER=
   nearest still forces sharp textures.
   Trees and black outlines: CLOSED - the real PSP shows both (user checked
   on hardware); possible later enhancements.
   Saves (PSP/PPSSPP compatible): pk/ (PortableKit, MIT) provides AES,
   CMAC, the save-data encryption/hashes and PARAM.SFO. Loading decrypts when
   SAVEDATA_PARAMS names a mode and the stored file hash matches, or when
   the file is the buffer + 16 bytes; anything else loads as plaintext
   (DXC's older saves, saves decrypted with PC tools). Saving with the game's
   key (SceUtilitySavedataParam 0x5DC) encrypts, stores the file hash in
   SAVEDATA_FILE_LIST and signs PARAM.SFO; the mode follows the firmware /
   PPSSPP rule (secure version 1/2/3 -> mode 1/3/5, else SDK >= 4 -> 5,
   older -> 3; sceKernelSetCompiledSdkVersion is now recorded and logged).
   ALJIBAXC_SAVE_PLAIN=1 writes plaintext as before. Tests: tests/savedata_test
   (the HLE path: plain, encrypted, tool-decrypted, hash-less) and
   tests/savedata_crypto_test (FIPS-197, RFC 4493, round trips) pass.
   Import/export (PortableKit's save_transfer) comes with the settings menu.
   Regression fixed (user captures_7, Stage 0): premultiplied alpha made
   white outlines around background silhouettes - alpha-0 texels kept their
   colour (for colour-only draws), and where it is white, dividing the alpha
   back out brightened the edges. Since the dark fringes are the original
   hardware's look, premultiplication is now opt-in (ALJIBAXC_GPU_PREMULTIPLY=1);
   default renders equal the earlier ones. Explosion judder: world-move
   pairing now accepts only unambiguous pairs (nearest look-alike under half
   the distance of the next one, at most 64 units), so pieces of an explosion
   are no longer paired with a neighbour.
   Interpolation (user captures_8): explosions are swarms of ~200 alike quads
   (texture 0x09230840, fresh vertices each frame, some reusing an unrelated
   particle's scratch address); keys with more than 24 look-alikes are now
   left out of the nearness pairing and of vertex motion (30 fps paths, no
   shaking). Stage 1's hazy background: layers the game repositions itself
   (identity world matrix, vertices rewritten in place) were matched by
   address and blended by camera only, lagging half a step; matched pairs with
   identical identity world matrices now add their vertex centroid's motion
   (times t) to the transform.
   Stage 0 effects shaking left-right in hybrid 60 fps (user captures
   report_007/008): explosions, Death's orb and the water under the horses are
   drawn anew each frame (no partner), and Yakumo's renderer moves such draws
   with its camera estimate - the median motion of all matched draws, right
   for Monster Hunter (camera in every world matrix). In Stage 0's ride the
   camera is still and the scenery scrolls by its world matrices (96 units a
   frame; 1450 matched draws moved, 1180 stood still), so the estimate was the
   scroll and the effects, which ride with the carriage, were pushed about 12
   pixels back in each in-between frame. Draws without a partner now follow
   the change of their own view matrix only (none here: they stay put);
   ALJIBAXC_INTERP_FOLLOW_ESTIMATE=1 restores the estimate. The neighbour-median
   motion tried before is opt-in (ALJIBAXC_INTERP_NEIGHBOUR_MOTION=1) for the same
   reason. tests/core_match_dump prints the camera estimate, the matched
   draws by eye-space move, and with LIST_TEX=<hex> a texture's draws.
   Monster Hunter leftovers, step 1 done: namespace mhp3rd -> yk, environment
   variables MHP3RD_* -> ALJIBAXC_* (e.g. ALJIBAXC_TRACE_INTERPOLATION), game identity
   ULES00841 / Castlevania (the MH executable hashes removed), renderer data
   (pipeline cache, texture packs) in gpu/ next to the executable (fallback
   PSPRecomp/DraculaXChronicles), CMake ALJIBAXC_HAS_SDL. Renders unchanged.
   The 60 fps shake, found (user video, 60 fps capture): the scenery scrolls
   3.75 px a frame with a 7.25 / 0 pair (one frame skipped, the next shown
   twice) every 12 frames, while the game made a new frame every vblank (120 of
   120). At 30 fps the same hitches hardly show. Not the monitor's rate
   (also at 60 / 59.95 Hz). Cause: the game's vblanks (the presents) run on
   their own 59.94 Hz clock; in a window the compositor takes the latest
   present at each of its refreshes, and presents landing near a refresh
   boundary are sometimes in time and sometimes not. (A lock of the vblank
   clock to the display's refresh was tried and removed: the frame rate must
   not depend on the display or on Windows.)
   Actors' poses (game-side): func_00039360 animates an actor only in tick 1
   (tick 2 branches past it at 0x393D8 -> 0x39478), so in the extra frame
   bodies had moved but limbs had not: poses changed at 30 Hz. 0x39478 is now a
   host hook (PSPRECOMP_HOOKS, both build scripts; one AOT unit regenerates):
   actors passing it in tick 2 are recorded, and for the extra frame the host
   runs the animation part of func_00039360 once more with half the step
   (func_00021464(model, 0xFFFF, f12 = step / 2), then the bone / world
   updates) on the saved RAM, with model+0x54 bit 2 set so the time is not
   rounded to a whole key. The game computes the in-between pose itself; RAM
   is restored after the extra draw. ALJIBAXC_FPS60_REANIM=0: off;
   ALJIBAXC_FPS60_REANIM_ROUND=1: keep the rounding. "[reanim]" every 600 frames.
   run14 (ALJIBAXC_TRACE_REANIM): Richter (actor = TaskPlayer00 + 0x30) and the
   enemies are re-animated (motion time 15 -> 15.5), yet the drawn bones were
   identical to before, value for value. The extra list runs after the RAM
   restore, and only the main list was kept: the sub-lists it CALLs (skinned
   meshes, bone matrices as commands) and vertices the draw wrote were put back
   to tick 2's state. The list is now walked (list_reads in fps60.cpp) and every
   range it reads outside itself is kept across the restore too.
   ALJIBAXC_FPS60_KEEP_REFS=0: off; "[keep]" lines with ALJIBAXC_TRACE_REANIM.
   The VFPU random generator (vrndf1 etc., vfpu_ext.cpp) is host state, not
   RAM: the extra draw's rolls are undone with the restore, or the game logic
   rolls different numbers than at 30 fps. Found from the Stage 0 cutscene's
   early landing sound: an actor's idle timer (actor+0x214, random 60..90 from
   func_00092070, counted down in func_00068D08) ran out two pad reads early at
   60 fps and switched its motion (func_00069EB0). ALJIBAXC_FPS60_KEEP_RNG=1: off.
   (The landing sound playing twice in that cutscene is the original game's:
   it happens on PPSSPP and on a PSP too.)
   run15: the shake is gone in gameplay (extra frames 50% of the poses'
   motion). Left: in-game cutscenes still shake; dying enemies' fade flickers.
   Cutscene characters: func_00039360 only advances their time (flag 8, a1 =
   1) and other code poses them (func_00021464 with step 0, e.g. 0x1B6F20);
   they are now re-animated too (ALJIBAXC_FPS60_REANIM_TIMEONLY=0: not). Hook
   0x0883D47C (flag 4: not animated by func_00039360) lists such actors in the
   ALJIBAXC_TRACE_REANIM output.
   run16/16b/16c: the dying apes' fade flickers only when the in-between
   poses are shown (on: flicker; KEEP_REFS=0 or REANIM=0: none). Dying enemies
   have no weighted motion (all +0x40 = 0; other code moves their bones):
   re-posing them put the animation's pose back in the extra frame. Actors
   without a weighted motion are now left alone. Cutscenes shook less with
   REANIM=0: some actors were re-posed, others (flag 4, posed from a time a
   script sets) not. Those are now re-posed too, half way along the time step
   seen since the previous real frame (ALJIBAXC_FPS60_REANIM_SCRIPTED=0: not).
   F12 reports: only frames with a new picture are kept (120 consecutive game
   frames), and the write watch starts with the first click (it slowed the
   game to ~18 fps for the whole capture).
   run17 + captures: the cutscene's extra frames showed the camera far off
   the real frames around them: in cutscenes the game moves the camera in tick
   2 too, and the extra frame replaced that real view with one extrapolated
   from tick 1. A camera vector tick 2 changed is now kept ("[camera]" lines
   with ALJIBAXC_TRACE_REANIM). The dying ape's body was missing from every extra
   frame: dying actors (flags 0x400000 / 0x800000) are not re-posed. F12
   frame reads use host-cached memory (a full-resolution read from uncached
   memory took ~100 ms).
   run18 captures (consecutive frames now): the cutscene camera's extra
   frames moved ~0.85 px against ~4.7 px for the real ones: the camera moves
   50-100 units a frame there, past the fixed 64-unit "cut" limit, so the
   extra frame kept the previous view. A cut is now a jump much larger than
   the motion the frame before. Peeping Eye: its tail hung straight down in
   every extra frame (code moves the tail's bones after the animation). Each
   re-posed model is now evaluated once at its current time first; nodes that
   come out different from tick 2 are moved by other code and keep tick 2's
   matrices (ALJIBAXC_FPS60_CODE_BONES=0: off). Parked: dying enemies' and the rock
   golem's death animations still change pose at 30 Hz (not re-posed).
   run19: gameplay smooth, Peeping Eye fixed; cutscenes still judder. The
   script moves cutscene actors (cart, horses) once per real frame, in tick 1:
   in the extra frame they stood still while the camera moved on. Actors tick
   2 did not move but that moved since the previous real frame are put half
   way (+0x90, world rebuilt by func_00038BD0 / func_0002161C), and actors
   attached to another (+0x48) get their world rebuilt after the re-posing
   (ALJIBAXC_FPS60_ACTOR_POS=0: off).
   Testing: recomp/windows/test.ps1 records the controller (--record: the
   state at each sceCtrlReadBuffer call, with a fingerprint of Richter's
   position) and replays it (--replay, minimized unfocused window with
   --test-window, the host stops at the recording's end) from a copy of the
   memory stick and settings the recording started with. The judder meter
   (ALJIBAXC_JUDDER=1, always on with --replay; fps60.cpp) measures, from the game's
   state, which share of the motion from one real frame to the next each extra
   frame covers, for the camera, each actor's position and each pose: 50% is
   even; "[judder]" lines every 600 frames and a final table at exit.
   STAGE title wave: find_framebuffer_texture compared up to ~2000 guest words
   for each of ~900 strips that sample the screen (89% of the list time in a
   profile of report_001_1: 9.5 ms -> 2.4 ms per frame here). The comparison is
   now made once per target and "memory epoch" (bumped by a new or resumed
   display list, block transfers, write-backs, uploads) as a prefix count of
   changed words; renders identical on all 16 test dumps.
   run8: on-screen positions move evenly (eye-space x -7.0 every frame while
   walking); drawn poses came out 26% / 74% with the evening on (less even
   than without), so it is now opt-in (ALJIBAXC_FPS60_POSE_EVEN=1). Next: a 60 fps
   screen recording to see what moves unevenly.
   STAGE title (report_001_1): ~900 small pieces each sample the screen they
   draw on; each needed a copy (and a render pass break). A run of draws that
   draw into and sample the same target now reads one copy made at the run's
   start (ALJIBAXC_FB_COPY_IN_RUNS=1: a copy per piece; the title differs by a few
   pixels' shading), and partial copies are remembered until the target is
   drawn again (the haze's 120 strips: one copy).
   run7: the evening ran on nearly every tick-1 mesh (poses evened ~20000 of
   40000 per 2 s) and the user saw no change, so the bones may not be what
   looks jerky. ALJIBAXC_TRACE_POSE now logs the bones as drawn (after evening) and
   the eye-space position of the frame's first skinned mesh, to look at the
   on-screen motion. STAGE title wave (report missed it: loading screen): a
   draw sampling a target now copies only the rectangle it samples when that
   is under half the target, instead of the whole target per strip.
   Pose trace (run4-6, Stage 1): the extra frame's poses cover 33-34% of each
   two-frame step, A frames the rest, with the animation clocks read ahead
   0.5, 0.75 or not at all - the share comes from the game's tick 2 itself.
   Steps of 1/3 and 2/3 in turn are the shaking. YakumoVideo::smooth_pose now
   evens them out per mesh: the tick-1 frame is drawn at B(n-1) +
   y (A(n) - B(n-1)), y = 0.5 / (1 - share), share measured per mesh from the
   frames before (smoothed). ALJIBAXC_FPS60_POSE_EVEN=0: off.
   User test (run1/run2, report_000_3): pose smoothing had counted 0 meshes
   (ALJIBAXC_FPS60_POSE_SMOOTH=0 was still set in that session, most likely), and
   the re-animation saw 0 animation calls: the AOT code calls func_00021464
   directly, so a wrapper registered for it is never reached. The capture's
   three frame dumps show Richter's bones changing in every shown frame, with
   uneven steps (9.7 then 19.7): ALJIBAXC_TRACE_POSE=1 now logs, per shown frame,
   its role and how much the skinned meshes' bones moved, to see the real
   pattern before more work on poses.
   STAGE title wave (frame rate collapse, worse with the extra frame): draws
   sampling a target were given a fresh full copy of it whenever anything had
   been drawn there since the last copy - one full-resolution copy per wavy
   strip. Targets now keep the rectangle drawn since their copy, and a draw
   whose sampled texels lie outside it uses the copy as it is
   (ALJIBAXC_FB_COPY_EVERY_DRAW=1: as before). 16 dumps render identically.
   60 fps, extra game frame (now the default, fps60_mode=1; hybrid parked
   at the user's request): the game poses characters only in logic tick 1
   (func_00039360 skips its animation call when g_frame_substep != 0), so the
   tick-2 frame repeated the pose and Richter, enemies and bosses looked
   jerky while moving smoothly. Bones are model-local (the actor's position
   is in the GE world matrix: report_007 dumps, world t=(1350,260,0), bone 0
   identity), so the tick-1 frame now draws each skinned mesh with its bones
   averaged with the previous frame's (YakumoVideo::smooth_pose, through a
   new GeState bone hook; frame roles from fps60.cpp). Poses then change
   every frame, half a frame behind the motion. Only meshes whose tick-2 pose
   repeated tick 1's are averaged (one posed every tick is left alone), and
   bone moves over 48 units count as a cut. tests/core_pose_mid renders a dump
   with the averaged pose (1236 skinned meshes in Stage 0; poses in between,
   no broken meshes). ALJIBAXC_FPS60_POSE_SMOOTH=0: off. The [gpu] status line
   counts the poses smoothed.
   Disassembly note (capstone over BOOT.BIN): func_00022058 rounds the motion
   time to a whole frame unless model+0x54 bit 4 is set; func_00038414 sets
   it for every actor model (func_00021734), so the engine itself can pose at
   fractional times - the lead for game-side in-between poses.
   Stage 1 background judder (user report_002, F12 while it juddered):
   the heat haze copies the screen, scaled down, into the buffer at
   0x04154000 (one sprite sampling the displayed target) and draws it back
   over the scene in 120 wavy strips. In-between frames replay only the
   displayed target's draws, so the strips sampled the copy from a real frame
   and everything under the haze stood still between frames. Replay now
   draws such screen copies again from the blended picture (a per-slot
   screen_copy_target), and draws sampling the displayed target sample the
   blended picture as drawn so far. tests/core_interp_dump (two dumps
   alternated as game frames, ALJIBAXC_CHECK_REPLAY=1 FRAMES=152) replays the
   older frame at t=0 and compares: Stage 1 174153 / 154260 pixels differed
   before, 0 now; Stage 0 0 before and after. ALJIBAXC_INTERP_NO_SCREEN_COPIES=1
   turns it off. Also: a texture scroll that wraps (Stage 1's cloud layers,
   offset 0.9952 -> 0.0016) is blended instead of held for a frame.
   Exclusive fullscreen no longer minimizes itself when it loses focus
   (SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS=0): clicking the taskbar button
   brought it back only for a moment.
   Settings menu (goal 2): Esc or F1 (Back+Start or Guide on a gamepad)
   pauses the game and opens a menu drawn with Dear ImGui over it by the
   Vulkan renderer (menu.cpp): Display (window mode and size, 30/60 fps, 60
   fps mode), Graphics (render resolution, aspect, scaling filter, texture
   filtering, MMPX for 2D textures; new settings.ini keys screen_filter,
   aspect, upscale_2d) and Saves (the memory stick's saves from PARAM.SFO;
   import from a save folder, a SAVEDATA folder or a memory stick, with the
   replaced save kept in save-backups/; export to "AljibaXC saves <date>/PSP/
   SAVEDATA/..." for a PSP or PPSSPP; saves.cpp). Changes apply at once and
   are saved. The pause is taken out of the real-time clock
   (Kernel::skip_real_time), and buttons held when the menu closes reach the
   game only after release. Quit is in the menu (Esc no longer quits). The
   Vulkan renderer is now the default in a window; ALJIBAXC_GPU=0 runs the
   software one (and headless runs use it). tests/menu_preview.cpp draws the
   menu over a frame dump (ALJIBAXC_MENU_TAB=0..2, ALJIBAXC_CAPTURE_PRESENTS=N).
   Step 2 done: removed the HUD system (game_hud with hooks at that game's
   code addresses, hud_layout, hud_packets), the free camera and its view
   hook, lock-on, the Hide HUD / screenshot / frame-step binds, the
   renderer's own input layer (gamepads, keyboard and mouse bindings,
   presets, chords, touch controls and layouts, scripted input, the held
   frame for the on-screen keyboard), the audio focus sink, the glyph-atlas
   text redraw, the installer parts of user_data, and Yakumo's settings
   module (its own settings.ini; core/settings now holds only what the
   renderer reads, filled by the host). Window events now come from the
   host's event loop (SdlPlatform::event_observer -> VulkanRenderer::
   handle_event): size, display and safe-area changes, F3 for the
   performance overlay. User-facing strings say AljibaXC. Kept as generic:
   texture packs (PPSSPP format, textures/ULES00841), MMPX, the ImGui
   backend (for the settings menu). 16 frame dumps render byte-identical
   before and after.
   Rename: the ported renderer lives in recomp/host/core/ (namespace aljibaxc::core,
   environment variables ALJIBAXC_*, e.g. ALJIBAXC_TRACE_INTERPOLATION; build define
   ALJIBAXC_HAS_SDL; tests core_*.cpp). Renders unchanged.
   Regression fixed (cutscenes, Stage 0/1): Richter and other models shook -
   vertex motion was added to skinned draws, whose motion the skinning replay
   already interpolates. Both motion rules (vertex motion of matched pairs,
   nearness pairing of unmatched ones) now skip skinned draws and require a
   rigid move: the same extent in both frames and the first vertex moving
   like the centroid (DrawSummary first_*/extent_*), which also rejects
   explosion pieces that grow, shrink or are another particle.
   Effects shaking only in hybrid mode (user checks: not at 30 fps, not in
   extra-frame mode; captures_9: explosions, Death's orb, water under the
   horses): effect quads live in a particle pool - fixed vertex buffers per
   slot (0x097B...), identity world, a slot reused for a new particle when
   one dies. Yakumo pairs slot with slot; vertex motion then moved the new
   particle halfway from the dead one. Vertex motion now also requires that a
   pair's motion agrees with its group's median motion (same texture, vertex
   type, count; within 0.5 + 10 % of it): a background layer's quads move
   alike (the pan), particles and respawns do not. Groups of one keep it,
   groups of two only when still.
   Effects still shook (captures_bb7901): run offline with Yakumo's matcher
   (tests/core_match_dump.cpp: two consecutive dumps, partners of the draws
   at given points), Stage 0 is a ride - the scenery scrolls 96 units a frame
   through its world matrices and is matched and blended; the effect quads
   (texture 0x09230840, new each frame) stay unpaired and were drawn where
   the older frame had them, lagging half a step behind the scenery, then
   jumping each real frame. Unpaired, unskinned draws now take the median
   motion of the matched, unskinned draws within 256 world units (at least
   3; under 160 units): in the capture exactly the scroll, (-96, 0, 0).
   Bug reports: F12 with the Vulkan renderer records a clip, a frame log,
   frame dumps and the user's clicks (docs/BUG_REPORTS.md).
   Hybrid 60 fps with the Vulkan renderer: YakumoVideo reports 3D draws to
   the hybrid mode (note_drew_3d), so 3D screens run the game at 30 and
   Yakumo's own frame interpolation is switched on (set_frame_rate(Fps60) at
   framerate 60 / fps60_mode 0): a flip presents with its time, the other
   vblanks call present_due() for the in-between frame; 2D screens keep the
   extra game frame. Confirmed working in play.
   Stage-title ripple (user captures gedump_009-011, Stage 1 start): it is a
   full-screen feedback warp. After the emblem and particles, 721 2D triangle
   strips (prim 4, 4 vertices each, bilinear, tcc 0, vertex alpha 0x33/0x19,
   blend SRC_ALPHA/1-SRC_ALPHA) draw buffer 0x4000000 onto itself with texture
   coordinates 1-3 px off their positions, each reading the result of the
   ones before. Software renderer: those draws change 130469 of 130560 pixels.
   Vulkan: ~2 % of the pixels, in the left part only (core_render_dump with
   ALJIBAXC_SKIP_RANGE=2300:3020 vs all). Yakumo recognises the self-sampling
   (texture 0x4000000 in framebuffer 0x4000000) and refreshes the target copy
   when draw_serial changed (bumped per draw), so feedback should work; not
   the through-quad clamp (ALJIBAXC_NO_SPRITE_CLAMP changes nothing). To check
   next: the framebuffer copy's UV mapping for prim-4 through strips, whether
   the copy is refreshed per strip in practice, and the vertex alpha path.
   (These captures display 0x4088000 while drawing into 0x4000000: compare
   0x4000000.)
   Next: then shade mode 0x50,
   logic op 0x28, clamp for 3D draws, the settings/user-data location
   (Yakumo's renderer keeps its settings and pipeline cache in the SDL
   preference folder), and interpolation for the hybrid 60 fps mode.

### GPU renderer (first attempt, ALJIBAXC_GPU=1; to be replaced)
gpu_raster.cpp rasterises the renderer's job batches on the GPU through SDL3's
GPU API (Vulkan; SPIR-V shaders in host/shaders/, embedded as headers, so no
shader compiler is needed to build). The renderer still decodes, transforms,
lights and clips vertices and decodes textures; the GPU draws the screen-space
triangles and sprites with shaders for the PSP texture functions, colour
doubling, alpha test and clear mode, PSP blend factors mapped to GPU blend
states, 16-bit depth, scissor and write masks. The framebuffer alpha (the PSP
stencil) is only written by clears. Batches using anything not handled yet
(stencil, logic op, colour test, fog, doubled blend factors, abs blending,
non-8888 targets) fall back to the software rasteriser.
Residency: within a display list the GPU copies of framebuffers and depth
buffers are authoritative; VRAM is synchronised at the end of every list and
at presentation (download of the GPU-newer rows), the copies are marked stale
at the start of every list (the CPU may have written VRAM) and re-uploaded on
first use; inside a list, sync points are software fallback batches (sync
before, invalidate after), VRAM textures (sync of the texture's range) and
block transfers (sync source, invalidate destination); the interpolation
replay invalidates/syncs around its VRAM restores. GPU work is submitted
without waiting except at those points. Gameplay frames: 2-4 framebuffer
uploads and 4-9 downloads per frame (was one round trip per batch, 27-45).
Textures are re-uploaded by content serial (assigned whenever the renderer
decodes a texture or refreshes a VRAM texture) instead of hashing (hashing
cost 23 ms per gameplay frame). VRAM textures on the GPU: an 8888 texture inside a resident framebuffer copy
(same stride) is not downloaded: at that draw the render pass is ended, the
region is copied on the GPU into a scratch texture (everything drawn before
the draw, as the software path would read it) and the pass resumes; a batch
that must fall back to software reads such textures back first. Heat haze
(120 strips) and the menu glow (480 strips) now run without downloads (menu
frame: 368 downloads before, 6 now). Overlapping copies: framebuffer copies
are 512 rows but PSP buffers are 272 rows apart, so a copy can reach into the
next buffer (e.g. scene overflow below row 272); targets record their write
order, overlapping copies are downloaded oldest first, made stale before
another overlapping target is drawn, and stale uploads first bring
overlapping newer rows to VRAM (this fixed a missing HUD). Logic op COPY is
accepted; other logic ops fall back, syncing only the buffers the batch uses.
CLUT loads and other texture reads from VRAM sync the GPU copy first. Validated with Mesa's software Vulkan
driver (lavapipe) on 10 frame dumps (gameplay with composite effects, stage
intro, menus): at most 0.11 % of pixels differ by more than 24 levels (edge
rounding); typically one fallback batch per frame. `ALJIBAXC_GPU_SKIP=alpha,...`
sends draws using a feature to software (bisecting). Built when SDL3 is
available (ALJIBAXC_GPU_RASTER); otherwise a stub keeps the software path. The
SPIR-V shaders need SDL's Vulkan GPU backend: vcpkg.json requests
sdl3[vulkan] (vcpkg's SDL3 has no Vulkan by default, so on Windows only the
D3D12 backend existed and the GPU path silently fell back to software; the
startup line now states which renderer is active). A D3D12 path (shaders
translated to DXIL) would cover systems without Vulkan.

### Switching programs in one window (sceKernelLoadExec)
Rondo of Blood (PCE.ELF), Peke (PEKE.ELF) and the way back (BOOT.BIN) are
started with sceKernelLoadExec. Each still runs in a fresh process (a clean
machine: no threads, files, audio or memory left over), but the window no
longer closes and reopens: the running process starts the next one while its
own window still shows the last frame, the next one builds its window hidden
(ALJIBAXC_WINDOW_HIDDEN, read by the renderer at window creation), puts it where the
old one was (`--window-pos`, windowed mode) and in the same mode, shows it with
its first frame and, two frames later, creates the file named by `--handover`;
only then does the old window close. The old process then waits for the new
one, as before. `ALJIBAXC_NO_HANDOVER=1` goes back to closing first. A seamless
switch within one process (all host state reset in place) was considered: the
host keeps state in about 25 files' globals, so it is left for later.

### TEXTURES retired
GRAPHICS is RESOLUTION, SCALING, 2D TEXTURES, 3D TEXTURES. TEXTURES (nearest
filtering for every texture) duplicated the other two; settings.ini's
texture_filter is read as 0 (the game's own filtering) whatever it says, and the
overlay's combo is gone. `ALJIBAXC_GPU_TEXTURE_FILTER` still forces one for tests.

### Texture keys read the whole palette (Rondo of Blood's colours and fades)
The Vulkan renderer's texture cache keyed an indexed texture by its pixels and
the palette's first word only. PCE.ELF draws its screen as one CLUT8 picture
(512x256, stride 288, in video memory) twice, with the background's and the
sprites' 256-entry palettes, and fades or recolours by rewriting those
palettes; entry 0 rarely changes, so the first decode (often during a fade from
black) stayed: black where colour belongs, and no fades. The key now mixes
every entry the texture can reach, the palette's shift/mask/offset (also in the
per-list memo), and reads textures in video memory whole up to 512 KB (a
sample every 256 bytes saw only column 0 of that screen).
`ALJIBAXC_CLUT_KEY_FIRST_WORD=1` restores the old palette key.
Verified on six Rondo frame dumps (Konami logo, intro, title, stage) with
`tests/core_render_dump` `RENDER_STALE_CLUT=1` (the frame drawn with black
palettes, then as dumped, in one renderer): 6,837-301,586 wrong pixels before,
0 after; six main-game dumps render identically before and after. Not yet
seen in the game itself.

### Colour doubling (Vulkan renderer)
The GE's texture function register (0xC9) bit 16 doubles the fragment colour
after texturing. The software renderer did this; the Vulkan one ignored it.
Now ge_state decodes it and ge.frag applies it (texture function + 32;
ge_shaders.inc regenerated: only the three fragment shaders changed).
Rondo of Blood's frame dumps do not use it (its dark picture was the palette
key above), and the main game's dumps render the same with it.

### The overlay's shortcuts
The settings overlay (menu.cpp) stays, but Esc / F1 / Guide / Back+Start no
longer open it: the settings live in the game's OPTIONS (RECOMP SETTINGS) and
END GAME quits. `ALJIBAXC_OVERLAY=1` brings the shortcuts back. Esc does nothing
otherwise.

### The 60 fps modes
60 fps is the extra game frame only. The hybrid mode (below) is retired: its
menu choices (DISPLAY's 60 FPS MODE, the overlay's combo) and the F8 / F7 keys
that compared the two are gone, and settings.ini's fps60_mode is read as 1
whatever it says. Its code stays in the renderer, unreachable, for reference.

### Hybrid 60 fps (retired; was fps60_mode=0)
Frames with 3D are interpolated by the renderer (below); pure-2D screens (title,
menus) get the extra game frame instead, since there is nothing to interpolate:
fps60.cpp asks the renderer each frame whether 3D was drawn
(renderer_drew_3d_since_last_query). fps60_mode=1 uses the extra game frame
everywhere. Confirmed in game: gameplay smooth at 60 fps with interpolation
(the first in-game test missed two bugs: one pending image shared by both
buffers, overwritten before display, and the wrong buffer chosen as target;
now one image per buffer drawn). Known cost: the replay is rendered
synchronously, roughly doubling render time on the main thread.

### 60 fps by interpolation
The renderer interpolates between two real frames: each display list is
recorded (start GE state, VRAM, commands); when it ends, it is replayed into a
scratch copy of VRAM with every matched 3D draw's transforms (world, view,
projection, bones) blended half way towards the previous frame's matching draw
(paired by vertex/index address, vertex type and count, in order; rotations
re-normalised, no blending across a mirror flip or > 90 degrees). That image
is shown on the new frame's first vblank, the real frame on the second: one
vblank (~17 ms) of extra delay; the game itself runs exactly as at 30 fps (real
frames pixel-identical to the original). 2D (HUD, menus) and CPU-built vertices
(some particles) are not interpolated. Tested on a gameplay dump: 2413 of 2413
3D draws matched; with the camera moved, the in-between image differs from the
two real frames by 70898 / 70653 pixels (half way). `ALJIBAXC_TRACE_INTERP=1` logs
the match count. fps60_mode=1 keeps the experimental extra game frame (H1/H2
hooks); true 60 fps animation research continues there (docs/res_format.md).

### Recompilation settings (settings.ini) and 60 fps
Settings live in `settings.ini` (working directory, or `--settings <path>`),
written with defaults on first start and saved on every change; every program
(BOOT.BIN and the extras) reads the same file. Applied live:

| Setting | Values |
|---|---|
| framerate | 30 (original), 60: drawn after both logic ticks (AOT builds; F10 toggles) |
| window_scale / window_mode | 1-8 x 480x272 / windowed, borderless, exclusive fullscreen |
| vsync, output_filter | on/off; scaling to the window sharp or smooth (letterboxed) |
| texture_filter | as the game sets it, nearest, bilinear |
| anti_aliasing | off, post-process edge smoothing (softens 2D art slightly) |
| internal_res, anisotropic | stored; need the GPU renderer (not yet) |

**60 fps.** game_frame (0x29AF0) runs the logic at 60 Hz but draws after
the first tick only. Generator patch 04 (`PSPRECOMP_HOOKS`: intra-unit jumps
to listed addresses leave through the dispatcher; the unit's entry switch is
untouched, and `Runtime::lookup_function` is public) lets `fps60.cpp` hook
0x29C94 (present tick 1's list at once) and 0x29D94 (run the game's own draw
block 0x29BE0 again after tick 2 and submit it). That extra draw is made
side-effect free: the game's drawing code advances state too (menu flames,
the stage-select model's spin, buffer toggles), so user RAM (24 MiB) and the
scratchpad are saved before it and restored once its list is rendered (VRAM,
with the picture, is kept). The camera is updated only in tick 1;
func_0004C968 builds the view matrix by look-at from the eye (+0x00) and
target (+0x20) vectors (or their +0x480/+0x490 copies when flag 0x10000 at
+0x260 is set) into +0x1A0 (+0x1D0/+0x1D4 = its translation row, plus shake
offsets). For the extra draw those vectors are placed half way along their
motion (current + half the last frame's movement; a jump over 64 units is a
cut and keeps the current position). Earlier versions ran the camera update
again (overshoot: jitter) or set +0x1D0 (overwritten: camera at 30 fps).
The extra draw runs in an exclusive section (Kernel::begin_exclusive): no
other thread or interrupt runs until the RAM restore, because their writes
would be undone with the draw's. Without it the music thread (priority 16,
above the main thread) could run after the GE list's finish interrupt, read
the next part of the music stream and have that undone: corrupted Atrac
data at 60 fps. If the draw blocks anyway, the restore is skipped that frame.
**Lists run after a swap (the original pipeline).** A stage frame is drawn as
scene -> copy into an off-screen buffer (0x4154000) -> final composite (a
full-screen distortion sampling the copy) plus HUD. The game picks the
composite's target when it *builds* the list, for the buffer that will be
drawn after the next swap (the original runs a list at the start of the next
frame). Running lists before the swap put the scene into one buffer and the
composite/HUD into the other: the HUD flickered at 60 fps (seen in a 60 fps
dump: scene in 0x4088000, composite in 0x4000000; at 30 fps both 0x4000000).
Now H1 waits for vblank, swaps (showing the previous extra frame) and then
runs tick 1's list; H2 only builds the extra list (RAM restored except the
list buffer) and the next frame's start runs it after the end-of-frame swap.
The HUD carry-over below is no longer triggered.

**Particles.** A stage trace showed ~620 floats inside the effect manager
(object at 0x3B2AA4) advancing by exactly 1.0 per frame: 8-particle emitters
of 0x90-byte records (groups 0x4D0 apart), values including negatives, i.e.
particle positions (e.g. embers). For the extra frame every float there that
advanced by exactly 1.0 reads +0.5 (restored with RAM). `ALJIBAXC_FPS60_ANIM=0`
turns this off.

**Richter.** His animation frame counter is the float at +0x14C of his object
(TaskPlayer00): +1.0 per real frame, wrapping at the end of an animation
(idle 0..23), the only field that changes while walking (ALJIBAXC_TRACE_PLAYER).
Setting it to +0.5 for the extra frame (Richter and Maria, TaskPlayer01 vtbl
0x2ECB8C) made the animation *more* twitchy in a test: the game does not blend
keyframes on a fractional counter. Off by default (`ALJIBAXC_FPS60_PLAYER_ANIM=1`
to experiment). **Pose blending.** Characters use hardware skinning (a gameplay frame: 923
bone-matrix commands, 619 skinned draws with 8 weights). The extra list is
built with the characters' *next* animation frame (counter +1.0, only while an
animation runs); the renderer records each skinned draw's bone matrices in the
real frame (keyed by vertex/index address, vertex type, count, in order) and
draws each matching skinned draw of the extra frame with the average of both
sets (model space: position is unaffected), i.e. half way between the poses.
Tested on a gameplay dump: all 619 skinned draws matched; in play Richter
animates clearly smoother, without glitches. `ALJIBAXC_FPS60_POSE=0` turns it off;
`ALJIBAXC_TRACE_POSE=1` logs, every 15 extra frames, skinned draws seen / matched /
with a different pose, and Richter's counter (next pose applied or not).
A first version never cleared the recorded poses between frames (memory growth,
blending with older poses); fixed, with a multi-frame test. In play: all
skinned draws match, each with a different pose; next pose applied in ~89% of
frames (the rest: animation changes and loop restarts). Blended rotations are
re-normalised (no shrinking in fast motion) and the world matrix's rotation is
blended too (a backflip turns the whole body), keeping this frame's position;
no blending across a mirror flip (turning around) or more than ~90 degrees.
Still reported as "30 fps-like" in play. Bursts (F9) showed the real cause:
about one displayed image in four repeats the previous one (`+++=` pattern,
~45 new images per second) because a half-frame occasionally misses its vblank
and then waits a whole refresh; [perf] counts refreshes, so it still said 60.
**VRAM write tracking** (ge_soft.cpp) removes the main renderer stall: a VRAM
texture was re-read with a full flush on every draw (121 per stage frame: the
120 strips of the full-screen distortion sample the same off-screen copy);
now the GE's writes to VRAM are tracked (draw targets, transfers; invalidated
at list end, as the CPU may write VRAM between lists) and an unchanged texture
is read once and reused (3 reads, 118 reuses; all 30 test dumps pixel-identical).
With it, several bursts reach 59/59 new images, heavy scenes still drop some.
Writes are tracked as rectangles (draw job bounding boxes within the scissor,
transfer rectangles), and a texture is checked only where the draw samples it;
true feedback passes (a menu glow: 360 draws sampling their own target) still
re-read, as they must. **Asynchronous list ends:** at the end of a display list
its jobs go to the render threads and the game continues (the next tick's logic
overlaps rendering); wait_async() before anything depending on the result
(further rasterizing, texture decodes, VRAM texture reads, transfers, present,
frame-dump/state). `ALJIBAXC_GE_ASYNC=0` turns it off. Pixel-identical on all 30
test dumps with 4 render threads; full runs identical to the synchronous ones.
Burst analysis (standing Richter, Richter-coloured pixels only): the change
per image alternates big/small (e.g. 47, 17, 35, 10, 37 ...) with the small
steps at noise level: the in-between image lands next to one neighbour instead
of half way. Richter *is* skinned (130 weighted draws at his position, world
translation = his position), so blending applies; the open question is whether
the predicted next pose (counter + 1) is the pose the next real frame shows.
`ALJIBAXC_TRACE_POSE=1` now also reports that ("next-pose check").
Burst capture now keeps the 60 images in memory and writes the PNGs after the
burst: writing them during the burst slowed the measured frames (same scene on
the test machine: 57/59 new images vs 48/59), so earlier bursts understated the
frame rate. **F9** saves the next 60 displayed images
(`captures/burst_NNN/`) to measure the motion image by image (`ALJIBAXC_BURST_AT=<frame>`
starts a burst automatically). Earlier search: not among regularly stepping values (it wraps). `ALJIBAXC_TRACE_PLAYER=1` logs the changes in
his object (TaskPlayer00, vtbl 0x2ECB38, 0x690 bytes; Player_update 0x82994,
Player_draw 0x83394) over 8 consecutive real frames every ~2 s, as 32-bit,
2x16-bit and float, plus its pointer-like fields.

**Draw-advanced animations.** Some animations (Richter's moves, the menu
torches) advance in the drawing code; with the extra draw undone they update
at 30 fps while positions update at 60, so Richter seems to shake. Next step:
find those timers and advance them half a step per draw.
`ALJIBAXC_FPS60_TRACE_DIRTY=1` logs every ~2 s the 32-bit values the extra draw
changed (`[dirty]`) and the values that change by small steps from one real
frame to the next (`[step]`), both without the display-list buffers and the
stack (e.g. on the main menu 0x08C8A60C, +1 per draw: the torch animation).
The extra draw also resets several "drawn" flags (1 -> 0), e.g. 0x08BFED1C.

**Copy-on-write snapshot** (`cow_snapshot.cpp`). Saving and restoring all
24 MiB of user RAM around the extra draw cost 3-8 ms per frame on the test
machine. Instead the range is made read-only (mprotect / VirtualProtect); the
first write to a page faults, the handler saves that page and unprotects it,
and only those pages are restored. Same frames as the full copy (61 of 61 on
the main menu, where the draw has side effects), 0.4-0.5 ms per frame. The
host RAM pointer is taken from the compiled code's fast-path view and
verified; `ALJIBAXC_FPS60_FULLCOPY=1` forces the full copy. The `[perf]` line
shows this cost as `60fps-copy`; `ALJIBAXC_FPS60_HUD=0` turns off the HUD
carry-over (diagnostics).

**HUD carry-over** (superseded by running lists after a swap). In scrolling rooms the extra frames lacked the HUD (the
game queues it once per frame; the first draw consumes it). The renderer
keeps a real frame's trailing 2D layer (the 2D draws after its last 3D draw:
14 of 17 2D draws in a gameplay frame; scene 2D draws come earlier), and
an extra frame with a smaller trailing 2D layer gets it drawn on top,
re-targeted to its buffer (ge_soft.cpp, set_frame_role). Tested on five
gameplay dumps: with the HUD layer removed, the carry-over restores the
frame exactly (0 pixels differ). The extra draw also runs with
g_frame_substep (0x2EE488) at 0, as every original draw does.
`ALJIBAXC_FPS60_CAMERA=0` disables the camera interpolation, `ALJIBAXC_TRACE_HUD=1`
logs the carry-over decisions (diagnostics). Known limits: animations advanced by the drawing code (Richter's flips) now
update at 30 fps at 60 fps (before the restore they ran at double speed);
smoothing them needs their timers identified. 0xF4/0xF8/0xFC are FOV/near/far.
Verified on
the animated title: a new image every frame, and every other frame
pixel-identical to the original 30 fps output. `build_windows.ps1 -Aot`
generates BOOT.BIN with these hooks.

Front-end tracking (`frontend.cpp`): TaskOpening (vtbl 0x2EC510) and
TaskTitle (vtbl 0x2EC7A8, the MAIN MENU at state 4), state at +0x30;
`ALJIBAXC_TRACE_OPENING=1` logs both. Groundwork for the native RECOMP SETTINGS menu.

### RECOMP SETTINGS in the game's OPTIONS, END GAME on its title menu (native_menu.cpp)

The recompilation's settings live in the game's own OPTIONS screen (title screen
-> OPTIONS), drawn by the game's own code with its own textures and sounds; no
overlay. That screen (TaskOpening states 0x258-0x25C; logic func_0003BDC4,
drawing func_00041388) spaces its bars 34 px apart (y 52, 86, 120, 154) with EXIT
at 228, and its drawing code already treats EXIT as entry 5: the EU build dropped
entry 4 (the JP/US LANGUAGE option). RECOMP SETTINGS takes that slot, and its
screens are the same screen with other labels and other actions:
- RECOMP SETTINGS: CHEATS (INFINITE HEALTH, INFINITE HEARTS), DISPLAY, GRAPHICS, SAVES,
  RESTORE DEFAULTS (YES / NO);
- DISPLAY: window mode, window size (windowed only), frame rate, 60 fps mode (at
  60 only), aspect ratio; GRAPHICS: resolution, scaling, textures, 2D textures:
  left/right or confirm change the value, applied and saved at once. These two
  screens look like VOICE LANGUAGE: its label + value plate (0x40D40, drawn from
  the same bar calls, 0x36 px left), the name and the value in 158 px boxes at
  x 0x62 and 0x113, and its red arrows (0xBC930) round the chosen value, kicked
  out on left/right and animated as the game does;
- GRAPHICS also has 3D TEXTURES: ORIGINAL (as the game filters them) or SHARP
  (the renderer's sharp bilinear, as for 2D: each texel stays square at any
  resolution); 2D TEXTURES reads ORIGINAL / SHARP (MMPX). On DISPLAY and GRAPHICS
  the light sits at the plate's left end, as on VOICE LANGUAGE;
- KEY CONFIG -> CONTROL METHOD gets a third choice, ANALOG + BUTTONS (hooks
  0x3F438 init, 0x3F62C left/right over three, 0x3F550/0x3F5AC set, 0x49028 draw):
  the game stays on DIRECTIONAL BUTTONS and the host adds the stick to the
  directional buttons (settings control_both; the stick read as the game's
  ANALOG STICK mode reads it, 0x21DA64). Its label is built in that screen's font
  (key_c00 rows 15-17, row 14 while shown) and its description is the analog one
  (key_c02 rows 0-63, while chosen) with one line rewritten in the description's
  own letters, e.g. "Use both control methods / for character / and menu options.";
- SAVES: IMPORT and EXPORT open the system's folder dialog (SDL3: Windows,
  Linux, Android), ERASE moves the game's saves to save-backups (YES / NO).
EXIT or the back button goes back one screen.

Hooks (32, in both build scripts' list; the AOT code is regenerated when it changes):
- logic: 0x3E058 light target, 0x3E0EC confirm, 0x3E12C OPTIONS' EXIT,
  0x3E154 back, 0x3E19C left/right (and sounds after the folder dialog),
  0x3E1D8 cursor (skips entries a screen does not have), 0x3E23C after the
  fade-out (opens the entry or our next screen, then the game fades back in);
- drawing: bars 0-3 in each of the three passes (skipped for missing entries),
  entry 4's bar in each pass (0x442B8, 0x4486C, 0x44BE8: the game's bar
  function 0x3FB50 with the same light/flame rules), 0x44C88 our screens'
  labels (the game's sprite function 0x301C8), 0x44DF0 RECOMP SETTINGS on OPTIONS;
- title menu: 0x4240C draws START GAME .. OPTIONS and END GAME (the same sizes
  and fade as the game: selected 256x14, others 220x12 at alpha 0x78; five
  entries sit 6 px higher), 0x3D014 cursor, 0x3D0BC END GAME closes the game.
Sounds: the title bank (setitle) through the game's 0x7E0F4: 1 confirm, 2 back,
3 not possible, 4 cursor/value.

All labels are pictures in the game, so new words are built from its own
letters: `tools/menu_font` cuts the label textures (key_c00, menu01 of each
language; digits and ? ! from the name-entry font menu04; the title font press00)
and writes `host/native_menu_glyphs.inc` (coordinates only, plus the labels per
language). Each letter keeps only its own strokes (the cells can hold bits of
the next letter or line); clear pixels stay the texture's clear colour. At run
time the host reads those textures from the disc, composes
the words and writes them into rows of the label textures in guest memory that
the screen does not use, in every copy (the resource file in RAM and the GPU's
copy in VRAM): key_c00 row 12 (VOICE LANGUAGE's LANGUAGE; OFF on its right
kept) on OPTIONS only (the original goes back before any of OPTIONS' own screens
opens), rows 0-3, 5, 6 (names) and 7-10, 13 (values) on our screens (the
originals are put back on OPTIONS), press00 row 5
(empty) for END GAME. The title font has no Q or X, so END GAME is "END GAME"
(fr SORTIR, ge ENDE, it TERMINA, sp SALIR). Language follows the PSP system
language (jp: English, like the game's own menus). ALJIBAXC_NATIVE_MENU=0: off.

The save messages (gl_pack.res save00) no longer mention the Memory Stick: the
start-up notice (rows 0-71, drawn at 0x41704) and "not enough space" (rows
72-113) are rebuilt from each language's own message font (cut by
tools/menu_font savecut.py; texts in savetext.py, "=y" keeps an original line),
e.g. "This game has an autosave feature. / Do not close the game while it is
saving." Done from native_menu_poll as soon as gl_pack.res is in memory (no
hook). Japanese keeps the original for now.

### Save folders like a PSP
A save now writes the full PSP folder: the data file, PARAM.SFO (CATEGORY,
PARENTAL_LEVEL, SAVEDATA_DETAIL/DIRECTORY/FILE_LIST/PARAMS/TITLE, TITLE from the
game's SFO parameters) and the files the game passes in (ICON0.PNG, PIC1.PNG,
and ICON1.PMF/SND0.AT3 when given). Saves stay unencrypted.
This game passes a save key (BOOT.BIN 0x27CDE8:
01020304050607080900010203040506), so a real PSP's DRACULA.BIN is encrypted by
the firmware (16-byte header, 0x20AE0 bytes instead of 0x20AD0). Such a file is
detected on load and reported (result 0x80110306 plus a message); decrypt it
with a PSP save decrypter and that key first. Test: tests/savedata_test.cpp.

### sceKernelLoadExec (Rondo of Blood, Symphony of the Night, Peke)
BOOT.BIN starts the extras with sceKernelLoadExec: res/pce/PCE.ELF (Rondo of
Blood), res/ps/PS.ELF (Symphony of the Night), res/peke/PEKE.ELF. The host used
to stop there. Now it restarts itself for the new program (a clean machine) with
`--exec <disc path> [--exec-args <hex>]`: the ELF is read from the disc, the
LoadExec argument block becomes the main thread's argument, and returning to
the menu (LoadExec of SYSDIR/EBOOT.BIN) boots BOOT.BIN again. BOOT.BIN's AOT
code is registered only for BOOT.BIN; other programs run in the interpreter
until they get their own AOT set (psp_recomp `--prefix`). Tested with an
injected request (`ALJIBAXC_TEST_LOADEXEC=<frame>:<path>`).
The extra ELFs are fixed-address executables (ET_EXEC); PCE.ELF loads and runs
(Rondo of Blood plays; returning to the menu works). PS.ELF (Symphony of the
Night) has one loadable segment and 181 empty program headers describing its
overlays, which it loads itself from res/ps/PSPBIN (dra.bin at 0x090DC980...);
it runs in the interpreter (no AOT set yet).

#### Symphony of the Night (PS.ELF)
It stopped on a black screen: its main loop (dra.bin 0x090F5520) waits, with
sceKernelDelayThreadCB(1), for a flag that its VBLANK sub-interrupt handler
clears, and the host had no sub-interrupts. Added, with the other imports it
used and the host lacked:
- `sceKernelRegisterSubIntrHandler` / `Release` / `Enable` / `DisableSubIntr`:
  handlers of interrupt 30 (VBLANK) run on the interrupt thread at each vblank
  (arguments: sub-interrupt number, handler argument).
- `sceCtrlPeekBufferPositive`, `sceIoGetstat`, `sceKernelPollEventFlag`,
  `sceKernelExitDeleteThread`, `sceKernelSleepThread`,
  `sceKernelIcacheInvalidateAll` (nothing to drop: the interpreter decodes
  from memory), `sceKernelPowerLock`/`Unlock`, `sceKernelVolatileMemUnlock`,
  `sceUmdGetDriveStat`, `sceUmdCancelWaitDriveStat`,
  `sceAtracGetBufferInfoForResetting`, `sceAtracResetPlayPosition`,
  `sceAtracGetOutputChannel`, `sceMpegAvcDecodeDetail`, `sceMpegAvcDecodeFlush`.
- The GE colour test (CTE 0x27; CTST 0xD8, CREF 0xD9, CMSK 0xDA), in both
  renderers: the fragment's RGB, masked, against a reference (never / always /
  equal / not equal). The PlayStation emulation draws everything with "not
  equal to black" (the PS1's transparent colour); without it black boxes
  covered the title, menus and stages. Vulkan: `viewport.w` bit 4, its
  parameters in `view_z` (fogged draws, which use `view_z`, skip it).
- Sharp pixels as for Rondo (`set_sharp_program`): the game samples its
  sprites and the stretched 256-wide picture bilinearly, which blurs them at
  any render resolution.
Checked with an image of res/ps on Linux: title, menus, name entry, the
prologue's text and loading screens, and Richter's stage, in both renderers.

Movies (res/ps/MOVIE/*.pmf, through sceMpeg): the game sizes the picture from
`sceMpegAvcDecodeDetail` (+0 result, +4 frames decoded, +8 width, +12 height,
+16..+28 crop, +32 frame status). The host wrote 480x272 at the crop offsets
and left the width and height 0, so the movies came out as one smeared colour.

Points and lines: the Vulkan renderer drew neither (`expand()` returned false).
Dracula's teleport flash in the prologue is a column of vertical lines drawn
additively in grey-to-white. Through-mode points, lines and line strips are now
quads one PSP pixel thick (x-major lines one pixel tall, y-major one pixel
wide, the last pixel left out as the GE does). 3D points and lines are still
not drawn. The software renderer already drew them.

Framebuffer write-back: some effects (Dracula's vortex after his first form,
the portrait after his second) copy parts of the PlayStation framebuffer (VRAM
0x040EC000/0x040EC200, 5551) with the CPU into texture pages. The Vulkan
renderer keeps what it draws on the GPU, so the CPU copied stale bytes and the
pieces came out as coloured noise. For PS.ELF, at every flip
`write_back_drawn_targets` writes each VRAM framebuffer drawn that frame (other
than the one shown, which `write_back_frame` handles) back to guest memory,
only inside the area drawn, waiting for the GPU once. `ALJIBAXC_NO_TARGET_WRITEBACK=1`
turns it off.

The HLE trace (`ALJIBAXC_TRACE_HLE`) prints the path for `sceIoOpen*`, `sceIoGetstat`
and `sceIoDopen`.

Music and voices stopping (the castle hall's music, Death's dialogue waiting
for its voice): every track and voice clip plays on a new "at3 thread 0" with
a 64 KB stack, ended with `sceKernelExitThread` and deleted by the main thread
with `sceKernelDeleteThread`; the stage loader's BACKREADL threads (4 KB) the
same way. `delete_thread` did not give the stack back (only ExitDeleteThread
did), and SotN leaves under 0.5 MB free: after a few minutes
`sceKernelCreateThread` failed and no further track started. DeleteThread now
frees the stack; a failed CreateThread is logged (`[kernel] ... FAILED`), and
the kernel status line shows the free memory.

#### Symphony of the Night's compiled code (PS.ELF and its overlays)
In the interpreter SotN took 8-14 ms of game code per frame in ordinary play
and 38 ms when a giant wolf dies (25 fps). PS.ELF is small: almost all of the
game is in overlays it loads itself (res/ps/PSPBIN/*.bin, the same files also
inside the PACK archives) into six fixed slots:

| slot | overlays |
|---|---|
| 0x090DC980 | dra (the engine) |
| 0x09237680 | sel, st0, the 50 stages (no0, rno0, ...) and bosses (bo0, rbo0, ...) |
| 0x092A6200 | ric, maria, arc_f (the player) |
| 0x092E7600 | tt_000..006 (familiars) |
| 0x092F2E00 / 0x092F6C00 | w0_000..058 / w1_000..058 (the two weapon slots) |

Each overlay starts with a 0x80-byte "MWo3" header: word 2 the load address,
word 3 the code size (code from load + 0x80), the file name at 0x20; the
layout agrees with sotn-decomp's splat configs for this release (pspeu, same
SHA-1s). `tools/sotn/sotn_overlays` wraps each overlay in an ELF (one PT_LOAD
for the file, a `.text` section over the code only) and writes
`sotn_overlays.inc`: slot, code range and FNV-1a hash of the code per overlay.
The build scripts (`-Aot` with the disc image) run psp_recomp on PS.ELF
(`--prefix ps_main`) and on every overlay (`--prefix ps_<name>`) into
deps/aot_ps (about 8 MB of code, 470 units: the first AOT build takes a while;
later builds reuse it while PS.ELF, the overlays and the tools are unchanged).

At run time (sotn_overlays.cpp) PS.ELF's code is registered at start; after
every overlay load the game calls `sceKernelIcacheInvalidateAll`, and then each
slot's header names the overlay there, its code hash confirms the bytes, and the
slot's previous compiled code is unregistered and the new overlay's registered
(`Runtime::unregister_functions`, as the framework intends for overlays). An
overlay without matching compiled code runs in the interpreter (logged).
`ALJIBAXC_SOTN_NO_OVERLAY_AOT=1` keeps only PS.ELF compiled, `ALJIBAXC_SOTN_INTERPRET=1`
interprets everything, `ALJIBAXC_TRACE_OVERLAYS=1` logs every switch.


#### AOT for the extra programs
psp_recomp `--prefix pce` / `--prefix peke` generate independent sets
(`pce_unit_*`, `register_pce_functions`); CMake links each found in
`ALJIBAXC_AOT_<NAME>_DIR` and the host registers the running program's set.
`build_windows.ps1 -Aot -Iso` copies PCE.ELF/PEKE.ELF from the disc and
generates them (98 units for PCE.ELF). Verified: PCE.ELF runs from compiled
code with frames identical to the interpreter.

#### Audio semantics for polling emulators
`sceAudioOutputPanned`/`sceAudioOutput` (non-blocking) now return busy
(0x80260002) while the channel has more than one block pending (real device:
more than ~93 ms queued), and `sceAudioGetChannelRestLength` returns the
samples still to play (device queue, or a per-channel playback model). Before,
non-blocking outputs were always accepted, so an audio thread could queue a
whole track at once and anything synchronised with it waited until the music
had played (Rondo of Blood's opening: music over a black screen, then the
animation in silence). Main-game movie audio re-verified: no gaps.

#### Async file IO takes time (Rondo of Blood's opening, the second cause)
`sceIoOpenAsync`/`sceIoReadAsync`/`sceIoLseekAsync` used to complete at once.
Rondo's CD-DA player (an ATRAC3 thread, priority 16, above the emulator's 64)
switches tracks through a state machine (open, seek, read 256 KB, then state
0xF "playing" at 0x09728FF4), one step a tick, moving on when
`sceIoPollAsync` says the operation is done. The emulator's "play and wait"
BIOS call (0x8824948, library 0x8983844) requests the track and loops on
`is_playing` with a vblank wait: the first check sees the old track still
playing; after the vblank, on a PSP, the UMD is still reading the new track, the
check fails and the call returns, so the animation runs with the music. With
instant IO the switch finished within the frame and the call waited the whole
63 s track over a frozen picture. Async operations now complete after a delay:
0.5 ms plus the read at 32 MB/s, and for PCE.ELF UMD timing, 10 ms plus the read
at 1.4 MB/s (the 256 KB read takes ~190 ms, about 12 frames). `sceIoPollAsync`
returns 1 (busy) until then and `sceIoWaitAsync` blocks until then.
`ALJIBAXC_IO_ASYNC_INSTANT=1` restores instant completion; `ALJIBAXC_IO_ASYNC_UMD=1/0`
forces UMD timing on/off.

#### Music stopping midway (Atrac stream underrun)
When the stream buffer runs dry, `sceAtracDecodeData` must return
SCE_ERROR_ATRAC_BUFFER_IS_EMPTY (0x80630023): the data is late, not bad. The
host returned 0x80630014 (BAD_ALIGNMENT). Rondo of Blood's player (0x8984860)
accepts 0x80630023 and ALL_DATA_DECODED, and on any other error sets its state
to 0xE and stops the track, so one late read (a host stall, the player catching
up afterwards) silenced the music until the next track. BOOT.BIN only checks
0x80630024 and 0x80630022, so the main game is unaffected. PPSSPP had the same
symptom (issue 11091).

#### WALLPAPER TYPE 7 and DISPLAY SIZE's SOTN SIZE (settings.ini, not the save)

OPTIONS > WALLPAPER keeps its choices in settings.ini (`[game]`), so a save
file stays exactly as the game writes it (valid on a PSP or another
emulator) and can be exported and imported freely:

- `wallpaper=1-7`: TYPE 1-6 are the game's pictures, TYPE 7 is none (black
  round the picture). The game reads and writes the type only through two
  small functions (0x2C468 / 0x2C474 in BOOT.BIN): hooked, they use
  settings.ini; the save still gets TYPE 1-6, and keeps the last of those when
  TYPE 7 is chosen. `0` (a new settings.ini) takes the save's type once. The
  WALLPAPER and DISPLAY SIZE previews draw the first wallpaper in black for
  TYPE 7.
- `sotn_size=0-2`: SOTN SIZE, a second row on the DISPLAY SIZE screen
  (between DISPLAY SIZE and EXIT; up/down goes DISPLAY SIZE, SOTN SIZE, EXIT;
  left/right or confirm changes it). Symphony of the Night in FULL display
  size draws its menus 4:3 (362x272) but play itself wider (418x272):
  ORIGINAL keeps that, 4:3 draws both 362 wide and 3:2 both 418 wide (the
  wallpaper's opening, which the movies fill; 418:272 is about 3:2). PERFECT display size (320x240) is the
  same width everywhere already and is left alone.
  The movies (the start's logo too) have their own size in the player's draw
  at 0x089140DC, 418x272 in FULL and 369x240 in PERFECT: 4:3 makes them 362
  and 320 wide, ORIGINAL and 3:2 leave them.

- `infinite_health=0/1`: CHEATS (RECOMP SETTINGS' first entry), the
  first cheat: a cheat for testing stages and bosses. In the main game
  the player's health, a byte at 0x08BF9A28 (func_00050CFC), is refilled to
  the maximum (the player's status, pointer at 0x08AF2950, +0x13C) once it has
  stayed put for 8 vblanks after a hit; the health bar (+0x138) follows it a
  step a frame. Four drops in a row are the stage's end counting the health
  into the score (the no-damage bonus): it is left alone until it has stayed
  put for 2 s (refilling it made the count go on for ever). A hit that takes
  all of it within one frame, or a fall, still ends the life.
- `infinite_hearts=0/1`: CHEATS' second entry. In the main game the hearts, the
  byte two after the health (0x08BF9A2A), are kept at 99.
- `unlock_games=0/1`: CHEATS' third entry. Puts 0x80 in the main game's three "extra unlocked"
  bytes (save +0x10, 0x08B7412C) where they are 0; the game's own unlocks are 1. The save written
  to disk gets 0 in its place (hle_system.cpp), so nothing is unlocked for good.

- `voice_rob=0/1`, `voice_sotn=0/1`: VOICE LANGUAGE (OPTIONS' fourth entry) is
  the recompilation's screen: DXC, ROB and SOTN, each ENGLISH or JAPANESE. The
  three programs share one save, and the game's own choice (the save's byte
  +0x25, 0x08B74141 in BOOT.BIN's RAM: 1 English, 0 Japanese) is what DXC's row
  shows and changes (the game saves it as before). Rondo of Blood and Symphony
  of the Night take their voices from that byte when they load the save (into
  0x096E607D / 0x08DED061: Rondo's SE bank jp/se/_SE_ALL.BIN or
  eng/se/_SE_ALL_E.BIN and its bgm folder; SotN's sound/ or snd_e/ voices and
  PACK/ or PACK_E/), so while one of them runs the save it loads carries its
  own row's choice there, and what it saves gets DXC's back (hle_system.cpp).
  Their menus and text stay in the system language.

In Symphony of the Night (sotn_options.cpp): GetDxCWallpaperIndex (0x08932768)
answers settings.ini's type, LoadWallpaper (0x08919E6C) loads nothing for
TYPE 7 (the game then draws black), and PutDispEnv (0x0891D68C), which sizes
the picture, is the game's own logic in C++ with SOTN SIZE's widths (only when
SOTN SIZE is not ORIGINAL). Addresses and names from PS.ELF and the
sotn-decomp project's main_psp. The original Rondo of Blood and the bonus
game read the save's type (TYPE 1-6) for now.

#### Symphony of the Night's music volume

The music is quiet next to the voices and sound effects, so it is raised to
120% by default (settings.ini `[audio] sotn_music_volume`, 0-200; 100 is the
original). Music and voices both play through Atrac, so they are told apart by
file name: the music tracks are `PS_*.at3` (the voices are named like
`wats1e.at3`), and sound effects play through SAS. hle_io.cpp remembers which
file's start was read into each guest buffer (`io_file_read_into`), and
sceAtracSetData* looks up the buffer it is given; a music track logs
`[atrac] id N: ps_name.at3 is music (volume 120%)`. sceAtracDecodeData scales
those tracks only; above 3/4 of full scale the peaks are eased into the
remaining headroom instead of clipping. Rondo of Blood and the other programs
have no `PS_*.at3` files and are unchanged.

#### Sharp pixels for Rondo of Blood
PCE.ELF draws the PC Engine picture (256x224) into a buffer and stretches it to
362x272 with bilinear filtering, which blurs the pixel art. When the program
is PCE.ELF, every textured draw is sampled sharp bilinear (`sharp_all`, the
same shader as the 2D interface's sharp textures): each pixel stays square at
any resolution and only its edge is blended. `ALJIBAXC_PCE_SMOOTH=1` keeps the
game's filtering. For the sharpest result also set SCALING to SHARP.

### Lit alpha (dying enemies fade out)
A lit vertex's alpha is material ambient alpha (vertex alpha with material
update bit 0, else 0x58) x global ambient alpha (0x5D) / 255; lights add to RGB
only. The renderer ignored 0x5D. Dying enemies are drawn lit with global
ambient colour 0 (black) and ambient alpha falling (0x7F in the dump), so they
stayed opaque black instead of fading. Verified on the dump: only the enemy's
867 pixels change, now 50% transparent.

### Movie end and music loop points
- **Movie ends by itself.** The player ends when the file is read and
  `sceMpegRingbufferAvailableSize` reports the ring completely free (0x780).
  Ring occupancy now counts consumption up to the furthest stream position
  (packets are copied out of the ring per stream on the PSP), a stream with
  nothing queued counts as consumed up to everything demuxed, and resync-skipped
  bytes count as consumed. The game continues after the movie (opens pl00pack).
- **Loop points.** smpl loop points are raw positions including the encoder
  delay (fact offset + 368 for Atrac3plus, 69 for Atrac3; PPSSPP's
  GetSoundSample subtracts the same). They were used as output positions, so a
  loop ending at the track's last sample lay beyond the end: the decoder
  reported "all data decoded" and the game (func_0007F690, state 0x10) ended the
  track instead of looping. Now: one coordinate system (output = raw - lead) for
  loop points, seeking and the initial skip; loop end clamped to the track end.
  `sceAtracSetLoopNum` returns 0x80630021 for files without loop information.

### Music looping (decoder pre-roll)
On a loop jump the decoder is reset; Atrac overlaps each frame with the
previous one, so the first frame after a reset decodes wrongly (a glitch at
every loop seam). `seek_sample` now pre-rolls: decodes one frame before the
target and drops it. Loop tests still land exactly on the loop-start sample.
Open: confirm the coordinate system of smpl loop points (with or without the
encoder delay) against a real game music file.

### Audio pacing and the movie-audio investigation
- **Blocking audio output is now paced by the device queue** (real-time mode):
  `sceAudioOutput*Blocking` returns once the channel's SDL queue has drained
  back to ~93 ms (4096 frames), so production follows playback exactly instead
  of drifting against the host clock. The old per-channel pause/resume logic
  (any channel could pause the whole device) is removed. Real-time test: 50.1 s
  of audio for 50 s of game time.
- **AU lookup by timestamp:** `sceMpegAtracDecode`/`sceMpegAvcDecode` decode the
  access unit the game's AU structure names (robust to prefetching).
- **Movie audio:** fixed, see "Movie audio fixed: NULL blocking outputs".
- Diagnostics: `ALJIBAXC_TRACE_AUDIO=1` (audio outputs, movie decodes, sleeps),
  `ALJIBAXC_TRACE_WAITS=1` (every blocking wait), `ALJIBAXC_TRACE_HLE=1` (every system
  call, interpreter builds); `--press` now also works with the window.

### Frame pacing (real-time clock)
- Waiting for the next vblank used a plain `sleep_for`. Windows' default timer
  resolution is ~15.6 ms, so short sleeps overshot and the game missed vblanks
  (a whole frame each, at 30 fps). Now: 1 ms timer resolution on Windows
  (`timeBeginPeriod(1)`) and a precise wait (sleep until ~1.5 ms before the
  target, then yield). Test: 600 frames in 10.06 s, steady 60 presents/s.
- The readout (window title, and `[perf]` lines in the console every ~2 s)
  splits each presented frame into game code, rendering, presenting and idle
  time; at full speed the four add up to 16.7 ms.

### Windows AOT notes
- `AljibaXC.exe` is linked with a 64 MiB stack (`/STACK:67108864`, as PSPRecomp's
  own host does): generated code calls between units natively.
- `crash_win.cpp` reports fatal exceptions (`[host] crash: exception 0x... at
  ...`, with stack overflow / access violation named) instead of a silent exit.
- `[interpreter] no recompiled function at 0x08AEF33C` at start-up is expected:
  the game's static-constructor code lives in the data section, which is not
  recompiled, so the interpreter runs it.

### Renderer test
`tests/ge_test.cpp` draws a synthetic scene: clear, Gouraud triangle,
CLUT4-textured sprite, alpha-blended sprite, and two intersecting 3D triangles
through the projection path with depth testing. The output matches.

### Known gaps / next steps
- **Calling guest code from HLE:** `Kernel::call_guest(ctx, func, args, cont)`
  runs a guest function and resumes the system call in `cont` when it returns
  (used by the movie ring buffer).
- **Disc sectors: done.** With `--iso`, the index the game builds holds the
  real sectors (verified: a test image with the three packs gave sectors 28,
  763 and 1845 in the game's own scratchpad index). Sector-based opens and the
  block device are implemented but not yet exercised by the game.
- **Renderer: first version done** (`ge_soft.cpp`). Implemented:
  - **vertices:** every vertex format, bone weights (8 bones) and morph targets;
  - **transforms:** world/view/projection, near-plane clipping, viewport and
    offset;
  - **2D (through) mode**;
  - **primitives:** points, lines, line strips, triangles, strips, fans, sprites;
  - **lighting:** ambient, diffuse and emissive with directional and point
    lights;
  - **textures:** direct-colour, 4/8/16/32-bit palette and swizzled formats,
    clamp/repeat, nearest/bilinear, all five texture functions, colour doubling;
  - **per-pixel:** depth test/write, alpha test, all blend equations and
    factors, colour/alpha write masks, scissor, clear mode, culling (disable
    with `ALJIBAXC_NO_CULL=1` if models vanish);
  - **block transfers**.

  Missing: DXT textures (drawn magenta, counted as "unsupported textures"),
  fog, stencil, specular and spot lights, mipmaps, texture-coordinate
  generation (projection/environment), Bézier/spline patches, logic ops,
  colour test, dithering. A Vulkan backend can replace it behind
  `VideoBackend` later for speed.
- **Window/input: done** (`platform_sdl.cpp`, SDL3).
- **Sound effects: done** (`sas.cpp`) and **audio output: done** (SDL3
  streams per PSP channel, mixed by SDL; WAV dump).
  - **Decoder:** a synthetic sine encoded to VAG decodes at 57.6 dB SNR.
  - **Pitch:** doubling the pitch doubles the frequency.
  - **Envelopes:** attack and release timings match their rates.
  - **Game data:** all 186 VAG clips in the Richter, Maria and title packs
    decode to a clean end (stored at 11,025-19,000 Hz; the game sets each
    voice's pitch).
  - **Pacing:** with the game, the sound thread produces exactly 10.0 s of
    audio per 600 frames.

  Not yet: reverb (accepted, not applied); the envelope curves are a close
  approximation, not bit-exact.
- **Music: implemented, untested with real data** (`atrac.cpp`). The game's
  Atrac calls now go to real tracks:
  - **Header:** the RIFF header is parsed (format, channels, rate, frame size,
    sample count, encoder delay, loop points).
  - **Streaming:** works like the PSP's buffer scheme (remaining frames; −1 once
    the whole file is loaded).
  - **Looping and end:** loops resume exactly at the loop start and honour the
    loop count; the track finishes after exactly the header's sample count.
  - **Decoding:** FFmpeg's `atrac3plus` decoder.

  The state machine passes its tests with synthetic files, and FFmpeg's decoder
  opens with the parsed parameters. Not yet verified: decoding the game's real
  music (no Atrac data was available here). With `--verbose` the log prints one
  `[atrac]` line per track; music that decodes as silence or noise will show up
  there first. Second-buffer mode is not implemented (reported as not needed).
- **Movies: implemented** (`mpeg.cpp`, needs FFmpeg).
  - **Read callback:** the game's own read function fills the ring buffer,
    called from the HLE through `Kernel::call_guest`.
  - **Demuxing:** program-stream packets are split into H.264 access units
    (with timestamps) and Atrac3plus audio frames.
  - **Video:** pictures decode into the game's buffer in its pixel format.
  - **Tests:** a synthetic H.264 test movie decodes all 60 frames with exact
    29.97 fps timestamps, also through the full `sceMpeg` path inside the
    dispatch loop (`movie_hle_test.cpp`).

  Not yet verified with the game's own movies; movie audio is the least
  certain part (its framing is parsed from the `0x0F 0xD0` headers). With
  `--verbose` the log shows one `[mpeg]` line per movie with the number of
  pictures and audio frames decoded.
- **LoadExec:** switching to PS.ELF / PCE.ELF / PEKE.ELF (currently stops and
  reports the path and `PSPDRAQ` argument block).
- **Speed:** the interpreter alone is far too slow for real-time play; build
  with `-DALJIBAXC_AOT_DIR=…` (the generated C++) for playable speed.

## Files
(Older notes in this file mention test programs under `host/tests/` and the
`harness/` smoke test: both were removed in the November 2026 cleanup.)

- `host/` — the AljibaXC host (see above), built with CMake by the platform scripts
- `patches/01..03-*.patch` — required framework patches (scratchpad, AOT import stubs, AOT extension hook)
- `windows/` — `build_windows.ps1` and `WINDOWS.md` (Windows build and test guide)
- `host/vcpkg.json` — SDL3 + FFmpeg for vcpkg manifest mode
- `testkit/` — `run_test.py` test runner and report

### LATENCY (GRAPHICS)
GRAPHICS' fifth entry. ORIGINAL (the default): as before, two frames in flight
(the CPU records a frame while the GPU still draws the one before; one in GPU
compatibility mode). ADJUSTED: one frame in flight, so no finished frame waits
behind another (up to a frame less between a press and the picture, at the cost
of the CPU/GPU overlap: slower devices may drop frames), and the keyboard's and
pad's state brought up to date when the game reads the controller
(`SDL_PumpEvents`, at most once a millisecond; the events stay queued for the
vblank's pump). Changes apply at the next frame; settings.ini `latency=0/1`.
`ALJIBAXC_FRAMES_IN_FLIGHT` still overrides the frame count.

### Presents and display waits (GitHub issue 4)
`ALJIBAXC_PRESENT_MODE=mailbox|fifo|immediate` picks the Vulkan present mode for a test (default: FIFO on
Linux, mailbox on Windows and Android; FIFO when the one asked for is not offered). The log's `[present]`
lines give the mode at the start and, on Windows and Linux, the window's focus changes and each second in
which one wait took 25 ms or more or the swapchain was rebuilt. "image" and "present" are waits for the
display, "submit" and "GPU" for the graphics card. `ALJIBAXC_TRACE_PRESENT=1` prints every second, on Android too.

On Windows and Linux a picture is skipped when the display has no free image within 3 ms, so a display slower than
the game (50 Hz, a frame limiter) shows fewer pictures and does not slow the game down. "pictures skipped" in the
`[present]` lines counts them (the first 30 seconds with any are logged). `ALJIBAXC_PRESENT_WAIT=1` waits without a
limit, as up to 1.03 and as Android does by default (`=0` skips there too). Screenshots and the settings overlay's
own pictures always wait.
