/* adf_menu.c -- ADF disk menu drawn on the RTG PIP/overlay.
 *
 * See adf_menu.h for the design rules. Short version: this is one more
 * background task of Core 0, it paints on the PIP (never on the RTG
 * framebuffer, so the guest is left untouched underneath), it is scaled to the
 * video mode, and closing it is just disable_overlay() -- nothing to restore.
 *
 * EVERYTHING here writes to the overlay buffer directly. Do NOT use the RTG
 * drawing primitives (displayStringAt, lcd_DrawPixel, copy_rect_nomask, ...):
 * those all target `fb`, the RTG framebuffer, so text sent through them lands
 * on the guest's screen instead of on the PIP (measured, user-visible bug).
 * The MPEG player hits the same wall and solves it the same way: it carries its
 * own pixel writer to the overlay (see draw_char in pl_mpeg_handler.c).
 *
 * The overlay is 32 bits per pixel (ARGB), its buffer is at
 * RTG_BASE+0x06000000, and its row pitch is the WIDTH OF THE VIDEO MODE (not
 * the width of the menu): the menu sits at (overlay_x, overlay_y) inside it.
 * Only the menu's own rectangle is written, and that band is flushed from cache
 * afterwards because the VDMA reads memory, not the ARM cache.
 */
#include <stdio.h>
#include <string.h>

#include "adf_menu.h"
#include "config_file.h"
#include "defines.h"
#include "memorymap.h"
#include "floppy/floppy.h"      /* pifloppy_mount()/pifloppy_unmount() */
#include "z3660_rtg_lib/fonts.h"
#include "z3660_rtg_lib/video_library.h"

/* Provided by video.c (same externs the MPEG player uses). */
extern ZZ_VIDEO_STATE vs;          /* vs.vmode_hsize / vs.vmode_hdiv */
void plm_hal_flush_cache(uintptr_t addr, uint32_t size);   /* provided by the RTG lib */

/* The overlay lives here; see the MPEG player for the same constant. */
#define ADF_OVL_BASE   (RTG_BASE + 0x06000000)

/* Colours (0x00RRGGBB, flat -- the PIP mixes hard, no blending, so whatever we
 * write is what shows). Kept dark so the guest's screen around it stays usable. */
#define COL_BACK       0x00202020u   /* menu background (dark grey)        */
#define COL_BORDER     0x00A0A0A0u   /* thin frame                         */
#define COL_TITLE      0x00E0E0E0u   /* title bar background (light grey)   */
#define COL_TITLE_TEXT 0x00000000u   /* title text: DARK on the light band  */
#define COL_TEXT       0x00FFFFFFu   /* normal text                        */
#define COL_TEXT_DIM   0x00909090u   /* unselected / help text             */
#define COL_SEL        0x000060A0u   /* selected slot row highlight        */
#define COL_ON         0x0000C040u   /* tick colour (green)                */
#define COL_OFF        0x00404040u   /* empty checkbox                     */

/* Fonts: sized by the boot screen resolution, same criterion as mobotest.c. */
static sFONT *Font = &Font12;
static int    menu_open = 0;

/* The menu's size comes from its CONTENT (see menu_min_visible_w): a config with
 * short ADF names gets a narrow menu, one with long names a wider one. These are
 * only the hard bounds: MENU_W/H cap it so it never eats the whole screen, and
 * MENU_MIN_W/H stop it from becoming a useless sliver when the content is tiny
 * or the screen is small. */
#define MENU_W 640
#define MENU_H 480
#define MENU_MIN_W 320     /* absolute floor: below this a row is unreadable */
#define MENU_MIN_H 240

/* Longest ADF name worth widening the menu for. A longer name is truncated with
 * "..." instead of stretching the window for one outlier. */
#define MENU_NAME_WANT 24

/* Provided by video.c. */
void enable_overlay(void);
void disable_overlay(void);
extern int overlay_is_enabled;
/* The PIP window origin. VERTICAL offset is applied by software when indexing
 * the buffer; HORIZONTAL is handled by the formatter hardware (see the drawing
 * helpers below). */
extern int16_t overlay_x, overlay_y, overlay_w, overlay_h;

/* Hook into main.c's hotkey state, so the combination that opened the menu can
 * close it again. Set once from adf_menu_init()'s caller. */
static int (*hotkey_check)(uint32_t keycode) = 0;

void adf_menu_set_hotkey_check(int (*fn)(uint32_t keycode))
{
   hotkey_check = fn;
}

/* --- model ------------------------------------------------------------- */

typedef struct {
   int file;      /* index into config.adf[], or FILE_DISABLED          */
   int mounted;   /* the checkbox: mount this slot?                     */
} ADF_SLOT;

/* Sentinel: the slot points at no ADF. The user can select it with the arrows,
 * so a slot can be explicitly emptied ("disabled") instead of being forced to
 * always show some file. */
