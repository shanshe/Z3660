/*
 * Z3660 Graphics Card Driver based on MNT ZZ9000 rev 1.13
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * GNU General Public License v3.0 or later
 */

/*
 * MNT ZZ9000 Amiga Graphics Card Driver (ZZ9000.card)
 * Copyright (C) 2016-2020, Lukas F. Hartmann <lukas@mntre.com>
 *                          MNT Research GmbH, Berlin
 *                          https://mntre.com
 *
 * More Info: https://mntre.com/zz9000
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 * GNU General Public License v3.0 or later
 *
 * https://spdx.org/licenses/GPL-3.0-or-later.html
 *
 */
#ifndef ZZREGS_H

#define ZZREGS_H
// Registers offsets relative to the register base, although the offset on the ARM side is always 0.

enum zz_reg_offsets {
   REG_ZZ_MODE           = 0x100,
   REG_ZZ_CONFIG         = 0x104,
//   REG_ZZ_SPRITE_X       = 0x108,
//   REG_ZZ_SPRITE_Y       = 0x10C,

//   REG_ZZ_X1             = 0x110,
//   REG_ZZ_Y1             = 0x114,
//   REG_ZZ_X2             = 0x118,
//   REG_ZZ_Y2             = 0x11C,

//   REG_ZZ_PAN            = 0x120,
//   REG_ZZ_ROW_PITCH      = 0x124,
//   REG_ZZ_X3             = 0x128,
//   REG_ZZ_Y3             = 0x12C,

//   REG_ZZ_RGB            = 0x130,
//   REG_ZZ_FILLRECT       = 0x134,
//   REG_ZZ_COPYRECT       = 0x138,
//   REG_ZZ_FILLTEMPLATE   = 0x13C,

//   REG_ZZ_BLIT_SRC       = 0x140,
//   REG_ZZ_BLIT_DST       = 0x144,
//   REG_ZZ_COLORMODE      = 0x148,
//   REG_ZZ_SRC_PITCH      = 0x14C,

//   REG_ZZ_RGB2           = 0x150,
//   REG_ZZ_P2C            = 0x154,
//   REG_ZZ_DRAWLINE       = 0x158,
//   REG_ZZ_P2D            = 0x15C,

//   REG_ZZ_USER1          = 0x160,
//   REG_ZZ_USER2          = 0x164,
//   REG_ZZ_USER3          = 0x168,
//   REG_ZZ_USER4          = 0x16C,

//   REG_ZZ_INVERTRECT     = 0x170,
   REG_ZZ_SPRITE_BITMAP  = 0x174,
//   REG_ZZ_SPRITE_COLORS  = 0x178,
   REG_ZZ_VBLANK_STATUS  = 0x17C,

   REG_ZZ_BLITTER_DMA_OP = 0x180,
   REG_ZZ_ACC_OP         = 0x184,
//   REG_ZZ_SET_SPLIT_POS  = 0x188,
   REG_ZZ_ORIG_RES       = 0x18C,

   REG_ZZ_ETH_TX         = 0x190,
   REG_ZZ_ETH_RX         = 0x194,
   REG_ZZ_ETH_MAC_HI     = 0x198,
   REG_ZZ_ETH_MAC_LO     = 0x19C,

   REG_ZZ_FW_VERSION     = 0x1A0,
   REG_ZZ_ETH_RX_ADDRESS = 0x1A4,
   REG_ZZ_INT_STATUS     = 0x1A8,
   REG_ZZ_RESERVED_1AC   = 0x1AC,

   REG_ZZ_USB_CMD_OP     = 0x1B0,
   REG_ZZ_USB_STATUS     = 0x1B4,
   REG_ZZ_USB_RESERVED0  = 0x1B8,
   REG_ZZ_USB_RESERVED1  = 0x1BC,

   REG_ZZ_DECODER_PARAM  = 0x1C0,
   REG_ZZ_DECODER_VAL    = 0x1C4,
   REG_ZZ_DECODE         = 0x1C8,
   REG_ZZ_DECODER_FIFOTX = 0x1CC,

