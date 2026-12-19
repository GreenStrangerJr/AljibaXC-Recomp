# PSPRecomp patches

Applied in order by the build scripts to a checkout of
[PSPRecomp (Yakumo)](https://github.com/TeamGDB/Yakumo). Like PSPRecomp itself,
these patches are provided under the **MIT license** (so they can be offered
upstream); the rest of this repository is GPL-2.0-or-later.

The patches are made for one version of PSPRecomp, named in `PSPRECOMP_COMMIT`;
the build scripts download that one. To move to a newer version, change the file,
build from an empty `deps/PSPRecomp` and remake any patch that no longer applies.

1. `01-psprecomp-scratchpad.patch` — maps the PSP scratchpad (16 KiB at 0x00010000).
2. `02-psprecomp-aot-import-stubs.patch` — calls to import stubs in the same
   generated unit go through the dispatcher (fixes a start-up deadlock).
3. `03-psprecomp-aot-extensions.patch` — instructions the generator cannot lower
   (VFPU) are offered to a host hook and run inline.
4. `04-psprecomp-host-hooks.patch` — `PSPRECOMP_HOOKS`: jumps to listed
   addresses leave through the dispatcher so host code can run there (60 fps);
   `Runtime::lookup_function` is public.
5. `05-psprecomp-main-corpus.patch` — `--main-corpus`: a prefixed corpus that is a
   main executable all the same (another release's BOOT.BIN, `--prefix us`) chains
   its units through the fast unit table like the unprefixed one.
6. `06-psprecomp-compact-registration.patch` — each generated unit registers its
   entry addresses with one loop per run of consecutive addresses instead of one
   call each (the same calls in the same order); the unrolled calls were most of
   the generated machine code.
7. `07-psprecomp-sparse-entries.patch` — `PSPRECOMP_SPARSE_ENTRIES=1` (set for BOOT.BIN by
   the build scripts): only real resume points (function starts, the word after
   every call or unconditional jump, cross-unit targets, hooks, `PSPRECOMP_ENTRIES`)
   are entries of a generated unit, so the rest of its code is ordinary control
   flow the compiler can optimise; any other address reached at run time is
   interpreted up to the next entry and reported once (`[aot] ... is not an
   entry`). `Runtime::register_function` gets an out-of-line `const char *`
   overload for the generated registries.
8. `08-psprecomp-small-units.patch` — generated units cover 4 KiB (1024 instruction
   words) instead of 16 KiB: MSVC silently left 16 KiB unit functions unoptimised
   (five times the code, guest registers in memory). `PSPRECOMP_UNIT_SPAN` overrides
   it (the Linux build keeps 0x4000: GCC optimises them, and smaller units cost it
   ~3%). The runtime's fast unit table grows from 512 to 2048 units.

A later patch must not change lines an earlier one adds or uses as context: the
build scripts check each patch on its own to tell whether it is applied.
