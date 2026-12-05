/*
 * ztop_config.c - ZTop portable configuration core (pure portable logic).
 *
 * Owns the mapping from the effective config state (base + preset) to the
 * REG_ZZ_* writes and the resource catalog strings. Identical on ARM32
 * firmware, ARM64 host, and Amiga m68k, so all three configure the card
 * identically. No AmigaOS / Xilinx / file I/O here; the platform provides the
 * write callbacks.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <stdarg.h>
#include "ztop_cfg.h"
#include "ztop_regs.h"

/* ------------------------------------------------------------------ */
/* ztop_cfg_emit_regs: translate state -> ordered REG_ZZ_* writes.     */
/* Ordering mirrors ARM b_apply_all_action / Amiga zz_set_apply_*.      */
/* ------------------------------------------------------------------ */
static void wr_eth_mac(ztop_reg_write_t w, void *ctx, const uint8_t mac[6])
{
    uint32_t hi = ((uint32_t)mac[0] << 8) | (uint32_t)mac[1];
    uint32_t lo = ((uint32_t)mac[2] << 24) | ((uint32_t)mac[3] << 16) |
                  ((uint32_t)mac[4] << 8)  | (uint32_t)mac[5];
    w(RT_REG_ZZ_ETH_MAC_HI, hi, ctx);
    w(RT_REG_ZZ_ETH_MAC_LO, lo, ctx);
}

/* Selector index values are 0-based (as written to REG_ZZ_*_SEL). */
static void wr_selector(ztop_reg_write_t w, void *ctx, uint32_t base,
                        uint32_t count, const int *sel)
{
    uint32_t i;
    for (i = 0; i < count; i++)
        w(base + 4u * i, (uint32_t)sel[i], ctx);
}

/* Emit a single group (per-tab "Apply X" semantics). Group = the same register
 * subset the ARM b_apply_*_action / Amiga zz_set_apply_* write for that tab.
 * monitor_switch belongs ONLY to the Info tab (ZT_GRP_INFO), applied via the
 * "Apply Info" button — the user decided so; it is NOT part of Boot. */