   REG_ZZ_DECODER_FIFORX = 0x1D0,
   REG_ZZ_TEMPERATURE    = 0x1D4,
   REG_ZZ_VOLTAGE_AUX    = 0x1D8,
   REG_ZZ_VOLTAGE_INT    = 0x1DC,

   REG_ZZ_SET_FEATURE    = 0x1E0,
   REG_ZZ_AUDIO_SWAB     = 0x1E4,
   REG_ZZ_AUDIO_SCALE    = 0x1E8,
   REG_ZZ_AUDIO_PARAM    = 0x1EC,

   REG_ZZ_AUDIO_VAL      = 0x1F0,
   REG_ZZ_AUDIO_CONFIG   = 0x1F4,
   REG_ZZ_CPU_FREQ       = 0x1F8,
   REG_ZZ_DEBUG          = 0x1FC,

   ZZ_CUSTOM_VIDMODE     = 0x200,
   ZZ_CUSTOM_VIDMODE_DATA= 0x204,
   REG_ZZ_EMULATION_USED = 0x208,
   REG_ZZ_JIT_ENABLE     = 0x20C,

   REG_ZZ_BOOTMODE       = 0x210,
   REG_ZZ_APPLY_BOOTMODE = 0x214,
   REG_ZZ_SCSIBOOT_EN    = 0x218,
   REG_ZZ_AUTOC_RAM_EN   = 0x21C,

   REG_ZZ_LTC_TEMP       = 0x220,
   REG_ZZ_LTC_V1         = 0x224,
   REG_ZZ_LTC_V2         = 0x228,
   REG_ZZ_LTC_060_TEMP   = 0x22C,

   REG_ZZ_LTC_VCC        = 0x230,
   REG_ZZ_CPU_RAM_EN     = 0x234,
   REG_ZZ_KS_SEL         = 0x238,
   REG_ZZ_EXT_KS_SEL     = 0x23C,

   REG_ZZ_KS_SEL_TXT     = 0x240,
   REG_ZZ_EXT_KS_SEL_TXT = 0x244,
   REG_ZZ_SCSI_SEL_0     = 0x248,
   REG_ZZ_SCSI_SEL_1     = 0x24C,

   REG_ZZ_SCSI_SEL_2     = 0x250,
   REG_ZZ_SCSI_SEL_3     = 0x254,
   REG_ZZ_SCSI_SEL_4     = 0x258,
   REG_ZZ_SCSI_SEL_5     = 0x25C,

   REG_ZZ_SCSI_SEL_6     = 0x260,
   REG_ZZ_SCSI_SEL_TXT   = 0x264,
   REG_ZZ_APPLY_SCSI     = 0x268,
   REG_ZZ_APPLY_ALL      = 0x26C,

   REG_ZZ_SOFT3D_OP      = 0x270,
   REG_ZZ_TEST_ENABLE    = 0x274,
   REG_ZZ_BPTON          = 0x278,
   REG_ZZ_BPTOFF         = 0x27C,

   REG_ZZ_FW_BETA        = 0x280,
   REG_ZZ_FW_ALFA        = 0x284,
   REG_ZZ_AUTOC_RTG_EN   = 0x288,
   REG_ZZ_APPLY_MISC     = 0x28C,

   REG_ZZ_APPLY_PRESET   = 0x290,
   REG_ZZ_PRESET_SEL     = 0x294,
   REG_ZZ_PRESET_SEL_TXT = 0x298,
   REG_ZZ_DELETE_PRESET  = 0x29C,

   REG_ZZ_ADF_SEL_0      = 0x2A0,
   REG_ZZ_ADF_SEL_1      = 0x2A4,
   REG_ZZ_ADF_SEL_2      = 0x2A8,
   REG_ZZ_ADF_SEL_3      = 0x2AC,

   REG_ZZ_ADF_SEL_4      = 0x2B0,
   REG_ZZ_ADF_SEL_5      = 0x2B4,
   REG_ZZ_ADF_SEL_6      = 0x2B8,
   REG_ZZ_ADF_SEL_7      = 0x2BC,

