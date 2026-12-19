# Castlevania: The Dracula X Chronicles (PSP) — BOOT.BIN decomp skeleton

**Target: ULES00841, disc version 1.03 (Europe), min. firmware 3.73.**
Other regions (ULUS10277, ULJM05xxx) are different binaries and won't match.

A matching-decompilation scaffold for the main executable (`BOOT.BIN`,
module name `simple`). The PS/PEKE/PCE sub-executables are out of scope.

This repo ships **no game code or data**. Everything under `asm/` is
generated locally from your own copy of BOOT.BIN.

## Status

`make` rebuilds BOOT.BIN **byte-for-byte**
(sha1 `256da5c56dfd5be7796c29beb2a350371cd7ad2c`), from 100% assembly.

## Requirements

- Python 3.10+: `pip install "splat64[mips]" spimdisasm`
- GNU binutils for MIPS (`binutils-mips-linux-gnu` on Debian/Ubuntu)
- For C work: Metrowerks **MW MIPS C Compiler 2.4.1.01** for PSP (the exact
  build named in the ELF's `.comment`), placed at `bin/mwccpsp.exe`, plus Wine
  on Linux/macOS. Not included.

## Usage

    cp /path/to/BOOT.BIN .      # decrypted PRX, NOT the encrypted ~PSP EBOOT.BIN
    make split                  # verify sha1, gen symbols, splat, post-process
    make                        # assemble, link, compare -> "OK ... matches"

## How it works

| File | Purpose |
|---|---|
| `tools/prx.py` | PSP PRX parser: sections, module info, `.lib.stub` imports, PSP relocations (0x700000A0) |
| `tools/gen_symbols.py` | Builds `config/symbol_addrs.txt`: names 207/212 syscall stubs from `tools/nids.json`, marks ~2,535 function starts from `jal` relocations, `module_start` at 0x22E278 |
| `tools/nids.json` | NID→name table from the open-source PSPSDK stub files, plus 26 entries from PSPRecomp's `configs/nids.csv` (MIT). 211/212 stubs named; only `sceMpeg_4571CC64` remains unknown |
| `config/boot.yaml` | splat config (single LOAD segment, file offset = vram + 0x60) |
| `tools/fix_unsupported.py` | Post-split pass: rewrites instructions GNU as rejects (VFPU) and all float literals as exact `.word`s |
| `tools/analyze.py`, `boundaries.py`, `subsystems.py` | Function table/call graph, file-boundary hints, subsystem tags (`make analyze`) |
| `tools/check.py` | Compares build vs original, reports the first differing section/vram |

### Memory map

| Range (vram) | Contents |
|---|---|
| 0x000000–0x22E640 | `.text` |
| 0x22E640–0x22ECE0 | `.sceStub.text` (212 syscall stubs, 23 libraries) |
| 0x22ECE0–0x22FA40 | lib.ent / lib.stub / sceModuleInfo / sceResident / sceNid |
| 0x22FA40–0x2ED4A0 | `.data` (MWCC also places rodata and jump tables here) |
| 0x2ED4A0–0x4D9F00 | `.bss` |

## Gotchas found while building this

- **PSP reloc `sh_info` is off by two.** A `.rel.X` section always directly
  follows section X; `prx.py` uses that instead.
- **VFPU**: binutils' `-march=allegrex` has no VFPU opcodes. 9,303
  instructions are emitted as `.word`. Many sit in functions spimdisasm marks
  as hand-written, which are likely hand-coded VFPU math routines to leave as asm.
- **Float literals**: 4,615 guessed `.float`/`.double`s (including NaN
  payloads that broke matching) are emitted as raw words.
- **`.set gp=64`** (splat's N64 default) is stripped; Allegrex is 32-bit.
- **Code inside `.data`**: `.data` carries 52 jump relocations and 314 HI/LO
  pairs, so some code lives there. It is currently treated as data.

## Code map (from `make analyze`)

6,199 functions (median 132 bytes, largest 44 KB). Functions start at every
4-byte alignment, so MWCC doesn't align them; file boundaries need other evidence.

| Range (vram) | Size | Functions | Notes |
|---|---|---|---|
| 0x000000–0x00C700 | 50 KB | 262 | Six small objects bounded by real 16-byte linker padding; graphics/IO/kernel-lock calls, likely runtime/framework |
| 0x00C700–0x22E640 | 2.2 MB | 5,937 | Game code, no hard boundaries |

The `.text` asm is split at the six hard boundaries
(`text_XXXXXXXX.s` + `game_text.s`); the build still matches.

**`config/boundary_hints.txt`**: 938 *candidate* file boundaries. Each is a
gap no short-range call crosses (static helpers stay in their file),
optionally backed by a jump in which `.data` region neighbours reference.
They are hints to check by hand, not ground truth.

**`config/subsystems.txt`**: 177 functions tagged by subsystem
(`snd` 44, `thread` 32, `gfx` 28, `sys` 24, `io` 21, `util` 13, `net` 10, `mem` 3,
`movie` 1, `pad` 1). The tag comes from direct syscalls, or is inherited by a
caller whose callees are all one subsystem (two levels max). Mixed functions
stay untagged. 19 thin wrappers are named after their call
(e.g. `io_sceIoRename_wrap`). `gen_symbols.py` merges these names.

## Decompiled so far (functional, non-matching)

`decomp/` holds readable C reconstructed from the disassembly. It isn't
compiled; the build keeps using asm until a matching compiler is set up.

- `decomp/crt0.c`: `module_start` and `_main`, Sony's PSP SDK newlib startup.
  Sets SDK version 3.5.0 and compiler version 0x30306, then starts a
  `user_main` thread (priority 0x20, 256 KB stack, user mode). That thread
  sets up the heap, splits the boot args into `argv` (max 20), initialises
  and registers the per-thread libc state, then runs `atexit(_fini)`,
  `_init()`, and `exit(main(argc, argv))`.
  **The game's `main()` is at 0x00029194.**

- `decomp/main.c`: `main()`. Runs 22 static initializers (whose code sits
  inside `.data` at 0x2EB33C+), then `game_init`, then `game_frame` until
  `g_next_program` is set, then `game_shutdown`. Finally it hands off to
  the chosen sub-executable with `sceKernelLoadExec`.
- `decomp/launcher.c`: the program-switching module (0x1A07D8–0x1A1170).
  It holds paths for PCE (1), PS (2) and PEKE (3). Each program is
  launched with the argument block `"PSPDRAQ\0" <code> "\0"`, and BOOT reads
  the same block back when relaunched (`g_boot_code`; 1 on cold boot).
  **This file was compiled without optimisation**, unlike the rest of the
  game, so it needs different MWCC flags for matching.

- `decomp/game.c`: `game_init` and `game_frame`.
  - **The game is C++**: vtables with offset-to-top/RTTI slots, `new` compiled
    as alloc + NULL check + constructor, and global constructors. This holds
    even though `.comment` names the "MW MIPS C Compiler".
  - **Init** registers a HOME-button exit callback, enables the VFPU, and
    picks the language (system FR/ES/DE/IT kept, everything else → English).
    It loads utility modules, then sets up graphics: 480×272, 32 bpp, double
    buffer at 0/0x88000, depth at 0x110000, two 256 KB display lists. It
    starts the C++ task manager and registers `EffectManager` ×2,
    `EventScriptManager`, `TaskFade` and `TaskOpening` (the first scene).
  - **Frame**: two logic ticks per displayed frame (60 Hz logic, 30 fps
    rendering; `g_frame_substep` = 0/1). The draw list is built between the
    ticks and submitted the following frame. A CPU-load meter measures time
    against a 1/30 s budget.
- `decomp/task.c`: the C++ task system every scene runs on.
  - **Lists:** each task sits on an update list (sorted by priority, lower
    runs first) and optionally a draw list (draw priority −1 = never drawn).
    Killed tasks go on a pending list and are destroyed at the start of the
    next tick.
  - **Virtuals:** `init(arg)` (failure deletes the task), `destroy`,
    `update`, `draw`, `kill`.
  - **Flags:** bit 0 paused (inferred), bit 1 dead.
  - **Allocator:** `operator new`/`delete` use a 0x40-byte header and track
    live and peak counts and bytes.
  - **Original bug:** `task_reap` writes to a task after freeing it. Harmless
    on PSP, and reproduced exactly by recompilation.
- `decomp/opening.c` (partial): `TaskOpening`, the front-end hub.
  - **Init:** starts from `g_boot_code` and an entry mode. Modes 1–4 jump
    straight to state 200; a relaunch by a sub-program sets the "returned"
    flags.
  - **Update:** a d-pad-driven state machine with blocks 1–108, 200, 400s,
    500s, 600s and 700. It spawns `TaskTitle`, `TaskGame` (modes 0/1/2,
    34 KB) and `TaskNet`, and launches the extras by setting
    `g_next_program` from the menu's item list (0 → PCE, 1 → PS, 2 → PEKE)
    after a fade-out and a 31-tick delay.
  - **Self-destruction:** it destroys itself after spawning a successor, then
    keeps reading and writing its own freed fields (original bug, preserved
    by recompilation).
  - **Supporting pieces:** a global screen fade (0..255, 32 per tick) and
    `pad_pressed`.
- `decomp/title.c` (partial): `TaskTitle::init`, `TaskGame::init`, and the
  scene-flow graph between the front-end tasks.
  - **`g_game_session`** (0x2EE470) records how `TaskGame` was started
    (0 normal, 1 ad hoc established, 2 from menu/title, 3 multiplayer from
    title) and decides where the game returns when it ends.
  - **`TaskGame` mode 2** starts at state 55.
- `decomp/unlock.c`: the extras menu lists only unlocked extras. Flags are
  `u8[3]` at save+0x10 (0x37012C), mirrored into the current slot record
  (0x1FC bytes per slot). The save block is 0x20AD0 bytes, with a shadow
  copy for change detection. Peke comes from timed course 1 under 15:00
  (the timed courses are part of the ad hoc mode);
  the PC Engine games and SOTN come from pickup codes 0x4E/0x4F.
- `decomp/events.c`: the item-pickup switch (80 codes), the player status
  block (health 0–92, hearts 0–99, score up to 9,999,999 with an extra life
  every 20,000 points, lives 0–99, a 0–9,999 counter), the 49 progress flags
  with an all-collected reward, and the timed-course reward table (three
  courses × three time tiers). The timed courses belong to the ad hoc mode:
  the course and a shuffled order of up to 15 entries are chosen by the host
  and sent to the partner, and the run timer is synced. Sub-weapons (codes 0x01–0x07) use one
  held slot: picking up a new one drops the old one as a `TaskObject`, and
  a duplicate drops +5 hearts instead. Code 0x19 registers a screen-sized box
  with damage 92 that the resolver never matches; how it clears enemies is
  still open (needs a runtime check). Pickups end by playing a sound effect
  from the `sesys` bank.
- `decomp/combat.c`: hitbox registry (2 pools × 60 boxes, double-buffered
  per tick).
  - **Results:** "collector" boxes receive the attributes of the "source"
    boxes they overlap, and owners query their boxes next tick.
  - **Damage:** a 7-bit field (attrB byte 2), plus an instant-kill bit.
  - **Player hits:** Maria takes damage ×1.5; a global last-hit
    protection leaves 1 HP; then the hurt state.
  - **Two-player health:** `g_stats[0/1]` is health for player 1 and 2.
  - **Enemies:** health byte at +0x118, an optional per-enemy damage table
    (resistances/weaknesses, +0x230), a "can't be killed" flag that leaves
    1 HP, and a point value (+0x11A) awarded on defeat.
- `decomp/save.c`: the save system. The whole save is one 0x20AD0-byte
  block (`DRACULA.BIN` of `ULES00841`), handled through sceUtilitySavedata
  with the full 0x600-byte parameter block.
  - **Encryption:** saves use a 16-byte per-game key embedded at 0x27CDE8;
    the host reads it from the user's BOOT.BIN.
  - **Load safety:** loads go into a shadow block and are committed only on
    success; saves write the live block.
  - **Seven operations:** load or autoload, save or autosave, delete, size
    query, existence check, run by a per-frame sequencer and servicer.
  - **Save-menu presentation:** a localized description lists the unlocked
    extras; ICON0 and PIC1 PNGs are embedded in BOOT.BIN.
- `decomp/characters.c`: the two playable characters, 0 = Richter
  (`TaskPlayer00`, assets `p00`) and 1 = Maria (`TaskPlayer01`, assets
  `p01`). The character is stored in the player at +0x2A0.
  - **Sources:** per save file (+0x1D0, toggled on the title screen), per
    mode, or network-synced in ad hoc.
  - **Open:** the Maria unlock condition is not yet found; the title-screen
    toggle has no unlock check (only a per-file setting must be 0). The
    title screen also has a music player whose tracks are unlocked by
    progress flags.
- `decomp/rush.c`: the ad hoc timed courses. The host picks Random or one of
  three fixed courses from a 4 × 15 table of encounter IDs (odd numbers
  105–131).
  - **Fixed courses:** 7, 7 and 14 entries, matching the 9/11/15- and
    20/24/30-minute reward tiers.
  - **Random:** always the first four entries, plus later ones unlocked by
    per-save flags, shuffled and sent to the partner.
- `tools/resc.py list|info|extract`: reads the game's RESC resource packs
  (`*.res`). See `docs/res_format.md` for the container, the GMO/GIM/SEPK/MED
  entry types, and the contents of the Richter, Maria and title-screen packs.
- `tools/savediff.py before.bin after.bin`: diffs two RAM dumps of the save
  block (PSP address 0x08B7411C, length 0x20AD0). It labels each changed byte
  with the decoded layout (global area, slot records, progress flags) and
  lists the functions that touch it. Use it with dumps taken before and after
  an in-game event, e.g. Maria's rescue.
- `tools/statetrace.py <func>`: ordered trace of a state-machine method
  (state writes, named-global stores, calls, task spawns with size/name).
- `tools/callseq.py <func>`: condensed view of a function (calls with
  tracked arguments, global loads/stores, branches). Built for reading large
  functions like these.

`config/symbols_manual.txt` holds hand-identified names (crt0, `strlen`,
`exit`, `atexit`, `__getreent`, the `sce_newlib_*` weak variables) and
overrides the automatic names.

## Static recompilation

See `recomp/README.md`: PSPRecomp analyses and recompiles BOOT.BIN, and the AljibaXC host in `recomp/host/` runs it through the frame loop up to its first disc asset load.

## Next steps: decompiling functions

1. Split `[0x60, asm, main_text]` into real translation units. Use string
   references (source-file names, asserts) and alignment padding between
   functions to guess where file boundaries are.
2. Mark a unit as `c` in `config/boot.yaml`. splat then writes per-function
   `.s` files to `asm/nonmatchings/` and a C stub using `INCLUDE_ASM`.
3. MWCC has no GCC-style global asm. Use **mwccgap** (the same approach
   sotn-decomp uses for its MWCC PSP build) to compile C files containing
   `INCLUDE_ASM`. This isn't wired into the Makefile yet.
4. Iterate per function with `asm-differ` until `make` reports OK again.
   Starting compiler flags in the Makefile are a guess and should be
   calibrated on a few small leaf functions first.
