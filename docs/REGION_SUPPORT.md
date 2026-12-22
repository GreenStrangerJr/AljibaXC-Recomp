# Supporting other releases (regions)

Analysis of 2026-11-29 of the five disc images in `D:\Dev\cdxcversions`. It was read-only:
the results are in `D:\Dev\cdxcversions\analysis`, which is private and not in the repo.
The scripts are in `tools/region/`.

The tables and numbers below come from the scan. Statements marked *(unverified)* are
inferences that no test has confirmed yet.

## Verdict

- **Every release can be supported.** The US and Korean games are the same game built a
  little differently. They are not a different port.
- **Most of the work is moving the host's EU addresses into tables per release.** About
  140 guest addresses are written into the host as literals. Plus the work of building
  and testing a second set of compiled code.
- **The European PSN image is the cheapest release.** Its game files are byte-identical to
  the supported disc. Only the executable is missing in plain form.
- **Korea costs little once the US release works.** Its executables differ from the US
  ones by 5–10 words each.

## The releases

| Image | Disc ID | Version | Plain BOOT.BIN | Files | Status today |
|---|---|---|---|---|---|
| Europe, disc | ULES00841 | 1.03 | yes, SHA-1 `256da5c5…` | 3,138 | **supported** (this is `config/boot.sha1`) |
| Europe, PSN | ULES00841 | 1.03 | **zero-filled** | 3,138 | supported from 2026-11-29: EBOOT.BIN is decrypted (item 7) |
| USA, disc | ULUS10277 | 1.02 | yes, `c2fc9a5b…` | 3,054 | refused |
| USA, PSN | ULUS10277 | 1.02 | **zero-filled** | 3,054 | refused |
| Korea, disc | ULKS46155 | 2.00 | yes, `d1ef509c…` | 3,054 | refused |

- **Europe PSN against the Europe disc:** 3,132 of 3,138 files are identical. The 6 that
  differ are PARAM.SFO, BOOT.BIN (zeros), EBOOT.BIN (encrypted differently) and the
  SYSDIR/UPDATE files.
- **USA PSN against the USA disc:** 3,050 of 3,054 files are identical, **EBOOT.BIN
  included**. Only BOOT.BIN (zeros) and the UPDATE files differ.
- **Korea against the USA disc:** 3,021 of 3,054 files are identical, with the same file
  list. These differ:
  - the four executables;
  - two SOTN stages (`STP08.BIN`, `STP31.BIN` in PACK and PACK_E) and `PSPBIN/cen.bin`,
    `st0.bin`;
  - UMD_DATA.BIN, PARAM.SFO (parental level 7);
  - SourceSafe `vssver.scc` leftovers.
- **Europe against the USA disc:**
  - 2,414 files are identical, and 639 differ.
  - 85 files exist only in Europe: the French, German, Italian and Spanish folders of
    `res/pce`, `res/psp` and `res/peke`.
  - One file exists only in the USA: `res/psp/movie/en_op.pmf`.
  - The files that differ include all 182 SOTN overlays in `res/ps/PSPBIN`, the SOTN PACK
    archives, `res/psp/en/gl_pack.res` and `res/pce/loc/*.BIN`.
  - `res/psp/en/opening.res` is identical.

## How close the code is (Europe → USA)

### BOOT.BIN (the remake: menus, Rondo of Blood 2.5D, the frontend)

- **Section sizes:** `.text` is 0x22E640 in Europe and 0x22D7EC in the USA (3.6 KB smaller).
  `.data` differs by 4 bytes. `.bss` is the same size. Europe imports 39 more NIDs.
- **Functions:** 7,449 in Europe and 7,446 in the USA.
- **Exact matches:** 6,316 functions match exactly and uniquely, which is 90.4 % of the
  code bytes. Before comparing, the relocated fields and the $gp offsets are masked.
- **The rest is mostly a masking artefact, not new code.** The two big menu functions that
  the native menu hooks into align 99–100 % with their US counterparts. The US
  "OPTIONS + title" function is 40 instructions shorter.
- **Every code address the host uses maps to a US address:** 79 of 79. The hooks, the
  hook list in the build scripts, and fps60's functions are included. 25 sit in functions
  that match exactly, and 54 map through the instruction alignment.
