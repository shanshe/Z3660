/******************************************************************************
 *
 * Copyright (C) 2009 - 2014 Xilinx, Inc.  All rights reserved.
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy
 * of this software and associated documentation files (the "Software"), to deal
 * in the Software without restriction, including without limitation the rights
 * to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 * copies of the Software, and to permit persons to whom the Software is
 * furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * Use of the Software is limited solely to applications:
 * (a) running on a Xilinx device, or
 * (b) that interact with a Xilinx device through a bus or interconnect.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
 * XILINX  BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY,
 * WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF
 * OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
 * SOFTWARE.
 *
 * Except as contained in this notice, the name of the Xilinx shall not be used
 * in advertising or otherwise to promote the sale, use or other dealings in
 * this Software without prior written authorization from Xilinx.
 *
 ******************************************************************************/

#include <stdio.h>
#include <stdarg.h>   /* va_start/va_end for z3660_printf */
#include "main.h"
#include "config_clk.h"
#include "mobotest.h"
#include "xil_misc_psreset_api.h"
#include "config_file.h"
#include "scsi/scsi.h"
#include "floppy/floppy.h"
#include "ltc2990/ltc2990.h"
#include "../../Z3660_emu/src/defines.h"
#include "ARM_ztop/slider.h"
#include "debug_console.h"
#include "adf_menu.h"
#include "memorymap.h"
#include "video.h"
#ifdef CPU_EMULATOR
#include "cpu_emulator.h"
#endif
#include "lwip.h"
#include <stdlib.h>
#include "ps7_init_simple.h"
extern SHARED *shared;
extern DEBUG_CONSOLE debug_console;
extern ENV_FILE_VARS env_file_vars_temp[9]; // really size 8

#include "pt/pt.h"
#include "ethernet.h"
#include <xtime_l.h>

#include "usb_proxy.h"
#include "rtg/rix_selftest.h"
/* The RasterIX backend lives in the portable library, which is built with
 * USERASTERIX; this file is not, so the one entry point used here is declared. */
void rix3d_enable(int on);
void rix3d_condemn(void);

// usb state
// Protocol: 0 = idle/error, 0xFFFF = busy (transfer in progress), other = success (blocks transferred)
#define USB_STATUS_BUSY 0xFFFF
uint16_t usb_status = 0;
uint16_t usb_proxy_status = 0;
uint32_t usb_read_write_num_blocks = 1;
volatile int usb_read_pending = 0;
volatile int usb_write_pending = 0;
volatile int usb_proxy_pending = 0;

/* Configurable base of the RTG space (see memorymap.h). Initialized to RTG_BASE
 * at startup; other projects can relocate it to their own memory. */
uintptr_t rtg_base = RTG_BASE;

extern uint32_t revision_alfa;
int rtg_thread(struct pt *pt);
int ethernet_thread(struct pt *pt);
int usb_thread(struct pt *pt);
int debug_thread(struct pt *pt);
int realcpu_reset_thread(struct pt *pt);
int measures_thread(struct pt *pt);
int emulator_thread(struct pt *pt);
int emulator_reset_thread(struct pt *pt);
int interrupt_thread(struct pt *pt);
extern uint32_t arm_bus_reads;    // mobotest.c: cycles the ARM has bus-mastered
// Core0's Amiga-bus byte accessors live in mobotest.c and take a timeout counter, which they set
// and count down. The core1 emulator has its own two-argument versions in a separate ELF; declaring
// those here made every core0 call pass a garbage pointer as `timeout`.
uint32_t arm_read_amiga_byte(uint32_t address, int *timeout);
void arm_write_amiga_byte(uint32_t address, uint32_t data, int *timeout);
int read_timings(void);

/* ========================================================================
 * ADF disk-change menu: key detector (Core 0)
 * ========================================================================
 * The Core 1 cia_bank publishes the raw CIA-A SDR byte ($BFEC01, the keyboard)
 * in shared->kbd_raw, bumping the MONOTONIC shared->kbd_seq. Core 0 is the only
 * consumer and the only decider, so the detector lives here once and the same
 * code will serve the 060 path (there the raw byte will come from an
 * FPGA-readable register instead of the Core 1 bank).
 *
 * kbd_seq is a counter and not a one-shot flag on purpose: Core 0 can be busy
 * for whole loops (ethernet/usb/reset threads) and skipping polls must not
 * lose a key. "seq != last_seen" survives that; a flag read-clear race does
 * not.
 *
 * ------------------------------------------------------------------------
 * Amiga keyboard protocol (measured on real hardware, not from the NDK)
 * ------------------------------------------------------------------------
 * Each key event is ONE raw byte on $BFEC01:
 *     bit0 = 0 -> key pressed, bit0 = 1 -> key released
 *     keycode = (~(raw >> 1)) & 0x7F     (RAWKEY, the AmigaOS key code)
 *
 * The RAWKEY codes below were VERIFIED by measuring every key of a real
 * keyboard and decoding the bytes the card returned:
 *     a..z      -> 0x20..0x28, 0x31..0x37   (F1..F10 -> 0x50..0x59)
 *     LALT      -> 0x64      RALT  -> 0x65
 *     LAMIGA    -> 0x66      RAMIGA-> 0x67
 *     CTRL (left, the only CTRL key) -> 0x63
 * IMPORTANT: the NDK labels 0x63 as RCTRL, but a keyboard with a single
 * left-hand CTRL reports 0x63. Nobody in this project had ever measured the
 * CTRL codes, so we go with the measurement and do NOT expose L/R variants
 * for CTRL: they are not distinguishable on the reported hardware. */

/* RAWKEY modifiers. CTRL accepts both 0x62/0x63 (see note above). */
#define RAWKEY_LSHIFT   0x60
#define RAWKEY_RSHIFT   0x61
#define RAWKEY_LCTRL    0x62
#define RAWKEY_RCTRL    0x63
#define RAWKEY_LALT     0x64
#define RAWKEY_RALT     0x65
#define RAWKEY_LAMIGA   0x66
#define RAWKEY_RAMIGA   0x67

/* Bit set in kbd_mods when the modifier is currently held down. */
#define MOD_AMIGA_ANY   (1u << 0)
#define MOD_AMIGA_L     (1u << 1)
#define MOD_AMIGA_R     (1u << 2)
#define MOD_CTRL_ANY    (1u << 3)
#define MOD_ALT_ANY     (1u << 4)
#define MOD_ALT_L       (1u << 5)
#define MOD_ALT_R       (1u << 6)

static uint32_t kbd_last_seq = 0;
static uint32_t kbd_mods = 0;      /* currently held modifiers */
static uint32_t kbd_last_key = 0;  /* last keycode seen PRESSED (for edge detect) */

/* Is the raw byte a press (vs a release)?
 *
 * MEASURED, not assumed: bit0 == 1 is a PRESS and bit0 == 0 is a RELEASE.
 * With the Amiga held down and released the card sent 0x33 then 0x32, and
 * pressing/releasing 'a' sent 0xBF then 0xBE (the user reported the physical
 * action alongside each line). The first version had this inverted because it
 * copied the polarity from mobotest.c:1052 (down = kb_data & 0x01) without
 * checking that its kb_data is the same byte this detector sees -- it is not.
 * Net effect of the bug: the modifier state was updated on the WRONG edge, so
 * "Amiga" was registered as held exactly while it was NOT, and the hotkey
 * could never match. */
#define KBD_IS_PRESS(raw) (((raw) & 0x01) != 0)
/* The RAWKEY code carried by the byte. */
#define KBD_KEYCODE(raw)  ((~(raw) >> 1) & 0x7F)

/* Feed one byte to the modifier state. Called for EVERY byte (press and
 * release) because a modifier is a level, not an event: we need to know it is
 * held while the key is pressed, and see it go when released. Returns 1 if the
 * byte WAS a modifier (so it must not be treated as a menu key). */
static int kbd_update_mods(uint32_t raw)
{
   uint32_t code = KBD_KEYCODE(raw);
   int press = KBD_IS_PRESS(raw);
   uint32_t bit = 0;

   switch (code) {
      case RAWKEY_LAMIGA: bit = MOD_AMIGA_ANY | MOD_AMIGA_L; break;
      case RAWKEY_RAMIGA: bit = MOD_AMIGA_ANY | MOD_AMIGA_R; break;
      case RAWKEY_LCTRL:
      case RAWKEY_RCTRL:  bit = MOD_CTRL_ANY; break;
      case RAWKEY_LALT:   bit = MOD_ALT_ANY | MOD_ALT_L; break;
      case RAWKEY_RALT:   bit = MOD_ALT_ANY | MOD_ALT_R; break;
      default: return 0;
   }
   if (press)
      kbd_mods |= bit;
   else
      kbd_mods &= ~bit;
   return 1;
}

/* --- Hotkey parser -------------------------------------------------------
 * Parses config.adf_menu_key ("AMIGA+F10", "CTRL+LAMIGA+F10", "NONE", ...) into
 * a modifier mask plus a single keycode. Grammar, chosen to be unambiguous:
 *   - tokens are separated by '+' and mean AND (all modifiers must be held)
 *   - the LAST token is the key; every token before it is a modifier
 *   - AMIGA/CTRL/ALT accept either side; LAMIGA/RAMIGA/LALT/RALT pin one side
 *   - keys: F1..F10, ESC, HELP, A..Z, 0..9
 * SHIFT is deliberately NOT in the vocabulary: read_keyboard() folds
 * shift/caps into one flag (mobotest.c:1053) and shift is heavily used by
 * games, so it would add ambiguity for no gain. An unknown token (SHIFT
 * included) is REJECTED with a console message naming it, instead of being
 * silently ignored -- a typo must not leave the menu dead with no clue.
 *
 * Parse is done ONCE (lazily, on first use) and cached, because it is called
 * from the per-key hot path. */
static uint32_t hk_mask = 0;    /* required modifiers held down */
static uint32_t hk_key = 0;     /* required keycode (0 = none / disabled) */
static int hk_parsed = 0;

/* Map a key token ("F10", "ESC", "A", ...) to a RAWKEY code. 0 = unknown.
 *
 * The letter codes are a LOOKUP TABLE because they follow no arithmetic
 * pattern: they are physical positions in the Amiga's QWERTY matrix (b=0x35,
 * c=0x33, e=0x12...), and a formula derived from the alphabet order is simply
 * WRONG. This table is the user's measurement of every key on a real keyboard,
 * decoded from the raw bytes the card returned (a..z in order):
 *   0x20 0x35 0x33 0x22 0x12 0x23 0x24 0x25 0x17 0x26 0x27 0x28 0x37
 *   0x36 0x18 0x19 0x10 0x13 0x21 0x14 0x16 0x34 0x11 0x32 0x15 0x31
 * If a letter is ever re-measured and differs, fix it HERE, not with a formula. */
static const uint32_t hk_letter_rawkey[26] = {
   0x20, 0x35, 0x33, 0x22, 0x12, 0x23, 0x24, 0x25, 0x17, 0x26, 0x27, 0x28, 0x37,
   0x36, 0x18, 0x19, 0x10, 0x13, 0x21, 0x14, 0x16, 0x34, 0x11, 0x32, 0x15, 0x31,
};

static uint32_t hk_key_token(const char *s)
{
   /* F1..F10 first, but ONLY when a digit follows: a bare "f"/"F" is the
    * letter f, not an F-key. Getting this wrong made "AMIGA+f" configurable
    * and silently rejected at the same time (the token fell into the F-key
    * branch, found no digit and returned 0). */
   if ((s[0] == 'F' || s[0] == 'f') && s[1] >= '0' && s[1] <= '9') {
      if (s[1] >= '1' && s[1] <= '9' && s[2] == 0)
         return 0x4F + (uint32_t)(s[1] - '0');      /* F1..F9  -> 0x50..0x58 */
      if ((s[1] == '1') && (s[2] == '0') && s[3] == 0)
         return 0x59;                              /* F10 -> 0x59 */
      return 0;                                     /* F0, F11.. = unknown */
   }
   if (s[1] == 0) {
      char c = s[0];
      if (c >= 'a' && c <= 'z') return hk_letter_rawkey[c - 'a'];
      if (c >= 'A' && c <= 'Z') return hk_letter_rawkey[c - 'A'];
      /* Digits: RAWKEY 1..9 = 0x01..0x09, 0 = 0x0A. */
      if (c >= '1' && c <= '9') return (uint32_t)(c - '0');
      if (c == '0') return 0x0A;
   }
   if (s[0]=='E'||s[0]=='e') { if ((s[1]=='S'||s[1]=='s') && (s[2]=='C'||s[2]=='c') && s[3]==0) return 0x45; }
   if (s[0]=='H'||s[0]=='h') { if ((s[1]=='E'||s[1]=='e') && (s[2]=='L'||s[2]=='l') && (s[3]=='P'||s[3]=='p') && s[4]==0) return 0x5F; }
   return 0;
}

/* Case-insensitive compare of a token (already bounded) against a literal. */
static int hk_is(const char *tok, const char *lit)
{
   while (*tok && *lit) {
      char a = *tok, b = *lit;
      if (a >= 'a' && a <= 'z') a -= 32;
      if (b >= 'a' && b <= 'z') b -= 32;
      if (a != b) return 0;
      tok++; lit++;
   }
   return (*tok == 0 && *lit == 0);
}

/* Parse the config string into hk_mask/hk_key. Returns 1 if a valid hotkey is
 * configured (including "NONE" = valid but disabled), 0 on a parse error. */
