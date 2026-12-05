/*
 * ztop_cfg.h - ZTop portable configuration core (shared by ARM32 firmware,
 *              ARM64 host, and Amiga m68k ZTop app).
 *
 * Owns the ZTop configuration state = config base (z3660cfg.txt) + the active
 * preset (a modifier over the base). Produces the SAME register writes and the
 * SAME catalog strings on every platform, so the Amiga and the hand-drawn ARM
 * ZTop configure the card identically.
 *
 * The core is PURE: no AmigaOS, no Xilinx, no file I/O. The platform supplies a
 * write callback (registry write) and, for the catalog, a memory-window write.
 * Layout of this struct does NOT cross the 68k/ARM boundary - only the emitted
 * values do. No endianness handling here (the platform callback does it).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef ZTOP_CFG_H_
#define ZTOP_CFG_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Fixed sizes (shared enums/layout). Values match the ARM reference. ---- */
#define ZT_SCSI_NUM   7     /* scsi0..scsi6 */
#define ZT_ADF_NUM    8     /* adf0..adf7   */
#define ZT_MAC_LEN    6     /* mac bytes    */
#define ZT_PRESET_NUM 8     /* presets 0..7 */
#define ZT_HDF_NUM    20    /* hdf0..hdf19  */
#define ZT_ADF_FILE_NUM 20  /* adf_file0..adf_file19 */
#define ZT_KICKSTARTS  32   /* mirror of KICK_MAX (config_file.h); these fields are unused */
#define ZT_STR_LEN    150   /* file path / language string size */

/* Preset selector: -1 = base z3660cfg.txt (default), 0..7 = active preset.
 * -1 keeps the preset count freely growable.  PRESET_CB_MAX=9 in the ARM UI. */
#define ZT_PRESET_DEFAULT (-1)

/* Boot modes (mirror of BOOTMODE enum in config_file.h). */
enum zt_bootmode {
    ZT_BOOT_MOBOCPU,
    ZT_BOOT_CPU,
    ZT_BOOT_MUSASHI,
    ZT_BOOT_UAE_030,
    ZT_BOOT_UAEJIT_030,
    ZT_BOOT_UAE_040,
    ZT_BOOT_UAEJIT_040,
    ZT_BOOT_EMU68,          /* Emu68-A964: the ARMv7/BE8 68k JIT firmware */
    ZT_BOOTMODE_NUM
};

/* Boot screen resolution (mirror of BOOTSCREEN_RES). ARM-only concern. */
enum zt_bootscreen_res {
    ZT_RES_800x600,
    ZT_RES_1280x720,
    ZT_RES_1920x1080,
    ZT_RES_NUM
};

/* ARM frequency (mirror of ARM_FREQUENCY). ARM-only concern. */
enum zt_arm_frequency {
    ZT_FREQ_667, ZT_FREQ_767, ZT_FREQ_867, ZT_FREQ_900, ZT_FREQ_933,
    ZT_FREQ_967, ZT_FREQ_1000, ZT_FREQ_1033, ZT_FREQ_1067, ZT_FREQ_1100,
    ZT_FREQ_1133, ZT_FREQ_1167, ZT_FREQ_1200, ZT_FREQ_1233, ZT_FREQ_1267,
    ZT_FREQ_1300, ZT_FREQ_NUM
};

/* Effective configuration state = config base + active preset.
 * Selector index fields are 0-BASED (as written to the REG_ZZ_* register;
 * the +1 shown by the Amiga UI is display-only, not part of the state). */
typedef struct {
    /* --- core (shared by Amiga and ARM) --- */
    int  boot_mode;              /* enum zt_bootmode */
    int  scsiboot;               /* 0/1 */
    int  autoconfig_ram;         /* 0/1 */
    int  autoconfig_rtg;         /* 0/1 */
    int  enable_test;            /* 0/1/2 (YESNOMIN: +2 = MIN) */
    int  cpu_ram;                /* 0/1 */
    int  mount_sd_0x76;          /* 0/1 */
    int  mount_sd_root;          /* 0/1 */
    int  cpufreq;                /* CPU freq index (CPUFREQ_MIN..MAX) */
    int  kickstart;              /* 0..9 (0 = none) */
    int  ext_kickstart;          /* 0..9 (0 = none) */
    int  bp_ton;                 /* register integer */
    int  bp_toff;                /* register integer */
    int  monitor_switch;         /* bitmask: CTS|SEL|CTS_level|SEL_level */
    int  scsi_num[ZT_SCSI_NUM];  /* which hdf index each scsi target maps */
    int  adf_num[ZT_ADF_NUM];    /* which adf index each adf target maps */
    uint8_t mac_address[ZT_MAC_LEN];

    /* --- timing config (cd[] index + M/D/phases/dividers; Amiga writes via
     * REG_ZZ_TIMING_*, the firmware applies) --- */
    int  timing_index;           /* cd[] entry (0..TIMING_CD_NUM-1) */
    int  timing_m;               /* global.multiplier */
    int  timing_d;               /* global.divider */
    int  timing_phases[6];       /* pclk, clken, bclk, cpuclk, clk90, emu_extra */
    int  timing_dividers[5];    /* pclk, clken, bclk, cpuclk, clk90 */

    /* --- ARM-only concerns (kept for blob compatibility; Amiga ignores) --- */
    int  bootscreen_resolution;  /* enum zt_bootscreen_res (ARM) */
    int  doubled_cursor;         /* 0/1 (ARM) */
    int  arm_frequency;          /* enum zt_arm_frequency (ARM) */
    int  boot_delay;             /* base-only: boot delay seconds (ARM) */
    int  sd_clock;               /* base-only: SD clock 25/50 MHz (ARM) */

    /* --- base resources (added ONLY in z3660cfg.txt, per the persistence model) --- */
    char hdf[ZT_HDF_NUM][ZT_STR_LEN];          /* hdf0..hdf19 */
    char adf_file[ZT_ADF_FILE_NUM][ZT_STR_LEN];/* adf_file0..adf_file19 */
    char kickstart_path[ZT_KICKSTARTS][ZT_STR_LEN];    /* kickstart1..31 paths (these fields are unused) */
    char ext_kickstart_path[ZT_KICKSTARTS][ZT_STR_LEN];/* ext_kickstart1..31 paths (these fields are unused) */
    char sound_language[ZT_STR_LEN];                     /* "eng", "spa", ... */

    /* --- active preset --- */
    int  preset_selected;        /* ZT_PRESET_DEFAULT (-1) or 0..7 */
    char preset_name[50];        /* selected preset's display name */
} ztop_cfg_t;