   // MPEG acceleration registers
   REG_ZZ_MPEG_CMD_OP    = 0x2C0,  // MPEG operation command
   REG_ZZ_MPEG_STATUS    = 0x2C4,  // MPEG operation status
   REG_ZZ_MPEG_PARAM0    = 0x2C8,  // MPEG parameter 0 (width/data_ptr)
   REG_ZZ_MPEG_PARAM1    = 0x2CC,  // MPEG parameter 1 (height/data_len)
   REG_ZZ_MPEG_PARAM2    = 0x2D0,  // MPEG parameter 2 (framerate_num/sync_time)
   REG_ZZ_MPEG_PARAM3    = 0x2D4,  // MPEG parameter 3 (framerate_den/reserved)
   REG_ZZ_MPEG_PARAM4    = 0x2D8,  // MPEG parameter 3 (framerate_den/reserved)
//   REG_ZZ_MPEG_COUNT     = 0x2DC,  // MPEG data length/frame count
//   REG_ZZ_MPEG_INFO      = 0x2E0,  // MPEG decoder information
   REG_ZZ_MPEG_FIFOTX    = 0x2E4,  // MPEG FIFO write index (68k -> ARM)
//   REG_ZZ_MPEG_FIFORX    = 0x2E8,  // MPEG FIFO read index (ARM -> 68k)
//   REG_ZZ_MPEG_FIFO_SIZE = 0x2EC,  // MPEG FIFO size in bytes
//   REG_ZZ_MPEG_FIFO_ADDR = 0x2F0,  // MPEG FIFO buffer base address

   //NOT USED 0x2F4 - 0x2F4
   REG_ZZ_ADF_SEL_TXT    = 0x2F8,
   REG_ZZ_APPLY_ADF      = 0x2FC,

   REG_ZZ_OP_DATA        = 0x300,
   REG_ZZ_OP             = 0x304,
   REG_ZZ_OP_NOP         = 0x308,
   REG_ZZ_OP_CAPTUREMODE = 0x30C,

   REG_ZZ_MOUNT_SD_0x76  = 0x310,
   REG_ZZ_MOUNT_SD_ROOT  = 0x314,
   REG_ZZ_MONITOR_SWITCH = 0x318,

   REG_ZZ_NOT_USED_0x31C   = 0x31C,
   REG_ZZ_OVERLAY_ENABLE   = 0x320,
   REG_ZZ_OVERLAY_ADDRESS  = 0x324,
   REG_ZZ_OVERLAY_ROWPITCH = 0x328,
   REG_ZZ_OVERLAY_YSTART   = 0x32C,
   REG_ZZ_OVERLAY_XSTART   = 0x330,
   REG_ZZ_OVERLAY_WIDTH    = 0x334,
   REG_ZZ_OVERLAY_HEIGHT   = 0x338,
   REG_ZZ_OVERLAY_SOURCE_WIDTH  = 0x33C,
   REG_ZZ_OVERLAY_SOURCE_HEIGHT = 0x340,
   REG_ZZ_OVERLAY_FORMAT   = 0x344,
   REG_ZZ_OVERLAY_COLORKEY = 0x348,
   REG_ZZ_OVERLAY_BASE     = 0x34C,

   REG_ZZ_USB_PROXY_CMD    = 0x350,

   // W3D (Warp3D) high-level layer registers
   REG_ZZ_W3D_OP           = 0x354,  // W3D_* opcode (handle_w3d_op)
   REG_ZZ_W3D_STATUS       = 0x358,  // W3D_* result (read back)

