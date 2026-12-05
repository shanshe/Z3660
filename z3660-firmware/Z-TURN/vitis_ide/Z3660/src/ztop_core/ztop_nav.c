/* ztop_nav.c - portable ZTop navigation model (shared core). See ztop_nav.h. */
#include "ztop_nav.h"

/* Active tab state. Decision: the core holds it because only one app (ARM or
 * Amiga) runs at a time; ARM boots with TAB_INFO active. */
static zt_tab_t g_current = ZT_TAB_INFO;

static const char *const k_names[ZT_TAB_NUM] = {
    [ZT_TAB_INFO]    = "Info",
    [ZT_TAB_BOOT]    = "Boot",
    [ZT_TAB_SCSI]    = "SCSI",
    [ZT_TAB_ADF]     = "ADF",
    [ZT_TAB_MISC]    = "Misc",
    [ZT_TAB_PRESET]  = "Preset",
    [ZT_TAB_TIMINGS] = "Timings",
};

void ztop_nav_init(void)
{
    g_current = ZT_TAB_INFO;
}

zt_tab_t ztop_nav_current(void)
{
    return g_current;
}

int ztop_nav_valid(zt_tab_t t)
{
    return (t >= ZT_TAB_INFO && t <= ZT_TAB_TIMINGS) ? 1 : 0;
}

zt_tab_t ztop_nav_set(zt_tab_t t)
{
    if (ztop_nav_valid(t))
        g_current = t;
    return g_current;
}

zt_tab_t ztop_nav_next(void)
{
    int n = (int)g_current + 1;
    if (n > ZT_TAB_TIMINGS)
        n = ZT_TAB_INFO;
    g_current = (zt_tab_t)n;
    return g_current;
}

zt_tab_t ztop_nav_prev(void)
{
    int n = (int)g_current - 1;
    if (n < ZT_TAB_INFO)
        n = ZT_TAB_TIMINGS;
    g_current = (zt_tab_t)n;
    return g_current;
}

const char *ztop_nav_name(zt_tab_t t)
{
    if (ztop_nav_valid(t))
        return k_names[t];
    return "?";
}