#define FILE_DISABLED (-1)

static ADF_SLOT slots[ADF_MENU_SLOTS];
static int cur_slot = 0;      /* row the cursor is on */
static int adf_count = 0;     /* how many ADFs config.adf[] actually holds */

/* A slot can only be mounted when it points at a real ADF: mounting
 * "(disabled)" makes no sense, so the checkbox is refused (and forced off). */
static int slot_can_mount(int idx)
{
   return idx >= 0 && idx < adf_count;
}

/* Put an ADF in (or take it out of) a unit.
 *
 * This runs on Core 0, the same core that serves the PIFLP registers, so it
 * calls the floppy code directly instead of going through a register write and
 * a read-back: the guest's disk accesses and this code are already serialised
 * on this core (the guest asks through shared->write_floppy and this core does
 * the work), so there is nothing to synchronise here.
 *
 * Nothing is persisted and nothing is restarted: the image lives until the
 * machine is powered off. */
static int adf_menu_mount_slot(int slot, int adf_idx, int want_mounted)
{
   if (want_mounted && !slot_can_mount(adf_idx))
      return 0;

   if (want_mounted) {
      if (pifloppy_mount(slot, config.adf[adf_idx]) != 0) {
         printf("[ADF] slot %d: mount failed (adf %d = %s)\n",
                slot + 1, adf_idx, config.adf[adf_idx]);
         return 0;
      }
      printf("[ADF] slot %d: ADF %d mounted (%s)\n",
             slot + 1, adf_idx, config.adf[adf_idx]);
   } else {
      pifloppy_unmount(slot);
      printf("[ADF] slot %d: ejected\n", slot + 1);
   }
   return 1;
}

/* --- geometry ---------------------------------------------------------- */

static int px, py, pw, ph;    /* the menu rectangle, in video-mode pixels   */
static int row_h;             /* height of one slot row                     */
static int screen_w, screen_h; /* real screen pixels (vs.vmode_hsize/vsize) */

/* Column layout, computed ONCE in compute_geometry() and reused on every
 * repaint. Deriving these inline at each paint made them drift every time the
 * font or the rectangle changed, and scattered the arithmetic through the
 * drawing code. */
static int col_check_x;       /* left edge of the checkbox                  */
static int col_label_x;       /* left edge of the "ADFd" label              */
static int col_name_x;        /* left edge of the file name                 */
static int col_arrow_x;       /* left edge of the "<>" hint                 */
static int col_name_max;      /* max characters the file name may occupy    */
static int col_margin;        /* generic inner margin (text from the frame) */

/* --- overlay geometry helpers ------------------------------------------ */

/* How many BUFFER columns one drawn column takes in the overlay.
 *
 * This is a CONSTANT 2 -- it does not depend on the guest's colour depth, and
 * it does not depend on the mode being doubled. Every attempt to derive it from
 * video_mode_init's hdiv failed because hdiv multiplies two unrelated things
 * (doubled x colour) and its value happens to be 2 exactly in the one case that
 * was tested most (16bpp, not doubled), which masked the error.
 *
 * Measured by the user, across doubled and non-doubled modes alike, the rule is
 * uniform:
 *     16bpp -> works   (hdiv is 2 there, so hdiv-based code looked correct)
 *     32bpp -> broken  (hdiv is 1 there)
 *      8bpp -> broken  (hdiv is 4 there)
 * With scale = 2 fixed, all three agree, and it also reproduces the earlier
 * measurement that fixed the "<ESC>/ES" truncation: overlay_w 640 showed 320px,
 * i.e. 640/2, which is 45 characters of Font12 -- exactly what was counted on
 * the card.
 *
 * If a future mode proves otherwise, measure it on screen rather than deriving
 * it: the cost of guessing here was a long string of wrong images. */
#define OVL_COL_SCALE 2

static inline int ovl_scale(void)
{
   return OVL_COL_SCALE;
}

/* Screen px that are actually visible inside the window. */
static inline int ovl_visible_w(void)
{
   int s = ovl_scale();
   return s ? (int)overlay_w / s : (int)overlay_w;
}

/* Screen px actually visible vertically. */
static inline int ovl_visible_h(void)
{
   int s = ovl_scale();
   return s ? (int)overlay_h / s : (int)overlay_h;
}

/* Buffer pitch: the width of one buffer row. */
static inline uint32_t ovl_pitch(void)
{
   return (uint32_t)vs.vmode_hsize;
}

/* --- help text wrapping ------------------------------------------------- */

/* The help text is split ADAPTIVELY: as many lines as needed to fit the menu
 * width, breaking at spaces. A fixed 1-or-2-line scheme was the first idea, but
 * the usable width varies a lot between modes (400 px at 800x600 vs 640 at
 * 1280x800), so the text is measured at run time and the menu height adapts to
 * the number of lines it needs. */
