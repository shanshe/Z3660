# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 AHI driver (AmigaOS m68k target).
#
# The source includes ../common/z3660_regs.h, so the Docker build must mount
# the repository root, not just this directory.

BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc6/bin/
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
endif
AMIGA_LIB    ?= $(AMIGA_PREFIX)/ndk/lib/libs/amiga.lib

# Plain assignment, not ?=: make predefines CC as "cc".
CC = $(AMIGA_BIN)m68k-amigaos-gcc
STRIP ?= $(AMIGA_BIN)m68k-amigaos-strip
VASM  ?= $(AMIGA_BIN)vasmm68k_mot

SYSINC_I     ?= -I$(AMIGA_PREFIX)/ndk-include -I$(AMIGA_PREFIX)/include

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/ahi amiga-gcc:16.2

TARGET = z3660ax.audio
OBJ    = z3660ax-ahi.o asmfuncs.o

CFLAGS  ?= -O3 -m68020 -m68881 -fomit-frame-pointer -nostartfiles -Wall -Wextra	
CPPFLAGS = -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  = -noixemul
PRINTF_FLOAT_FLAGS ?= -Wl,-u,_printf_float
LDLIBS   = $(AMIGA_LIB) -lm -lgcc

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL ahi -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) $(PRINTF_FLOAT_FLAGS) -o $@ $(OBJ) $(LDLIBS)
#	@echo "STRIP  $@"
#	@$(STRIP) --strip-all $@
	@echo "AS  prefsfile.a"
	@$(VASM) -quiet -phxass -m68020 -Fhunk $(SYSINC_I) prefsfile.a -o PREFSFILE.uncut
	@echo "BIN Z3660AX"
	@dd bs=1 skip=40 if=PREFSFILE.uncut of=Z3660AX
	@$(RM) PREFSFILE.uncut
	@$(RM) $(OBJ)

z3660ax-ahi.o: z3660ax-ahi.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

asmfuncs.o: asmfuncs.s
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(TARGET)

docker-build:
	@echo "DOCKER ahi -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