static int hk_parse(void)
{
   const char *s = config.adf_menu_key;
   char tok[24];
   int ntok = 0;
   uint32_t mask = 0, key = 0;

   hk_mask = 0; hk_key = 0; hk_parsed = 1;

   /* empty or NONE -> menu disabled (valid, not an error) */
   if (s[0] == 0 || hk_is(s, "NONE"))
      return 1;

   while (*s) {
      int n = 0;
      uint32_t bit = 0;
      while (*s && *s != '+' && n < (int)sizeof(tok) - 1)
         tok[n++] = *s++;
      tok[n] = 0;
      if (*s == '+') s++;
      if (n == 0) break;               /* "A++B" or trailing '+' */
      ntok++;

      /* modifiers */
      if      (hk_is(tok, "AMIGA"))  bit = MOD_AMIGA_ANY;
      else if (hk_is(tok, "LAMIGA")) bit = MOD_AMIGA_L;
      else if (hk_is(tok, "RAMIGA")) bit = MOD_AMIGA_R;
      else if (hk_is(tok, "CTRL"))   bit = MOD_CTRL_ANY;
      else if (hk_is(tok, "ALT"))    bit = MOD_ALT_ANY;
      else if (hk_is(tok, "LALT"))   bit = MOD_ALT_L;
      else if (hk_is(tok, "RALT"))   bit = MOD_ALT_R;
      /* LCTRL/RCTRL deliberately absent: a single left CTRL reports 0x63, so
       * the two sides are not distinguishable (see the measured table). */
      if (bit) {
         /* A modifier written after the key is a mistake ("F10+CTRL"): the
          * grammar is modifiers first, then the key. Reject it instead of
          * quietly accepting a hotkey the user did not mean. */
         if (key) {
            printf("[MENU] adf_menu_key: \"%s\" is a modifier after the key (\"%s\")\n",
                   tok, config.adf_menu_key);
            return 0;
         }
         mask |= bit;
         continue;
      }

      /* not a modifier -> must be the key, and there must be no other one */
      if (key) {
         printf("[MENU] adf_menu_key: \"%s\" is a second key (\"%s\")\n",
                tok, config.adf_menu_key);
         return 0;
      }
      key = hk_key_token(tok);
      if (key == 0) {
         printf("[MENU] adf_menu_key: unknown token \"%s\" (key \"%s\" ignored)\n",
                tok, config.adf_menu_key);
         return 0;
      }
   }

   if (key == 0) {
      printf("[MENU] adf_menu_key: no key in \"%s\" (need e.g. AMIGA+F10)\n",
             config.adf_menu_key);
      return 0;
   }

   hk_mask = mask;
   hk_key = key;
   printf("[MENU] hotkey = \"%s\" (mods=0x%02lX key=0x%02lX)\n",
          config.adf_menu_key, (unsigned long)hk_mask, (unsigned long)hk_key);
   (void)ntok;
   return 1;
}

/* Does the currently held state match the configured hotkey? */
static int hk_match(void)
{
   if (!hk_parsed)
      hk_parse();
   if (hk_key == 0)
      return 0;
   return ((kbd_mods & hk_mask) == hk_mask);
}

/* Same question asked by the menu (which holds no hotkey state of its own):
 * "is this keycode, with the modifiers currently held, the hotkey?".
 * Exposed through adf_menu_set_hotkey_check() so the open/close combination is
 * defined in exactly one place. */
static int hk_key_is(uint32_t keycode)
{
   if (!hk_parsed)
      hk_parse();
   if (hk_key == 0 || keycode != hk_key)
      return 0;
   return ((kbd_mods & hk_mask) == hk_mask);
}

/* Process ONE raw byte: update the modifier level state, and if it is a press
 * of the configured key with the required modifiers held, fire the hotkey. */
static void kbd_handle_byte(uint32_t raw)
{
   /* Modifiers MUST keep updating even while the menu is open. The menu closes
    * with the same combination that opened it (AMIGA+F10), so "Amiga" has to be
    * tracked while the menu is up -- if we swallowed modifier events here, the
    * hotkey check inside the menu could never see Amiga held. */
   int was_modifier = kbd_update_mods(raw);

   /* If the menu is up it takes every non-modifier key, so the arrows navigate
    * it instead of being interpreted as a hotkey or forwarded to the guest. */
   if (adf_menu_is_open()) {
      if (!was_modifier)
         adf_menu_key(raw, KBD_IS_PRESS(raw));
      return;
   }

   if (was_modifier)
      return;

   /* Only presses can trigger the menu. */
   if (KBD_IS_PRESS(raw)) {
      uint32_t code = KBD_KEYCODE(raw);
      kbd_last_key = code;
#ifdef MENU_HOTKEY_DEBUG
      if (code == hk_key) {
         printf("[MENU-DBG] key match: code=0x%02lX mods=0x%02lX mask=0x%02lX -> %s\n",
                (unsigned long)code, (unsigned long)kbd_mods,
                (unsigned long)hk_mask,
                hk_match() ? "OPEN" : "no (mods don't cover mask)");
      }
#endif
      if (code == hk_key && hk_match()) {
         printf("[MENU] hotkey! (%s)\n", config.adf_menu_key);
         adf_menu_open();       /* STEP 3a: paint on the PIP and show it */
      }
   }
}

void key_trace_poll(void)
{
   uint32_t rd, wr;

   /* *** TRAZA DE PRUEBA (quitar al cerrar el diagnostico) ***
    *
    * Muestra la tecla que ve el snoop del RTL (z3660.v, s00[0x24]/s00[0x28]).
    *
    * Va AQUI, y no mas abajo, porque el resto de la funcion sale antes de tiempo
    * si la FIFO esta vacia -- y con el 060 real esa FIFO esta vacia a proposito:
    * quien la llenaba era el emulador (Core 1, cia_obs_byte), y con el 060 no corre.
    *
    * Es el paso 2 del orden que manda el skill: confirmar que el registro SE MUEVE
    * antes de cablear nada. Cuando se confirme, el siguiente paso es que el Core 0
    * llene ESA MISMA FIFO desde el registro (solo en modo 060, para no pisarse con el
    * emulador), y entonces TODO lo de arriba -- esta traza, el hotkey, el menu --
    * funciona igual en los dos caminos sin tocar una linea.
    *
    * OJO: en el EMU esto no se movera nunca, y no es un fallo. Las lecturas del CIA
    * alli las sirve el emulador por su propio banco, no pasan por el bus del Amiga.
    * Las dos mitades se prueban por separado.
    *
    * bit0 de sdr = 1 pulsacion, 0 suelta (KBD_IS_PRESS); el keycode sale de ~(sdr>>1).
    */
   /* --- Real 68060: the keyboard snoop is OFF ------------------------------
    *
    * It was supposed to be the 060's source of key bytes: under EMU, Core 1's
    * cia_bank publishes every CIA-A access into the shared FIFO, but on a real
    * 060 nothing emulates the CPU, so that FIFO stays empty and the hotkey
    * could never fire.
    *
    * Measured in use: it never produced a real keypress on the 060, and it did
    * produce false ones -- the snoop register carries bus traffic that is not
    * the keyboard, every change was fed to the modifier tracker, and sooner or
    * later the ADF menu opened by itself on the PIP. A feature that does not
    * work and opens windows on its own is worse than no feature.
    *
    * So it is disabled, deliberately and visibly, rather than deleted: the
    * design is sound (see [RTLICR] and the note in key_trace_poll), what is
    * missing is a snoop that only latches real $BFEC01 keyboard reads. Until
    * the RTL can tell them apart, the ADF menu is reachable only from the EMU
    * path; set this to 1 to bring the wiring back for experiments.
    */
#ifndef RIX_KEY_SNOOP_060
#define RIX_KEY_SNOOP_060 0
#endif

#if RIX_KEY_SNOOP_060
   if (!bootmode_is_emulator(config.boot_mode))
   {
      static uint32_t last_kbd_sdr = 0xFFFFFFFFu;
      uint32_t rtl_sdr = CIA_BYTE_FROM_WORD(read_reg_s00(SAXI_CIA_SDR), CIA_A_SDR_ADDR);

      if (rtl_sdr != last_kbd_sdr)
      {
         last_kbd_sdr = rtl_sdr;
         if (rtl_sdr != 0xFFu && KBD_KEYCODE(rtl_sdr) <= 0x67u)
            kbd_handle_byte(rtl_sdr);
      }
   }
#endif

   if (debug_console.debug_key)
   {
      static uint32_t last_rtl_sdr = 0xFFFFFFFFu, last_rtl_icr = 0xFFFFFFFFu;
      uint32_t rtl_sdr_w = read_reg_s00(SAXI_CIA_SDR);
      uint32_t rtl_icr_w = read_reg_s00(SAXI_CIA_ICR);
      uint32_t rtl_sdr = CIA_BYTE_FROM_WORD(rtl_sdr_w, CIA_A_SDR_ADDR);
      uint32_t rtl_icr = CIA_BYTE_FROM_WORD(rtl_icr_w, CIA_A_ICR_ADDR);

      if (rtl_sdr != last_rtl_sdr || rtl_icr != last_rtl_icr)
      {
         last_rtl_sdr = rtl_sdr;
         last_rtl_icr = rtl_icr;
         printf("[RTLKEY] sdr=0x%02lX code=0x%02lX %s icr=0x%02lX\n",
                (unsigned long)rtl_sdr, (unsigned long)KBD_KEYCODE(rtl_sdr),
                KBD_IS_PRESS(rtl_sdr) ? "PRESS" : "release",
                (unsigned long)rtl_icr);
         if (rtl_icr != 0x00u)
            printf("[RTLICR] non-zero CIA-A ICR read by the guest: 0x%02lX\n",
                   (unsigned long)rtl_icr);
      }

      /* Diagnostic heartbeat, bounded so it cannot flood: the LAST armed CIA access.
       *   wait_clocks  0..2  -> the "end of cycle" fired immediately: the snoop is not
       *                         waiting for a real cycle, and what it latched is whatever
       *                         was on the bus. This is the shape of the first version.
       *   wait_clocks  large -> it waited, and the latched byte is the real one.
       *   last_addr          -> what the address comparison is actually matching. If it
       *                         is not 0x00BFEC01/0x00BFED01, the decode is wrong.
       *   arms               -> how often it fires at all. */
      {
         static uint32_t rtl_dbg_tick = 0;
         if (++rtl_dbg_tick >= 100000u)
         {
            rtl_dbg_tick = 0;
            printf("[RTLDBG] arms=%lu arm_master_reads=%lu wait_clocks=%lu last_addr=0x%08lX sdrw=0x%08lX icrw=0x%08lX\n",
                   (unsigned long)read_reg_s00(SAXI_CIA_ARMS),
                   (unsigned long)arm_bus_reads,
                   (unsigned long)read_reg_s00(SAXI_CIA_WAIT),
                   (unsigned long)read_reg_s00(SAXI_CIA_ADDR),
                   (unsigned long)read_reg_s00(SAXI_CIA_SDR),
                   (unsigned long)read_reg_s00(SAXI_CIA_ICR));
         }
      }
   }

   /* Parse the hotkey ONCE, before anything compares against hk_key. This used
    * to be lazy inside hk_match(), called as `code == hk_key && hk_match()`: a
    * catch-22, because hk_key stays 0 until hk_parse() runs and hk_parse() only
    * ran from hk_match(), which was only reached when code == hk_key. The parser
    * NEVER ran, so the hotkey could never match. The unit tests passed because
    * they called hk_parse() directly. */
   if (!hk_parsed)
      hk_parse();

   /* Drain EVERY event Core 1 queued, in order.
    *
    * Reading a single shared->kbd_raw per poll LOST events: Core 0 polls once
    * per main-loop turn, and two bytes (e.g. the modifier press plus the key
    * press) can land in the same window. With one value the first was
    * overwritten by the second, which is why the trace showed a hotkey firing
    * on the Amiga key alone and the sequence coming out of order (measured).
    * The FIFO (see main.h) preserves order; we consume up to the producer's
    * index, and if many events piled up we accept the gap and keep the newest
    * ones (kbd_rd jumps forward) instead of replaying stale keys. */
   wr = shared->kbd_wr;
   rd = shared->kbd_rd;
   if (rd == wr)
      return;
   if ((uint32_t)(wr - rd) > 16u)      /* producer overtook the ring: resync */
      rd = wr - 16u;

   while (rd != wr) {
      uint32_t raw = shared->kbd_fifo[rd & 15u] & 0xFF;
      rd++;

      /* Trace BEFORE handling, so each line appears ABOVE any [MENU] line the
       * byte produces. Printing after handling made the hotkey look like it
       * fired on the PREVIOUS event (it always seemed to fire on a release),
       * which cost a whole round of debugging. */
      if (debug_console.debug_key)
         printf("[KEY] seq=%lu mods=0x%02lX raw=0x%02lX code=0x%02lX %s\n",
                (unsigned long)(kbd_last_seq + 1), (unsigned long)kbd_mods,
                (unsigned long)raw, (unsigned long)KBD_KEYCODE(raw),
                KBD_IS_PRESS(raw) ? "PRESS" : "release");
      kbd_last_seq++;

      kbd_handle_byte(raw);
   }
   shared->kbd_rd = rd;
}

static struct pt pt_rtg;
static struct pt pt_ethernet;
static struct pt pt_usb;
static struct pt pt_debug;
static struct pt pt_reset;
struct pt pt_measures;
static struct pt pt_emulator;
static struct pt pt_emulator_reset;
static struct pt pt_interrupt;
extern int eth_backlog_nag_counter_max;

void hard_reboot(void);
void z3660_printf(const char *format, ...)
{
   /* One format-and-emit call. outbyte() takes the console lock for the whole line now, so this
      only has to hand the whole line to vprintf - taking the semaphore here as well would nest it
      and leave Core 1 waiting a full guard timeout per byte. */
   va_list args;
   va_start(args, format);
   vprintf(format, args);
   va_end(args);
}
void init_shared(void);
#define DEBUG(...)
//#define DEBUG printf

//#define LED_HDD

XGpioPs GpioPs;
XGpioPs_Config *GpioPsConfigPtr;
//XGpio Gpio;
//XGpio_Config *GpioConfigPtr;

extern uint32_t clken;
#define ENABLE_TSCONDITION(A) do{   DiscreteSet(REG0, A);\
      }while(0)

#define ENABLE_ENCONDITION_PCLK0_CLKEN0 do{   DiscreteSet(REG0, FPGA_ENCONDITION_PCLK0_CLKEN0);\
      }while(0)
#define ENABLE_ENCONDITION_PCLK1_CLKEN0 do{   DiscreteSet(REG0, FPGA_ENCONDITION_PCLK1_CLKEN0);\
      }while(0)
#define ENABLE_ENCONDITION_PCLK0 do{   clken=0;DiscreteSet(REG0, FPGA_ENCONDITION_PCLK0);\
      }while(0)
#define ENABLE_ENCONDITION_PCLK1 do{   clken=0;DiscreteSet(REG0, FPGA_ENCONDITION_PCLK1);\
      }while(0)

#define ENABLE_FPGA_ADVANCED_BURST do{   DiscreteSet(REG0, FPGA_ADVANCED_BURST);\
      }while(0)
#define DISABLE_FPGA_ADVANCED_BURST do{   DiscreteClear(REG0, FPGA_ADVANCED_BURST);\
      }while(0)

#define ENABLE_FPGA_PREFETCH_ENABLE do{   DiscreteSet(REG0, FPGA_PREFETCH_ENABLE);\
      }while(0)
#define DISABLE_FPGA_PREFETCH_ENABLE do{   DiscreteClear(REG0, FPGA_PREFETCH_ENABLE);\
      }while(0)

#define ENABLE_CPUCLK_OUPUT_FPGA do{   DiscreteSet(REG0, FPGA_ENABLE_CPUCLK_OUTPUT);\
      }while(0)
