# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 Floppy driver (AmigaOS m68k target).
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

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/floppy amiga-gcc:16.2

TARGET = z3660_floppy.device
SRC    = z3660_floppy.c
OBJ    = z3660_floppy.o

CFLAGS   ?= -m68020 -O2 -Wall -Wextra -fomit-frame-pointer
# -nostartfiles

CPPFLAGS ?= -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  ?= -noixemul -nostartfiles
#-nostdlib
LDLIBS   = -lc -lamiga -ldebug

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL floppy -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)
#	@echo "STRIP  $@"
#	@$(STRIP) --strip-all $@
	@$(RM) $(OBJ)

$(OBJ): $(SRC)
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(TARGET)

docker-build:
	@echo "DOCKER floppy -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
