#
# makefile for building z3660 drivers
#

UAEPATH := ~/Documents/FS-UAE/HardDrives/Almacen/z3660_drivers

SRC_AHI  = ahi
SRC_MHI  = mhi
SRC_RTG  = rtg
SRC_ETH  = eth
SRC_ZTP  = ZTop
SRC_ZAC  = z3660_autoconfig
SRC_W3D  = Z3660_Wazp3D
SRC_W3DQ = Z3660_Warp3D

# Which Warp3D.library goes into the ADF and therefore onto the pen drive. The default is the
# driver that works; the new transport is asked for:
#
#   make A4000 W3D_LIB=Z3660_Warp3D/Warp3D.library
#
# and the A4000 target then prints which of the two it just copied.
W3D_LIB ?= $(SRC_W3D)/Wazp3D.library
# Forwarded to the new driver's Makefile; 1 compiles the command ring in.
W3D_QUEUE ?= 0
SRC_SCSI = scsi
SRC_MPG  = mpg
SRC_USB  = usb
SRC_KICK31_060 = kick31_060
SRC_FLP  = floppy
# The ROM lives in scsi/: it is built by the SCSI device rule (makerom is there).
SRC_ROM  = scsi
SRC_EXFAT = exfat

RM = @rm -rf
CP = cp -f

BUILD ?= docker

# Whether the ROM carries the floppy driver as well as the SCSI one.
#
#   0 (default)  SCSI only, 16 KB -> the v1.5 layout, which boots on the 060
#   1            both drivers, 32 KB -> the v1.6 layout, which does not
#
# v1.5 booted on the 060 and v1.6 does not, and the only difference between the
# two was the floppy device going into the ROM. So the default is the layout
# that is known to boot, and it holds for EVERY entry point - plain 'make',
# 'make adf', 'make scsi', 'make rom' - with no extra argument to remember.
#
# To put the floppy back in the ROM once it is fixed:
#   make BUILD=local PIFLP_IN_ROM=1 rom
# Local ROM settings, when they exist. The Makefile ALWAYS reads them, so they apply
# to every entry point - including `make adf` - with no extra arguments. See rom_config.mk.
-include rom_config.mk

PIFLP_IN_ROM ?= 0
# Whether the boot loader actually LOADS the floppy driver. Separate from
# PIFLP_IN_ROM on purpose: "it sits in the ROM" and "something loads it" are two
# different questions and want answering one at a time. Defaults to following it.
#   make PIFLP_IN_ROM=1 PIFLP_LOAD=0 rom    floppy in the ROM, nothing loads it
PIFLP_LOAD ?= $(PIFLP_IN_ROM)
# DIAGNOSTIC (temporary): zero the floppy driver's 4AFC inside the ROM image.
PIFLP_HIDE_ROMTAG ?= 0
ROM_FLP_DEP = $(if $(filter 1,$(PIFLP_IN_ROM)),$(SRC_FLP)/z3660_floppy.device,)

ifeq ($(BUILD),local)
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos-16.2.rc6/m68k-amigaos
else
AMIGA_PREFIX ?= /opt/amiga/m68k-amigaos
endif

.PHONY: all
all: clean $(SRC_RTG)/Z3660.card $(SRC_ETH)/Z3660Net.device $(SRC_ZTP)/ZTop $(SRC_ZAC)/z3660_autoconfig $(SRC_W3D)/Wazp3D.library $(SRC_AHI)/z3660ax.audio $(SRC_MHI)/mhiz3660.library $(SRC_SCSI)/z3660_scsi.device $(SRC_KICK31_060)/kick060.rom $(SRC_MPG)/mpeg_streamer $(SRC_USB)/z3660_usb.device $(SRC_FLP)/z3660_floppy.device $(SRC_EXFAT)/exFATFileSystem

$(SRC_RTG)/Z3660.card: $(SRC_RTG)/gfx.c $(SRC_RTG)/gfx.h $(SRC_RTG)/rtg.h common/z3660_regs.h
	@$(MAKE) -C $(SRC_RTG) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX) DEBUG=$(DEBUG)
	$(CP) $(SRC_RTG)/Z3660.card $(UAEPATH)/Libs/Picasso96
	$(CP) $(SRC_RTG)/Monitors/Z3660 $(UAEPATH)/Devs/Monitors
	$(CP) $(SRC_RTG)/Monitors/Z3660.info $(UAEPATH)/Devs/Monitors
	$(CP) $(SRC_RTG)/p96-z3660-hdmi $(UAEPATH)/Devs