#define HELP_MAX_LINES 4
static const char *help_text = "U/D slot  L/R file  SPACE mark";

static char help_lines[HELP_MAX_LINES][80];
static int  help_nlines = 1;

/* Maximum characters that fit on one help line, using the width that is
 * ACTUALLY visible (overlay_w / ovl_scale()), not the nominal window width.
 * Using the nominal width is what let the text run past the visible edge. */
static int help_chars_per_line(void)
{
   int avail = ovl_visible_w() - 2 * col_margin;     /* visible screen px     */
   int per   = Font->Width ? avail / Font->Width : 0;
   if (per < 1)
      per = 1;
   return per;
}

/* Wrap `text` into `out` (each up to `maxlen` chars), breaking on spaces.
 * Returns the number of lines produced (capped at `maxlines`). */
static int wrap_text(const char *text, int maxlen, char out[][80], int maxlines)
{
   int n = 0;
   while (*text && n < maxlines) {
      int len = (int)strlen(text);
      if (len <= maxlen) {
         snprintf(out[n], 80, "%s", text);
         n++;
         break;
      }
      /* Find the last space at or before maxlen. */
      int cut = maxlen;
      while (cut > 0 && text[cut] != ' ')
         cut--;
      if (cut == 0)                        /* a single word longer than the line */
         cut = maxlen;
      int k = cut;
      while (k > 0 && text[k - 1] == ' ')  /* trim trailing spaces */
         k--;
      snprintf(out[n], 80, "%.*s", k, text);
      n++;
      while (cut > 0 && text[cut] == ' ')  /* skip the spaces */
         cut++;
      text += cut;
   }
   return n;
}

/* ---- minimum size the menu actually needs ------------------------------ */

/* Defined further down (drawing section); used here for the fallback name. */
static const char *adf_name(int idx);

/* Widest ADF name currently configured (without the "1:/" root). Used to size
 * the menu from its CONTENT instead of a fixed guess: a menu with three short
 * names does not need the same width as one with long ones. */
static int widest_adf_name(void)
{
   int w = 0;
   for (int i = 0; i < adf_count; i++) {
      int n = (int)strlen(config.adf[i] + strlen(DEFAULT_ROOT));
      if (n > w)
         w = n;
   }
   if (w == 0) {                       /* nothing configured: keep it usable */
      const char *d = adf_name(FILE_DISABLED);
      w = (int)strlen(d);
   }
   return w;
}

/* Minimum width, in VISIBLE px, needed to draw everything without truncating.
 * It is the widest of:
 *   - a row: margin + checkbox + "ADFd" + name + gap + "<>"
 *   - the title bar: "ADF disks" ... "[ESC] close"
 *   - the help line at its current wrapping
 * The "<>" needs two characters of clearance before it, and the name is cut
 * with "..." when it does not fit, so the name term asks for the full name only
 * when it is short enough to be worth it. */
static int menu_min_visible_w(void)
{
   int margin = 6;
   int checkbox = Font->Height + 8;
   int label    = Font->Width * 5;      /* "ADFd" + gap */
   int arrows   = Font->Width * 4;      /* "<>" + 2 chars clearance */

   /* A row, with the widest name (bounded so one huge name does not blow the
    * menu up; beyond MENU_NAME_WANT the name gets truncated with "..."). */
   int name = widest_adf_name();
   if (name > MENU_NAME_WANT)
      name = MENU_NAME_WANT;
   int row_need = margin + checkbox + label + name * Font->Width + arrows;

   /* Title bar: both texts on one line. */
   int title_need = margin + (int)strlen("ADF disks") * Font->Width + 8
                  + (int)strlen("[ESC] close") * Font->Width + margin;

   /* Help: measured as ONE line. The menu is allowed to widen to fit it, so
    * asking for the single-line width is what lets the window grow; the help is
    * only wrapped afterwards, if the screen could not provide that width. */
   int help_need = margin + (int)strlen(help_text) * Font->Width + margin;

   int need = row_need;
   if (title_need > need) need = title_need;
   if (help_need  > need) need = help_need;
   return need;
}