#define DISABLE_CPUCLK_OUTPUT_FPGA do{ DiscreteClear(REG0, FPGA_ENABLE_CPUCLK_OUTPUT);\
      }while(0)

#define ENABLE_CPU_RAM_FPGA do{   DiscreteSet(REG0, FPGA_RAM_EN);\
      }while(0)
#define DISABLE_CPU_RAM_FPGA do{ DiscreteClear(REG0, FPGA_RAM_EN);\
      }while(0)
#define ENABLE_MAPROM_FPGA do{   DiscreteSet(REG0, FPGA_MAPROM_EN);\
      }while(0)
#define DISABLE_MAPROM_FPGA do{ DiscreteClear(REG0, FPGA_MAPROM_EN);\
      }while(0)
#define ENABLE_MAPROMEXT_FPGA do{   DiscreteSet(REG0, FPGA_MAPROMEXT_EN);\
      }while(0)
#define DISABLE_MAPROMEXT_FPGA do{ DiscreteClear(REG0, FPGA_MAPROMEXT_EN);\
      }while(0)

#define ENABLE_256MB_AUTOCONFIG do{DiscreteSet(REG0, FPGA_256MB_AUTOCONFIG_EN);\
      }while(0)
#define DISABLE_256MB_AUTOCONFIG do{DiscreteClear(REG0, FPGA_256MB_AUTOCONFIG_EN);\
      }while(0)

#define ENABLE_RTG_AUTOCONFIG do{DiscreteSet(REG0, FPGA_RTG_AUTOCONFIG_EN);\
      }while(0)
#define DISABLE_RTG_AUTOCONFIG do{DiscreteClear(REG0, FPGA_RTG_AUTOCONFIG_EN);\
      }while(0)

#define ENABLE_SCSI_AUTOCONFIG do{DiscreteSet(REG0, FPGA_SCSI_AUTOCONFIG_EN);\
      }while(0)
#define DISABLE_SCSI_AUTOCONFIG do{DiscreteClear(REG0, FPGA_SCSI_AUTOCONFIG_EN);\
      }while(0)

//uint8_t DestinationAddress[10*1024*1024] __attribute__ ((aligned(32)));
//uint8_t SourceAddress[10*1024*1024] __attribute__ ((aligned(32)));

/*
//
// To test logical drive 0, FileName should be "0:/<File name>" or
// "<file_name>". For logical drive 1, FileName should be "1:/<file_name>"
//
static char FileName[32] = DEFAULT_ROOT "Test.bin";
static char *SD_File;
int FfsSdPolledExample(void)
{
   FRESULT Res;
   UINT NumBytesRead;
   UINT NumBytesWritten;
   uint32_t BuffCnt;
//   BYTE work[FF_MAX_SS];
   uint32_t FileSize = (8*1024*1024);


   // To test logical drive 0, Path should be "0:/"
   // For logical drive 1, Path should be "1:/"
   //
   TCHAR *Path = DEFAULT_ROOT;

   for(BuffCnt = 0; BuffCnt < FileSize; BuffCnt++){
      SourceAddress[BuffCnt] = TEST + BuffCnt;
   }

   //
   // Register volume work area, initialize device
   //
   Res = f_clk_mount(&fatfs, Path, 0);

   if (Res != FR_OK) {
      return XST_FAILURE;
   }

   //
   //  Path - Path to logical driver, 0 - FDISK format.
   //  0 - Cluster size is automatically determined based on Vol size.
   //

//   Res = f_mkfs(Path, FM_FAT32, 0, work, sizeof work);
//   if (Res != FR_OK) {
//      return XST_FAILURE;
//   }

   //
   // Open file with required permissions.
   // Here - Creating new file with read/write permissions. .
   // To open file with write permissions, file system should not
   // be in Read Only mode.
   //
   SD_File = (char *)FileName;

   Res = f_open(&fil, SD_File, FA_CREATE_ALWAYS | FA_WRITE | FA_READ);
   if (Res) {
      return XST_FAILURE;
   }

   //
   // Pointer to beginning of file .
   //
   Res = f_lseek(&fil, 0);
   if (Res) {
      return XST_FAILURE;
   }

   //
   // Write data to file.
   //
   Res = f_write(&fil, (const void*)SourceAddress, FileSize,
         &NumBytesWritten);
   if (Res) {
      return XST_FAILURE;
   }

   //
   // Pointer to beginning of file .
   //
   Res = f_lseek(&fil, 0);
   if (Res) {
      return XST_FAILURE;
   }

   //
   // Read data from file.
   //
   Res = f_read(&fil, (void*)DestinationAddress, FileSize,
         &NumBytesRead);
   if (Res) {
      return XST_FAILURE;
   }

   //
   // Data verification
   //
   for(BuffCnt = 0; BuffCnt < FileSize; BuffCnt++){
      if(SourceAddress[BuffCnt] != DestinationAddress[BuffCnt]){
         return XST_FAILURE;
      }
   }

   //
   // Close file.
   //
   Res = f_close(&fil);
   if (Res) {
      return XST_FAILURE;
   }

   return XST_SUCCESS;
}
 */
/*
//char Filename[]=DEFAULT_ROOT "Test.hdf";
//char Filename[]=DEFAULT_ROOT "hd0.img";
char Filename[]=DEFAULT_ROOT "hd0.hdf";
void CreateHdf(void)
{
   TCHAR *Path = DEFAULT_ROOT;
   uint32_t BufferSize = (10*1024*1024);

   //
   // Register volume work area, initialize device
   //
   for(int32_t BuffCnt = 0; BuffCnt < BufferSize; BuffCnt++){
      SourceAddress[BuffCnt] = 0;
   }
   f_clk_mount(&fatfs, Path, 0);
   f_open(&fil, Filename, FA_CREATE_ALWAYS | FA_WRITE | FA_READ);
   UINT len;
   for(int i=0;i<10;i++)
      f_write(&fil, (const void*)SourceAddress, BufferSize, &len);
   f_close(&fil);
}

//static FIL fil;      // File object
//static FATFS fatfs;
void PrepareHdf(void)
{
   TCHAR *Path = DEFAULT_PATH;

   f_clk_mount(&fatfs, Path, 0);
   set_hard_drive_image_file_amiga(0,Filename);
}
 */
ZZ_VIDEO_STATE vs;
XClk_Wiz clkwiz;

void configure_gpio(void)
{
   GpioPsConfigPtr = XGpioPs_LookupConfig(XPAR_XGPIOPS_0_DEVICE_ID);
   XGpioPs_CfgInitialize(&GpioPs, GpioPsConfigPtr, GpioPsConfigPtr->BaseAddr);

   XGpioPs_SetDirectionPin(&GpioPs, n040RSTI, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, n040RSTI, 0);

   XGpioPs_SetDirectionPin(&GpioPs, JP2_PIN, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, JP2_PIN, 0);
   XGpioPs_SetDirectionPin(&GpioPs, JP1_PIN, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, JP1_PIN, 1);
   XGpioPs_WritePin(&GpioPs, JP1_PIN, 0);

   XGpioPs_SetDirectionPin(&GpioPs, USER_SW1, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, USER_SW1, 0);

   XGpioPs_SetDirectionPin(&GpioPs, LED1, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, LED1, 1);
   ACTIVITY_LED_OFF; // OFF

   XGpioPs_WritePin(&GpioPs, PS_MIO_13, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_13, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_13, 1);

   XGpioPs_WritePin(&GpioPs, PS_MIO_8, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_8, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_8, 1);

   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_0, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_0, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_9, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_9, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_12, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_12, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_15, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_15, 0);

   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO51_501, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO51_501, 1);
   XGpioPs_WritePin(&GpioPs, PS_MIO51_501, 0);
   xc3_usleep(10000);
   XGpioPs_WritePin(&GpioPs, PS_MIO51_501, 1);

   //   GpioConfigPtr = XGpio_LookupConfig(XPAR_AXI_GPIO_0_DEVICE_ID);
   //   XGpio_CfgInitialize(&Gpio, GpioConfigPtr, GpioConfigPtr->BaseAddress);

/*
   DiscreteClear(REG0, FPGA_RAM_EN);
   DiscreteClear(REG0, FPGA_MAPROM_EN);
   DiscreteClear(REG0, FPGA_MAPROMEXT_EN);
   DiscreteClear(REG0, FPGA_RAM_BURST_READ_EN);
   DiscreteClear(REG0, FPGA_RAM_BURST_WRITE_EN);
   DiscreteSet(REG0, FPGA_RESET);
   xc3_usleep(500);
   DiscreteClear(REG0, FPGA_RESET);
*/
   printf("[Core0] Configured GPIO...\n");
}
void fpga_feature_enable(int en_ram,int en_rtg,int en_z3ram,int en_maprom, int en_mapromext)
{
   if(en_ram)
   {
      ENABLE_CPU_RAM_FPGA;
      ENABLE_BURST_READ_FPGA;
      ENABLE_BURST_WRITE_FPGA;
      printf("FPGA CPU RAM ENABLED\n");
   }
   else
   {
      DISABLE_CPU_RAM_FPGA;
      DISABLE_BURST_READ_FPGA;
      DISABLE_BURST_WRITE_FPGA;
      printf("FPGA CPU RAM DISABLED\n");
   }
   if(en_rtg)
   {
      ENABLE_RTG_AUTOCONFIG;
      printf("FPGA RTG AUTOCONFIG ENABLED\n");
   }
   else
   {
      DISABLE_RTG_AUTOCONFIG;
      printf("FPGA RTG AUTOCONFIG DISABLED\n");
   }
   if(en_z3ram)
   {
      ENABLE_256MB_AUTOCONFIG;
      printf("FPGA Z3 RAM AUTOCONFIG ENABLED\n");
   }
   else
   {
      DISABLE_256MB_AUTOCONFIG;
      printf("FPGA Z3 RAM AUTOCONFIG DISABLED\n");
   }
   if(en_maprom)
   {
      ENABLE_MAPROM_FPGA;
      printf("FPGA MAPROM ENABLED\n");
   }
   else
   {
      DISABLE_MAPROM_FPGA;
      printf("FPGA MAPROM DISABLED\n");
   }
   if(en_mapromext)
   {
      ENABLE_MAPROMEXT_FPGA;
      printf("FPGA MAPROMEXT ENABLED\n");
   }
   else
   {
      DISABLE_MAPROMEXT_FPGA;
      printf("FPGA MAPROMEXT DISABLED\n");
   }
}
char Filename[]=DEFAULT_ROOT "Z3660.bin";
//extern uint32_t *frameBuf;
extern ZZ_VIDEO_STATE* video_state;
int state68k=M68K_RUNNING;
#define ARM_NO_BUS_MASTER 0
#define ARM_REQUEST_BUS_MASTER 1
#define ARM_BUS_MASTER 2
#define ARM_RELINQUISH_BUS_MASTER 3
int stateARM=ARM_NO_BUS_MASTER;
int arm_command=0;
int arm_request_bus_master=0;
#include "xil_mmu.h"
void reset_run(int cpu_boot_mode,int counter, int counter_max,int long_reset);
void reset_init(void);
int load_rom(void);
int load_romext(void);

#define AMR1_STARTADDR 0xFFFFFFF0

/* Where the Emu68 image (ARMv7/BE8 68k JIT) lives: the FSBL loads it at 0x31000000 from its own
   BOOT.BIN partition ([load=0x31000000]Emu68.img). Core 0 does NOT start it there - the hardware
   only ever accepted the 0x30000000 entry, tested on the real board - so Core 1 always starts
   Z3660_emu, which hands the core over when the boot mode is EMU68 (emu68_handoff() in
   Z3660_emu/src/main.cpp). Emu68's JIT pool sits further up, at 0x32000000. */
#define ARM1_BASEADDR    0x30000000
/* The FSBL parks the Emu68 image here. It is storage, not where it runs: the boot path only
   accepts 0x30000000 as a core 1 entry, so core 0 copies it into place before releasing core 1.
   The size must match Emu68-A964/build-z3660/Emu68.img, which is what the .bif loads. */
#define EMU68_STORED_AT  0x31000000
/* How much of it to copy is not maintained here: emu68_size.h is generated from the image itself by
   the top-level Makefile (see the comment there), so the copy length cannot drift from the file the
   .bif packs. */
#include "emu68_size.h"
#define EMU68_IMAGE_SIZE EMU68_IMAGE_BYTES
#define NOP __asm(" nop")

int enables=0;
uint32_t data=0;
void arm_write_amiga(uint32_t address, uint32_t data, uint32_t size)
{
   uint32_t bank=(address>>24)&0xFF;
   write_reg_s00(0x18,bank);
   NOP;
   if(size==LONG_)
      write_mem32(address,data);
   else if(size==WORD_)
      write_mem16(address,data);
   else
      write_mem8(address,data);
   NOP;
   while(read_reg_s00(0x14)==0) // read ack
   {}
   ////   write_reg_s00(0x08,address);         // address
   ////   write_reg_s00(0x0C,data);    // data
   //   write_reg64_s00(0x08,(((uint64_t)data)<<32)|address);    // data
   //   write_reg_s00(0x10,0x11|WRITE_|size); // command
   //   while(read_reg_s00(0x14)==0) // read ack
   //   {}
   //   write_reg_s00(0x10,0x01); // confirm ack
}
void arm_write_nowait(uint32_t address, uint32_t data)
{
   uint32_t bank=(address>>24)&0xFF;
   write_reg_s00(0x18,bank);
   NOP;
   write_mem32(address,data);
   NOP;
   //   while(read_reg_s00(0x14)==0) // read ack
   //   {}
   write_reg(REG4,0x0); // Bus Hi-Z
}
uint32_t arm_read_amiga(uint32_t address, uint32_t size)
{
   write_reg_s00(0x08,address);        // address
   write_reg_s00(0x10,0x11|READ_|size); // command
   while(read_reg_s00(0x14)==0) // read ack
   {}
   //   write_reg_s00(0x10,0x01); // confirm ack
   data=read_reg_s00(0x1C); // read data
   return(data);
}
uint32_t amiga_address=0,amiga_data=0,amiga_size=WORD_;
void flash_colors(void)
{
//#define FLASH_COLORS
#ifdef FLASH_COLORS
   NBR_ARM(0);
   CPLD_RESET_ARM(1);

   xc3_usleep(100);
   {
      NBR_ARM(0);
      int a,c;
      for(c=0;c<20;c++)
         for(a=2047;a>=1024;a--)
            arm_write_amiga(0xDFF180,a<<4,WORD_);
      arm_write_amiga(0xDFF180,0,WORD_);
      write_reg(REG4,0x0); // Bus Hi-Z
      NBR_ARM(1);
   }
#endif

}

