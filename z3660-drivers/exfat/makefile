# SPDX-License-Identifier: GPL-2.0-or-later
#
# exFAT filesystem for MorphOS / AmigaOS (Z3660 build)
#
# Builds inside the same amiga-gcc:16.2 docker image used by the other
# Z3660 drivers (usb, scsi, floppy, ...), so no local Amiga toolchain is
# required on the host.

BUILD ?= docker

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc5/m68k-amigaos
AMIGA_BIN := /opt/amiga/m68k-amigaos-16.2.rc5/bin/
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
AMIGA_BIN :=
endif

CC      = $(AMIGA_BIN)m68k-amigaos-gcc
STRIP   ?= $(AMIGA_BIN)m68k-amigaos-strip
AR      ?= $(AMIGA_BIN)m68k-amigaos-ar
RANLIB  ?= $(AMIGA_BIN)m68k-amigaos-ranlib
RM      := rm -f
CHMOD   := chmod
CP      := cp -f

DOCKER_RUN = docker run --rm --user $$(id -u):$$(id -g) -v $(abspath ..):/work -w /work/exfat amiga-gcc:16.2

CFLAGS  = -O2 -Wall -m68020 -m68881 -ffast-math -fomit-frame-pointer -fno-builtin \
          -Wno-strict-aliasing -Wno-unused-variable -Wno-pointer-sign

LFLAGS  = -lm -noixemul -nostartfiles
CDEFS   = \
	-D__AMIGADATE__=\"$(shell date "+%d.%m.%y")\" \
	-D__YEAR__=\"$(shell date "+%Y")\" \
	-D__68881__ \
#	-D__READ_ONLY__

NAME = exFATFileSystem

OFILES = \
	fs_startup.o \
	fs_disk.o \
	fs_lock.o \
	fs_main.o \
	fs_notify.o \
	fs_ops.o \
	fs_os3.o \
	fs_packet.o \
	fs_scsi.o \
	fs_string.o \
	fs_support.o \
	fs_timer.o \
	ef_cluster.o \
	ef_format.o \
	ef_io.o \
	ef_log.o \
	ef_lookup.o \
	ef_mount.o \
	ef_node.o \
	ef_time.o \
	ef_utf.o \
	ef_utils.o

#------------------------------------------------------------------------------

MAKE_TARGETS = $(NAME)

all: build

build: $(BUILD)-build

local-build:
	@echo "LOCAL exfat -> $(NAME)"
	@$(MAKE) $(MAKE_TARGETS)

$(NAME): $(OFILES)
	@echo "LD $@"
	@$(CC) $(OFILES) -o $@.debug $(LFLAGS)
	@echo "STRIP $@"
	@$(STRIP) --strip-all --strip-unneeded --remove-section .comment $@.debug -o $@
	@$(CHMOD) +x $(NAME)

.c.o:
	@echo "CC $<"
	@$(CC) $(CDEFS) $(CFLAGS) -c $< -o $@

#------------------------------------------------------------------------------

clean:
	@echo "CLEAN $(NAME)"
	@$(RM) -f $(OFILES) $(NAME) $(NAME).debug

docker-build:
	@echo "DOCKER exfat -> $(NAME)"
	@$(DOCKER_RUN) make $(MAKE_TARGETS)

docker-clean:
	@$(DOCKER_RUN) make clean

.PHONY: all build local-build clean docker-build docker-clean