static void compute_geometry(void)
{
   /* The overlay rectangle may be set by the GUEST through the REG_ZZ_OVERLAY_*
    * registers (the firmware syncs the globals in overlay_enable(), see
    * rtg/rtg_services_fw.c). But the guest usually does NOT have a PIP open --
    * only the MPEG player does -- so if nothing sensible is configured we
    * define the window ourselves. */

   /* Font follows the boot screen resolution, same criterion as mobotest.c. */
   switch (config.bootscreen_resolution) {
   case RES_1920x1080: Font = &Font20; break;
   case RES_1280x720:
   case RES_800x600:
   default:            Font = &Font12; break;
   }

   /* Decide the overlay window.
    *
    * UNITS. Three quantities, and the fix for the whole saga was to keep them
    * straight:
    *   - overlay_x/y/w/h : what the formatter gets. The width it actually SHOWS
    *                      on screen is overlay_w / ovl_scale() (measured).
    *   - px/py/pw/ph     : the same values in screen units -- the layout uses
    *                      these, and they are the VISIBLE size, not overlay_w.
    *   - drawing columns : buffer columns, offset * ovl_scale() (see put_px).
    *
    * So the menu's usable width on screen is the VISIBLE one, ovl_visible_w().
    * Working from overlay_w here (twice the visible width at 16bpp) is what made
    * the help text overflow its visible area and get cut at "ES".
    *
    * The buffer constraint is separate: the drawing occupies pw * scale buffer
    * columns per row, which must fit in `pitch`; hence pw <= pitch / scale. */
   screen_w = (int)vs.vmode_hsize;      /* real screen pixels          */
   screen_h = (int)vs.vmode_vsize;
   int scale = ovl_scale();
   int max_w = (int)ovl_pitch() / (scale ? scale : 1);   /* fits the buffer row */

   int menu_w = MENU_W;
   int menu_h = MENU_H;

   /* Clamp to what fits: the screen (real pixels) and the buffer row. */
   if (screen_w < menu_w) menu_w = screen_w;
   if (max_w    < menu_w) menu_w = max_w;
   if (screen_h < menu_h) menu_h = screen_h;

   /* Size the menu from its CONTENT. The help is measured as a single line on
    * purpose: the menu may WIDEN to fit it (that is the point of sizing from the
    * content), and only if the screen/buffer cannot provide that width does the
    * text get wrapped. So compute the needed width first, choose the window,
    * then wrap the help to whatever width was finally available. */
   int need_vis_w = menu_min_visible_w();
   int min_vis_w  = (MENU_MIN_W > need_vis_w) ? MENU_MIN_W : need_vis_w;
   int min_vis_h  = MENU_MIN_H;

   /* Hard caps in VISIBLE pixels. The floor must never exceed them, or the
    * window ends up larger than the screen once multiplied back by scale: in a
    * doubled mode (hdiv 4, screen 640x512) an overlay_h of 4 * 240 = 960 was
    * twice the screen, and the centring produced a NEGATIVE overlay_y. */
   int max_vis_w = max_w;                                  /* buffer row    */
   if (screen_w < max_vis_w) max_vis_w = screen_w;
   int max_vis_h = screen_h / (scale ? scale : 1);

   if (min_vis_w > max_vis_w) min_vis_w = max_vis_w;
   if (min_vis_h > max_vis_h) min_vis_h = max_vis_h;

   int menu_w_vis = menu_w / (scale ? scale : 1);
   int menu_h_vis = menu_h / (scale ? scale : 1);

   /* Grow to the content's need (or the floor), never past the caps. */
   if (menu_w_vis < min_vis_w)
      menu_w_vis = min_vis_w;
   if (menu_h_vis < min_vis_h)
      menu_h_vis = min_vis_h;
   if (menu_w_vis > max_vis_w)
      menu_w_vis = max_vis_w;
   if (menu_h_vis > max_vis_h)
      menu_h_vis = max_vis_h;

   /* Convert the chosen VISIBLE size back to what the formatter needs. */
   menu_w = menu_w_vis * (scale ? scale : 1);
   menu_h = menu_h_vis * (scale ? scale : 1);

   /* If the guest already has a REAL overlay open (the MPEG player does), use
    * its rectangle instead of imposing ours -- it is the one whose geometry the
    * hardware is using right now. A guest window counts as real only if it is
    * at least as big as the menu (otherwise it is just the untouched default
    * and we would end up with a 320x240 menu, which was a measured bug). */
   if (overlay_w >= menu_w && overlay_h >= menu_h &&
       overlay_x >= 0 && overlay_y >= 0 &&
       overlay_x + overlay_w <= screen_w && overlay_y + overlay_h <= screen_h) {
      /* Adopt the guest's window, but express the layout in VISIBLE units. */
      pw = ovl_visible_w();
      ph = ovl_visible_h();
      px = overlay_x;
      py = overlay_y;
   } else {
      /* Set the window ourselves. overlay_w/h go to the formatter in SCREEN
       * units, and the width it will SHOW is overlay_w / scale -- so px/pw must
       * use the visible size, which is what the layout works in. Sending
       * overlay_w = menu_w and then laying out for menu_w px is what cut the
       * help text at "ES": the layout assumed twice the room actually shown. */
      overlay_x = (screen_w - menu_w) / 2;
      overlay_y = (screen_h - menu_h) / 2;
      overlay_w = menu_w;
      overlay_h = menu_h;
      px = overlay_x;
      py = overlay_y;
      pw = ovl_visible_w();
      ph = ovl_visible_h();
   }

   /* Help rows: wrapped to the width, so the menu height adapts to them. */
   help_nlines = wrap_text(help_text, help_chars_per_line(), help_lines,
                           HELP_MAX_LINES);

   /* Fit the rows and the help lines inside the rectangle. Row height is
    * LINE-BASED, not a fair share of the menu height: dividing evenly left huge
    * gaps between rows (measured). A row is one text line plus a small margin,
    * and the PIP is then sized to what the rows plus the help lines need. */
   int title_band = Font->Height + 4;
   int help_band  = help_nlines * (Font->Height + 2) + 4;
   row_h = Font->Height + 4;
   int need_h = title_band + ADF_MENU_SLOTS * row_h + help_band + 4;
   if (need_h < ph) {                   /* shrink the window to fit the rows */
      ph = need_h;
      overlay_h = ph;                   /* the formatter must show the same */
      /* Keep it centred vertically now that the height changed. */
      py = (screen_h - ph) / 2;
      overlay_y = py;
   }

   /* Column layout, computed once. All in VISIBLE screen units, like px/pw.
    *
    * The name column gets whatever is left after the checkbox, the "ADFd" label
    * and the "<>" hint, minus two characters of breathing room before the
    * arrows, so a long name never runs into them (it is truncated with "..."). */
   col_margin   = 6;
   col_check_x  = px + col_margin;
   col_label_x  = col_check_x + Font->Height + 8;      /* after the square */
   col_name_x   = col_label_x + Font->Width * 5;       /* "ADFd" + gap     */
   col_arrow_x  = px + pw - col_margin - Font->Width * 2;
   col_name_max = (col_arrow_x - 2 * Font->Width - col_name_x) / Font->Width;
   if (col_name_max < 4)
      col_name_max = 4;
}