- **Data and .bss:** the shift is a uniform −0xF00 across the variables the host uses. 19 of
  the 27 data addresses the host uses are confirmed exactly by a reference from matched
  code. The other 8 are estimated from the nearest referenced symbol *(unverified)*.

### Korea against the USA

- BOOT.BIN differs by **10 words** in the loaded image.
- PCE.ELF, PEKE.ELF and PS.ELF differ by **5 words** each.
- The Korean release can therefore share the US tables except for whatever those words
  touch.

### The other programs (fixed-address ELFs with no relocations, so the comparison is rougher)

| Program | Functions EU / US | Exact matches | Host addresses in it |
|---|---|---|---|
| PCE.ELF (Rondo of Blood) | 9,648 / 9,640 | 49 % (70 % of bytes) | none: only a recompile is needed |
| PEKE.ELF | 465 / 465 | 85 % (97 % of bytes) | none |
| PS.ELF (Symphony of the Night) | 731 / 677 | 48 % (51 % of bytes) | 14 (`sotn_options.cpp`), plus the overlay slots in `sotn_overlays.cpp` |

- **PS.ELF is the one real exception.** The European build has 54 more functions and a
  25 KB larger `.text`, probably its five-language support *(unverified)*. None of the four
  SOTN functions that `sotn_options.cpp` calls matched automatically. Those addresses, and
  the display variables next to them, have to be found again by hand.
- **The 182 overlays are not a manual job.** They differ in every file, but their AOT is
  generated from the disc. Their table (name, base, range, hash) is regenerated per
  release.

## What the host assumes today

1. **About 142 guest addresses are literals.** The counts by file:
   - native_menu.cpp: 68
   - fps60.cpp: 31
   - sotn_options.cpp: 14
   - cow_snapshot.cpp, sotn_overlays.cpp: 6 each
   - frontend.cpp: 5
   - main.cpp: 3
   - wallpaper.cpp, write_probe.cpp, aljibaxc_nids.inc: 2 each
   - the probes: 1 each

   They are written as `kBase + 0x…`, `A(0x…)` or absolute values. The 51 hook addresses in
   `PSPRECOMP_HOOKS` (`build_linux.sh`, `build_windows.ps1`) are a subset of them.
2. **One BOOT.BIN SHA-1** is checked in `main.cpp` (`disc_is_supported`), the build
   scripts, `config/boot.sha1` and `release_check`.
3. **One disc ID** is used in several places:
   - `game_identity.hpp` (the texture-pack folder);
   - `saves.hpp` (`kGameId`, the save folder `SAVEDATA/ULES00841`);
   - the messages in `main.cpp`, `menu.cpp` and the Linux scripts.
4. **One AOT set per program.** The code is compiled for EU BOOT.BIN, PCE.ELF, PEKE.ELF
   and PS.ELF plus its overlays. Another executable falls back to the interpreter. For
   BOOT.BIN, the disc check stops it before that.
5. **The native menu cuts glyphs and texture pieces out of the European textures.** It
   works per language (en/fr/sp/ge/it/jp). `opening.res` is the same in the USA. But
   `gl_pack.res`, the source of the save messages, is 30 KB smaller in the USA, so those
   coordinates must be checked. The USA has only English and Japanese.
6. **The decomp (`decomp/`, `config/boot.yaml`) matches the European BOOT.BIN only.** It
   can stay EU-only: the shipped game does not depend on it.

## The work

The sizes are relative (S, M or L) and do not promise a schedule.