   // ZTop Timings (the Amiga has no SD; it writes here, the firmware applies)
   REG_ZZ_TIMING_INDEX     = 0x35C,  // cd[] entry to edit (timing_selected)
   REG_ZZ_TIMING_M         = 0x360,  // global.multiplier
   REG_ZZ_TIMING_D         = 0x364,  // global.divider
   REG_ZZ_TIMING_PHASE_0   = 0x368,  // pclk.phase
   REG_ZZ_TIMING_PHASE_1   = 0x36C,  // clken.phase
   REG_ZZ_TIMING_PHASE_2   = 0x370,  // bclk.phase
   REG_ZZ_TIMING_PHASE_3   = 0x374,  // cpuclk.phase
   REG_ZZ_TIMING_PHASE_4   = 0x378,  // clk90.phase
   REG_ZZ_TIMING_PHASE_5   = 0x37C,  // emu_extra_phase
   REG_ZZ_TIMING_DIV_0     = 0x380,  // pclk.divider
   REG_ZZ_TIMING_DIV_1     = 0x384,  // clken.divider
   REG_ZZ_TIMING_DIV_2     = 0x388,  // bclk.divider
   REG_ZZ_TIMING_DIV_3     = 0x38C,  // cpuclk.divider
   REG_ZZ_TIMING_DIV_4     = 0x390,  // clk90.divider
   REG_ZZ_APPLY_TIMINGS    = 0x394,  // magic 0x55AA -> apply

   // ZTop Info (Info tab: screen res, doubled cursor, arm freq; the Amiga has no
   // SD, it writes here and the firmware applies it like b_apply_screen_res_action)
   REG_ZZ_BOOTSCREEN_RES   = 0x398,  // enum BOOTSCREEN_RES (800x600/1280x720/1920x1080)
   REG_ZZ_DOUBLED_CURSOR   = 0x39C,  // 0/1
   REG_ZZ_ARM_FREQ         = 0x3A0,  // enum ARM_FREQUENCY (FREQ_667..FREQ_1300)
   REG_ZZ_APPLY_INFO       = 0x3A4,  // magic 0x55AA -> apply (ps7_init + hard_reboot)

   /* Preset name, Amiga -> ARM: the SEL_*_TXT windows are READ-ONLY from the
    * Amiga (the firmware serves them), so the name cannot be pushed through
    * them. Like REG_ZZ_DEBUG, the Amiga stores the ADDRESS of the NUL-terminated
    * name here and the firmware copies the string out of Amiga memory. */
   REG_ZZ_SET_PRESET_NAME = 0x3A8,  // puntero (68k) al nombre del preset

   //NOT USED 0x3AC - 0x4DC

   // AMIX mode (z3_map.c): a loader that re-autoconfigured the Z3 RAM and the RTG
   // (pvmk's z3reloc) tells core 0 the new 060 bases.  Serviced only with z3660cfg.txt
   // "amix_relocate YES" and a real 060; otherwise these behave as unused offsets.
   // Big-endian longwords from the 060.
   REG_ZZ_AMIX_RAM_BASE    = 0x4E0,  // W: requested Z3 RAM base   R: active z3ram_base060
   REG_ZZ_AMIX_RTG_BASE    = 0x4E4,  // W: requested RTG base      R: active rtg_base060
   REG_ZZ_AMIX_COMMIT      = 0x4E8,  // W: AMIX_CMD_COMMIT/DEFAULTS R: AMIX_ID
   REG_ZZ_AMIX_STATUS      = 0x4EC,  // R: AMIX_ST_* (signed)      W: ignored
   REG_ZZ_AMIX_FPGA_RESET  = 0x4F0,  // W: AMIX_CMD_BUSRESET        R: 1

   //NOT USED 0x4F4 - 0x4FC

