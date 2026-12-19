# SPDX-License-Identifier: GPL-2.0-or-later
# Castlevania: The Dracula X Chronicles (PSP) - BOOT.BIN matching build
CROSS    ?= mips-linux-gnu-
AS       := $(CROSS)as
LD       := $(CROSS)ld
OBJCOPY  := $(CROSS)objcopy
PYTHON   ?= python3

ASFLAGS  := -EL -march=allegrex -G0 -I include -no-pad-sections
LDFLAGS  := -EL --no-check-sections -nostdlib -T build/boot.ld \
            -T config/undefined_syms_auto.txt -T config/undefined_funcs_auto.txt \
            -Map build/boot.map

# MWCC 2.4.1.01 for PSP (not included - supply your own copy; see README)
MWCC     ?= bin/mwccpsp.exe
WINE     ?= wine
CFLAGS   := -gccinc -Iinclude -Isrc -O4,p -c -lang c -sdatathreshold 0 -char signed

ASM_FILES := $(shell find asm -name '*.s' -not -path 'asm/nonmatchings/*' 2>/dev/null)
C_FILES   := $(shell find src -name '*.c' 2>/dev/null)
BIN_FILES := $(shell find assets -name '*.bin' 2>/dev/null)
O_FILES   := $(ASM_FILES:%=build/%.o) $(C_FILES:%=build/%.o) $(BIN_FILES:%=build/%.o)

TARGET := build/BOOT.BIN

.PHONY: all split check analyze clean distclean
all: check

split: config/symbol_addrs.txt
	@sha1sum -c config/boot.sha1
	$(PYTHON) -m splat split config/boot.yaml
	$(PYTHON) tools/fix_unsupported.py $$(find asm -name '*.s')

config/symbol_addrs.txt: BOOT.BIN tools/gen_symbols.py tools/prx.py tools/nids.json
	$(PYTHON) tools/gen_symbols.py BOOT.BIN

build/%.s.o: %.s
	@mkdir -p $(dir $@)
	$(AS) $(ASFLAGS) -o $@ $<

build/%.bin.o: %.bin
	@mkdir -p $(dir $@)
	$(OBJCOPY) -I binary -O elf32-tradlittlemips -B mips --rename-section .data=.data $< $@

build/%.c.o: %.c
	@mkdir -p $(dir $@)
	$(WINE) $(MWCC) $(CFLAGS) -o $@ $<

build/boot.elf: $(O_FILES) build/boot.ld
	$(LD) $(LDFLAGS) -o $@

$(TARGET): build/boot.elf
	$(OBJCOPY) -O binary $< $@

check: $(TARGET)
	@$(PYTHON) tools/check.py $(TARGET) BOOT.BIN

analyze:
	@mkdir -p build
	$(PYTHON) tools/analyze.py
	$(PYTHON) tools/boundaries.py
	$(PYTHON) tools/subsystems.py

clean:
	rm -rf build
distclean: clean
	rm -rf asm assets .splache config/undefined_*_auto.txt config/symbol_addrs.txt
