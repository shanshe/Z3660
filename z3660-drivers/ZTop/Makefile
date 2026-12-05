# SPDX-License-Identifier: 0BSD

# ZTop -- Z3660 configuration utility (AmigaOS m68k target).
#
# The source includes ../common/z3660_regs.h, so the Docker build must mount
# the repository root, not just this directory.

BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc6/bin/
REACTION_LIB ?= $(AMIGA_PREFIX)/vbcc/lib/reaction.lib
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
REACTION_LIB ?= $(AMIGA_PREFIX)/vbcc/targets/m68k-amigaos/lib/reaction.lib
endif
AMIGA_LIB    ?= $(AMIGA_PREFIX)/ndk/lib/libs/amiga.lib

# Plain assignment, not ?=: make predefines CC as "cc".
CC = $(AMIGA_BIN)m68k-amigaos-gcc
STRIP ?= $(AMIGA_BIN)m68k-amigaos-strip

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v ..:/work -w /work/ZTop amiga-gcc:16.2

TARGET = ZTop
SRC    = ZTop.c
CORE_OBJ = ztop_core/ztop_config.o ztop_core/ztop_nav.o
OBJ    = ZTop.o

CFLAGS  ?= -O2 -m68020 -m68881 -fomit-frame-pointer
CPPFLAGS = -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  = -noixemul
PRINTF_FLOAT_FLAGS ?= -Wl,-u,_printf_float
LDLIBS   = $(REACTION_LIB) $(AMIGA_LIB) -lm -lgcc

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL ZTop -> $(TARGET)"
	@$(MAKE) BUILD=$(BUILD) $(MAKE_TARGETS)

$(TARGET): $(OBJ) $(CORE_OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) $(PRINTF_FLOAT_FLAGS) -o $@ $(OBJ) $(CORE_OBJ) $(LDLIBS)
	@$(STRIP) --strip-all $@

$(OBJ): $(SRC)
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

ztop_core/ztop_config.o: ztop_core/ztop_config.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

ztop_core/ztop_nav.o: ztop_core/ztop_nav.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(CORE_OBJ) $(TARGET)

docker-build:
	@echo "DOCKER ZTop -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