   REG_ZZ_SEL_KS_TXT     = 0x500,
   REG_ZZ_SEL_SCSI_TXT   = 0x600,
   REG_ZZ_SEL_PRESET_TXT = 0x700,
   REG_ZZ_SEL_ADF_TXT    = 0x800,

//   REG_ZZ_RX_BUFF        = 0x2000,
//   REG_ZZ_TX_BUFF        = 0x8000
/*
   REG_ZZ_ARM_RUN_HI     = 0x90,
   REG_ZZ_ARM_RUN_LO     = 0x92,
   REG_ZZ_ARM_ARGC       = 0x94,
   REG_ZZ_ARM_ARGV0      = 0x96,
   REG_ZZ_ARM_ARGV1      = 0x98,
   REG_ZZ_ARM_ARGV2      = 0x9A,
   REG_ZZ_ARM_ARGV3      = 0x9C,
   REG_ZZ_ARM_ARGV4      = 0x9E,

   REG_ZZ_ARM_ARGV5      = 0xA0,
   REG_ZZ_ARM_ARGV6      = 0xA2,
   REG_ZZ_ARM_ARGV7      = 0xA4,
   REG_ZZ_UNUSED_REGA6   = 0xA6,
   REG_ZZ_UNUSED_REGA8   = 0xA8,
   REG_ZZ_UNUSED_REGAA   = 0xAA,
   REG_ZZ_UNUSED_REGAC   = 0xAC,
   REG_ZZ_UNUSED_REGAE   = 0xAE,

   REG_ZZ_ARM_EV_SERIAL  = 0xB0,
   REG_ZZ_ARM_EV_CODE    = 0xB2,
   REG_ZZ_UNUSED_REGB4   = 0xB4,
   REG_ZZ_UNUSED_REGB6   = 0xB6,
   REG_ZZ_UNUSED_REGB8   = 0xB8,
   REG_ZZ_UNUSED_REGBA   = 0xBA,
   REG_ZZ_UNUSED_REGBC   = 0xBC,
   REG_ZZ_UNUSED_REGBE   = 0xBE,

*/
};

// REG_ZZ_AMIX_COMMIT / REG_ZZ_AMIX_FPGA_RESET values
#define AMIX_CMD_COMMIT    0x434F4D54UL  // "COMT": switch to the bases written above (validated)
#define AMIX_CMD_DEFAULTS  0x44454654UL  // "DEFT": back to the Amiga-mode bases
#define AMIX_CMD_BUSRESET  0x42525354UL  // "BRST": FPGA bus reset (REG0 bit 31, 10 ms)
#define AMIX_ID            0x414D5831UL  // "AMX1": read from REG_ZZ_AMIX_COMMIT
// REG_ZZ_AMIX_STATUS
#define AMIX_ST_DEFAULT       0   // Amiga-mode bases active
#define AMIX_ST_COMMITTED     1   // the written bases are active
#define AMIX_ST_RESET_PENDING 2   // bus reset accepted, not yet done
#define AMIX_ST_RESET_DONE    3   // bus reset done; boards unconfigured until autoconfig
#define AMIX_ST_ERR_NOT_060  (-2) // no real 060 on the bus (emulation modes)
#define AMIX_ST_ERR_BOARDS   (-3) // autoconfig_ram and autoconfig_rtg must both be YES
#define AMIX_ST_ERR_RAM      (-4) // RAM base: not 256 MB aligned, below 0x18000000 or top > 0x40000000
#define AMIX_ST_ERR_RTG      (-5) // RTG base: not 128 MB aligned, below 0x18000000, top > 0x40000000,
                                  //  or on ARM 0x20000000-0x2FFFFFFF / 0x38000000-0x3FFFFFFF
#define AMIX_ST_ERR_OVERLAP  (-6) // RAM and RTG overlap
#define AMIX_ST_ERR_CMD      (-7) // unknown command

enum z3660_card_features {
   CARD_FEATURE_NONE,
   CARD_FEATURE_SECONDARY_PALETTE,
   CARD_FEATURE_NONSTANDARD_VSYNC,
   CARD_FEATURE_NUM,
};

enum gfx_soft3d_op {
  OP_SETBITMAP,
  OP_SETCLIPPING,
  OP_SETDRAWSTATE,
  OP_DRAWPRIMITIVE,
  OP_DOUPDATE,
  OP_FLUSH,
  OP_END,
  OP_CREATETEXTURE,
  OP_FREETEXTURE,
  OP_UPDATETEXTURE,
  OP_START,
  OP_ALLOCZBUFFER,
  OP_ALLOCIMAGEBUFFER,
  OP_CLEARZBUFFER,
  OP_READZSPAN,
  OP_WRITEZSPAN,
  OP_DEBUG,
  OP_SOFT3D_NUM,
};
#endif