| # | Item | Size | Notes |
|---|---|---|---|
| 1 | **Release identity layer** | S–M | One table of supported releases, keyed by the BOOT.BIN SHA-1. It holds the region, disc ID, folder names and which address table and AOT set to use. It replaces the hard-coded ID in the check, saves, texture packs, messages and build scripts. |
| 2 | **Address tables** | M | Move the ~142 literals into a struct per release, with the EU values first and no behaviour change. Then generate the US table with `tools/region/` (code addresses mapped, data shifted) and review the 8 estimated entries. The hook list is generated from the same table. |
| 3 | **PS.ELF addresses for the USA** | S–M | The 14 SOTN addresses by hand: the wallpaper functions, the PutDispEnv/DrawSolidRect pair and the display variables. Also check the overlay slot bases. |
| 4 | **A second AOT set** | M–L | Recompile BOOT/PCE/PEKE/PS plus the overlays for the USA, and make the host pick the set at start. Decided: **one package with every release compiled in** (2026-12-05: about 200 MB with the generated code made smaller, so kept; `-Region EU` or `US` build one region for quicker tests). |
| 5 | **Native menu on US textures** | M | Check the glyph and texture-piece coordinates against the US `gl_pack.res`, and limit the language lists to en/jp. The menu rework on the roadmap (item 1) touches the same code, so do the two together. |
| 6 | **Saves** | S | A save folder per release (ULUS10277, ULKS46155). Whether a European save loads in the US game, and the reverse, is *(unverified)*. Import probably keeps the folder ID check. |
| 7 | **PSN images** | done | Both PSN BOOT.BINs are zero-filled. Decided: the host decrypts EBOOT.BIN with PPSSPP's PrxDecrypter and libkirk (`recomp/third_party/ppsspp`; the builds become GPL 3.0, docs/DECISIONS.md). Tested with those files: all five EBOOT.BINs decrypt to their release's plain BOOT.BIN (EU PSN → `256da5c5…`, US PSN → `c2fc9a5b…`), with no PSN licence key. The US PSN image follows once the USA is supported. |
| 8 | **Testing** | M | Every feature again on the USA release: 60 fps (actor tick-2 hook), OPTIONS, display, saves, SOTN options, wallpapers. `dracula.rec` and `moneybag.rec` are European recordings, so new US recordings are needed for replay checks. |
| 9 | **Korea** | S (after the USA) | Diff the 10 + 3×5 words against the US table. Check the two SOTN stages and the Korean text display, which is not looked at yet. |

**Suggested order:**
1. Europe PSN (item 7): done, tested on Windows (2026-11-29).
2. Items 1–2 with only the EU table: done (2026-11-29), played on Windows with no change.
   `recomp/host/release.hpp`: the release table (by BOOT.BIN SHA-1, used by the disc
   check) and the address types `BootAddr`/`PsAddr`. Every European address the game
   features use goes through them; for the European release the translation is the
   address itself. Still EU-only: the hook list in the build scripts, the save and
   texture-pack disc ID, and the function addresses of the debugging probes.
3. The USA (items 3–6, 8).
4. Korea (item 9).

## Open questions

- **Decided 2026-11-29:** PSN EBOOT.BINs are decrypted in the host (item 7).
- **Decided 2026-12-05:** one package with every release (item 4): the split per region
  was tried and dropped once the European code came to 98 MB.
- **Korea on the US code (2026-12-05, a word-by-word comparison of the four programs):**
  each differs from the US one only in the disc ID text (ULUS10277 -> ULKS46155, data)
  and two `li v0, 5` -> `li v0, 7` (the save's parental level: Korea's PARAM.SFO says
  7); BOOT.BIN also swaps two numbers passed to a drawing call (`li a1, 0xC6` and
  `li a1, 0xB4` at 0x58904 / 0x5893C), probably the positions of the circle and cross
  icons *(unverified)*. Of the data files, two SOTN stages (STP08/STP31) and the overlays
  `cen.bin` and `st0.bin` differ. So the US package's code can run Korea with the
  release entry, the parental level, two hooks for the swapped numbers and the two
  Korean overlays compiled as extras.
- **Korean text:** none (2026-12-23, file lists and SHA-1s of the two discs). The Korean disc has the same 3,054 file
  names as the US one, no Korean folder, and identical menu, font and subtitle files; the programs name only en, fr, ge,
  it, sp and jp. Both discs have English (and Japanese) game files; for French, German, Italian and Spanish only
  Symphony's `ms/<language>/save00.tm2`. So OPTIONS > LANGUAGE > TEXT is rightly left out there. Not looked into:
  what the bytes that differ in the two SOTN stages and overlays are.
- **Cross-region saves:** compatibility has not been tested.
