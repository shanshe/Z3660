/* adf_menu.h -- ADF disk menu drawn on the RTG PIP/overlay.
 *
 * STEP 3a: the menu UI only. It is shown by the AMIGA+F10 hotkey (detected by
 * the Core 0 keyboard observer, see key_trace_poll in main.c) and lets the user
 * pick, for each of 8 slots, which ADF (from the list in z3660cfg.txt) would go
 * in that drive, plus a checkbox per slot saying whether to mount it.
 *
 * DESIGN RULES (decided with the user, do not violate):
 *
 *  - Nothing is persisted and nothing is written to disk. No reboot either.
 *    The selection is meant to be applied live ("montaje al vuelo"); this step
 *    only edits it in RAM. It is lost on power-off, which is intended: on next
 *    power-up the ADFs come from z3660cfg.txt and the presets again, with
 *    nothing mounted until the user mounts it from this menu.
 *
 *  - The menu runs as one MORE BACKGROUND TASK of Core 0, alongside the guest.
 *    The guest keeps running in parallel (Core 0 and Core 1 both busy); the PIP
 *    is a hardware video mixer, so painting over it does not disturb the RTG.
 *
 *  - Drawn on the PIP (overlay), NOT on the RTG framebuffer: the RTG keeps
 *    showing the guest's screen underneath. Closing the menu is just
 *    disable_overlay(); there is no screen to restore.
 *
 *  - Scaled to the video mode (half of it, centred) and the font size follows
 *    the boot screen resolution, same criterion as mobotest.c.
 *
 * STEP 3b (not here): actually calling into floppy.c to open the .adf file and
 * fill pifloppy_devs[]. That has to be done without racing the guest, which may
 * be mid-transfer on the PIFLP registers.
 */
#ifndef _ADF_MENU_H_
#define _ADF_MENU_H_

#include <inttypes.h>

#define ADF_MENU_SLOTS   8     /* one per floppy unit, matches NUM_FLOPPY_UNITS */

/* Called once at startup. Only prepares state; paints nothing. */
void adf_menu_init(void);

/* Feed it one keyboard event (already decoded by the Core 0 observer).
 * raw    = the raw CIA-A SDR byte
 * press  = 1 for a press, 0 for a release (see KBD_IS_PRESS)
 * Returns 1 if the menu consumed the event (so the caller may skip other
 * handling), 0 if the menu is closed and the event is not for it. */
int adf_menu_key(uint32_t raw, int press);

/* Open/close. Opening paints and enables the overlay; closing disables it. */
void adf_menu_open(void);
void adf_menu_close(void);
int  adf_menu_is_open(void);

/* Set by main.c: does the currently held modifier state (plus this keycode)
 * match the configured hotkey? The menu uses it so the SAME combination that
 * opened the menu closes it again. Kept as a hook because the hotkey state and
 * its parser live in main.c; the menu must not duplicate that logic. */
void adf_menu_set_hotkey_check(int (*fn)(uint32_t keycode));

#endif /* _ADF_MENU_H_ */