unsigned int READ_NBG_ARM(void)
{
   /*   uint32_t read=*(volatile uint32_t*)(XPAR_PS7_GPIO_0_BASEADDR+XGPIOPS_DATA_RO_OFFSET);
   mux.nbg_arm=(read>>8)&1;*/
//   return(XGpioPs_ReadPin(&GpioPs, PS_MIO_15));
   return(0);
}
extern u32 DataAbortAddr;
extern u32 PrefetchAbortAddr;

void DataAbortHandler(void *data)
{
   (void) data;
   uint32_t FaultStatus;
   unsigned int FaultAddress;
   FaultAddress = mfcp(XREG_CP15_DATA_FAULT_ADDRESS);
   FaultStatus = mfcp(XREG_CP15_DATA_FAULT_STATUS);
   xc3_usleep(100000); // let other printf to finish
   printf("[Core0] DataAbortHandler()!!!!\n");
   printf("Data abort with Data Fault Status Register 0x%08lx\n",FaultStatus);
   printf("Address of Instruction causing Data abort 0x%08lx\n",DataAbortAddr);
   unsigned int write_fault=FaultStatus&(1<<11);
   if(write_fault)
      printf("Write Fault to 0x%08X\n",FaultAddress);
   else
      printf("Read Fault from 0x%08X\n",FaultAddress);
   printf("Instruction 0x%08lX\n",*((uint32_t *)(uint32_t)DataAbortAddr));
   xc3_usleep(10000);
   hard_reboot();
   while(1);
}
void PrefetchAbortHandler(void *CallBackRef){
   (void) CallBackRef;
   u32 FaultStatus;

   FaultStatus = mfcp(XREG_CP15_INST_FAULT_STATUS);

   printf("Prefetch abort with Instruction Fault Status Register  0x%08lx\n",FaultStatus);
   printf("Address of Instruction causing Prefetch abort 0x%08lx\n",PrefetchAbortAddr);
   xc3_usleep(10000);
   hard_reboot();
   while(1);
}
void Enable_Abort_Interrutps(void)
{
   Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_DATA_ABORT_INT, DataAbortHandler,0);
   Xil_ExceptionRegisterHandler(XIL_EXCEPTION_ID_PREFETCH_ABORT_INT, PrefetchAbortHandler,0);
   Xil_ExceptionEnable();
}

extern CONFIG config;
extern int no_init;
extern uint32_t MMUTable;
uint32_t *MMUTable_ptr=&MMUTable;
void dump_mmu(void)
{
   printf("Core 0 MMUTable 0x%08lX\n",(uint32_t)(MMUTable_ptr));
   for(uint32_t i=0;i<0x200;i++)
   {
      printf("0x%03lX ",i*8);
      for(uint32_t j=0;j<8;j++)
      {
         uint32_t data=*((uint32_t *)(MMUTable_ptr+(i*8+j)));
         printf("%08lX ",data);
      }
      printf("\n");
   }
   if(config.boot_mode==CPU || config.boot_mode==MOBOCPU) // if core 0 is the only active core
      return;               // then return
   printf("\n");
   printf("Core 1 MMUTable 0x%08lX\n",(uint32_t)((uint32_t *)shared->mmu_core1_add));
   for(uint32_t i=0;i<0x200;i++)
   {
      printf("0x%03lX ",i*8);
      for(uint32_t j=0;j<8;j++)
      {
         uint32_t data=*((uint32_t *)(((uint32_t *)shared->mmu_core1_add)+(i*8+j)));
         printf("%08lX ",data);
      }
      printf("\n");
   }
}
inline void setMMU(u32 Addr, u32 attrib)
{
   u32 * ptr;
   u32 section;

   section = Addr>>20;// / 0x100000U;
   ptr = MMUTable_ptr;
   ptr += section;
   if(ptr != (u32 *)NULL) {
      *ptr = attrib;
   }
}
void finish_MMU_OP(void)
{
   Xil_DCacheFlush();

   mtcp(XREG_CP15_INVAL_UTLB_UNLOCKED, 0U);
   /* Invalidate all branch predictors */
   mtcp(XREG_CP15_INVAL_BRANCH_ARRAY, 0U);

   dsb(); /* ensure completion of the BP and TLB invalidation */
   isb(); /* synchronize context on this processor */
}

void rtg_cache_policy_core0(uint32_t ini, uint32_t fb_policy, uint32_t soft3d_policy)
{
/*
   for(int i=ini,j=0;j<2;i++,j++) // RTG registers
   {
      uint32_t address=(rtg_base+j*0x100000UL);
      setMMU(address,address|NORM_NONCACHE);
      setMMU(i*0x100000UL,address|NORM_NONCACHE);
   }
*/
   // +2 -> don't use RTG registers with MMU (write to RTG registers is emulated)
   for(unsigned int i=ini+2,j=2;j<0x042;i++,j++) // RTG
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|fb_policy);
      setMMU(i*0x100000UL,address|fb_policy);
   }
   // SOFT3D registers
   for(unsigned int i=ini+0x042,j=0x042;j<0x043;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|NORM_NONCACHE);
      setMMU(i*0x100000UL,address|NORM_NONCACHE);
   }
   // SOFT3D RAM
   for(unsigned int i=ini+0x043,j=0x043;j<0x060;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|soft3d_policy);
      setMMU(i*0x100000UL,address|soft3d_policy);
   }
   // Overlay
   for(unsigned int i=ini+0x060,j=0x060;j<0x070;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|AUDIO_CACHE_POLICY);
      setMMU(i*0x100000UL,address|AUDIO_CACHE_POLICY);
   }
   // Audio
   for(unsigned int i=ini+0x070,j=0x070;j<0x07E;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|AUDIO_CACHE_POLICY);
      setMMU(i*0x100000UL,address|AUDIO_CACHE_POLICY);
   }
   // Mpeg
   for(unsigned int i=ini+0x07A,j=0x07A;j<0x07B;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|ETHERNET_CACHE_POLICY);
      setMMU(i*0x100000UL,address|ETHERNET_CACHE_POLICY);
   }
   // Ethernet
   for(unsigned int i=ini+0x07E,j=0x07E;j<0x080;i++,j++)
   {
      uint32_t address=((uintptr_t)rtg_base+j*0x100000UL);
      setMMU(address,address|ETHERNET_CACHE_POLICY);
      setMMU(i*0x100000UL,address|ETHERNET_CACHE_POLICY);
   }

   finish_MMU_OP();
}
struct Soft3DData {
   volatile uint32_t offset[4];
   volatile uint32_t format[2];
   volatile uint16_t x[2], y[2];
};
extern volatile struct Soft3DData* data3d;
extern volatile int read_reset;
extern volatile unsigned int reset_irq_count;
extern volatile int reset_own_pulse;
static unsigned int reset_sequences;
int reset_time_counter=0;
int reset_time_counter_max=60*4;
void other_tasks(void);

/* Core 1 loader. With a real 060 (boot mode CPU) core 1 is never started and waits in the boot
   ROM's loop. The 68k can then put a core 1 program into board memory and have core 0 start it,
   without a new BOOT.BIN: it fills the block at board offset C1LD_OFF (big-endian words, in the
   MPEG FIFO's uncached megabyte) and writes C1LD_CMD_LOAD; core 0 copies the image into core 1's
   region and starts core 1 the way the emulators are started (0xFFFFFFF0 + SEV).
   Once per power cycle: core 1 is never reset from here (an SLCR reset of core 1 froze core 0),
   so a second image needs a power cycle. In the emulator modes core 1 is taken and every
   request is refused. */
#define C1LD_OFF          0x07AFE000UL
#define C1LD_MAGIC        0x43314C44UL   // "C1LD": the loader is there
#define C1LD_CMD_LOAD     0x4C4F4144UL   // "LOAD"
#define C1LD_CMD_STOP     0x53544F50UL   // "STOP": always refused, kept so a client gets an answer
enum { C1LD_W_MAGIC, C1LD_W_CMD, C1LD_W_SRC, C1LD_W_SIZE, C1LD_W_ADDR, C1LD_W_ENTRY,
       C1LD_W_STATUS, C1LD_W_COUNT,
       C1LD_W_FEAT };     // what this firmware offers core 1 programs: C1LD_FEAT_* (none yet)
/* C1LD_W_STATUS: 1 started; negative = refused, nothing changed:
   -1 image not in board memory below the block, -2 target not in core 1's region,
   -3 entry outside the image, -4 core 1 already runs (or an emulator owns it), -5 STOP */
#define C1LD_REGION_LO    0x38000000UL   /* clear of Z3660_emu/Emu68 (0x30000000-) and its JIT pool */
#define C1LD_REGION_HI    0x40000000UL
static volatile uint32_t *c1ld;
static int core1_started=0;
static uint32_t c1ld_get(int w) { return __builtin_bswap32(c1ld[w]); }
static void c1ld_put(int w, uint32_t v) { c1ld[w]=__builtin_bswap32(v); }
static void core1_loader_init(int core1_taken)
{
   c1ld=(volatile uint32_t *)(rtg_base+C1LD_OFF);
   core1_started=core1_taken;
   c1ld_put(C1LD_W_CMD,0);
   c1ld_put(C1LD_W_STATUS,0);
   c1ld_put(C1LD_W_COUNT,0);
   c1ld_put(C1LD_W_FEAT,0);
   c1ld_put(C1LD_W_MAGIC,C1LD_MAGIC);
}
static void core1_loader_poll(void)
{
   uint32_t cmd=c1ld_get(C1LD_W_CMD);
   if(cmd!=C1LD_CMD_LOAD && cmd!=C1LD_CMD_STOP)
      return;
   uint32_t src=c1ld_get(C1LD_W_SRC), size=c1ld_get(C1LD_W_SIZE);
   uint32_t addr=c1ld_get(C1LD_W_ADDR), entry=c1ld_get(C1LD_W_ENTRY);
   int32_t err=0;
   if(core1_started)
      err=-4;
   else if(cmd==C1LD_CMD_STOP)
      err=-5;
   else if(src<0x00200000UL || src>=0x07A00000UL || size==0 || size>0x07A00000UL-src)
      err=-1;
   else if(addr<C1LD_REGION_LO || size>C1LD_REGION_HI-addr || (addr&3))
      err=-2;
   else if(entry<addr || entry>=addr+size || (entry&3))
      err=-3;
   if(err)
   {
      c1ld_put(C1LD_W_STATUS,(uint32_t)err);
      c1ld_put(C1LD_W_CMD,0);
      return;
   }
   memcpy((void *)addr,(const void *)(rtg_base+src),size);
   /* Only the copied range leaves the caches: a whole Xil_DCacheFlush() holds up the L2's line
      fills while it runs, and the 060, which keeps running here, then misses its RAM and takes
      a bus error. */
   Xil_DCacheFlushRange(addr,size);
   *(volatile uint32_t *)0xFFFF0000=1;          // OCM, uncached
   *(volatile uint32_t *)(0xFFFFFFF0)=entry;
   dsb();
   __asm__("sev");
   core1_started=1;
   c1ld_put(C1LD_W_COUNT,c1ld_get(C1LD_W_COUNT)+1);
   c1ld_put(C1LD_W_STATUS,1);
   c1ld_put(C1LD_W_CMD,0);
}
extern long int task_counter;

int realcpu_reset_thread(struct pt *pt)
{
   PT_BEGIN(pt);
   while(1)
   {
      PT_WAIT_UNTIL(pt,read_reset);
      /* Diagnostic only: one line per sequence with the edge count, so the log says whether the
       * guest is resetting once or several times per boot attempt. */
      printf("[MAIN] reset sequence #%u begins (edges so far: %u)\n", ++reset_sequences, reset_irq_count);
      /* RESET_CPLD='0' also pulls n040RSTI low, so the CPLD hold below fires the same
       * falling-edge interrupt as the guest's own RESET. Ignore it, or every guest reset is
       * counted twice. */
      reset_own_pulse=1;
      CPLD_RESET_ARM(0);
      // wait 1s for a possible power down...
      xc3_usleep(1000000);
      piscsi_refresh_drives();
      printf("Reset active (DOWN)...\n");
      printf("[PISCSI] Refreshed drives\n");
      xc3_usleep(100000);
      /* The handoff to the main loop is deliberate: state68k stays at M68K_RESET, the loop's own
       * M68K_RESET case sees the pin high, prints "Reset inactive (UP)", puts state68k back to
       * M68K_RUNNING and calls video_reset()/audio_reset(). */
      state68k=M68K_RESET;
      reset_time_counter_max=60*4; // 4 seconds
      reset_time_counter=0;
      reset_init();               // video_reset(0): keep the guest's mode, do not wipe the RTG
      // TODO reset ETH
      //      EmacPsResetDevice(EmacPsInstancePtr);
      ethernet_init();

      /* The FPGA comes out of its reset BEFORE the CPU is released: the 060 fetches as soon as
       * CPLD_RESET_ARM(1) arrives and the FPGA is what serves the guest CPU RAM it runs from. */
      DiscreteSet(REG0, FPGA_RESET);
      xc3_usleep(10000);
      DiscreteClear(REG0, FPGA_RESET);
      xc3_usleep(10000);
      CPLD_RESET_ARM(1);
      xc3_usleep(10000);
      reset_own_pulse=0;
      /* Diagnostic only: the reset line must come back high, or nothing else in the guest matters. */
      printf("[MAIN] after release: n040RSTI=%lu%s\n",
             (unsigned long)XGpioPs_ReadPin(&GpioPs, n040RSTI),
             XGpioPs_ReadPin(&GpioPs, n040RSTI) ? " (released)" : " (STILL IN RESET)");
      read_reset=0;
   }
   PT_END(pt);
}
uint16_t argb888_to_rgb565(uint32_t argb);
uint16_t rgba888_to_rgb565(uint32_t rgba);
uint16_t abgr888_to_rgb565(uint32_t abgr);

void test_beeper(uint32_t ton, uint32_t toff)
{
   write_reg_s01(REG2,ton); // 100 us aprox
   write_reg_s01(REG3,toff); // 10 ms
   for(int i=0;i<10000;i++)
   {
      ACTIVITY_LED_ON;
      xc3_usleep(50);
      ACTIVITY_LED_OFF;
   }
}
#include "xsdps_core.h"