$(SRC_AHI)/z3660ax.audio: $(SRC_AHI)/z3660ax-ahi.c $(SRC_AHI)/asmfuncs.s
	@$(MAKE) -C $(SRC_AHI) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_AHI)/z3660ax.audio $(UAEPATH)/Devs/AHI
	$(CP) $(SRC_AHI)/Z3660AX $(UAEPATH)/Devs/AudioModes

$(SRC_MHI)/mhiz3660.library: $(SRC_MHI)/StartUp.c $(SRC_MHI)/LibInit.c $(SRC_MHI)/mhi_z3660.c $(SRC_MHI)/asmfuncs.s
	@$(MAKE) -C $(SRC_MHI) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_MHI)/mhiz3660.library $(UAEPATH)/Libs/MHI
	$(CP) $(SRC_MHI)/axmp3 $(UAEPATH)/C

$(SRC_MPG)/mpeg_streamer: $(SRC_MPG)/mpeg_streamer.c
	@$(MAKE) -C $(SRC_MPG) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX) diag
	$(CP) $(SRC_MPG)/mpeg_streamer $(UAEPATH)/C

# The SCSI device target runs makerom, which builds z3660_scsi.rom out of BOTH
# drivers: the SCSI one and ../floppy/z3660_floppy.device. Declare that
# dependency, otherwise the SCSI is built first (it comes first in `all`) and
# makerom fails with "Missing ../floppy/z3660_floppy.device".
$(SRC_SCSI)/z3660_scsi.device: $(SRC_SCSI)/z3660_scsi.c $(SRC_SCSI)/z3660_scsi_enums.h $(SRC_SCSI)/makerom.c $(SRC_SCSI)/bootrom.asm $(SRC_FLP)/z3660_floppy.device
	@$(MAKE) -C $(SRC_SCSI) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX) PIFLP_IN_ROM=$(PIFLP_IN_ROM) PIFLP_LOAD=$(PIFLP_LOAD) PIFLP_HIDE_ROMTAG=$(PIFLP_HIDE_ROMTAG)
	$(CP) $(SRC_SCSI)/z3660_scsi.device $(UAEPATH)/Devs

$(SRC_FLP)/z3660_floppy.device: $(SRC_FLP)/z3660_floppy.c $(SRC_FLP)/z3660_floppy.h $(SRC_FLP)/z3660_floppy_enums.h $(SRC_FLP)/newstyle.h common/z3660_regs.h
	@$(MAKE) -C $(SRC_FLP) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_FLP)/z3660_floppy.device $(UAEPATH)/Devs

$(SRC_USB)/z3660_usb.device: $(SRC_USB)/z3660_usb_device.c $(SRC_USB)/z3660_usb.h
	@$(MAKE) -C $(SRC_USB) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_USB)/z3660_usb.device $(UAEPATH)/Devs/USBHardware

$(SRC_KICK31_060)/kick060.rom: $(SRC_KICK31_060)/kick31_060.asm
	@$(MAKE) -C $(SRC_KICK31_060) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_KICK31_060)/kick060.rom $(UAEPATH)/kicks
	$(CP) $(SRC_KICK31_060)/kick060_z3660scsi.rom $(UAEPATH)/kicks
	$(CP) $(SRC_KICK31_060)/kick060_noscsi.rom $(UAEPATH)/kicks
	$(CP) $(SRC_KICK31_060)/kick060_z3660scsi_noscsi.rom $(UAEPATH)/kicks

$(SRC_ETH)/Z3660Net.device: $(SRC_ETH)/deviceheader.c $(SRC_ETH)/deviceinit.c $(SRC_ETH)/device.c $(SRC_ETH)/device.h $(SRC_ETH)/compiler.h $(SRC_ETH)/macros.h $(SRC_ETH)/sana2.h $(SRC_ETH)/version.h
	@$(MAKE) -C $(SRC_ETH) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_ETH)/Z3660Net.device $(UAEPATH)/Devs/Networks