/* --- drawing (all of it on the overlay, never on fb) ------------------- */

static inline uint32_t *ovl(void)
{
   return (uint32_t *)ADF_OVL_BASE;
}

/* One pixel, 32bpp.
 *
 * BUFFER coordinates are menu-LOCAL, not screen coordinates:
 *   column = (x - px) * ovl_scale()          <- no screen offset at all
 *   row    = (y - py) * 1 + overlay_y        <- only the vertical window offset
 *
 * There is NO horizontal equivalent of overlay_y: overlay_x is applied by the
 * formatter hardware, which places the whole block on screen. Adding px (the
 * screen position) into the buffer index pushed the menu outside its own row:
 * measured with the on-screen debug line, R came out 1918 while the buffer row
 * is only 1280 columns wide, so everything past column 1280 wrapped out of the
 * row and the right-hand part of the menu was lost (the help text cut at "ES").
 *
 * Vertically it is different: the buffer rows really do start at overlay_y, so
 * that offset IS added -- exactly as the MPEG player does with
 * `framebuffer[(y + overlay_y) * pitch_4 + x]`. */
static void put_px(int x, int y, uint32_t color)
{
   if (x < px || x >= px + pw || y < py || y >= py + ph)
      return;
   ovl()[(uint32_t)(y - py + overlay_y) * ovl_pitch()
         + (uint32_t)((x - px) * ovl_scale())] = color;
}

static void ovl_fill_rect(int x, int y, int w, int h, uint32_t color)
{
   /* Clip against the menu box first (screen units), then write row by row,
    * expanding each row to buffer columns by ovl_scale(). */
   int x0 = x < px ? px : x;
   int y0 = y < py ? py : y;
   int x1 = x + w > px + pw ? px + pw : x + w;
   int y1 = y + h > py + ph ? py + ph : y + h;
   if (x1 <= x0 || y1 <= y0)
      return;

   uint32_t *base  = ovl();
   uint32_t  pitch = ovl_pitch();
   int       scale = ovl_scale();
   for (int yy = y0; yy < y1; yy++) {
      uint32_t *row = base + (uint32_t)(yy - py + overlay_y) * pitch
                           + (uint32_t)((x0 - px) * scale);
      int n = (x1 - x0) * scale;
      for (int xx = 0; xx < n; xx++)
         row[xx] = color;
   }
}

static void hline(int x, int y, int w, uint32_t color)
{
   ovl_fill_rect(x, y, w, 1, color);
}

/* Draw ONE character. All coordinates here are SCREEN units; the only place
 * that converts to buffer columns is put_px(). Do NOT scale here as well. */