s32 XSdPs_CalcBusSpeed(XSdPs *InstancePtr, u32 *Arg)
{
   s32 Status = XST_SUCCESS;

   switch (InstancePtr->Mode) {
      case XSDPS_UHS_SPEED_MODE_SDR12:
         *Arg = XSDPS_SWITCH_CMD_SDR12_SET;
         InstancePtr->BusSpeed = XSDPS_SD_SDR12_MAX_CLK;
         break;
      case XSDPS_UHS_SPEED_MODE_SDR25:
         *Arg = XSDPS_SWITCH_CMD_SDR25_SET;
         InstancePtr->BusSpeed = XSDPS_SD_SDR25_MAX_CLK;
         break;
      case XSDPS_UHS_SPEED_MODE_SDR50:
         *Arg = XSDPS_SWITCH_CMD_SDR50_SET;
         InstancePtr->BusSpeed = XSDPS_SD_SDR50_MAX_CLK;
         break;
      case XSDPS_UHS_SPEED_MODE_SDR104:
         *Arg = XSDPS_SWITCH_CMD_SDR104_SET;
         InstancePtr->BusSpeed = XSDPS_SD_SDR104_MAX_CLK;
         break;
      case XSDPS_UHS_SPEED_MODE_DDR50:
         *Arg = XSDPS_SWITCH_CMD_DDR50_SET;
         InstancePtr->BusSpeed = XSDPS_SD_DDR50_MAX_CLK;
         break;
      case XSDPS_HIGH_SPEED_MODE:
         *Arg = XSDPS_SWITCH_CMD_HS_SET;
         InstancePtr->BusSpeed = XSDPS_CLK_50_MHZ;
         break;
      default:
         Status = XST_FAILURE;
         break;
   }
   if(config.sd_clock<50)
      InstancePtr->BusSpeed=InstancePtr->BusSpeed/2;
//   printf("Initializing SD Clock to %6.3f MHz\n",InstancePtr->BusSpeed/1000000.);
   return Status;
}

FRESULT f_clk_mount (FATFS* fs, const TCHAR* path, BYTE opt)
{
   FRESULT res=f_mount(fs,path,opt);
/*
   SdConfig = XSdPs_LookupConfig(0);
   int32_t Status = XSdPs_Change_ClkFreq(&SdInstance[0], SdInstance[0].BusSpeed);
   if (Status != XST_SUCCESS) {
      Status = XST_FAILURE;
      printf("No puedo cambiar la frecuencia...\n");
   }
   else
      printf("Cambiada la frecuencia...\n");
*/
   return(res);
}
BYTE disk_reinitialize (
   BYTE pdrv   /* Physical drive number (0) */
);
FRESULT f_umount(const TCHAR* path)
{
   FRESULT res=f_mount(NULL,path,1);
   disk_reinitialize (0);
   return(res);
}
void monitor_switch(int RTG)
{
#define CIAB_PRA  0xbfd000
#define CIAB_DDRA 0xbfd200
   // monitor switch
   // Every CIA-B access is bounded. The first call runs while the FPGA is held in reset, and on
   // the A4000T the bus may not answer yet; then the switch is skipped and a later call
   // (main.c after mobotest(), mobotest.c) makes it once the bus is live.
   int timeout;
   if((config.monitor_switch&3)==0)
      return;
   uint32_t ciab_ddra=arm_read_amiga_byte(CIAB_DDRA,&timeout);
   if(timeout==0)
   {
      printf("[MONSW] CIA-B DDRA read got no bus ack, monitor switch skipped\n");
      return;
   }
//   printf("ciab_ddra read 0x%08lX\n",ciab_ddra);
   int write=0;
   uint32_t mask=0;
   // set as output
   if(config.monitor_switch&1) // CTS
   {
      ciab_ddra |= (0x10<<24);
      write=1;
      mask|=(0x10<<24);
   }
   if(config.monitor_switch&2) // SEL
   {
      ciab_ddra |= (0x04<<24);
      write=1;
      mask|=(0x04<<24);
   }
   if(write==1)
   {
//      do{
         arm_write_amiga_byte(CIAB_DDRA,ciab_ddra,&timeout);
//      }while((arm_read_amiga_byte(CIAB_DDRA)&mask)!=(ciab_ddra&mask));
      if(timeout==0)
      {
         printf("[MONSW] CIA-B DDRA write got no bus ack, monitor switch skipped\n");
         return;
      }

//      ciab_ddra=arm_read_amiga_byte(CIAB_DDRA);
//      printf("ciab_ddra read 0x%08lX\n",ciab_ddra);


      uint32_t ciab=arm_read_amiga_byte(CIAB_PRA,&timeout);
      if(timeout==0)
      {
         printf("[MONSW] CIA-B PRA read got no bus ack, monitor switch skipped\n");
         return;
      }
      mask=0;
//      printf("ciab read 0x%08lX\n",ciab);
      if(RTG)
      {
         if(config.monitor_switch&1) // CTS
         {
            if(config.monitor_switch&0x10)
            {
               // CTS to high level
               ciab &= ~(0x10<<24);
            }
            else
            {
               // CTS to low level
               ciab |= (0x10<<24);
            }
            mask|=(0x10<<24);
         }
         if(config.monitor_switch&2) // SEL
         {
            if(config.monitor_switch&0x20)
            {
               // SEL to high level
               ciab &= ~(0x04<<24);
            }
            else
            {
               // SEL to low level
               ciab |= (0x04<<24);
            }
            mask|=(0x04<<24);
         }
      }
      else
      {
         if(config.monitor_switch&1) // CTS
         {
            if(config.monitor_switch&0x10)
            {
               // CTS to low level
               ciab |= (0x10<<24);
            }
            else
            {
               // CTS to high level
               ciab &= ~(0x10<<24);
            }
            mask|=(0x10<<24);
         }
         if(config.monitor_switch&2) // SEL
         {
            if(config.monitor_switch&0x20)
            {
               // SEL to low level
               ciab |= (0x04<<24);
            }
            else
            {
               // SEL to high level
               ciab &= ~(0x04<<24);
            }
            mask|=(0x04<<24);
         }
      }
//      do{
         arm_write_amiga_byte(CIAB_PRA,ciab,&timeout);
      if(timeout==0)
         printf("[MONSW] CIA-B PRA write got no bus ack, monitor switch not confirmed\n");
      else
         printf("[MONSW] monitor switched to %s (monitor_switch 0x%02X)\n",RTG?"RTG":"native",config.monitor_switch);
//      }while((arm_read_amiga_byte(CIAB_PRA)&mask)!=(ciab&mask));
//      ciab=arm_read_amiga_byte(CIAB_PRA);
//      printf("ciab read 0x%08lX\n",ciab);
   }
}
#include "alfa.txt"
#define STRINGIZER_(exp) #exp
#define STRINGIZER(exp) STRINGIZER_(exp)
#if REVISION_BETA==0 && REVISION_ALFA==0
char boot_bin_version[]="$VER:" STRINGIZER(REVISION_MAJOR) ".0" STRINGIZER(REVISION_MINOR);
#endif
#if REVISION_BETA>0 && REVISION_ALFA==0
char boot_bin_version[]="$VER:" STRINGIZER(REVISION_MAJOR) ".0" STRINGIZER(REVISION_MINOR) " BETA " STRINGIZER(REVISION_BETA);
#endif
#if REVISION_BETA>0 && REVISION_ALFA>0
const char boot_bin_version[]="$VER:" STRINGIZER(REVISION_MAJOR) ".0" STRINGIZER(REVISION_MINOR) " BETA " STRINGIZER(REVISION_BETA) " ALFA " STRINGIZER(REVISION_ALFA);
#endif

void show_bootscreen()
{
   printf("Internal boot bin string %s\n",boot_bin_version);
   video_state=video_init();
   video_reset();
   {
      static FIL fil;      /* File object */
      static FATFS fatfs;
      TCHAR *Path = DEFAULT_ROOT;
#define boot_filename_base "images/bootscreen_z3660_"
#define boot_filename_ext ".bin"
      int w=1920;
      int h=1080;
      int offset=0;
      char resname[20]="1920x1080";
      switch(config.bootscreen_resolution)
      {
      case RES_1920x1080:
         w=1920;
         h=1080;
         offset=0;
         strcpy(resname,"1920x1080");
         break;
      case RES_1280x720:
         w=1280;
         h=720;
         offset=0;
         strcpy(resname,"1280x720");
         break;
      case RES_800x600:
      default:
         w=800;
         h=600;
         offset=800*((600-450)/2)*2;
         strcpy(resname,"800x600");
         break;
      }
      char boot_filename[50];
      memset(video_state->framebuffer,0,w*h*2);
      sprintf(boot_filename,"%s%s%s%s",DEFAULT_ROOT,boot_filename_base,resname,boot_filename_ext);
      f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
      FRESULT res=f_open(&fil,boot_filename, FA_READ);
      if(res==FR_OK)
      {
         f_lseek(&fil, 0);
         UINT NumBytesRead;
         uint8_t *buffer=malloc(w*h*4);
         memset(buffer,0,w*h*4);
         printf("Reading %s file:\n[----------]\n\033[F",boot_filename);
         for(int32_t i=0,j=0,k=1;i<w*h*4;i+=10*h*4,j++)
         {
            if(j==w/100)
            {
               j=0;
               printf("%.*s\n\033[F",(int)++k,"[==========]");
            }
            f_read(&fil, (void*)((uint32_t)buffer+i), 10*h*4,&NumBytesRead);
         }
         f_close(&fil);
         for(int32_t i=0,j=0;i<w*h*4;i+=4,j+=2)
         {
            uint32_t data32=*(uint32_t *)(buffer+i);
            *(uint16_t *)((uint8_t *)(video_state->framebuffer)+offset+j)=abgr888_to_rgb565(data32);
         }
         printf("\nFile read OK\n");
         free(buffer);
         printf("[BOOTSCREEN] pixel conversion done, buffer freed\n");
      }
      else
      {
         printf("\nCan't open File %s\n",boot_filename);
      }
   }
   /* Flush L1+L2 instead of Xil_DCacheDisable()/Enable(). The disable did a
    * clean+invalidate of the whole L1 while the PL310 L2 (SHARED with core1) was
    * left dirty and enabled: invalidating L1 without maintaining the shared L2
    * is the classic way to hang the Cortex-A9 silently, right after the
    * "File read OK" print and before the first clock line. handle_cache_flush()
    * is the project's idiom (L1 + L2, see video.c) and keeps both levels
    * coherent. Same buffer/size the rest of the video code flushes for the
    * VDMA to see: framebuffer + framebuffer_size. */
   printf("[BOOTSCREEN] flushing framebuffer cache (%lu bytes)...\n",
          (unsigned long)video_state->framebuffer_size);
   handle_cache_flush((uint32_t)video_state->framebuffer,
                      video_state->framebuffer_size);
   printf("[BOOTSCREEN] done, leaving show_bootscreen()\n");
}
void mobo_change_jumpers(int reg6);
/* Silicon Versions */
#define PCW_SILICON_VERSION_1 0
#define PCW_SILICON_VERSION_2 1
#define PCW_SILICON_VERSION_3 2

int ps7GetSiliconVersion (void);
uint32_t main_speed_test();
uint32_t get_current_cpu_frequency();
uint32_t counts_per_second=COUNTS_PER_SECOND;

/* Enable VFP/NEON coprocessor on ARM Cortex-A9 */
static void enable_vfp_neon(void)
{
    uint32_t cpacr;
    
    /* Read CPACR (Coprocessor Access Control Register) */
    __asm__ volatile ("mrc p15, 0, %0, c1, c0, 2" : "=r" (cpacr));
    
    /* Enable CP10 (VFP) and CP11 (NEON) for full access */
    cpacr |= (0xF << 20);  /* Bits 20-23: CP10 and CP11 = 11 (full access) */
    
    /* Write back CPACR */
    __asm__ volatile ("mcr p15, 0, %0, c1, c0, 2" : : "r" (cpacr));
    
    /* Ensure the change takes effect */
    __asm__ volatile ("dsb" ::: "memory");
    __asm__ volatile ("isb" ::: "memory");
    
    /* Enable VFP/NENR in FPEXC (Floating-Point Exception Register) */
    __asm__ volatile (
        "vmrs %0, fpexc\n\t"
        "orr %0, %0, #0x40000000\n\t"  /* Set bit 30 (EN) to enable VFP/NEON */
        "vmsr fpexc, %0\n\t"
        : "=r" (cpacr)
    );
}

/* --- Guest CPU RAM (the 128 MB the 68k sees at 0x08000000) ---------------------
 * Wiped on EVERY start of this firmware, i.e. on a power-on and on every
 * hard_reboot() (a PS software reset also brings the ARM up from zero).
 *
 * What must NOT wipe is a reset that keeps the ARM alive: in EMU/Emu68 mode an
 * Amiga reset is served by emulator_reset_thread() (it resets the emulator and
 * pulses FPGA_RESET, main() is not re-entered), so the guest RAM is left alone.
 * That falls out of where this is called, no flag needed.
 *
 * The window is mapped with RAM_CACHE_POLICY (write-back), so the stores stay in
 * L1/L2 and only reach DDR when the lines are evicted. Flush both levels afterwards
 * or the 68k / Core 1 would still read the old contents. handle_cache_flush() is the
 * project idiom for that: whole L1 + whole L2, no per-line L2 accesses.
 */
#define CPURAM_START_ADDRESS   0x08000000UL   /* ARM view of guest RAM */
#define CPURAM_SIZE            0x08000000UL   /* 128 MB: 0x08000000..0x0FFFFFFF */
#define SLCR_REBOOT_STATUS     (XPS_SYS_CTRL_BASEADDR + 0x258)
#define REBOOT_REASON_MASK     0x7Fu          /* bits 22:16 of slcr.REBOOT_STATUS */
#define REBOOT_REASON_POR      (1u << 6)      /* POR = bit 22 */

static void wipe_guest_ram(void)
{
   /* Only for the log: slcr.REBOOT_STATUS[22:16] tells POR (bit 22, set by the
    * BootROM and reset by POR only) apart from a software reset. */
   uint32_t reboot_status = Xil_In32(SLCR_REBOOT_STATUS);
   uint32_t reason = (reboot_status >> 16) & REBOOT_REASON_MASK;

   printf("[MAIN] slcr.REBOOT_STATUS 0x%08lX, reason 0x%02lX (%s) -> zeroing guest CPURAM"
          " 0x%08lX-0x%08lX (%lu MB)...\n",
          (unsigned long)reboot_status, (unsigned long)reason,
          (reason & REBOOT_REASON_POR) ? "POR" : "hard reboot",
          (unsigned long)CPURAM_START_ADDRESS,
          (unsigned long)(CPURAM_START_ADDRESS + CPURAM_SIZE - 1),
          (unsigned long)(CPURAM_SIZE / (1024 * 1024)));

   XTime t0, t1;
   XTime_GetTime(&t0);
   memset((void *)(uintptr_t)CPURAM_START_ADDRESS, 0, CPURAM_SIZE);
   handle_cache_flush(CPURAM_START_ADDRESS, CPURAM_SIZE);
   XTime_GetTime(&t1);
   printf("[MAIN] guest CPURAM wiped in %lu ms\n",
          (unsigned long)((t1 - t0) / (COUNTS_PER_SECOND / 1000)));
}