/* ---- Write callbacks (provided by the platform). Endianness/swap32 is done
 * by the platform implementation of these, NOT here. ---- */
typedef void (*ztop_reg_write_t)(uint32_t reg, uint32_t val, void *ctx);

/* ---- Core API ---- */

/* Emit the full REG_ZZ_* write sequence for the effective state (same ordering
 * as ARM b_apply_all_action / Amiga zz_set_apply_*). */
void ztop_cfg_emit_regs(const ztop_cfg_t *cfg, ztop_reg_write_t write, void *ctx);

/* Per-tab emit groups: each "Apply X" button only touches the registers of its
 * own tab (the ARM b_apply_*_action and the Amiga zz_set_apply_* semantics),
 * while Apply All (ztop_cfg_emit_regs) writes everything. */
typedef enum {
    ZT_GRP_BOOT,    /* bootmode, scsiboot, autoconfig, test, cpu_ram, mount_sd,
                       cpufreq, kickstart(s), monitor_switch */
    ZT_GRP_INFO,    /* bootscreen_res, doubled_cursor, arm_freq, monitor_switch */
    ZT_GRP_SCSI,    /* scsi_num[0..6] */
    ZT_GRP_ADF,     /* adf_num[0..7] */
    ZT_GRP_MISC,    /* mac, bp_ton, bp_toff */
    ZT_GRP_TIMINGS, /* timing_index/m/d/phases/dividers */
    ZT_GRP_PRESET,  /* preset_selected index */
    ZT_GRP_NUM
} zt_grp_t;
void ztop_cfg_emit_group(const ztop_cfg_t *cfg, zt_grp_t grp,
                         ztop_reg_write_t write, void *ctx);

/* Resource lists (kickstarts, hdf, adf) are populated by each platform reading
 * the state directly (cfg->kickstart_path[] / hdf[] / adf_file[]), exactly as
 * the ARM ZTop does in list_select.c (config.kickstartN +3 skips "1:/"). No
 * core-side catalog emitter is needed: the memory window REG_ZZ_SEL_*_TXT is
 * filled by the FIRMWARE when the selector registers are written, not by the
 * app. */

/* Serialize the effective state to text ("key value" lines, preset style).
 * Returns number of bytes written (excluding NUL), or a negative value if the
 * output buffer is too small. Pure text, no endianness. */
int ztop_cfg_serialize(const ztop_cfg_t *cfg, char *out, int outsz);

/* Parse "key value" text back into the state. Returns number of items applied,
 * or a negative value on malformed input. */
int ztop_cfg_parse(ztop_cfg_t *cfg, const char *txt);

/* Set a scalar field by its textual key (used by ztop_cfg_parse and by the
 * config-file loaders). Returns 0 on success, -1 on unknown key. */
int ztop_cfg_set_int(ztop_cfg_t *cfg, const char *key, int val);

/* Set a field by textual key/value ("bootmode UAEJIT", "scsiboot YES", ...).
 * Mirrors config_file.c names so presets round-trip with the ARM format.
 * Returns 0 on success, -1 on unknown/malformed. */
int ztop_cfg_set_str(ztop_cfg_t *cfg, const char *key, const char *val);

/* Fill cfg with the ARM defaults (mirror of load_default_config + the preset
 * fields). Safe to call before ztop_cfg_parse when loading a preset over a
 * clean state. */
void ztop_cfg_set_defaults(ztop_cfg_t *cfg);

/* Textual name tables (mirror of config_file.c bootmode_names/yesno_names/...). */
extern const char *zt_bootmode_names[ZT_BOOTMODE_NUM];
extern const char *zt_yesno_names[2];
extern const char *zt_yesnomin_names[3];
extern const char *zt_resolution_names[ZT_RES_NUM];
extern const char *zt_armfreq_names[ZT_FREQ_NUM];

#ifdef __cplusplus
}
#endif

#endif /* ZTOP_CFG_H_ */