$(SRC_ZTP)/ZTop: $(SRC_ZTP)/ZTop.c common/z3660_regs.h
	@$(MAKE) -C $(SRC_ZTP) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_ZTP)/ZTop $(UAEPATH)
	$(CP) $(SRC_ZTP)/ZTop.info $(UAEPATH)
	$(CP) $(SRC_ZTP)/Disk.info $(UAEPATH)

$(SRC_ZAC)/z3660_autoconfig: $(SRC_ZAC)/z3660_autoconfig.c common/z3660_regs.h
	@$(MAKE) -C $(SRC_ZAC) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_ZAC)/z3660_autoconfig $(UAEPATH)/C

$(SRC_W3D)/Wazp3D.library: $(SRC_W3D)/Wazp3D_lib.c $(SRC_W3D)/Wazp3D_w3shim.c $(SRC_W3D)/Wazp3D.h
	@$(MAKE) -C $(SRC_W3D) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)
	$(CP) $(SRC_W3D)/Wazp3D.library $(UAEPATH)/Libs/Warp3D.library

# The new transport (command ring, see Z3660_Warp3D/OPCODES.md). It is NOT part of `all`: it
# installs over the same Libs:Warp3D.library, so building it by accident would silently replace
# the driver that works. `make wazp3d` puts the old one back.
.PHONY: FORCE
FORCE:

$(SRC_W3DQ)/Warp3D.library: FORCE $(SRC_W3DQ)/Warp3D_w3shim.c $(SRC_W3DQ)/w3d_queue.c common/w3d_queue.h
	@$(MAKE) -C $(SRC_W3DQ) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX) W3D_QUEUE=$(W3D_QUEUE)
	$(CP) $(SRC_W3DQ)/Warp3D.library $(UAEPATH)/Libs/Warp3D.library

.PHONY: wazp3d warp3d
wazp3d: $(SRC_W3D)/Wazp3D.library
warp3d: $(SRC_W3DQ)/Warp3D.library

$(SRC_EXFAT)/exFATFileSystem: $(SRC_EXFAT)/fs_disk.c $(SRC_EXFAT)/ef_mount.c $(SRC_EXFAT)/ef_io.c
	@$(MAKE) -C $(SRC_EXFAT) clean build BUILD=$(BUILD) AMIGA_PREFIX=$(AMIGA_PREFIX)

clean: clean_scsi clean_floppy clean_kickrom clean_eth clean_ztop clean_z3660_autoconfig clean_rtg clean_soft3d clean_mhi clean_ahi clean_mpg clean_usb clean_rom clean_exfat
	@echo cleaning...

.PHONY: clean_rom
clean_rom:
	$(RM) $(SRC_ROM)/z3660_scsi.rom
	$(RM) $(SRC_ROM)/bootrom
	$(RM) $(SRC_ROM)/makerom
	$(RM) $(SRC_ROM)/bootrom_uncut