void ztop_cfg_emit_group(const ztop_cfg_t *cfg, zt_grp_t grp,
                         ztop_reg_write_t w, void *ctx)
{
    int i;
    if (!cfg || !w) return;

    switch (grp) {
    case ZT_GRP_BOOT:
        w(RT_REG_ZZ_BOOTMODE,       (uint32_t)cfg->boot_mode, ctx);
        w(RT_REG_ZZ_SCSIBOOT_EN,    (uint32_t)cfg->scsiboot, ctx);
        w(RT_REG_ZZ_AUTOC_RAM_EN,   (uint32_t)cfg->autoconfig_ram, ctx);
        w(RT_REG_ZZ_AUTOC_RTG_EN,   (uint32_t)cfg->autoconfig_rtg, ctx);
        w(RT_REG_ZZ_TEST_ENABLE,    (uint32_t)cfg->enable_test, ctx);
        w(RT_REG_ZZ_CPU_RAM_EN,     (uint32_t)cfg->cpu_ram, ctx);
        w(RT_REG_ZZ_MOUNT_SD_0x76,  (uint32_t)cfg->mount_sd_0x76, ctx);
        w(RT_REG_ZZ_MOUNT_SD_ROOT,  (uint32_t)cfg->mount_sd_root, ctx);
        w(RT_REG_ZZ_CPU_FREQ,       (uint32_t)cfg->cpufreq, ctx);
        w(RT_REG_ZZ_KS_SEL,         (uint32_t)cfg->kickstart, ctx);
        w(RT_REG_ZZ_EXT_KS_SEL,     (uint32_t)cfg->ext_kickstart, ctx);
        w(RT_REG_ZZ_KS_SEL_TXT,     (uint32_t)cfg->kickstart, ctx);
        w(RT_REG_ZZ_EXT_KS_SEL_TXT, (uint32_t)cfg->ext_kickstart, ctx);
        break;
    case ZT_GRP_INFO:
        w(RT_REG_ZZ_BOOTSCREEN_RES, (uint32_t)cfg->bootscreen_resolution, ctx);
        w(RT_REG_ZZ_DOUBLED_CURSOR, (uint32_t)cfg->doubled_cursor, ctx);
        w(RT_REG_ZZ_ARM_FREQ,       (uint32_t)cfg->arm_frequency, ctx);
        w(RT_REG_ZZ_MONITOR_SWITCH,  (uint32_t)cfg->monitor_switch, ctx);
        break;
    case ZT_GRP_SCSI:
        wr_selector(w, ctx, RT_REG_ZZ_SCSI_SEL_0, ZT_SCSI_NUM, cfg->scsi_num);
        break;
    case ZT_GRP_ADF:
        wr_selector(w, ctx, RT_REG_ZZ_ADF_SEL_0, ZT_ADF_NUM, cfg->adf_num);
        break;
    case ZT_GRP_MISC:
        wr_eth_mac(w, ctx, cfg->mac_address);
        w(RT_REG_ZZ_BPTON,          (uint32_t)cfg->bp_ton, ctx);
        w(RT_REG_ZZ_BPTOFF,         (uint32_t)cfg->bp_toff, ctx);
        break;
    case ZT_GRP_TIMINGS:
        w(RT_REG_ZZ_TIMING_INDEX,   (uint32_t)cfg->timing_index, ctx);
        w(RT_REG_ZZ_TIMING_M,       (uint32_t)cfg->timing_m, ctx);
        w(RT_REG_ZZ_TIMING_D,       (uint32_t)cfg->timing_d, ctx);
        for (i = 0; i < 6; i++)
            w(RT_REG_ZZ_TIMING_PHASE_0 + 4u * (uint32_t)i,
              (uint32_t)cfg->timing_phases[i], ctx);
        for (i = 0; i < 5; i++)
            w(RT_REG_ZZ_TIMING_DIV_0 + 4u * (uint32_t)i,
              (uint32_t)cfg->timing_dividers[i], ctx);
        break;
    case ZT_GRP_PRESET:
        w(RT_REG_ZZ_PRESET_SEL, (uint32_t)(cfg->preset_selected < 0 ?
                                           0 : cfg->preset_selected), ctx);
        break;
    default:
        break;
    }
}

void ztop_cfg_emit_regs(const ztop_cfg_t *cfg, ztop_reg_write_t w, void *ctx)
{
    int grp;
    if (!cfg || !w) return;

    for (grp = 0; grp < ZT_GRP_NUM; grp++)
        ztop_cfg_emit_group(cfg, (zt_grp_t)grp, w, ctx);
}

/* ------------------------------------------------------------------ */
/* serialize / parse (text "key value", preset style).                  */
/* ------------------------------------------------------------------ */
/* Append one formatted line to out, updating pos. Returns 0 ok, -1 full. */
static int zt_apnd(char *out, int outsz, int *pos, const char *fmt, ...)
{
    va_list ap;
    int r;
    va_start(ap, fmt);
    r = vsnprintf(out + *pos, (size_t)(outsz - *pos), fmt, ap);
    va_end(ap);
    if (r < 0 || *pos + r >= outsz) return -1;
    *pos += r;
    return 0;
}

