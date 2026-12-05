# SPDX-License-Identifier: 0BSD

# Z3660.card -- Z3660 Picasso96 RTG driver (AmigaOS m68k target).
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

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v ..:/work -w /work/rtg amiga-gcc:16.2

TARGET = Z3660.card
SRC    = gfx.c
OBJ    = gfx.o

CFLAGS  ?= -O2 -m68020 -m68881 -fomit-frame-pointer -DDMARTG -nostartfiles -Wall -Wextra
# Debug build: make DEBUG=1 adds -DDEBUG (enables KPrintF debug output)
ifeq ($(DEBUG),1)
CFLAGS  += -DDEBUG
endif
CPPFLAGS = -DNO_INLINE_STDARG -I. -I$(AMIGA_PREFIX)/include
LDFLAGS  = -noixemul
PRINTF_FLOAT_FLAGS ?= -Wl,-u,_printf_float
LDLIBS   = $(AMIGA_LIB) -lm -lgcc
# kprintf() lives in debug.lib; only needed for DEBUG builds
ifeq ($(DEBUG),1)
LDLIBS  += -ldebug
endif

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL rtg -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) $(LDFLAGS) $(PRINTF_FLOAT_FLAGS) -o $@ $(OBJ) $(LDLIBS)
#	$(STRIP) --strip-all $@
	@$(RM) $(OBJ)

$(OBJ): $(SRC)
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(TARGET)

docker-build:
	@echo "DOCKER rtg -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
