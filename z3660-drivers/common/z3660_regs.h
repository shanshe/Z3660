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
#define uint8_t  unsigned char
#define uint16_t unsigned short
#define uint32_t unsigned long

#define u16 uint16_t
#define u32 uint32_t

#define MNTVA_COLOR_8BIT     0
#define MNTVA_COLOR_16BIT565 1
#define MNTVA_COLOR_32BIT    2
#define MNTVA_COLOR_15BIT    3
#define MNTVA_COLOR_NO_USE   255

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
   REG_ZZ_SET_SPLIT_POS  = 0x188,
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
   REG_ZZ_APPLY_TIMINGS    = 0x394,  // magic 0x55AA -> applies

   // ZTop Info (tab Info: screen res, doubled cursor, arm freq; the Amiga has no
   // SD, it writes here and the firmware applies as b_apply_screen_res_action)
   REG_ZZ_BOOTSCREEN_RES   = 0x398,  // enum BOOTSCREEN_RES (800x600/1280x720/1920x1080)
   REG_ZZ_DOUBLED_CURSOR   = 0x39C,  // 0/1
   REG_ZZ_ARM_FREQ         = 0x3A0,  // enum ARM_FREQUENCY (FREQ_667..FREQ_1300)
   REG_ZZ_APPLY_INFO       = 0x3A4,  // magic 0x55AA -> applies (ps7_init + hard_reboot)

   /* Preset name, Amiga -> ARM: the SEL_*_TXT windows are READ-ONLY from the
    * Amiga (the firmware serves them), so the name cannot be pushed through
    * them. Like REG_ZZ_DEBUG, the Amiga stores the ADDRESS of the NUL-terminated
    * name here and the firmware copies the string out of Amiga memory. */
   REG_ZZ_SET_PRESET_NAME = 0x3A8,  // pointer (68k) to the preset name

   //NOT USED 0x3AC - 0x4FC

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

// Commands for REG_ZZ_OP and REG_ZZ_SOFT3D_OP
#define ARM_CMD_NONE            0
#define ARM_CMD_INIT            1
#define ARM_CMD_PROCESS         2
#define ARM_CMD_RESET           3
#define ARM_CMD_CLOSE           5
#define ARM_CMD_DISPLAY_FRAME   6

// Status flags
#define ARM_STATUS_READY          0x00
#define ARM_STATUS_BUSY           0x01
#define ARM_STATUS_ERROR         0x02
#define ARM_STATUS_SETUP_NEEDED  0x04
#define ARM_STATUS_VIDEO_REFRESH 0x08
#define ARM_STATUS_VIDEO_INIT    0x10
#define ARM_STATUS_FINISHED      0x20

#define AUDIO_TX_BUFFER_ADDRESS 0x07CE0000
#define TX_FRAME_ADDRESS        0x07EE0000

enum custom_vmode_params {
	VMODE_PARAM_HRES,
	VMODE_PARAM_VRES,
	VMODE_PARAM_HSTART,
	VMODE_PARAM_HEND,
	VMODE_PARAM_HMAX,
	VMODE_PARAM_VSTART,
	VMODE_PARAM_VEND,
	VMODE_PARAM_VMAX,
	VMODE_PARAM_POLARITY,
	VMODE_PARAM_MHZ,
	VMODE_PARAM_PHZ,
	VMODE_PARAM_VHZ,
	VMODE_PARAM_HDMI,
	VMODE_PARAM_MUL,
	VMODE_PARAM_DIV,
	VMODE_PARAM_DIV2,
	VMODE_PARAM_NUM,
};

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

// Commands for REG_ZZ_ACC_OP
enum gfx_dma_op {
    OP_NONE,
    OP_DRAWLINE,
    OP_FILLRECT,
    OP_COPYRECT,
    OP_COPYRECT_NOMASK,
    OP_RECT_TEMPLATE,
    OP_RECT_PATTERN,
    OP_P2C,
    OP_P2D,
    OP_INVERTRECT,
    OP_PAN,
    OP_SPRITE_XY,
    OP_SPRITE_COLOR,
    OP_SPRITE_BITMAP,
    OP_SPRITE_CLUT_BITMAP,
    OP_ETH_USB_OFFSETS,
    OP_SET_SPLIT_POS,
    OP_SET_PALETTE,
    OP_NUM,
};

enum gfx_acc_op {
    ACC_OP_NONE,
    ACC_OP_BUFFER_FLIP,
    ACC_OP_BUFFER_CLEAR,
    ACC_OP_BLIT_RECT,
    ACC_OP_ALLOC_SURFACE,
    ACC_OP_FREE_SURFACE,
    ACC_OP_SET_BPP_CONVERSION_TABLE,
    ACC_OP_DRAW_LINE,
    ACC_OP_FILL_RECT,
    ACC_OP_NUM,
};

enum gfxdata_offsets {
    GFXDATA_DST,
    GFXDATA_SRC,
};

enum gfxdata_u8_types {
    GFXDATA_U8_COLORMODE,
    GFXDATA_U8_DRAWMODE,
    GFXDATA_U8_LINE_PATTERN_OFFSET,
    GFXDATA_U8_LINE_PADDING,
};

#pragma pack(4)
struct GFXData {
    volatile uint32_t offset[2];
    volatile uint32_t rgb[2];
    volatile uint16_t x[4], y[4];
    volatile uint16_t user[4];
    volatile uint16_t pitch[4];
    volatile uint8_t u8_user[8];
    volatile uint8_t op, mask, minterm, u8offset;
    volatile uint32_t u32_user[8];
    volatile uint8_t clut1[768];
    volatile uint8_t clut2[768];
    volatile uint8_t clut3[768];
    volatile uint8_t clut4[768];
};
#pragma pack(4)
struct Soft3dData {
    volatile uint32_t offset[4];
    volatile uint32_t format[2];
    volatile uint16_t x[2], y[2];
};

// Structure for ARM-68k MPEG communication (must match mpeg2dec_arm_comm_arm.h)
typedef struct {
    volatile uint32_t status;
    volatile uint32_t status2;
    volatile uint32_t  frames_decoded;
    volatile uint32_t error_code;
    
    volatile uint32_t input_length;
    volatile uint32_t gray_mode;
    double sync_time;
    
    uint32_t frame_width;
    uint32_t frame_height;
    
    float framerate;
    uint32_t frame_coded_width;
    
    uint32_t skipped_frames;
    uint32_t decode_time_us;
    uint32_t megabytes_remaining;           /* Total bytes processed by ARM decoder */
    uint32_t bytes_remaining;
    
    struct {
        double sync_time;
        double video_time;
        uint16_t drop_flag;
        uint16_t padding1;
        uint16_t padding2;
        uint16_t padding3;
        uint32_t framebuffer_addr;  /* Framebuffer address in Amiga memory */
        uint32_t framebuffer_pitch;  /* Pitch/stride of framebuffer */
    } display_frame;    
} arm_decoder_shared_arm_t;
#endif