int ztop_cfg_serialize(const ztop_cfg_t *cfg, char *out, int outsz)
{
    int pos = 0;
    int i;
    if (!cfg || !out || outsz <= 0) return -1;

    if (zt_apnd(out,outsz,&pos,"bootmode %s\n",
            zt_bootmode_names[cfg->boot_mode & (ZT_BOOTMODE_NUM-1)])) return -1;
    if (zt_apnd(out,outsz,&pos,"scsiboot %s\n",zt_yesno_names[cfg->scsiboot?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"autoconfig_ram %s\n",zt_yesno_names[cfg->autoconfig_ram?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"autoconfig_rtg %s\n",zt_yesno_names[cfg->autoconfig_rtg?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"cpu_ram %s\n",zt_yesno_names[cfg->cpu_ram?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"mount_sd_0x76 %s\n",zt_yesno_names[cfg->mount_sd_0x76?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"mount_sd_root %s\n",zt_yesno_names[cfg->mount_sd_root?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"cpufreq %d\n",cfg->cpufreq)) return -1;
    if (zt_apnd(out,outsz,&pos,"kickstart %d\n",cfg->kickstart)) return -1;
    if (zt_apnd(out,outsz,&pos,"ext_kickstart %d\n",cfg->ext_kickstart)) return -1;
    if (zt_apnd(out,outsz,&pos,"enable_test %s\n",
            (cfg->enable_test>=0 && cfg->enable_test<3)?zt_yesnomin_names[cfg->enable_test]:"NO")) return -1;
    if (zt_apnd(out,outsz,&pos,"bootscreen_resolution %s\n",
            (cfg->bootscreen_resolution>=0 && cfg->bootscreen_resolution<ZT_RES_NUM)
              ?zt_resolution_names[cfg->bootscreen_resolution]:"800x600")) return -1;
    for (i=0;i<ZT_SCSI_NUM;i++)
        if (zt_apnd(out,outsz,&pos,"scsi%d %d\n",i,cfg->scsi_num[i])) return -1;
    for (i=0;i<ZT_ADF_NUM;i++)
        if (zt_apnd(out,outsz,&pos,"adf%d %d\n",i,cfg->adf_num[i])) return -1;
    if (zt_apnd(out,outsz,&pos,"mac_address %02X:%02X:%02X:%02X:%02X:%02X\n",
            cfg->mac_address[0],cfg->mac_address[1],cfg->mac_address[2],
            cfg->mac_address[3],cfg->mac_address[4],cfg->mac_address[5])) return -1;
    if (zt_apnd(out,outsz,&pos,"bp_ton %f\n",cfg->bp_ton/1000.0f)) return -1;
    if (zt_apnd(out,outsz,&pos,"bp_toff %f\n",cfg->bp_toff/1000.0f)) return -1;
    if (zt_apnd(out,outsz,&pos,"doubled_cursor %s\n",zt_yesno_names[cfg->doubled_cursor?1:0])) return -1;
    if (zt_apnd(out,outsz,&pos,"monitor_switch %d\n",cfg->monitor_switch)) return -1;
    if (zt_apnd(out,outsz,&pos,"arm_frequency %s\n",
            (cfg->arm_frequency>=0 && cfg->arm_frequency<ZT_FREQ_NUM)
              ?zt_armfreq_names[cfg->arm_frequency]:"667")) return -1;
    return pos;
}

int ztop_cfg_set_int(ztop_cfg_t *cfg, const char *key, int val)
{
    int i;
    if (!cfg || !key) return -1;

    if      (!strcmp(key, "bootmode"))   cfg->boot_mode = val;
    else if (!strcmp(key, "scsiboot"))   cfg->scsiboot = val;
    else if (!strcmp(key, "autoconfig_ram")) cfg->autoconfig_ram = val;
    else if (!strcmp(key, "autoconfig_rtg")) cfg->autoconfig_rtg = val;
    else if (!strcmp(key, "enable_test"))    cfg->enable_test = val;
    else if (!strcmp(key, "cpu_ram"))        cfg->cpu_ram = val;
    else if (!strcmp(key, "mount_sd_0x76"))  cfg->mount_sd_0x76 = val;
    else if (!strcmp(key, "mount_sd_root"))  cfg->mount_sd_root = val;
    else if (!strcmp(key, "cpufreq"))        cfg->cpufreq = val;
    else if (!strcmp(key, "kickstart"))      cfg->kickstart = val;
    else if (!strcmp(key, "ext_kickstart"))  cfg->ext_kickstart = val;
    else if (!strcmp(key, "bp_ton"))         cfg->bp_ton = val;
    else if (!strcmp(key, "bp_toff"))        cfg->bp_toff = val;
    else if (!strcmp(key, "monitor_switch")) cfg->monitor_switch = val;
    else if (!strcmp(key, "bootscreen_resolution")) cfg->bootscreen_resolution = val;
    else if (!strcmp(key, "doubled_cursor"))  cfg->doubled_cursor = val;
    else if (!strcmp(key, "arm_frequency"))  cfg->arm_frequency = val;
    else if (sscanf(key, "scsi%d", &i) == 1 && i >= 0 && i < ZT_SCSI_NUM)
        cfg->scsi_num[i] = val;
    else if (sscanf(key, "adf%d", &i) == 1 && i >= 0 && i < ZT_ADF_NUM)
        cfg->adf_num[i] = val;
    else
        return -1;
    return 0;
}

/* ---- Textual name tables (mirror of config_file.c, so presets round-trip
 * with the ARM format: "bootmode UAEJIT", "scsiboot YES"). ---- */
const char *zt_bootmode_names[ZT_BOOTMODE_NUM] = {
    "MOBOCPU", "CPU", "MUSASHI", "UAE_030", "UAEJIT_030",
    "UAE_040", "UAEJIT_040", "EMU68"
};
const char *zt_yesno_names[2] = { "NO", "YES" };
const char *zt_yesnomin_names[3] = { "NO", "YES", "MIN" };
const char *zt_resolution_names[ZT_RES_NUM] = { "800x600", "1280x720", "1920x1080" };
const char *zt_armfreq_names[ZT_FREQ_NUM] = {
    "667","767","867","900","933","967","1000","1033","1067","1100",
    "1133","1167","1200","1233","1267","1300"
};

/* map a name to index in a table, or return -1. */
static int name_to_idx(const char *const *tab, int n, const char *name)
{
    int i;
    for (i = 0; i < n; i++)
        if (tab[i] && strcmp(tab[i], name) == 0) return i;
    return -1;
}

/* Serialize a scalar key with an optional textual value. key/value already
 * split by caller. Returns 0 handled / -1 unknown. */
int ztop_cfg_set_str(ztop_cfg_t *cfg, const char *key, const char *val)
{
    int i;
    if (!cfg || !key || !val) return -1;

    if (!strcmp(key, "bootmode")) {
        i = name_to_idx(zt_bootmode_names, ZT_BOOTMODE_NUM, val);
        if (i < 0) return -1;
        cfg->boot_mode = i;
        return 0;
    }
    if (!strcmp(key, "scsiboot") || !strcmp(key, "autoconfig_ram") ||
        !strcmp(key, "autoconfig_rtg") || !strcmp(key, "cpu_ram") ||
        !strcmp(key, "mount_sd_0x76") || !strcmp(key, "mount_sd_root") ||
        !strcmp(key, "doubled_cursor")) {
        i = name_to_idx(zt_yesno_names, 2, val);
        if (i < 0) return -1;
        if      (!strcmp(key,"scsiboot"))         cfg->scsiboot = i;
        else if (!strcmp(key,"autoconfig_ram"))    cfg->autoconfig_ram = i;
        else if (!strcmp(key,"autoconfig_rtg"))    cfg->autoconfig_rtg = i;
        else if (!strcmp(key,"cpu_ram"))           cfg->cpu_ram = i;
        else if (!strcmp(key,"mount_sd_0x76"))     cfg->mount_sd_0x76 = i;
        else if (!strcmp(key,"mount_sd_root"))     cfg->mount_sd_root = i;
        else                                      cfg->doubled_cursor = i;
        return 0;
    }
    if (!strcmp(key, "enable_test")) {
        i = name_to_idx(zt_yesnomin_names, 3, val);
        if (i < 0) return -1;
        cfg->enable_test = i;
        return 0;
    }
    if (!strcmp(key, "bootscreen_resolution")) {
        i = name_to_idx(zt_resolution_names, ZT_RES_NUM, val);
        if (i < 0) return -1;
        cfg->bootscreen_resolution = i;
        return 0;
    }
    if (!strcmp(key, "arm_frequency")) {
        i = name_to_idx(zt_armfreq_names, ZT_FREQ_NUM, val);
        if (i < 0) return -1;
        cfg->arm_frequency = i;
        return 0;
    }
    if (!strcmp(key, "mac_address")) {
        unsigned m[6];
        if (sscanf(val, "%x:%x:%x:%x:%x:%x", &m[0],&m[1],&m[2],&m[3],&m[4],&m[5]) == 6) {
            int k; for (k=0;k<6;k++) cfg->mac_address[k] = (uint8_t)m[k];
            return 0;
        }
        return -1;
    }
    if (!strcmp(key, "bp_ton") || !strcmp(key, "bp_toff")) {
        /* Config file stores a float (seconds). The core keeps the register
         * integer (per user decision). Store as raw int via atoi tolerance:
         * a float line "0.001" -> atoi = 0. Caller / platform maps float<->int
         * against the slider scale (TON_MAX/TOFF_MAX). */
        float f = atof(val);
        if      (!strcmp(key,"bp_ton"))  cfg->bp_ton  = (int)(f * 1000.0f + 0.5f);
        else                             cfg->bp_toff = (int)(f * 1000.0f + 0.5f);
        return 0;
    }
    return ztop_cfg_set_int(cfg, key, atoi(val));
}

/* Preset defaults, mirroring the ARM: boot_mode default is UAEJIT_040, cpu_ram
 * on, cpufreq 80, boot_delay 2, sd_clock 50, resource paths empty, mac from
 * EmacPsMAC (left zero here; the platform fills it), preset 0 name empty. */
void ztop_cfg_set_defaults(ztop_cfg_t *cfg)
{
    int i;
    memset(cfg, 0, sizeof(*cfg));
    cfg->boot_mode = ZT_BOOT_UAEJIT_040;
    cfg->scsiboot = 0;
    cfg->autoconfig_ram = 0;
    cfg->autoconfig_rtg = 0;
    cfg->cpu_ram = 1;
    cfg->mount_sd_0x76 = 0;
    cfg->mount_sd_root = 0;
    cfg->cpufreq = 80;
    cfg->kickstart = 0;
    cfg->ext_kickstart = 0;
    cfg->enable_test = 0;
    cfg->bootscreen_resolution = ZT_RES_800x600;
    cfg->doubled_cursor = 0;
    cfg->boot_delay = 2;        /* ARM config.boot_delay */
    cfg->sd_clock = 50;         /* ARM config.sd_clock */
    for (i = 0; i < ZT_SCSI_NUM; i++)      cfg->scsi_num[i] = -1;
    for (i = 0; i < ZT_ADF_NUM; i++)       cfg->adf_num[i] = -1;
    cfg->preset_selected = ZT_PRESET_DEFAULT;
    cfg->preset_name[0] = 0;
}

int ztop_cfg_parse(ztop_cfg_t *cfg, const char *txt)
{
    /* Minimal tolerant parse of "key value" lines. Full preset/base parser is
     * the Fase-1 increment that reuses config_file.c name tables; here we
     * implement the scalar/numeric subset so round-trip is testable. */
    const char *line = txt;
    int n = 0;
    char key[128];
    char val[512];
    if (!cfg || !txt) return -1;

    while (*line) {
        const char *eol = line;
        while (*eol && *eol != '\n') eol++;
        /* Skip comment / blank lines (presets written by the ARM start with
         * '#', '#########', '#BOOT options', '#preset_name "..."'). */
        if (*line == '#' || *line == ';' || *line == '/' ) {
            line = (*eol == '\n') ? eol + 1 : eol;
            while (*line && (*line == '\n' || *line == '\r')) line++;
            continue;
        }
        /* parse key (before first space) and value (rest of line, trimmed) */
        const char *sp = line; while (sp < eol && *sp != ' ' && *sp != '\t') sp++;
        if (sp < eol) {
            size_t klen = (size_t)(sp - line);
            /* skip spaces after key */
            const char *vs = sp; while (vs < eol && (*vs == ' ' || *vs == '\t')) vs++;
            size_t vlen = (size_t)(eol - vs);
            if (klen < sizeof(key) && vlen < sizeof(val)) {
                memcpy(key, line, klen); key[klen] = 0;
                memcpy(val, vs, vlen); val[vlen] = 0;
                if (ztop_cfg_set_str(cfg, key, val) == 0) n++;
            }
        }
        line = (*eol == '\n') ? eol + 1 : eol;
        /* skip empty lines */
        while (*line && (*line == '\n' || *line == '\r')) line++;
        if (*line == 0) break;
    }
    return n;
}