static void draw_char(int x, int y, uint8_t c, uint32_t color)
{
   /* Fonts start at ' ' (0x20); skip anything below it. */
   if (c < ' ')
      return;

   int width  = Font->Width;
   int height = Font->Height;
   int bytes_per_row = (width + 7) / 8;
   int offset = 8 * bytes_per_row - width;
   const uint8_t *glyph = &Font->table[(c - ' ') * height * bytes_per_row];

   for (int i = 0; i < height; i++) {
      const uint8_t *pchar = glyph + bytes_per_row * i;
      uint32_t line = 0;
      switch (bytes_per_row) {
      case 1:  line = pchar[0]; break;
      case 2:  line = (pchar[0] << 8) | pchar[1]; break;
      default: line = (pchar[0] << 16) | (pchar[1] << 8) | pchar[2]; break;
      }
      for (int j = 0; j < width; j++) {
         if (line & (1u << (width - j + offset - 1)))
            put_px(x + j, y + i, color);
      }
   }
}

/* Text on the overlay, left aligned. Screen units, like everything else. */
static void text_at(int x, int y, const char *s, uint32_t color)
{
   while (*s) {
      draw_char(x, y, (uint8_t)*s, color);
      x += Font->Width;
      s++;
   }
}

/* The check mark is a GLYPH in the font, at code 0x7F, right after '~' (0x7E).
 *
 * Both fonts carry one: font12.c (7x12) and font20.c (14x20), each placed at
 * the offset draw_char() computes for 0x7F, so the tick is drawn with exactly
 * the same code path as any letter -- no separate drawing code to drift out of
 * tune. This is also what the ZTop checkbox uses (displayStringAt with "\x7F"),
 * so both UIs show the same mark.
 *
 * An earlier version drew the tick with its own bit table and interpolation,
 * which had to be re-tuned whenever the box size changed and was mistuned more
 * than once. Editing the glyph now means editing the font table, like any other
 * character. */
#define GLYPH_TICK "\x7F"

/* A checkbox: an empty square, or the same square with the tick inside.
 * When the slot cannot be mounted (it points at "(disabled)") the box is drawn
 * in a dimmer frame and no tick is ever shown, so the user sees it is not
 * actionable instead of pressing SPACE with no effect. */
static void draw_checkbox(int x, int y, int on, int selected, int enabled)
{
   int box = Font->Height;
   uint32_t frame = !enabled ? COL_OFF
                  : (selected ? COL_TEXT : COL_TEXT_DIM);

   ovl_fill_rect(x, y, box, box, COL_OFF);
   hline(x, y, box, frame);
   hline(x, y + box - 1, box, frame);
   ovl_fill_rect(x, y, 1, box, frame);
   ovl_fill_rect(x + box - 1, y, 1, box, frame);

   if (on && enabled) {
      /* Centre the glyph in the box (both are about the font's height). */
      int gx = x + (box - Font->Width) / 2;
      text_at(gx, y, GLYPH_TICK, COL_ON);
   }
}

/* Short name shown for an ADF: skip the "1:/" root that config.adf[] carries.
 * DEFAULT_ROOT is exactly 3 characters ("1:/"), verified in defines.h.
 *
 * Truncated to fit: the name must stop two characters before the "<>" hint, and
 * when it does not fit it is cut and ended with "..." so it is obvious it was
 * shortened (instead of silently losing characters). */
static const char *adf_name(int idx)
{
   if (idx == FILE_DISABLED)
      return "(disabled)";
   if (idx < 0 || idx >= adf_count)
      return "(none)";
   return config.adf[idx] + strlen(DEFAULT_ROOT);
}

/* Buffer for the possibly-truncated name; the menu is single-threaded so one
 * static buffer is enough. */
static char adf_name_buf[80];

/* Returns the name, cut to fit `maxchars` and ended with "..." when it had to
 * be shortened. */
static const char *adf_name_fitted(int idx, int maxchars)
{
   const char *s = adf_name(idx);
   int len = (int)strlen(s);

   if (maxchars < 4 || len <= maxchars) {           /* fits as is            */
      snprintf(adf_name_buf, sizeof(adf_name_buf), "%s", s);
      return adf_name_buf;
   }
   /* Keep maxchars-3 characters, then "..." (total = maxchars). */
   int keep = maxchars - 3;
   snprintf(adf_name_buf, sizeof(adf_name_buf), "%.*s...", keep, s);
   return adf_name_buf;
}

