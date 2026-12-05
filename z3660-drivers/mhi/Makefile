# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 Picasso96 SCSI driver (AmigaOS m68k target).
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

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/mhi amiga-gcc:16.2

TARGET = mhiz3660.library
AXTARGET = axmp3
OBJ    = StartUp.o LibInit.o mhi_z3660.o asmfuncs.o

CFLAGS  ?= -O2 -m68020 -m68881 -fomit-frame-pointer -nostartfiles -Wall -Wextra	
CPPFLAGS = -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  = -noixemul
PRINTF_FLOAT_FLAGS ?= -Wl,-u,_printf_float
LDLIBS   = $(AMIGA_LIB) -lm -lgcc

MAKE_TARGETS = $(TARGET) $(AXTARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL mhi -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) $(PRINTF_FLOAT_FLAGS) -o $@ $(OBJ) $(LDLIBS)
#	$(STRIP) --strip-all $@
	@$(RM) $(OBJ)

StartUp.o: StartUp.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

LibInit.o: LibInit.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

mhi_z3660.o: mhi_z3660.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

asmfuncs.o: asmfuncs.s
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

$(AXTARGET): axmp3.c
	@echo "CCLD $<"
	@$(CC) -IInclude -O2 -m68030 -Wall -Wextra -o $@ $< -lamiga -noixemul

clean:
	@rm -f $(OBJ) $(TARGET) $(AXTARGET)

docker-build:
	@echo "DOCKER mhi -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
