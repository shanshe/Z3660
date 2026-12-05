/* ztop_nav.h - portable ZTop navigation model (shared core).
 *
 * Single source of truth for the ZTop tab bar semantics, used identically by:
 *   - Amiga app (MUI/ReAction gadgets, ZTop.c)
 *   - ARM app (hand-drawn widgets, ARM_ztop/tabs.c)  <- REFERENCE (must match)
 *   - host (ARM64/SDL)
 *
 * This TU holds the ACTIVE-tab STATE (decided by the user: only one of the two
 * apps runs at a time, so a single shared active-tab value is safe and simple).
 * The painting/UI mapping (ReAction gadgets vs hand-drawn widgets) stays in each
 * shell; only the tab ORDER, NAMES, ACTIVE tab and next/prev/validate semantics
 * are shared here.
 *
 * The enum numbering matches the ARM's `Tabs` (ztop.h): TAB_INFO=1..TAB_TIMINGS=7
 * so integrations map 1:1. ZT_TAB_NONE=0 means "no tab active".
 */
#ifndef _ZTOP_NAV_H_
#define _ZTOP_NAV_H_

#include <stdint.h>

/* Tab identifiers. Numbering matches ARM_ztop/ztop.h `Tabs` exactly. */
typedef enum {
    ZT_TAB_NONE   = 0,
    ZT_TAB_INFO   = 1,   /* boot screen res, doubled cursor, arm freq, monitor sw */
    ZT_TAB_BOOT   = 2,   /* bootmode, scsiboot, autoconfig, cpufreq, kickstart... */
    ZT_TAB_SCSI   = 3,   /* scsi_num[0..6] */
    ZT_TAB_ADF    = 4,   /* adf_num[0..7] */
    ZT_TAB_MISC   = 5,   /* mac, bp_ton/toff */
    ZT_TAB_PRESET = 6,   /* preset selector */
    ZT_TAB_TIMINGS= 7,   /* M/D, phase[6], div[5] */
    ZT_TAB_NUM    = 8,   /* count of tabs */
} zt_tab_t;

/* Reset the active tab to the ARM boot default (Info). */
void ztop_nav_init(void);

/* Current active tab (ZT_TAB_NONE if never initialized). */
zt_tab_t ztop_nav_current(void);

/* Valid tabs are ZT_TAB_INFO..ZT_TAB_TIMINGS (1..7). Returns 1 if valid. */
int ztop_nav_valid(zt_tab_t t);

/* Set the active tab. If t is not valid, state is unchanged (returns the
 * previously active tab). Returns the resulting active tab. */
zt_tab_t ztop_nav_set(zt_tab_t t);

/* Move to the next tab in order (Info->Boot->...->Timings->Info) and return it. */
zt_tab_t ztop_nav_next(void);

/* Move to the previous tab in order (Timings->Preset->...->Info->Timings). */
zt_tab_t ztop_nav_prev(void);

/* Stable display name of a tab ("Info","Boot","SCSI","ADF","Misc","Preset",
 * "Timings", "?" for invalid). */
const char *ztop_nav_name(zt_tab_t t);

#endif /* _ZTOP_NAV_H_ */
