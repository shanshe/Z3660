/* layout.c - see layout.h for why this exists.
 *
 * Everything here reproduces, byte for byte, the geometry the widgets already
 * compute by hand. Nothing is redesigned yet: the point is to have one named
 * place for it, so the following steps (anchoring, then per-tab reflow) can be
 * verified as pixel-identical against the previous drawing.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "layout.h"
#include "tabs.h"
#include "win.h"
#include "list_button.h"   /* NUM_BOOT_MODE_LABELS: the boot list drives the BOOT tab */
#include "list_select.h"   /* ls_scsi / ls_adf: their arrays give the selector counts */
#include "checkbox.h"      /* PRESET_CB_MAX */
#include "textedit.h"      /* TIMINGS_TE_PHASE_MAX */

extern WIN win;   /* the window rect is a global shared by every widget */

int lay_content_top(void)
{
   return win.y + win.t + TAB_HEIGHT;
}

int lay_bottom_row_y(void)
{
   return win.y + win.h - LAY_BOT_MARGIN - LAY_BTN_H;
}

int lay_list_h(int n_items)
{
   return (Font12.Height + 1) * n_items + 3;
}

/* --- BOOT tab ------------------------------------------------------------- */

int lay_boot_list_y(void)
{
   return 8 + (Font12.Height + 3);
}

int lay_boot_list_bottom(void)
{
   return lay_boot_list_y() + lay_list_h(NUM_BOOT_MODE_LABELS);
}

int lay_boot_mount_sd_y(void)
{
   /* Below the list, NOT at a fixed offset: this is the checkbox the 8th boot-mode
    * entry (Emu68) used to land on top of. */
   return lay_boot_list_bottom() + LAY_LIST_GAP;
}

int lay_boot_mount_sd_root_y(void)
{
   return lay_boot_mount_sd_y() + LAY_ROW_H;
}

int lay_boot_kickstart_y(void)
{
   return lay_boot_mount_sd_root_y() + LAY_CTRL_H + LAY_KICK_GAP;
}

int lay_boot_kickstart_ext_y(void)
{
   return lay_boot_kickstart_y() + LAY_ROW_H + 1;
}

/* Natural height of a tab's content, i.e. where it would end if it were drawn from
 * the content top. The per-tab centring offset is added on top by lay_content_h(). */
static int lay_content_h_base(Tabs tab)
{
   /* Offsets are relative to lay_content_top(), i.e. relative to win.y+win.t+
    * TAB_HEIGHT, which is what the widget code subtracts from when it writes
    * `win.y + win.t + TAB_HEIGHT + ...`. */
   switch (tab) {

   case TAB_BOOT:
      /* Now derived from the boot list, so the window grows with it: this is the
       * whole point of the reflow (see risk 7 in the plan). */
      return lay_boot_kickstart_ext_y() + LAY_CTRL_H;

   case TAB_INFO:
      /* Bottom row is the 7th checkbox ("SEL act. level"). The monitor-switch rows are
       * a fixed set, so the 7 is a literal row number, not a count that can grow. */
      return 74 - (win.t + TAB_HEIGHT) + LAY_ROW_H * 7 + LAY_CTRL_H;   /* 172 */

   case TAB_SCSI:
      /* Selectors at LAY_SEL_PITCH, starting 8+25 below the content top. The row count
       * is read from the array itself, so growing the array cannot leave the window
       * behind (this is the mistake that bit the Boot tab). */
      return 8 + 25 + LAY_SEL_PITCH * (LAY_N(ls_scsi) - 1) + LAY_CTRL_H;   /* 149 */

   case TAB_ADF:
      /* Same, one row more than SCSI. */
      return 8 + 25 + LAY_SEL_PITCH * (LAY_N(ls_adf) - 1) + LAY_CTRL_H;    /* 166 */

   case TAB_MISC:
      /* mac text edit, then the two beeper sliders (see recalculate_coords_sliders). */
      return 10 + 12 + 14 + 14 + 10 + LAY_CTRL_H;           /* 74 */

   case TAB_PRESET:
      /* PRESET_CB_MAX rows (checkbox + name text edit) at LAY_ROW_H+1 pitch. The
       * bottom-most widget is a TEXT EDIT, so it is LAY_FIELD_H, not LAY_CTRL_H. */
      return 7 + 16 + (Font12.Height + 5) * (PRESET_CB_MAX - 1) + LAY_FIELD_H; /* 175 */

   case TAB_TIMINGS:
      /* The phase fields (last one is emu_extra) sit below the M/D row. Bottom-most
       * widget is a text edit. */
      return 40 + 35 + (Font12.Height + 5) * TIMINGS_TE_PHASE_MAX + LAY_FIELD_H; /* 176 */

   default:
      return 0;
   }
}

/* How much room the tab actually needs, measured from the content top. Include the
 * centring offset: a tab nudged down ends lower than its natural height says, and
 * the window has to fit that. Boot is the tallest tab and has no offset, so it still
 * drives the window size. */
int lay_content_h(Tabs tab)
{
   return lay_content_h_base(tab) + lay_dy(tab);
}

int lay_window_h(void)
{
   int maxh = 0;
   for (int t = TAB_INFO; t <= TAB_TIMINGS; t++) {
      int h = lay_content_h((Tabs)t);
      if (h > maxh) maxh = h;
   }
   return (win.t + TAB_HEIGHT) + maxh + LAY_BTN_GAP + LAY_BTN_H + LAY_BOT_MARGIN;
}

/* Measured centring offsets, in px, one entry per tab. Index 0 is unused (tabs are
 * numbered from TAB_INFO=1). Tabs left at 0 are the ones that already fill the
 * window: Boot sizes it, and SCSI/ADF/Timings were not re-centred.
 *
 * How they were obtained: render each tab in the host, take the bounding box of the
 * ink inside the frame (excluding the button row), and split the leftover space in
 * two -- using the VISIBLE band, tab strip bottom to top of the button row, which is
 * why these are a few px more than centring against the band minus LAY_BTN_GAP.
 * See tools/measure_content.py in the host repo.
 *
 * Misc reads +62 for a true centre, but its content is only 74 px tall in a 208 px
 * band -- the window is sized for Boot -- and centring it exactly left it floating in
 * the middle, visibly detached from the tab strip. It was halved to +30 on purpose, so
 * the tab keeps more air below than above. */
static const int lay_tab_dx[NUM_TABS + 1] = {
   [TAB_INFO]   = 12,
   [TAB_MISC]   = 12,
   [TAB_PRESET] = 16,
};

static const int lay_tab_dy[NUM_TABS + 1] = {
   [TAB_INFO]   = 16,
   [TAB_MISC]   = 30,
   [TAB_PRESET] =  7,
};

int lay_dx(Tabs tab)
{
   if (tab < TAB_INFO || tab > TAB_TIMINGS)
      return 0;
   return lay_tab_dx[tab];
}

int lay_dy(Tabs tab)
{
   if (tab < TAB_INFO || tab > TAB_TIMINGS)
      return 0;
   return lay_tab_dy[tab];
}