int main()
{
   init_platform();
   /* Enable VFP/NEON before using any NEON instructions */
   enable_vfp_neon();
   
   printf("[Core0] Starting...\n");
   Xil_ICacheEnable();
#ifdef L1_CACHE_ENABLED
   Xil_L1DCacheEnable();
#else
   Xil_L1DCacheDisable();
#endif
#ifdef L2_CACHE_ENABLED
   Xil_L2CacheEnable();
#else
   Xil_L2CacheDisable();
#endif
   //   Xil_L1DCacheDisable();
   //   Xil_L2CacheDisable();

   //   Xil_DisableMMU();
   Xil_SetTlbAttributes(0xFFFF0000UL,NORM_NONCACHE);//0x14DE2);//STRONG_ORDERED|SHAREABLE);//NORM_WT_CACHE);//0x14de2);//NORM_NONCACHE);
   //   for(int i=0x000;i<0x010;i++)
   //      Xil_SetTlbAttributes(i*0x100000UL,NORM_NONCACHE);
   for(int i=0x080;i<0x180;i++)
      Xil_SetTlbAttributes(i*0x100000UL,RAM_CACHE_POLICY);
   for(int i=0x180;i<0x182;i++) // RTG Registers (2 MB reserved, fb is at 0x200000)
      Xil_SetTlbAttributes(i*0x100000UL,NORM_NONCACHE);
   for(int i=0x1FC;i<0x1FE;i++) // AUDIO
      Xil_SetTlbAttributes(i*0x100000UL,AUDIO_CACHE_POLICY);//NORM_NONCACHE);// NORM_WB_CACHE);//0x14de2);
   for(int i=0x1FE;i<0x200;i++) // ETHERNET
      Xil_SetTlbAttributes(i*0x100000UL,ETHERNET_CACHE_POLICY);//NORM_NONCACHE);// NORM_WB_CACHE);//0x14de2);
   for(int i=0x400;i<0x780;i++)
      Xil_SetTlbAttributes(i*0x100000UL,RESERVED);
   for(int i=0x780;i<0x800;i++) //
      Xil_SetTlbAttributes(i*0x100000UL,STRONG_ORDERED);
   for(int i=0xE00;i<0xE03;i++) //
      Xil_SetTlbAttributes(i*0x100000UL,STRONG_ORDERED);//NORM_NONCACHE);

   for(int i=0;i<0x1200;i++)
      *(uint8_t*)(RTG_BASE+0x06000000+i)=0; // clean audio buffer

   /* Done here, not before the first loop: at this point CPURAM is mapped with its
    * final WB attributes, nothing has written to it yet and neither Core 1 nor the
    * 060 is running, so the wipe is the last thing that touches it before the guest. */
   wipe_guest_ram();

   configure_gpio();

//   NBR_ARM(0);
//   xc3_usleep(1000);
//   CPLD_RESET_ARM(0);
   int sw1_is_down=0;
   sw1_is_down|=!XGpioPs_ReadPin(&GpioPs, USER_SW1);

   xc3_usleep(1000);
   DiscreteSet(REG0, FPGA_RESET);

   ENABLE_TSCONDITION(FPGA_TSCONDITION0);

   ENABLE_ENCONDITION_PCLK0_CLKEN0;
   //   ENABLE_ENCONDITION_PCLK1_CLKEN0;
   //   ENABLE_ENCONDITION_PCLK0;
   //   ENABLE_ENCONDITION_PCLK1;

   ENABLE_FPGA_ADVANCED_BURST;
   ENABLE_FPGA_PREFETCH_ENABLE;

//   DISABLE_FPGA_ADVANCED_BURST;
//   DISABLE_FPGA_PREFETCH_ENABLE;

   int clk_config=10; // 50 MHz
   int verbose=0;
   int emu=1; //emu=1 will configure the 060 at 50 MHz or less
   switch(clk_config)
   {
   case 0:
      configure_clk(100,verbose,emu);
      break;
   case 1:
      configure_clk(95,verbose,emu);
      break;
   case 2:
      configure_clk(90,verbose,emu);
      break;
   case 3:
      configure_clk(85,verbose,emu);
      break;
   case 4:
      configure_clk(80,verbose,emu);
      break;
   case 5:
      configure_clk(75,verbose,emu);
      break;
   case 6:
      configure_clk(70,verbose,emu);
      break;
   case 7:
      configure_clk(65,verbose,emu);
      break;
   case 8:
      configure_clk(60,verbose,emu);
      break;
   case 9:
      configure_clk(55,verbose,emu);
      break;
   case 10:
      configure_clk(50,verbose,emu);
      break;
   }

   ACTIVITY_LED_OFF; // OFF
   DiscreteClear(REG0,FPGA_INT6); // set int6 to 0 (active high)

   //   printf("\033[2J");
   printf("Z3660 starting...\n\n");
   printf(" ________   ______   ______   ______   ______ \n");
   printf("|___    /  |____  | |  ____| |  ____| |  __  | a.k.a. PishaStorm\n");
   printf("    /  /    ____| | | |____  | |____  | |  | | a.k.a. N\314\203Storm\n");
   printf("   /  /    |____  | |  __  | |  __  | | |  | |\n");
   printf("  /  /___   ____| | | |__| | | |__| | | |__| |\n");
   printf(" /_______| |______| |______| |______| |______|\n");
   printf("\n");
   printf("FPGA version number 0x%08lX\n",read_reg_s01(REG2));
   /* Which firmware this is, in one line. The library and the BOOT.BIN are installed separately
    * and a log without it cannot be dated: today a whole round was spent working out whether the
    * board was running a build that had a given change. revision_alfa lives in alfa.txt. */
   if(revision_alfa > 0)
      printf("Z3660 firmware alfa %lu\n", (unsigned long)revision_alfa);
   printf("ARM IDCODE 0x%08lX\n",*(uint32_t*)0xF8000530);
   unsigned long si_ver = ps7GetSiliconVersion ();

   int pcw_ver = 0;
   float silicon_MHZ=666.666667;
   if (si_ver == PCW_SILICON_VERSION_1) {
      pcw_ver = 1;
      silicon_MHZ=666.666667;
   } else if (si_ver == PCW_SILICON_VERSION_2) {
      pcw_ver = 2;
      silicon_MHZ=766.666667;
   } else {
      pcw_ver = 3;
      silicon_MHZ=866.666667;
   }
   printf("[Core0] ARM Silicon Version %d -> %3.3f MHz Max\n",pcw_ver, silicon_MHZ);
   printf("Current CPU Frequency: %3.3f MHz\n",get_current_cpu_frequency()/1000000.0f);

   // A more robust way to detect if the CPUCLK and CLK90 are connected to the FPGA
   // @kavanoz detected this issue in a board with version 0.23. It always detected the CPUCLK and CLK90 even if the jumpers were in EXT position.
   // The problem was that the CPUCLK output was always enabled or counters were not cleared, so the FPGA detected it.
   // The solution is to disable the CPUCLK output for a while (also reseting the counters).
#if 1 // NEEDS A FIX: this disables the CLK detection...
   DiscreteSet(REG0, FPGA_RESET);
   usleep(1000);
   DiscreteClear(REG0, FPGA_RESET);
   usleep(1000);
   
   DISABLE_CPUCLK_OUTPUT_FPGA;
   usleep(1000);
   ENABLE_CPUCLK_OUPUT_FPGA;
   usleep(10000);
#endif
   int register6=read_reg_s01(REG6);
   if(register6&(FPGA_CLK90_DETECTED|FPGA_CPUCLK_DETECTED))
   {
      DISABLE_CPUCLK_OUTPUT_FPGA;
      if((register6&(FPGA_CLK90_DETECTED|FPGA_CPUCLK_DETECTED))==FPGA_CPUCLK_DETECTED)
         printf("\e[31m\e[103mFPGA detected CPUCLK!!! For the love of your Amiga, change it now to EXT position !!!\e[0m\n");
      else if((register6&(FPGA_CLK90_DETECTED|FPGA_CPUCLK_DETECTED))==FPGA_CLK90_DETECTED)
         printf("\e[31m\e[103mFPGA detected CLK90!!! For the love of your Amiga, change it now to EXT position !!!\e[0m\n");
      else
         printf("\e[31m\e[103mFPGA detected CPUCLK and CLK90!!! For the love of your Amiga, change them now to EXT position !!!\e[0m\n");
      init_shared();
      VolToPart[1].pd=0; // point second volume to second partition
      VolToPart[1].pt=2;
      read_config_file(0);
      read_env_files(0);
      show_bootscreen();
      mobo_change_jumpers(register6);
      while(1);
   }
   else
   {
      ENABLE_CPUCLK_OUPUT_FPGA;
   }
   

#if REVISION_BETA > 0
   if(revision_alfa > 0)
      printf("BOOT.bin version number %d.%02d (BETA %d ALFA %ld)\n",REVISION_MAJOR,REVISION_MINOR,REVISION_BETA,revision_alfa);
   else
      printf("BOOT.bin version number %d.%02d (BETA %d)\n",REVISION_MAJOR,REVISION_MINOR,REVISION_BETA);
#else
   printf("BOOT.bin version number %d.%02d\n",REVISION_MAJOR,REVISION_MINOR);
#endif
   int enable_ram=1;       // RAM initial state
   int enable_rtg=0;       // RTG initial state
   int enable_z3ram=1;     // Z3 RAM initial state
   int enable_maprom=1;    // MAPROM initial state
   int enable_mapromext=1; // MAPROM initial state

   fpga_feature_enable(enable_ram,enable_rtg,enable_z3ram,enable_maprom,enable_mapromext);
   sw1_is_down|=!XGpioPs_ReadPin(&GpioPs, USER_SW1);

   init_shared();

   VolToPart[1].pd=0; // point second volume to second partition
   VolToPart[1].pt=2;

   read_config_file(1);

   read_env_files(1);

   switch(config.arm_frequency)
   {
      case FREQ_667:
         counts_per_second=666666687 / 2;
         break;
      case FREQ_767:
         counts_per_second=766666687 / 2;
         break;
      case FREQ_867:
         counts_per_second=866666687 / 2;
         break;
      case FREQ_900:
         counts_per_second=900000021 / 2;
         break;
      case FREQ_933:
         counts_per_second=933333355 / 2;
         break;
      case FREQ_967:
         counts_per_second=966666689 / 2;
         break;
      case FREQ_1000:
         counts_per_second=1000000023 / 2;
         break;
      case FREQ_1033:
         counts_per_second=1033333355 / 2;
         break;
      case FREQ_1067:
         counts_per_second=1066666689 / 2;
         break;
      case FREQ_1100:
         counts_per_second=1100000000 / 2;
         break;
      case FREQ_1133:
         counts_per_second=1133333333 / 2;
         break;
      case FREQ_1167:
         counts_per_second=1166666667 / 2;
         break;
      case FREQ_1200:
         counts_per_second=1200000000 / 2;
         break;
      case FREQ_1233:
         counts_per_second=1233333333 / 2;
         break;
      case FREQ_1267:
         counts_per_second=1266666667 / 2;
         break;
      case FREQ_1300:
         counts_per_second=1300000000 / 2;
         break;
      default:
         counts_per_second=666666687 / 2;
         config.arm_frequency=FREQ_667;
   }

   shared->arm_freq_code=config.arm_frequency;

//ps7_ddr_init_custom(1); // DDR a 667 MHz  
//ps7_ddr_init_custom(2); // DDR a 800 MHz
//   int ddr_freq = ps7_ddr_get_frequency_simple();
   int ddr_freq = ps7_ddr_get_frequency(0);
   printf("DDR running at %d MHz\n", ddr_freq);

   switch(pcw_ver)
   {
      case 1: // 667 Max
         if(config.arm_frequency==FREQ_667)
         {
            ps7_init_custom(0); // 0=667
         }
         else
            printf("Error, can't apply ARM frequency %d\n",config.arm_frequency);
         break;
      case 2: // 767 Max
         if(config.arm_frequency==FREQ_667)
         {
            ps7_init_custom(0); // 0=667
         }
         else if(config.arm_frequency==FREQ_767)
         {
            ps7_init_custom(1); // 1=767
         }
         else
            printf("Error, can't apply ARM frequency %d\n",config.arm_frequency);
         break;
      case 3: // All frequencies up to 1300 MHz
         if(config.arm_frequency==FREQ_667)
         {
            ps7_init_custom(0); // 0=667
         }
         else if(config.arm_frequency==FREQ_767)
         {
            ps7_init_custom(1); // 1=767
         }
         else if(config.arm_frequency==FREQ_867)
         {
            ps7_init_custom(2); // 2=867
         }
         else if(config.arm_frequency==FREQ_900)
         {
            ps7_init_custom(3); // 3=900
         }
         else if(config.arm_frequency==FREQ_933)
         {
            ps7_init_custom(4); // 4=933
         }
         else if(config.arm_frequency==FREQ_967)
         {
            ps7_init_custom(5); // 5=967
         }
         else if(config.arm_frequency==FREQ_1000)
         {
            ps7_init_custom(6); // 6=1000
         }
         else if(config.arm_frequency==FREQ_1033)
         {
            ps7_init_custom(7); // 7=1033
         }
         else if(config.arm_frequency==FREQ_1067)
         {
            ps7_init_custom(8); // 8=1067
         }
         else if(config.arm_frequency==FREQ_1100)
         {
            ps7_init_custom(9); // 9=1100
         }
         else if(config.arm_frequency==FREQ_1133)
         {
            ps7_init_custom(10); // 10=1133
         }
         else if(config.arm_frequency==FREQ_1167)
         {
            ps7_init_custom(11); // 11=1167
         }
         else if(config.arm_frequency==FREQ_1200)
         {
            ps7_init_custom(12); // 12=1200
         }
         else if(config.arm_frequency==FREQ_1233)
         {
            ps7_init_custom(13); // 13=1233
         }
         else if(config.arm_frequency==FREQ_1267)
         {
            ps7_init_custom(14); // 14=1267
         }
         else if(config.arm_frequency==FREQ_1300)
         {
            ps7_init_custom(15); // 15=1300
         }
         else
            printf("Error, can't apply ARM frequency %d\n",config.arm_frequency);
         break;
   }
   printf("Current CPU Frequency: %3.3f MHz (applied value)\n",get_current_cpu_frequency()/1000000.0f);

   /* EMU68 does not need this Core 1: Core 0 copies the Emu68 image the FSBL left
    * at 0x31000000 over Core 1 (ARM1_BASEADDR) and releases it, so Z3660_emu is
    * never started in that mode - see the copy further down. If the BOOT.BIN was
    * built without the image, that address holds zeros and the mode would jump
    * into nothing: check it and fall back to the UAE JIT instead of hanging. */
   if(config.boot_mode==EMU68 && *(volatile uint32_t *)(uintptr_t)EMU68_STORED_AT==0u)
   {
      printf("\e[31m\e[103mBoot mode EMU68 but there is no Emu68 image at 0x%08lX "
             "(BOOT.BIN built without it): using 040 UAE JIT\e[0m\n",
             (unsigned long)EMU68_STORED_AT);
      config.boot_mode=UAEJIT_040;
      if(preset_selected>=0)
         env_file_vars_temp[preset_selected].boot_mode=UAEJIT_040;
   }
   if(   config.boot_mode==MOBOCPU    )
      emu=2;
   else if(bootmode_is_emulator(config.boot_mode))
      emu=1; // -> 060 not used -> PCLK/2
   else
      emu=0;
   write_reg_s01(REG2,INT_TON); // 100 us aprox
   write_reg_s01(REG3,INT_TOFF); // 10 ms

   if(config.cpu_ram)
      ENABLE_CPU_RAM_FPGA;
   else
      DISABLE_CPU_RAM_FPGA;

   if(config.autoconfig_rtg)
   {
      ENABLE_RTG_AUTOCONFIG;
      DISABLE_SCSI_AUTOCONFIG;
   }
   else
   {
      DISABLE_RTG_AUTOCONFIG;
      if(config.scsiboot)
         ENABLE_SCSI_AUTOCONFIG;
      else
         DISABLE_SCSI_AUTOCONFIG;
   }

   if(config.autoconfig_ram)
      ENABLE_256MB_AUTOCONFIG;
   else
      DISABLE_256MB_AUTOCONFIG;

   if(config.scsiboot && config.cpu_ram)
   {
      DiscreteSet(REG0,FPGA_AUTOCONFIG_BOOT_EN);
      shared->scsiboot_rom_loaded=1;
   }
   else
   {
      if(config.scsiboot && config.cpu_ram==0)
      {
         printf("\e[30m\e[103mCPURAM disabled -> SCSI boot disabled\e[0m\n");
      }
      DiscreteClear(REG0,FPGA_AUTOCONFIG_BOOT_EN);
      shared->scsiboot_rom_loaded=0;
   }
   show_bootscreen();

   sw1_is_down|=!XGpioPs_ReadPin(&GpioPs, USER_SW1);

   if(emu==1) // EMUs
   {
      //the autoconfig and CPU RAM are emulated in cpu_emulator(), so we don't need hardware autoconfig
//      DISABLE_CPU_RAM_FPGA;
      DiscreteSet(REG0, FPGA_RESET);
      ENABLE_CPU_RAM_FPGA;// enable for DMA???
      DISABLE_MAPROM_FPGA;
      DISABLE_MAPROMEXT_FPGA;
      DISABLE_BURST_READ_FPGA;
      DISABLE_BURST_WRITE_FPGA;
//      ENABLE_BURST_READ_FPGA;
//      ENABLE_BURST_WRITE_FPGA;
      DISABLE_256MB_AUTOCONFIG;
      DISABLE_RTG_AUTOCONFIG;
      DISABLE_SCSI_AUTOCONFIG;
      DiscreteClear(REG0, FPGA_RESET);
      //      int ini=config.autoconfig_ram?0x500:0x400;
      int ini=0x100;
      if(config.autoconfig_rtg==1)
         ini=config.autoconfig_ram?0x500:0x400;
      rtg_cache_policy_core0(ini,RTG_FB_CACHE_POLICY_FOR_EMU,RTG_SOFT3D_CACHE_POLICY_FOR_EMU);
      rtg_cache_policy_core0(((uintptr_t)RTG_BASE>>20)&0xFFF, RTG_FB_CACHE_POLICY_FOR_EMU, RTG_SOFT3D_CACHE_POLICY_FOR_EMU);
   }
   else // 060 or Mohter Board CPU
   {
      int ini;
      if(config.autoconfig_rtg==1)
      {
         ini=config.autoconfig_ram?0x500:0x400;
         DISABLE_SCSI_AUTOCONFIG;
      }
      else
      {
         ini=0x100;
         if(config.scsiboot)
            ENABLE_SCSI_AUTOCONFIG;
         else
            DISABLE_SCSI_AUTOCONFIG;
      }
      rtg_cache_policy_core0(ini,RTG_FB_CACHE_POLICY_FOR_060,RTG_SOFT3D_CACHE_POLICY_FOR_060);
      rtg_cache_policy_core0(((uintptr_t)RTG_BASE>>20)&0xFFF, RTG_FB_CACHE_POLICY_FOR_060, RTG_SOFT3D_CACHE_POLICY_FOR_060);
   }
   //   DISABLE_BURST_READ_FPGA;  // read bursts doesn't work with CLKEN=0
   //   DISABLE_BURST_WRITE_FPGA; // write bursts work with CLKEN=0 and 50 MHz but doesn't work at >50MHz

   if(config.autoconfig_ram)
   {
      for(int i=0x200;i<0x300;i++) //
         Xil_SetTlbAttributes(i*0x100000UL,RAM_CACHE_POLICY);
      finish_MMU_OP();
   }

   char *kickstart_pointer=0;
   char *ext_kickstart_pointer=0;
   if(config.kickstart>0 && config.kickstart<KICK_MAX)
      kickstart_pointer=&config.kickstart_file[config.kickstart][0];
   if(config.ext_kickstart>0 && config.ext_kickstart<KICK_MAX)
      ext_kickstart_pointer=&config.ext_kickstart_file[config.ext_kickstart][0];
   /*
   if((read_reg_s01(REG0)&2)==0)
      printf("Read Bursts DISABLED\n");
   else
      printf("Read Bursts ENABLED\n");
   if((read_reg_s01(REG0)&4)==0)
      printf("Write Bursts DISABLED\n");
   else
      printf("Write Bursts ENABLED\n");
    */

   // configure CPU frequency with verbose = 1, nbr = 0

   printf("[BOOT] show_bootscreen() returned, reading timings...\n");
   read_timings();
   printf("[BOOT] read_timings() returned\n");

   /* Seed the timing registers with the entry in use so the Amiga ZTop Timings
    * tab (which reads the card's registers) shows the real values on open. */
   printf("[BOOT] seeding timing registers...\n");
   seed_timing_registers(get_clock_index(config.cpufreq));
   printf("[BOOT] seeding sel registers...\n");
   /* Seed SCSI/ADF selection registers from the active config (display index). */
   seed_sel_registers();
   printf("[BOOT] seeding info registers...\n");
   /* Seed the Info registers (arm_freq/bootscreen_res/doubled_cursor) so the
    * Amiga ZTop Info tab shows the values in use, not item 0. */
   seed_info_registers();
   printf("[BOOT] seeds done, calling configure_clk()...\n");

   configure_clk(config.cpufreq,0,1);
   printf("[BOOT] configure_clk() returned\n");
   extern unsigned int cpufreq_values[FREQ_NUM];
   set_cpu_freq_for_usleep(cpufreq_values[config.arm_frequency]);
   ps7_init_custom(config.arm_frequency);

   //    PrepareHdf();
   //    InitGayle();

   //   video_reset();

   /* Decide and load the kickstart / extended kickstart BEFORE the final FPGA_RESET
    * pulse. The FPGA latches maprom_enable/mapromext_enable from REG0 bits 3/7 only
    * while the reset line in GPIO_s[31] is high (z3660.v), so a DISABLE_MAPROM_FPGA
    * issued after the pulse is never latched and MAPROM stays enabled at its init
    * value of 1: with kickstart 0 on a real CPU the core reads an empty MAPROM window
    * instead of the motherboard ROM (black screen, no bus activity).
    * Must go BEFORE the Set, never between Set and Clear: load_rom() mounts the SD
    * (and retries with a 5 s sleep on failure), which would keep FPGA_RESET asserted. */
   /* load_rom()/load_romext() read their destination from shared->load_rom_addr and
    * shared->load_ext_rom_addr, so these must be set BEFORE the decision block below. */
   shared->load_rom_addr=(uint32_t)0x00F80000;
   shared->load_ext_rom_addr=(uint32_t)0x00F00000;

   if(config.kickstart!=0 && (kickstart_pointer[config.kickstart]!=0))
   {
      shared->load_rom_emu=load_rom();
      if(shared->load_rom_emu==1)
      {
         ENABLE_MAPROM_FPGA;
      }
      else
      {
         printf("[INFO] kickstart is not loaded -> disabling MAPROM\n");
         DISABLE_MAPROM_FPGA;
      }
   }
   else
   {
      shared->load_rom_emu=2;
      printf("[INFO] kickstart is not loaded -> disabling MAPROM\n");
      DISABLE_MAPROM_FPGA;
   }
   if(config.ext_kickstart!=0 && (ext_kickstart_pointer[config.ext_kickstart]!=0))
   {
      shared->load_romext_emu=load_romext();
      if(shared->load_romext_emu==1)
      {
         ENABLE_MAPROMEXT_FPGA;
      }
      else
      {
         printf("[INFO] extended kickstart is not loaded -> disabling MAPROMEXT\n");
         DISABLE_MAPROMEXT_FPGA;
      }
   }
   else
   {
      shared->load_romext_emu=2;
      printf("[INFO] extended kickstart is not loaded -> disabling MAPROMEXT\n");
      DISABLE_MAPROMEXT_FPGA;
   }

   DiscreteSet(REG0, FPGA_RESET);
   xc3_usleep(2500);
   monitor_switch(1); // 1=RTG
   DiscreteClear(REG0, FPGA_RESET);

   xc3_usleep(1000);
   CPLD_RESET_ARM(0); // CPLD RESET
   xc3_usleep(100);
   // PS_MIO_15 as output
   XGpioPs_WritePin(&GpioPs, PS_MIO_15, 0);
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_15, 1);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_15, 1);
   xc3_usleep(100);

   if(config.boot_mode==MOBOCPU)
   {
      printf("\e[31m\e[103mBoot mode is MOBOCPU... setting nBOSS...\e[0m\n");
      // INT6 is nBOSS when a reset is active
      XGpioPs_WritePin(&GpioPs, PS_MIO_15, 1);
   }
   else
   {
      printf("\e[31m\e[103mBoot mode is NOT MOBOCPU... clearing nBOSS...\e[0m\n");
      // INT6 is nBOSS when a reset is active
      XGpioPs_WritePin(&GpioPs, PS_MIO_15, 0);
   }
   // Move as a clock NBR
   NBR_ARM(0);
   xc3_usleep(100);
   NBR_ARM(1);
   xc3_usleep(100);
   NBR_ARM(0);
   xc3_usleep(100);
   NBR_ARM(1);
   xc3_usleep(100);
   NBR_ARM(0);
   xc3_usleep(100);

   // PS_MIO_15 as input
   XGpioPs_SetDirectionPin(&GpioPs, PS_MIO_15, 0);
   XGpioPs_SetOutputEnablePin(&GpioPs, PS_MIO_15, 0);
   xc3_usleep(100);

   CPLD_RESET_ARM(1); // CPLD RUN
   xc3_usleep(100000);
   read_reset=0;
   xc3_usleep(10000);
   if(!sw1_is_down)
   {
      if(read_reset)
      {
         Xil_ExceptionDisable();
         read_reset=0;
         char message[200];
         sprintf(message,"CPLD reset is still active after 100 ms!!! Check your board!!!");
         void print_hdmi_ln(int xpos, char *message, int line_inc);
         print_hdmi_ln(0,message,1);
         printf("\e[31m\e[103m%s\e[0m\n",message);
         mobotest(2); // try to program the CPLD
      }
      else
      {
         printf("CPLD reset released, ARM should be running now\n");
      }
   }
   DiscreteClear(REG0,FPGA_INT6); // set int6 to 0 (active high)

   for(int i=0;i<200;i++)
   {
      sw1_is_down|=!XGpioPs_ReadPin(&GpioPs, USER_SW1);
      xc3_usleep(10000);
   }

   mobotest(sw1_is_down);
   monitor_switch(1); // 1=RTG
   //   if(config.update_sd==YES)