static void adf_menu_paint(void)
{
   compute_geometry();

   char line[64];

   /* Background + frame. */
   ovl_fill_rect(px, py, pw, ph, COL_BACK);
   hline(px, py, pw, COL_BORDER);
   hline(px, py + ph - 1, pw, COL_BORDER);
   ovl_fill_rect(px, py, 1, ph, COL_BORDER);
   ovl_fill_rect(px + pw - 1, py, 1, ph, COL_BORDER);

   /* Title bar. Text is DARK on the light band: the band is light grey, so
    * white text on it has almost no contrast (user-reported: unreadable). */
   ovl_fill_rect(px + 1, py + 1, pw - 2, Font->Height + 2, COL_TITLE);
   text_at(px + col_margin, py + 2, "ADF disks", COL_TITLE_TEXT);
   {
      const char *esc = "[ESC] close";
      int ex = px + pw - col_margin - (int)strlen(esc) * Font->Width;
      text_at(ex, py + 2, esc, COL_TITLE_TEXT);
   }

   /* Slot rows, starting below the title band. */
   int title_band = Font->Height + 6;
   int y0 = py + title_band + 2;
   for (int i = 0; i < ADF_MENU_SLOTS; i++) {
      int y = y0 + i * row_h;
      int selected = (i == cur_slot);

      if (selected)
         ovl_fill_rect(px + 2, y - 1, pw - 4, row_h - 1, COL_SEL);

      draw_checkbox(col_check_x, y, slots[i].mounted, selected,
                    slot_can_mount(slots[i].file));
      snprintf(line, sizeof(line), "ADF%d", i);
      text_at(col_label_x, y, line, selected ? COL_TEXT : COL_TEXT_DIM);

      text_at(col_name_x, y, adf_name_fitted(slots[i].file, col_name_max),
              selected ? COL_TEXT : COL_TEXT_DIM);

      /* Arrows on the selected row, to hint that < > change the file. */
      if (selected)
         text_at(col_arrow_x, y, "<>", COL_TEXT);
   }

   /* Help lines at the bottom, as many as the width needed. */
   {
      int hy = py + ph - (help_nlines * (Font->Height + 2)) - 2;
      for (int i = 0; i < help_nlines; i++) {
         text_at(px + col_margin, hy + i * (Font->Height + 2),
                 help_lines[i], COL_TEXT_DIM);
      }
   }

   /* The VDMA reads memory directly, not the ARM cache, so everything we wrote
    * must be flushed or the hardware shows stale/garbage pixels for the part
    * that stayed in cache.
    *
    * Flush from the buffer base and cover the full extent we may have touched:
    * the rows start at overlay_y, not at 0. */
   plm_hal_flush_cache((uintptr_t)ovl(),
                       (uint32_t)((int)overlay_y + ph) * ovl_pitch() * 4);
}

/* --- public API -------------------------------------------------------- */

void adf_menu_init(void)
{
   /* Count the ADFs the config actually holds; config.adf[i][0]==0 means empty. */
   adf_count = 0;
   for (int i = 0; i < ADF_MAX; i++) {
      if (config.adf[i][0] != 0)
         adf_count = i + 1;
   }

   /* Initial state: NOTHING mounted and every slot UNCHECKED, as agreed.
    * The preset's adf_num[] only suggests which file each slot would point at;
    * the user is the one who mounts. Slots start pointing at no file at all. */
   for (int i = 0; i < ADF_MENU_SLOTS; i++) {
      slots[i].mounted = 0;
      slots[i].file = FILE_DISABLED;
   }
   cur_slot = 0;
   menu_open = 0;

   printf("[ADF] menu init: %d ADF(s) in config, %d slots, nothing mounted\n",
          adf_count, ADF_MENU_SLOTS);
}

void adf_menu_open(void)
{
   if (menu_open)
      return;
   compute_geometry();
   menu_open = 1;
   adf_menu_paint();
   /* Turn the PIP on. The guest does NOT normally have one open (only the MPEG
    * player does), so the menu has to enable it or its pixels are never shown
    * -- measured: removing this made the menu invisible. compute_geometry()
    * has already decided the rectangle: the guest's if it looked deliberate,
    * otherwise a fresh one centred at half the screen. */
   enable_overlay();
   printf("[ADF] menu open: screen %dx%d | pip rect %dx%d at %d,%d | visible %dx%d | buf pitch %lu | vmode %lux%lu hdiv %lu | font %dx%d\n",
          screen_w, screen_h, pw, ph, px, py,
          ovl_visible_w(), ovl_visible_h(), (unsigned long)ovl_pitch(),
          (unsigned long)vs.vmode_hsize, (unsigned long)vs.vmode_vsize,
          (unsigned long)vs.vmode_hdiv,
          Font->Width, Font->Height);
   printf("[ADF] name column: x=%d, max %d chars; help needs %d chars/line -> %d line(s)\n",
          col_name_x, col_name_max, help_chars_per_line(), help_nlines);
   {
      /* Re-read the globals AFTER enable_overlay(): if the guest (or the
       * register dispatcher) rewrote them, the values here differ from the ones
       * the menu sized itself with -- which is exactly how the menu can end up
       * wider than the window that is really shown. */
      extern int16_t overlay_x, overlay_y, overlay_w, overlay_h;
      printf("[ADF] after enable: overlay x/y/w/h = %d/%d/%d/%d (menu used %d/%d/%d/%d)\n",
             overlay_x, overlay_y, overlay_w, overlay_h, px, py, pw, ph);
   }
   {
      /* Report how the help text ended up wrapped, so a too-narrow mode is
       * visible in the log instead of being discovered on screen. */
      printf("[ADF] help wrapped into %d line(s) of %d chars max (menu %d px wide):\n",
             help_nlines, help_chars_per_line(), (int)overlay_w);
      for (int i = 0; i < help_nlines; i++)
         printf("[ADF]   |%s|\n", help_lines[i]);
   }
   fflush(stdout);
}

