# SPDX-License-Identifier: 0BSD

BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc6/bin/
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
endif

CC = $(AMIGA_BIN)m68k-amigaos-gcc
STRIP ?= $(AMIGA_BIN)m68k-amigaos-strip

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/usb amiga-gcc:16.2

TARGET = z3660_usb.device
SRC    = z3660_usb_device.c
OBJ    = z3660_usb_device.o

CFLAGS   ?= -m68020 -mtune=68020-60 -msoft-float -s -Wall -Wextra -fomit-frame-pointer -nostartfiles -O2
CPPFLAGS ?= -DNO_INLINE_STDARG -I. -I.. -I$(AMIGA_PREFIX)/include
LDFLAGS  ?= -lgcc -lc

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL usb -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS)
	@$(RM) $(OBJ)

$(OBJ): $(SRC)
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(CFLAGS) -c -o $@ $<

clean:
	@rm -f $(OBJ) $(TARGET)

docker-build:
	@echo "DOCKER usb -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
