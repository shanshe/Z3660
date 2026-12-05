/*
 * ztop_regs.h - REG_ZZ_* offsets used by the ZTop core.
 *
 * These mirror the values in common/z3660_regs.h (drivers) and zzregs.h
 * (firmware). They live in the core so emit_regs can write registers without
 * the core depending on either platform header. Platform-specific regs NOT
 * needed for config (RTG, soft3d, usb, overlay...) deliberately omitted.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ZTOP_REGS_H_
#define ZTOP_REGS_H_

/* Config/selector output registers */
#define RT_REG_ZZ_BOOTMODE       0x210u
#define RT_REG_ZZ_APPLY_BOOTMODE 0x214u
#define RT_REG_ZZ_SCSIBOOT_EN    0x218u
#define RT_REG_ZZ_AUTOC_RAM_EN   0x21Cu
#define RT_REG_ZZ_CPU_RAM_EN     0x234u
#define RT_REG_ZZ_KS_SEL         0x238u
#define RT_REG_ZZ_EXT_KS_SEL     0x23Cu
#define RT_REG_ZZ_KS_SEL_TXT     0x240u
#define RT_REG_ZZ_EXT_KS_SEL_TXT 0x244u
#define RT_REG_ZZ_SCSI_SEL_0     0x248u
#define RT_REG_ZZ_SCSI_SEL_TXT   0x264u
#define RT_REG_ZZ_TEST_ENABLE    0x274u
#define RT_REG_ZZ_BPTON          0x278u
#define RT_REG_ZZ_BPTOFF         0x27Cu
#define RT_REG_ZZ_AUTOC_RTG_EN   0x288u
#define RT_REG_ZZ_APPLY_MISC     0x28Cu
#define RT_REG_ZZ_PRESET_SEL     0x294u
#define RT_REG_ZZ_PRESET_SEL_TXT 0x298u
#define RT_REG_ZZ_ADF_SEL_0      0x2A0u
#define RT_REG_ZZ_ADF_SEL_TXT    0x2F8u
#define RT_REG_ZZ_MOUNT_SD_0x76  0x310u
#define RT_REG_ZZ_MOUNT_SD_ROOT  0x314u
#define RT_REG_ZZ_MONITOR_SWITCH 0x318u
#define RT_REG_ZZ_CPU_FREQ       0x1F8u
#define RT_REG_ZZ_ETH_MAC_HI     0x198u
#define RT_REG_ZZ_ETH_MAC_LO     0x19Cu
#define RT_REG_ZZ_JIT_ENABLE     0x20Cu

/* ZTop timings (Amiga writes; the firmware applies via dispatcher).
 * Offsets: free zone after W3D (0x35C..0x394), mirror of zzregs.h. */
#define RT_REG_ZZ_TIMING_INDEX    0x35Cu
#define RT_REG_ZZ_TIMING_M        0x360u
#define RT_REG_ZZ_TIMING_D        0x364u
#define RT_REG_ZZ_TIMING_PHASE_0  0x368u
#define RT_REG_ZZ_TIMING_DIV_0   0x380u
#define RT_REG_ZZ_APPLY_TIMINGS   0x394u

/* ZTop Info (tab Info: screen res / doubled cursor / arm freq). Mirror of zzregs.h. */
#define RT_REG_ZZ_BOOTSCREEN_RES  0x398u
#define RT_REG_ZZ_DOUBLED_CURSOR  0x39Cu
#define RT_REG_ZZ_ARM_FREQ        0x3A0u
#define RT_REG_ZZ_APPLY_INFO     0x3A4u

/* Catalog memory-window bases */
#define RT_REG_ZZ_SEL_KS_TXT     0x500u
#define RT_REG_ZZ_SEL_SCSI_TXT   0x600u
#define RT_REG_ZZ_SEL_PRESET_TXT 0x700u
#define RT_REG_ZZ_SEL_ADF_TXT    0x800u

#endif /* ZTOP_REGS_H_ */