void adf_menu_close(void)
{
   if (!menu_open)
      return;

   /* Wipe the rectangle back to the PIP's transparent colour, then turn the
    * overlay off. 0x000000 is what enable_overlay()'s test pattern uses as
    * "transparent". If the guest had its own overlay we still switch it off --
    * the menu took it over when it opened; the MPEG player re-enables it on its
    * next frame (it calls enable_overlay() itself in z3660_mpeg_handler.c). */
   ovl_fill_rect(px, py, pw, ph, 0x00000000u);
   plm_hal_flush_cache((uintptr_t)ovl(), (uint32_t)ph * ovl_pitch() * 4);
   disable_overlay();

   menu_open = 0;
   printf("[ADF] menu closed\n");
}

int adf_menu_is_open(void)
{
   return menu_open;
}

/* Only presses move the UI; releases are ignored. Codes are the ones the Core 0
 * observer decodes. */
#define K_UP     0x4C
#define K_DOWN   0x4D
#define K_LEFT   0x4F
#define K_RIGHT  0x4E
#define K_ESC    0x45
#define K_SPACE  0x40

int adf_menu_key(uint32_t raw, int press)
{
   if (!menu_open)
      return 0;
   if (!press)
      return 1;              /* consume releases while open, but do nothing */

   uint32_t code = (~(raw >> 1)) & 0x7F;

   /* The SAME combination that opened the menu closes it. Checked FIRST, so a
    * key that is both the hotkey and a navigation key would still close. */
   if (hotkey_check && hotkey_check(code)) {
      printf("[ADF] hotkey again -> close\n");
      adf_menu_close();
      return 1;
   }

   switch (code) {
   case K_ESC:
      adf_menu_close();
      return 1;

   case K_UP:
      cur_slot = (cur_slot + ADF_MENU_SLOTS - 1) % ADF_MENU_SLOTS;
      adf_menu_paint();
      return 1;

   case K_DOWN:
      cur_slot = (cur_slot + 1) % ADF_MENU_SLOTS;
      adf_menu_paint();
      return 1;

   case K_LEFT:
      /* Cycle: DISABLED, 0, 1, ..., adf_count-1, then back to DISABLED. So the
       * arrows can empty a slot explicitly (user request). */
      if (adf_count > 0) {
         slots[cur_slot].file--;
         if (slots[cur_slot].file < FILE_DISABLED)
            slots[cur_slot].file = adf_count - 1;
         /* Selecting "disabled" clears the mark: a slot with no ADF cannot be
          * mounted, so the checkbox must not stay on -- and the drive must be
          * emptied, not left holding the previous image. Changing the file of a
          * mounted slot also unmounts: the new one is mounted when the user asks
          * for it, so the drive and the tick never disagree. */
         if (!slot_can_mount(slots[cur_slot].file) || slots[cur_slot].mounted) {
            adf_menu_mount_slot(cur_slot, slots[cur_slot].file, 0);
            slots[cur_slot].mounted = 0;
         }
         adf_menu_paint();
      }
      return 1;

   case K_RIGHT:
      if (adf_count > 0) {
         slots[cur_slot].file++;
         if (slots[cur_slot].file >= adf_count)
            slots[cur_slot].file = FILE_DISABLED;
         /* Same on the other direction. */
         if (!slot_can_mount(slots[cur_slot].file) || slots[cur_slot].mounted) {
            adf_menu_mount_slot(cur_slot, slots[cur_slot].file, 0);
            slots[cur_slot].mounted = 0;
         }
         adf_menu_paint();
      }
      return 1;

   case K_SPACE:
      /* Refuse to mark a "(disabled)" slot; never leave it marked either. */
      if (!slot_can_mount(slots[cur_slot].file)) {
         slots[cur_slot].mounted = 0;
         printf("[ADF] slot %d is (disabled): cannot be marked\n", cur_slot + 1);
      } else {
         int want = !slots[cur_slot].mounted;
         /* The tick follows the ARM's answer, not the keystroke: if the image
          * will not open (missing file, bad path) the slot stays unmarked
          * instead of claiming a disk that is not there. */
         if (adf_menu_mount_slot(cur_slot, slots[cur_slot].file, want))
            slots[cur_slot].mounted = want;
         else
            slots[cur_slot].mounted = 0;
      }
      adf_menu_paint();
      return 1;

   default:
      return 1;              /* swallow everything else while the menu is up */
   }
}
