/* layout.h - named metrics and edge anchors for the hand-drawn ZTop ARM layout.
 *
 * The ZTop ARM UI is drawn by hand, one widget at a time, and every position is
 * literally written out in the widget's own recalculation function
 * (e.g. `b_apply_all_boot->y = win.y+164+16+16+16+16`). That has two costs:
 *
 *  - growing any list silently pushes it into whatever sits below, and
 *  - the bottom row of buttons is pinned to a fixed offset from the TOP of the
 *    window, so it only lines up across tabs by coincidence, not by construction.
 *
 * This module gives the layout its two missing ideas:
 *
 *  - the vertical metrics, named once instead of repeated as `+16+16+16` chains;
 *  - the BOTTOM edge, so the button row is anchored to the foot of the window and
 *    every tab's buttons sit at the same height by construction.
 *
 * It is deliberately pure arithmetic over compile-time constants: init_win() runs
 * BEFORE the widgets exist (show_ztop() paints the window background with
 * win.w/win.h before creating them), so the window size cannot be measured by
 * interrogating widgets.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef _LAYOUT_H_
#define _LAYOUT_H_

#include "ztop.h"

/* --- vertical metrics -------------------------------------------------------
 * Values reproduce the current drawing exactly; they are named here so the
 * refactor can be verified pixel-for-pixel before anything is redesigned. */
#define LAY_ROW_H        16    /* vertical pitch of one control row */
#define LAY_LABEL_GAP     2   /* label baseline offset inside a control */
#define LAY_SECTION_GAP  10   /* gap between two blocks of content */
#define LAY_LIST_GAP      4   /* gap between a list and the block below it */
#define LAY_BTN_GAP       8   /* tallest tab's content -> top of the button row */
#define LAY_BOT_MARGIN   14   /* window bottom -> bottom of the button row (outer) */

/* Height of the bottom button row.
 *
 * Font12 explicitly, NOT Font->: init_win() runs BEFORE show_ztop(), and it is
 * show_ztop() that does `Font = &Font12`. Reading the mutable global here would
 * dereference whatever Font happened to hold at that moment (uninitialised on the
 * firmware, harmless on the host only because the host pre-sets it). ZTop always
 * draws with Font12, so naming it directly is both correct and independent of the
 * call order. */
#define LAY_BTN_H        (Font12.Height + 2)

/* Content widget heights. They are NOT interchangeable: a checkbox, selector or
 * slider is Font12.Height+2, but a text field / text edit is one line taller.
 * Using the wrong one silently mis-measures the tab (it cost +2 px on Preset). */
#define LAY_CTRL_H       (Font12.Height + 2)          /* checkbox, selector, slider */
#define LAY_FIELD_H      ((Font12.Height + 1) + 3)    /* text field / text edit */

/* Gap between the "MOUNT SD ROOT" checkbox and the kickstart selectors below it. */
#define LAY_KICK_GAP      5

/* Vertical pitch of a list-selector row (the `17*i` in the selector loops). */
#define LAY_SEL_PITCH    17

/* Item count of an array, so a formula can follow the array instead of a literal. */
#define LAY_N(a)         ((int)(sizeof(a) / sizeof((a)[0])))

/* --- edges ----------------------------------------------------------------- */

/* Absolute y of the top of the content area (just under the tab strip). */
int lay_content_top(void);

/* --- BOOT tab block anchors ------------------------------------------------
 * All offsets are relative to the content top (i.e. relative to what the widget
 * code writes as `win.y + win.t + TAB_HEIGHT + ...`). They are functions, not
 * constants, because the whole point is that the blocks below the boot-mode list
 * follow its height: that list grows with NUM_BOOT_MODE_LABELS, and while the
 * checkboxes were pinned to a fixed offset they ended up inside it. */
int lay_boot_list_y(void);           /* top of the boot-mode list */
int lay_boot_list_bottom(void);      /* bottom of the boot-mode list */
int lay_boot_mount_sd_y(void);       /* "MOUNT SD 0x76" checkbox, below the list */
int lay_boot_mount_sd_root_y(void);  /* "MOUNT SD ROOT" checkbox */
int lay_boot_kickstart_y(void);      /* main kickstart selector */
int lay_boot_kickstart_ext_y(void);  /* ext kickstart selector */

/* Height the content of one tab needs, measured from lay_content_top() down to the
 * bottom edge of its lowest widget (the button row is NOT included; it is anchored
 * separately, see lay_bottom_row_y).
 *
 * Pure arithmetic over compile-time constants on purpose: init_win() has to size
 * the window before any widget exists, because show_ztop() paints the window
 * background with win.w/win.h and only then creates and positions the widgets.
 * test_layout cross-checks these numbers against the real widgets, so the two
 * cannot drift apart silently. */
int lay_content_h(Tabs tab);

/* Window height that fits the tallest tab, plus the anchored button row. */
int lay_window_h(void);

/* Absolute y of the top of the bottom button row, anchored to the BOTTOM of the
 * window. Every "Apply"/"Apply All" button must use this, so that the bottom row
 * of all tabs ends up at the same height regardless of how tall each tab's
 * content is. */
int lay_bottom_row_y(void);

/* Height of the boot-mode list for n_items entries (shared by the list widget and
 * the text field drawn behind it). */
int lay_list_h(int n_items);

/* --- per-tab content origin -------------------------------------------------
 *
 * The window is sized for the TALLEST tab (Boot), so every other tab has slack.
 * Each tab draws its content from its own origin, so that it ends up centred in
 * the space it actually has instead of crammed against the tab strip and the left
 * frame edge. The offset is PER TAB and only moves the tab that asks for it: Boot
 * defines the window size and does not move.
 *
 * These are additive offsets on purpose. Call sites keep the original literal and
 * append the offset --
 *
 *     slider_bpton->x = win.x+104 + lay_dx(TAB_MISC);
 *
 * -- so the drawing it produces can still be read (and diffed) against what it
 * was. Rewriting the literals in terms of a new origin is what silently shifted a
 * label 10 px the last time this was done.
 *
 * dy is a MEASURED constant rather than derived: a tab also draws labels and text
 * fields that are not widgets, and several of them do not start at the content
 * top, so a tab's real ink extent cannot be computed from the widget table. Measure
 * the render if a tab's content changes materially (host: tools/measure_content.py). */
int lay_dx(Tabs tab);   /* px to the right so the tab's content sits centred */
int lay_dy(Tabs tab);   /* px down so the tab's content sits centred */

#endif /* _LAYOUT_H_ */