.PHONY: clean_usb
clean_usb:
	$(RM) $(SRC_USB)/z3660_usb.device
	$(RM) $(SRC_USB)/*.o

.PHONY: clean_rtg
clean_rtg:
	$(RM) $(SRC_RTG)/Z3660.card

.PHONY: clean_scsi
clean_scsi:
	$(RM) $(SRC_SCSI)/z3660_scsi.device
	$(RM) $(SRC_SCSI)/z3660_scsi.rom
	$(RM) $(SRC_SCSI)/*.o
	$(RM) $(SRC_SCSI)/bootrom

.PHONY: clean_floppy
clean_floppy:
	$(RM) $(SRC_FLP)/z3660_floppy.device
	$(RM) $(SRC_FLP)/*.o
	$(RM) $(SRC_FLP)/bootrom

.PHONY: clean_eth
clean_eth:
	$(RM) $(SRC_ETH)/Z3660Net.device

.PHONY: clean_ztop
clean_ztop:
	$(RM) $(SRC_ZTP)/ZTop

.PHONY: clean_z3660_autoconfig
clean_z3660_autoconfig:
	$(RM) $(SRC_ZAC)/z3660_autoconfig

.PHONY: clean_kickrom
clean_kickrom:
	$(RM) $(SRC_KICK31_060)/kick060.rom
	$(RM) $(SRC_KICK31_060)/kick060_scsi.rom
	$(RM) $(SRC_KICK31_060)/kick060_z3660scsi.rom
	$(RM) $(SRC_KICK31_060)/kick060_z3660scsi_noscsi.rom

.PHONY: clean_soft3d
clean_soft3d:
	$(RM) $(SRC_W3D)/Wazp3D56.o
	$(RM) $(SRC_W3D)/Wazp3D_lib.o
	$(RM) $(SRC_W3D)/Wazp3D.library

.PHONY: clean_mhi
clean_mhi:
	$(RM) $(SRC_MHI)/axmp3
	$(RM) $(SRC_MHI)/mhiz3660.library

.PHONY: clean_mpg
clean_mpg:
	$(RM) $(SRC_MPG)/mpeg_streamer.o
	$(RM) $(SRC_MPG)/mpeg_streamer

.PHONY: clean_ahi
clean_ahi:
	$(RM) $(SRC_AHI)/z3660ax.audio
	$(RM) $(SRC_AHI)/Z3660AX

.PHONY: clean_exfat
clean_exfat:
	$(RM) $(SRC_EXFAT)/exFATFileSystem
	$(RM) $(SRC_EXFAT)/exFATFileSystem.debug
	$(RM) $(SRC_EXFAT)/*.o

adf: all $(W3D_LIB)
	@echo creating adf...
	$(RM)   0_Z3660.adf
	xdftool 0_Z3660.adf format z3660Drivers DOS1 + makedir C + makedir L + makedir Libs + makedir Libs/Picasso96 + makedir Libs/MHI + makedir Devs + makedir Devs/Monitors + makedir Devs/Networks + makedir Devs/AudioModes + makedir Devs/USBHardware + makedir Devs/AHI + makedir Devs/DOSDrivers

	xdftool 0_Z3660.adf write $(SRC_RTG)/Z3660.card Libs/Picasso96
	xdftool 0_Z3660.adf write $(SRC_RTG)/Monitors/Z3660 Devs/Monitors
	xdftool 0_Z3660.adf write $(SRC_RTG)/Monitors/Z3660.info Devs/Monitors
	xdftool 0_Z3660.adf write $(SRC_RTG)/p96-z3660-hdmi Devs
	xdftool 0_Z3660.adf write $(SRC_AHI)/z3660ax.audio Devs/AHI
	xdftool 0_Z3660.adf write $(SRC_AHI)/Z3660AX Devs/AudioModes
	xdftool 0_Z3660.adf write $(SRC_MHI)/mhiz3660.library Libs/MHI
	xdftool 0_Z3660.adf write $(SRC_MHI)/axmp3 C
	xdftool 0_Z3660.adf write $(SRC_MPG)/mpeg_streamer C
	xdftool 0_Z3660.adf write $(SRC_ETH)/Z3660Net.device Devs/Networks
	xdftool 0_Z3660.adf write $(SRC_ETH)/Z3660Net_beta21.device Devs/Networks
	xdftool 0_Z3660.adf write $(SRC_ZAC)/z3660_autoconfig C
	xdftool 0_Z3660.adf write $(SRC_ZTP)/ZTop
	xdftool 0_Z3660.adf write $(SRC_ZTP)/ZTop.info
	xdftool 0_Z3660.adf write $(SRC_ZTP)/Disk.info
	xdftool 0_Z3660.adf write $(SRC_SCSI)/z3660_scsi.device Devs
	xdftool 0_Z3660.adf write $(SRC_FLP)/z3660_floppy.device Devs
	xdftool 0_Z3660.adf write $(SRC_USB)/z3660_usb.device Devs/USBHardware
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/exFATFileSystem L
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/amiga_files/SDFAT0 Devs/DOSDrivers
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/amiga_files/SDFAT0.info Devs/DOSDrivers
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/amiga_files/SDFAT1 Devs/DOSDrivers
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/amiga_files/SDFAT1.info Devs/DOSDrivers
	xdftool 0_Z3660.adf write $(SRC_EXFAT)/amiga_files/filesysbox.library Libs
	xdftool 0_Z3660.adf write $(W3D_LIB) Libs/Warp3D.library + list

.PHONY: A4000
# The pen drive has to be mounted BEFORE anything is built: checking it at the end meant
# five minutes of compiling for a copy that could never happen. The check is its own
# recipe and the build is a recursive call, so nothing runs if the volume is missing.
A4000:
	@if [ ! -d /Volumes/A4000 ]; then \
		echo ""; \
		echo "  *** /Volumes/A4000 IS NOT MOUNTED ***"; \
		echo "  Plug the pen drive in and try again. Nothing has been compiled."; \
		echo ""; \
		exit 1; \
	fi
	@$(MAKE) adf
	@if strings 0_Z3660.adf | grep -q "queue ON"; then \
		echo "  Libs/Warp3D.library in the ADF: the NEW one, transport ON (ring)"; \
	elif strings 0_Z3660.adf | grep -q "queue OFF"; then \
		echo "  Libs/Warp3D.library in the ADF: the NEW one, transport OFF (same as the usual one)"; \
	else \
		echo "  Libs/Warp3D.library in the ADF: the usual one (Z3660_Wazp3D)"; \
	fi
	@echo "  identity in the ADF: $$(strings 0_Z3660.adf | grep -o 'W3DQ:lib [^ ]* [^ ]*' | head -1)"
	$(CP) 0_Z3660.adf /Volumes/A4000/0_Z3660.adf
	@cmp -s 0_Z3660.adf /Volumes/A4000/0_Z3660.adf \
		|| { echo "  *** the copy on the pen drive does not match ***"; exit 1; }
	@echo "  copied and verified in /Volumes/A4000/0_Z3660.adf"
	@$(RM) 0_Z3660.adf
	diskutil eject /Volumes/A4000
	@echo "Ejected"

# The experiment in one word, with no variables to forget: the new driver with the ring.
.PHONY: A4000-warp3d
A4000-warp3d:
	@$(MAKE) A4000 W3D_LIB=$(SRC_W3DQ)/Warp3D.library W3D_QUEUE=1

rtg: clean_rtg $(SRC_RTG)/Z3660.card

scsi: clean_scsi $(SRC_SCSI)/z3660_scsi.device

floppy: clean_floppy $(SRC_FLP)/z3660_floppy.device

eth: clean_eth $(SRC_ETH)/Z3660Net.device

ZTop: clean_ztop $(SRC_ZTP)/ZTop

autoconfig: clean_z3660_autoconfig $(SRC_ZAC)/z3660_autoconfig

kickrom: clean_kickrom $(SRC_KICK31_060)/kick060.rom

soft3d: clean_soft3d $(SRC_W3D)/Wazp3D.library

mhi: clean_mhi $(SRC_MHI)/mhiz3660.library

mpg: clean_mpg $(SRC_MPG)/mpeg_streamer $(SRC_MPG)/mpeg_streamer.h

ahi: clean_ahi $(SRC_AHI)/z3660ax.audio $(SRC_AHI)/Z3660AX

usb: clean_usb $(SRC_USB)/z3660_usb.device

# The ROM itself is produced by the SCSI device rule above (it runs makerom), so
# it is not a separate target here.
rom: clean_rom clean_scsi $(SRC_SCSI)/z3660_scsi.device $(ROM_FLP_DEP)
	@sz=$$(stat -f %z $(SRC_SCSI)/z3660_scsi.rom); \
	 echo ""; \
	 printf "  final ROM: %s bytes (%sK) -- PIFLP_IN_ROM=$(PIFLP_IN_ROM) PIFLP_LOAD=$(PIFLP_LOAD)\n" "$$sz" "$$((sz/1024))"; \
	 if [ "$$sz" -gt 16384 ]; then \
		echo "  WITH the floppy inside -> NOT the v1.5 reproduction"; \
	 else \
		echo "  WITHOUT the floppy -> v1.5 reproduction, this is the good one"; \
	 fi

exfat: clean_exfat $(SRC_EXFAT)/exFATFileSystem