//   Xil_DCacheDisable();
   Xil_DCacheEnable();
   update_sd();
   Xil_DCacheEnable();
   // Restore RTG CACHE Policy modified in mobotest
   if(config.boot_mode==CPU || config.boot_mode==MOBOCPU)
   {
      int ini;
      if(config.autoconfig_rtg==1)
         ini=config.autoconfig_ram?0x500:0x400;
      else
         ini=0x100;
      rtg_cache_policy_core0(ini,RTG_FB_CACHE_POLICY_FOR_060,RTG_SOFT3D_CACHE_POLICY_FOR_060);
      rtg_cache_policy_core0(((uintptr_t)RTG_BASE>>20)&0xFFF, RTG_FB_CACHE_POLICY_FOR_060, RTG_SOFT3D_CACHE_POLICY_FOR_060);
   }
   else
   {
      int ini=0x100;
      rtg_cache_policy_core0(ini,RTG_FB_CACHE_POLICY_FOR_EMU,RTG_SOFT3D_CACHE_POLICY_FOR_EMU);
      rtg_cache_policy_core0(((uintptr_t)RTG_BASE>>20)&0xFFF, RTG_FB_CACHE_POLICY_FOR_EMU, RTG_SOFT3D_CACHE_POLICY_FOR_EMU);
   }

   ACTIVITY_LED_ON; // ON
   //   int ret=0;
   //   int timer_counter_update_led=0;
   /*
   // Zturn Patch for Ateros phy
   Xil_Out32(0xE000A000 + 0x244,0x00080000);
   Xil_Out32(0xE000A000 + 0x248,0x00080000);
   Xil_Out32(0xE000A000 +   0xC,0xFFF70008);
    */

   debug_console_init();

   xadc_init();

   ethernet_init();
   PrintEthernetPLLFrequencies_z3660();
   ltc2990_init();
   //   lwip_init();

   shared->z3_enabled|=config.autoconfig_rtg?2:0;
   shared->z3_enabled|=config.autoconfig_ram?1:0;
   shared->z2_enabled|=!config.autoconfig_rtg && config.scsiboot?1:0;

   /* The kickstart / extended kickstart decision and the load_rom_addr /
    * load_ext_rom_addr assignments moved above, before the final FPGA_RESET pulse,
    * so that the FPGA latches the MAPROM enable bits. See there. */

#ifndef DISABLE_SCSI
   piscsi_init();
#endif
//#define DISABLE_FLOPPY
#ifndef DISABLE_FLOPPY
   pifloppy_init();
