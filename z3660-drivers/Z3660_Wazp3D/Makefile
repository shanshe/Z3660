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

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/Z3660_Wazp3D amiga-gcc:16.2

TARGET = Wazp3D.library
OBJ    = Wazp3D_lib.o Wazp3D_w3shim.o

WARP3D_COPTS  ?= -m68020-40 -m68881 -nostartfiles -noixemul -Wall -Wextra
WARP3D_COPTS  += -DMOTOROLAORDER -D__Z3660__ -DWAZP3DDEBUG -DSOFT3DLIB
CPPFLAGS      ?= -I. -I$(AMIGA_PREFIX)/include

MAKE_TARGETS = $(TARGET)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL Z3660_Wazp3D -> $(TARGET)"
	@$(MAKE) $(MAKE_TARGETS)

Wazp3D_lib.o: Wazp3D_lib.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(WARP3D_COPTS) -O0 -c $< -o $@

Wazp3D_w3shim.o: Wazp3D_w3shim.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(WARP3D_COPTS) -O0 -c $< -o $@

Wazp3D56.o: Wazp3D56.c
	@echo "CC  $<"
	@$(CC) $(CPPFLAGS) $(WARP3D_COPTS) -O0 -c $< -o $@

$(TARGET): $(OBJ)
	@echo "LD  $@"
	@$(CC) $(OBJ) -o $@ -nostartfiles -noixemul -lm -ldebug -lamiga
	@$(STRIP) --strip-all $@

clean:
	@rm -f Wazp3D_lib.o Wazp3D_w3shim.o Wazp3D56.o $(TARGET)

docker-build:
	@echo "DOCKER Z3660_Wazp3D -> $(TARGET)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
