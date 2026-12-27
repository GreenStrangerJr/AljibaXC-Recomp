# PPSSPP's PRX decryption

Used by the host to decrypt the game's EBOOT.BIN when the disc image has no plain
BOOT.BIN (PSN images: their BOOT.BIN is blank). See `read_disc_boot` in
`recomp/host/main.cpp`.

Copied unchanged from PPSSPP (<https://github.com/hrydgard/ppsspp>), commit
`b00192d54b76f5a984e58c927fa243a8ab8af5d7` (2026-11-28):

- `Core/ELF/PrxDecrypter.cpp`, `Core/ELF/PrxDecrypter.h` - GPL 2.0 (PPSSPP Project;
  PPSSPP is released under GPL 2.0 and later).
- `ext/libkirk/` - Draan's KIRK engine (`kirk_engine.c`, GPL 3.0 or later), Segher
  Boessenkool's `bn.c` and `ec.c` (GPL 2 or 3), `amctrl.c` (by tpu), the public-domain
  Rijndael code in `AES.c` and David Ireland's `SHA1.c`.

`Common/` is AljibaXC's own: it stands in for the parts of PPSSPP's Common headers
these files include (types, little-endian aliases, logging to stderr).

Because libkirk is GPL 3.0 or later, AljibaXC's builds are distributed under
GPL 3.0 (the project itself is GPL 2.0 or later); see CREDITS.md.

To update: copy the same files from a newer PPSSPP checkout, record the commit here,
and check that every EBOOT.BIN of a supported release still decrypts to its BOOT.BIN
(SHA-1s: `config/boot.sha1` and `tools/release_aot.py`).
