# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 SCSI driver (AmigaOS m68k target).
#
# The source includes ../common/z3660_regs.h, so the Docker build must mount
# the repository root, not just this directory.

# Plain assignment, not ?=: make predefines CC as "cc".
BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc6/bin/
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
endif
AMIGA_LIB    ?= $(AMIGA_PREFIX)/ndk/lib/libs/amiga.lib

CC = $(AMIGA_BIN)m68k-amigaos-gcc
STRIP ?= $(AMIGA_BIN)m68k-amigaos-strip
VASM  ?= $(AMIGA_BIN)vasmm68k_mot

SYSINC_I     ?= -I$(AMIGA_PREFIX)/ndk-include -I$(AMIGA_PREFIX)/include

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/scsi amiga-gcc:16.2

# Whether the ROM carries the floppy driver as well as the SCSI one.
#   0 (default)  SCSI only, 16 KB -> the v1.5 layout, the one that boots
#   1            both drivers, 32 KB -> v1.6
# v1.5 boots on the 060 and v1.6 does not, and the only difference was the
# floppy going into the ROM. The default is therefore the layout that is known
# to boot, and it applies with no extra argument.
-include ../rom_config.mk

PIFLP_IN_ROM ?= 0
# Loading the driver and carrying it in the ROM are independent questions.
PIFLP_LOAD ?= $(PIFLP_IN_ROM)
# DIAGNOSTIC (temporary): zero the floppy driver's 4AFC inside the ROM image.
#   1 -> makerom gets "hide-romtag": the third RTC_MATCHWORD disappears from the
#        autoconfig window while every other byte of the driver stays put.
#   Answers "is it the floppy's romtag breaking the ROM scan, or the content".
PIFLP_HIDE_ROMTAG ?= 0
MAKEROM_HIDE = $(if $(filter 1,$(PIFLP_HIDE_ROMTAG)),hide-romtag,)
MAKEROM_FLOPPY = $(if $(filter 1,$(PIFLP_IN_ROM)),../floppy/z3660_floppy.device,)
# v1.5 was 16 KB with the SCSI driver only; the floppy pushed it to 32 KB. The
# size is advertised to the Amiga through the autoconfig window, so a ROM
# without the floppy is built at 16 KB to be a faithful v1.5 reproduction.
MAKEROM_SIZE = $(if $(filter 1,$(PIFLP_IN_ROM)),0x8000,0x4000)

TARGET = z3660_scsi.device
SRC    = z3660_scsi.c
OBJ    = z3660_scsi.o

CFLAGS  ?= -O2 -m68020 -m68881 -fomit-frame-pointer -nostartfiles
CPPFLAGS = -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  = -noixemul
PRINTF_FLOAT_FLAGS ?= -Wl,-u,_printf_float
LDLIBS   = $(AMIGA_LIB) -lm -lgcc

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL scsi -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) $(PRINTF_FLOAT_FLAGS) -o $@ $(OBJ) $(LDLIBS)
#	$(STRIP) --strip-all $@
	@echo "AS  bootrom.asm"
	@$(VASM) -quiet -m68020 -Fhunk $(SYSINC_I) -DPIFLP_IN_ROM=$(PIFLP_IN_ROM) -DPIFLP_LOAD=$(PIFLP_LOAD) bootrom.asm -o bootrom_uncut
	@echo "BIN bootrom"
	@dd bs=1 skip=40 if=bootrom_uncut of=bootrom
	@$(RM) bootrom_uncut
	@echo "HOST makerom"
	@echo "  (needs z3660_scsi.device and ../floppy/z3660_floppy.device: the ROM"
	@echo "   carries BOTH drivers, at PISCSI_DRIVER_OFFSET and PIFLP_DRIVER_OFFSET)"
	@gcc makerom.c -o makerom
	@if [ "$(PIFLP_IN_ROM)" = "1" ] && [ "$(PIFLP_LOAD)" = "1" ]; then \
		echo "  MODE: ROM=1 LOAD=1 -> floppy loaded, 32 KB (v1.6 layout)"; \
	elif [ "$(PIFLP_IN_ROM)" = "1" ]; then \
		echo "  MODE: ROM=1 LOAD=0 -> floppy IN the ROM but NOT loaded, 32 KB"; \
	else \
		echo "  MODE: ROM=0 LOAD=0 -> SCSI ONLY, 16 KB (v1.5 layout)"; \
	fi
	@./makerom z3660_scsi.device '$(MAKEROM_FLOPPY)' $(MAKEROM_SIZE) $(MAKEROM_HIDE)
	@$(RM) makerom

$(OBJ): $(SRC)
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(TARGET)

docker-build:
	@echo "DOCKER scsi -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
