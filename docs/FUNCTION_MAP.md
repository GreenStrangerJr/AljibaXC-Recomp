# Function and address map

Offsets are from BOOT.BIN's load base 0x08804000 unless an absolute address is
given (`A(off)` in host code). Only entries with evidence belong here; add the
evidence and date with each new entry.

## Sources (search these first)

| Source | What it holds | Query |
|---|---|---|
| `config/symbols_manual.txt` | hand-identified BOOT.BIN symbols (crt0, libc, game) | `grep -n NAME config/symbols_manual.txt` |
| `config/subsystems.txt`, `config/boundary_hints.txt` | subsystem ranges, function boundaries for the decomp | grep |
| Host code `constexpr k... = A(0x...)` | addresses the host hooks or reads (menus, 60 fps, SotN options...) with comments | `grep -rn PATTERN recomp/host` |
| Generated units | the code at an address | grep the address in `deps/aot/gen` |

## Key anchors (from code comments and this project's investigations)

| Offset / signature | What | Evidence |
|---|---|---|
| 0x29AF0 `game_frame` | runs two logic ticks per displayed frame, draws after tick 1 | `recomp/host/fps60.cpp` header |
| 0x29BE0-0x29C90 | the draw block of a frame | `fps60.cpp` header |
| 0x29C94 (H1), 0x29D94 (H2) | 60 fps host hooks after tick 1's list / after tick 2 | `fps60.cpp` header, patch 04 |
| 0x4C968 `func_0004C968` | builds the view matrix from camera eye/target (look-at into +0x1A0) | `fps60.cpp` header |
| heap task "TaskScorePop" (strings "Task" "Scor" "ePop", 16-aligned) | score pop-up; height float at +0x24 raised by draw code | `fps60.cpp`, investigation 2026-11 (money bag) |
| 0x4707C, 0x470B0 | wallpaper preview: the call that gets the backdrop, and the draw after it (`kWpBackdrop`, `kWpBackdropDraw`) | `native_menu.cpp:113` |