#endif
   /* STEP 3a: prepare the ADF disk menu. It starts with every slot unchecked
    * and nothing mounted -- on power-up the ADFs come from z3660cfg.txt and the
    * presets, and mounting is the user's job from the menu (AMIGA+F10). */
   adf_menu_set_hotkey_check(hk_key_is);
   adf_menu_init();
   Xil_L1DCacheFlush();
   Xil_L2CacheFlush();

#if !RIX_SELFTEST
   /* The self test used to be the only thing that switched the core on, so turning it off left
    * every application on the software renderer. Switch it on here instead: nothing has been
    * measured this boot, the drawing path itself will say if the core is not there. */
   rix3d_enable(1);
   printf("[RIX3D] 3D PATH: HARDWARE (RasterIX in the FPGA, self test off)\n");
#endif
#if RIX_SELFTEST
   /* Draws a triangle into the GPU pool and reads it back: validates the whole
    * RasterIX path (FIFO, command stream, setup, rasterizer, DDR writes) without
      touching anything the Amiga uses. See rtg/rix_selftest.h. */
   if (rix_selftest_run() != 0)
   {
      /* The core cannot be reached or cannot draw. Leave the 3D to the software
       * renderer instead of feeding a core that will never answer: a slow picture
       * is better than none. */
      rix3d_condemn();
      printf("[RIX3D] 3D PATH: SOFTWARE (self test failed, renderer is Wazp3D on the ARM)\n");
   }
   else
   {
      /* Unmistakable: this line only exists when the core is going to draw. */
      printf("[RIX3D] 3D PATH: HARDWARE (RasterIX in the FPGA)\n");
   }
#endif

   if(data3d==NULL)
   {
      uint32_t offset=0x10000000;
      if(config.autoconfig_rtg==1)
      {
         offset=config.autoconfig_ram?0x50000000:0x40000000;
      }
      data3d = (volatile struct Soft3DData*)((uintptr_t)Z3_SOFT3D_ADDR_DATA3D-(uintptr_t)RTG_BASE+offset);
   }


   PT_INIT(&pt_debug);
   PT_INIT(&pt_measures);
   PT_INIT(&pt_interrupt);

   ACTIVITY_LED_OFF; // OFF
//   DiscreteClear(REG0, FPGA_RESET);
   printf("[MAIN] About to call fpga_interrupt_connect with ipl=%d\n", INT_IPL_ON_THIS_CORE);
   #define isr_usb NULL
   fpga_interrupt_connect(isr_video, isr_audio_tx, isr_usb, INT_IPL_ON_THIS_CORE);
   printf("[MAIN] fpga_interrupt_connect completed\n");
   
   // Check USB interrupt status immediately after setup
//   check_usb_interrupt_status("After fpga_interrupt_connect");

   Enable_Abort_Interrutps();

   zz_usb_host_init();
   usb_status = 0;
   usb_read_write_num_blocks = 1;
   usb_read_pending = 0;
   usb_write_pending = 0;

   if(emu==1) // EMUs
   {
      configure_clk(config.cpufreq,1,1);
      audio_reset();

      printf("Starting CPU emulator on Core1\n");
      printf("Waiting ack from core1...\n");
      /* Which firmware Core 1 starts: always Z3660_emu (0x30000000, the only entry the boot path
       * accepts). In EMU68 mode it hands the core over to the Emu68 image the FSBL loaded at
       * 0x31000000, and this OCM word is what Core 1's bootrom jumps to. */
      {
         /* Core 1 always starts at Z3660_emu: that entry is the only one the boot path accepts
            (measured on the board), so Z3660_emu is the dispatcher - in EMU68 mode it hands the
            core over to the Emu68 image the FSBL left at 0x31000000. */
         uint32_t core1_entry = ARM1_BASEADDR;
         printf("Core1 entry point 0x%08lX (%s)\n", (unsigned long)core1_entry,
                config.boot_mode==EMU68 ? "Emu68" : "Z3660_emu");
         *(volatile uint32_t *)(AMR1_STARTADDR)=core1_entry;

         /* In EMU68 mode core 1 must run the Emu68 image, not this engine. Core 0 copies it into
            place before releasing core 1: the result is exactly the layout Emu68 ran with before
            (its own image at 0x30000000), with no handover between the two images - the handover
            is the part that never worked.

            The copy overwrites Z3660_emu in memory, which is fine: it is simply not started in
            this mode. It must happen before the cache flush below so core 1 sees it. */
         if (config.boot_mode == EMU68) {
            const uint32_t *src = (const uint32_t *)(uintptr_t)EMU68_STORED_AT;
            uint32_t *dst = (uint32_t *)(uintptr_t)ARM1_BASEADDR;
            uint32_t n = (EMU68_IMAGE_SIZE + 3u) / 4u;
            printf("Copying Emu68 from 0x%08lX to 0x%08lX (%lu bytes)\n",
                   (unsigned long)EMU68_STORED_AT, (unsigned long)ARM1_BASEADDR,
                   (unsigned long)(n * 4u));
            for (uint32_t i = 0; i < n; i++)
               dst[i] = src[i];
            printf("Emu68 copied; first word now %08lX (E59FB148 = its first instruction)\n",
                   (unsigned long)*(volatile uint32_t *)(uintptr_t)ARM1_BASEADDR);
         }
         Xil_DCacheFlush();
         Xil_ICacheInvalidate();
         __asm__("sev");
         shared->shared_data=1;
         /* Wait for the ack, but do not hang silently forever: after a few seconds report what
            can be seen from here and keep waiting. The bytes at the entry point MUST be the
            image's reset vector (Emu68: 00 40 0F E1 1F 04 04 E2) - all zeros means the FSBL
            never loaded it. OCM 0xFFFFE000 is Core 1's bootprog() progress marker. */
         {
            uint32_t spin = 0;
            while(shared->shared_data==1)
            {
               spin++;
               if (spin == 100000000u)
               {
                  /* The most valuable value first: reading the image bytes hangs/aborts this
                     core on the board (a byte read is all it takes), so nothing that must be
                     seen may come after it. */
                  printf("   core1 DDR marker (bootstrap/boot): %08lX\n",
                         (unsigned long)*(volatile uint32_t *)(0x31600000));
                  printf("   core1 progress marker (OCM): %08lX\n",
                         (unsigned long)*(volatile uint32_t *)(0xFFFFE000));
                  printf("   core1 boot step (b/swapped, B007B011=pre-cache B012=caches B014=map): "
                         "%08lX\n",
                         (unsigned long)__builtin_bswap32(*(volatile uint32_t *)(0x31600008)));
                  printf("   (DDR marker 0 = Emu68 never ran; B007B001 = _start entered, "
                         "B007B002 = bootstrap done, B007B003 = boot() reached)\n");
                  printf("** core1 has not acked yet (shared_data=%lu) **\n",
                         (unsigned long)shared->shared_data);
               }
            }
            printf("handoff trace (OCM): %08lX %08lX %08lX %08lX\n",
                   (unsigned long)*(volatile uint32_t *)(0xFFFFE100),
                   (unsigned long)*(volatile uint32_t *)(0xFFFFE104),
                   (unsigned long)*(volatile uint32_t *)(0xFFFFE108),
                   (unsigned long)*(volatile uint32_t *)(0xFFFFE10C));
            printf("core1 ack OK after %lu spins; progress marker %08lX, boot step %08lX\n",
                   (unsigned long)spin,
                   (unsigned long)*(volatile uint32_t *)(0xFFFFE000),
                   (unsigned long)__builtin_bswap32(*(volatile uint32_t *)(0x31600008)));

            /* The Amiga's reset is released HERE, before any sampling. This used to sit after the
               sampling loop below, which delayed it past core1's own ~15 s wait for the Amiga:
               core1 gave up, started the m68k against a machine still held in reset, and nothing
               ever appeared on screen. The release has to happen first, exactly as the original
               code had it; only then is it worth watching core1. */
            Xil_DCacheFlush();
            NBR_ARM(0);        // bus request
            eth_backlog_nag_counter_max = ETH_BACKLOG_NAG_COUNTER_MAX_EMU;
            CPLD_RESET_ARM(1); // CPLD RUN
            while(READ_NBG_ARM()!=0); // make sure that we have the bus control

            
         }
      }
      Xil_DCacheFlush();
      //   printf("[Core0] ACK OK\n");

      /* The bus request and the Amiga's reset release moved up, right after the ack: they must not
         wait behind the sampling loop. */
      PT_INIT(&pt_emulator);
      PT_INIT(&pt_emulator_reset);
      PT_INIT(&pt_ethernet);
      PT_INIT(&pt_usb);
      while(1)
      {
         {
            static int debug_thread_counter=0;
            debug_thread_counter++;
            if(debug_thread_counter==20)
            {
               debug_thread(&pt_debug);
               debug_thread_counter=0;
            }
         }
         measures_thread(&pt_measures);
         interrupt_thread(&pt_interrupt);
         key_trace_poll(); // STEP 2: trace the CIA bytes Core 1 serves (DEBUG KEY)

         emulator_thread(&pt_emulator);
         {
            static int reset_thread_counter=0;
            reset_thread_counter++;
            if(reset_thread_counter==40)
            {
               emulator_reset_thread(&pt_emulator_reset);
               reset_thread_counter=0;
            }
         }
         ethernet_thread(&pt_ethernet);
         usb_thread(&pt_usb);
         other_tasks();
         task_counter++;
      }

   }
// exclusive for real CPU (060 or Mother board CPU)
   PT_INIT(&pt_rtg);
   PT_INIT(&pt_ethernet);
   PT_INIT(&pt_usb);
   PT_INIT(&pt_reset);

   /*
   if(config.cpufreq <= 66)
   {
      arm_write_nowait(0xFEA00000,0); // write when CPLD_RESET = 0 => PCLK/BCLK = 2
   }
   else
   {
      arm_write_nowait(0xFE500000,0); // write when CPLD_RESET = 0 => PCLK/BCLK = 4
   }
    */
   configure_clk(config.cpufreq,1,0);

   flash_colors();

   xc3_usleep(10000);
   read_reset=0;
   
   // Check USB interrupt status BEFORE starting 060
//   check_usb_interrupt_status("Before 060 startup");
   
   core1_loader_init(emu==1);   // an emulator owns core 1
   CPLD_RESET_ARM(1); // CPLD RUN -> 060 RUN
   NBR_ARM(1);        // relinquish bus
   xc3_usleep(1000);
   printf("060 starting now...\n");
   
   // Wait a bit and check USB interrupt status AFTER starting 060
   xc3_usleep(10000); // Give 060 time to start
//   check_usb_interrupt_status("After 060 startup");
   while(1)
   {
      switch(state68k)
      {
      case M68K_RUNNING: {
         {
            static int debug_thread_counter=0;
            debug_thread_counter++;
            if(debug_thread_counter==20)
            {
               debug_thread(&pt_debug);
               debug_thread_counter=0;
            }
         }
         measures_thread(&pt_measures);
         interrupt_thread(&pt_interrupt);

         /* The real 68k needs this too, and it was missing: key_trace_poll() lived only
          * in the emulator's loop, so with the 060 running nothing ever looked at the
          * keyboard -- DKEY was a switch with nobody reading it. The whole key path
          * (this trace, the hotkey, the ADF menu) was EMU-only because of it.
          *
          * In this mode the shared FIFO stays empty (Core 1 is not emulating, so
          * nothing fills it) and the probe at the top of key_trace_poll() is the only
          * thing that does anything -- which is exactly what we want here: it reads
          * the CIA-A snoop straight out of the FPGA (s00[0x24]/s00[0x28]).
          *
          * Cost: one AXI read per main-loop turn while DEBUG KEY is on. Fine for a
          * trace; when this becomes the real path, read the register from a slower
          * thread instead. */
         key_trace_poll();

         rtg_thread(&pt_rtg);
         {
            static int reset_thread_counter=0;
            reset_thread_counter++;
            if(reset_thread_counter==40)
            {
               realcpu_reset_thread(&pt_reset);
               reset_thread_counter=0;
            }
         }
         ethernet_thread(&pt_ethernet);
         usb_thread(&pt_usb);
         {
            static int core1_loader_counter=0;
            if(++core1_loader_counter==40)
            {
               core1_loader_poll();
               core1_loader_counter=0;
            }
         }
         other_tasks();
         task_counter++;
         break;
      }
      case M68K_RESET: {
         int long_reset=0;
         while(XGpioPs_ReadPin(&GpioPs, n040RSTI)==0)
         {
            reset_run(env_file_vars_temp[preset_selected].boot_mode,reset_time_counter,reset_time_counter_max,long_reset);
            reset_time_counter++;
            if(reset_time_counter==60) // 60 -> 1 sec
               no_init=1;
            if(reset_time_counter==reset_time_counter_max) // 60 -> reset_run waits for vblank;
            {
               reset_time_counter=0;
               //               no_init=1;
               if(long_reset==0)
               {
                  long_reset=1;
                  reset_time_counter_max=60*4; // 4 seconds
                  env_file_vars_temp[preset_selected].boot_mode++;
                  if(env_file_vars_temp[preset_selected].boot_mode>=BOOTMODE_NUM)
                     env_file_vars_temp[preset_selected].boot_mode=0;
                  write_env_files(&env_file_vars_temp[preset_selected]);
                  for(int i=0;i<env_file_vars_temp[preset_selected].boot_mode+1;i++)
                  {
                     DiscreteSet(REG0,FPGA_BP); // beep
                     xc3_usleep(10000);
                     DiscreteClear(REG0,FPGA_BP);
                     xc3_usleep(100000);
                  }
               }
               else // long_reset==1
               {
                  printf("Long x2 Reset detected. Deleting env files and Hard reboot...\n");
                  delete_env_files();
                  for(int i=0;i<5+1;i++)
                  {
                     DiscreteSet(REG0,FPGA_BP); // beep
                     xc3_usleep(10000);
                     DiscreteClear(REG0,FPGA_BP);
                     xc3_usleep(100000);
                  }
                  DiscreteSet(REG0,FPGA_BP); // beep
                  xc3_usleep(30000);
                  DiscreteClear(REG0,FPGA_BP);
                  hard_reboot(); //
               }
            }
         }
#ifndef NO_ARM_RESET_ON_AMIGA_RESET
         //         audio_set_interrupt_enabled(0);
         //         CPLD_RESET_ARM(0);
         hard_reboot(); //
#else
         printf("Reset inactive (UP)...\n");
         if(long_reset)
         {
            printf("Long Reset detected. Hard reboot...\n");
            hard_reboot();
         }

         //         piscsi_init();
         state68k=M68K_RUNNING;
         //         flash_colors();
         video_reset();
         audio_reset();
#endif
         break;
      }
      }
   }
   cleanup_platform();
   return(0);
}
