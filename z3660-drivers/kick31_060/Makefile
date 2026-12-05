# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 Extended kickstart files (AmigaOS m68k target).
#

BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc6/bin/
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
endif

VASM  ?= $(AMIGA_BIN)vasmm68k_mot

SYSINC_I     ?= -I$(AMIGA_PREFIX)/ndk-include -I$(AMIGA_PREFIX)/include

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/kick31_060 amiga-gcc:16.2

TARGETS = kick060.rom kick060_z3660scsi.rom kick060_noscsi.rom kick060_z3660scsi_noscsi.rom

MAKE_TARGETS = $(TARGETS)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL kick31_060 -> $(TARGETS)"
	@$(MAKE) $(MAKE_TARGETS)

kick060.rom: kick31_060.asm
	@echo "AS  $@"
	@$(VASM) -quiet -m68060 -Fbin $(SYSINC_I) $< -o $@

kick060_z3660scsi.rom: kick31_060.asm
	@echo "AS  $@"
	@$(VASM) -quiet -m68060 -Fbin $(SYSINC_I) $< -o $@ -DEXP_MODULE_ENABLED=1

kick060_noscsi.rom: kick31_060.asm
	@echo "AS  $@"
	@$(VASM) -quiet -m68060 -Fbin $(SYSINC_I) $< -o $@ -DNOSCSI_MODULE_ENABLED=1

kick060_z3660scsi_noscsi.rom: kick31_060.asm
	@echo "AS  $@"
	@$(VASM) -quiet -m68060 -Fbin $(SYSINC_I) $< -o $@ -DEXP_MODULE_ENABLED=1 -DNOSCSI_MODULE_ENABLED=1

clean:
	@rm -f $(TARGETS)

docker-build:
	@echo "DOCKER kick31_060 -> $(TARGETS)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
