/*
sc Page.c LINK LIB lib:reaction.lib NOSTACKCHECK
quit
*/

//#define UAETEST
#define CPU_FREQ_STEP 5
#define CPU_FREQ_THRESHOLD 3
//#define CPU_FREQ_STEP 50
//#define CPU_FREQ_THRESHOLD 25

#define Z3660_ZTOP_VERSION_MAJOR "Z3660 ZTop 1.03"
#define Z3660_ZTOP_VERSION_MINOR 21 // BETA number (0 = full version, no beta)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <exec/types.h>
#include <exec/memory.h>
#include <libraries/gadtools.h>
#include <pragmas/gadtools_pragmas.h>
#include <intuition/intuition.h>
#include <intuition/gadgetclass.h>
#include <graphics/gfxbase.h>
#include <graphics/text.h>
#include <graphics/gfxmacros.h>
#include <utility/tagitem.h>
#include <workbench/startup.h>
#include <workbench/workbench.h>

#include <clib/alib_protos.h>
#include <clib/reaction_lib_protos.h>

#include <clib/intuition_protos.h>
#include <clib/graphics_protos.h>
#include <clib/exec_protos.h>
#include <clib/dos_protos.h>
#include <clib/utility_protos.h>
#include <clib/wb_protos.h>
#include <clib/icon_protos.h>
#include <clib/clicktab_protos.h>
#include <clib/label_protos.h>
#include <clib/layout_protos.h>
#include <clib/listbrowser_protos.h>
#include <clib/string_protos.h>
#include <clib/window_protos.h>
#include <clib/expansion_protos.h>

#include <reaction/reaction.h>
#include <reaction/reaction_macros.h>
#include <gadgets/clicktab.h>
#include <images/label.h>
#include <gadgets/layout.h>
#include <gadgets/listbrowser.h>
#include <classes/window.h>

#include <pragmas/clicktab_pragmas.h>
#include <pragmas/label_pragmas.h>
#include <pragmas/layout_pragmas.h>
#include <pragmas/listbrowser_pragmas.h>
#include <pragmas/string_pragmas.h>
#include <pragmas/window_pragmas.h>

#include <gadgets/checkbox.h>
#include <proto/checkbox.h>

#include <gadgets/slider.h>
#include <proto/slider.h>

#include <gadgets/space.h>
#include <proto/space.h>

#include <gadgets/chooser.h>
#include <proto/chooser.h>

#include <gadgets/button.h>
#include <proto/button.h>

#include <images/bevel.h>

#include <stdio.h>
#include <stdlib.h>

#include "../common/z3660_regs.h"
#include "ztop_core/ztop_cfg.h"
#include "ztop_core/ztop_nav.h"
#include <string.h>

void refresh_zz_info(struct Window *win);

enum { MAC_STR_LEN = 18 };

#define SPACE LAYOUT_AddChild, SpaceObject, End

IMPORT struct Library *ButtonBase,
                      *CheckBoxBase,
                      *SliderBase,
                      *ClickTabBase,
                      *LabelBase,
                      *LayoutBase,
                      *ListBrowserBase,
                      *StringBase,
                      *WindowBase,
                      *GadToolsBase;

/* Global library bases required by reaction.lib (GetAttrsA/SetAttrsA and the
 * class helpers reference these symbols directly: they do
 * movea.l _UtilityBase,a6 / _IntuitionBase,a6). Without them the attribute
 * calls jump through a NULL base and return garbage.
 *
 * DEFINITION, not IMPORT: `IMPORT` expands to `extern` in exec/types.h, so it
 * only DECLARES the symbol. reaction.lib references _GfxBase/_IntuitionBase/
 * _UtilityBase but does not define them either (verified with nm over the
 * library objects), so with IMPORT nobody defined them, the linker resolved
 * them to 0 and every GetAttrsA() from reaction.lib jumped through a NULL base:
 * a silent no-op. SetAttrs happened to work (different path) but GetAttrs never
 * wrote its destination, so zz_fill_cfg() silently kept the defaults. */
struct IntuitionBase *IntuitionBase = NULL;
struct Library       *UtilityBase   = NULL;
struct GfxBase       *GfxBase       = NULL;

struct Library* ExpansionBase;

struct List dlist;
struct List *kickstarts_list;
struct List *ext_kickstarts_list;
struct List *scsis_list;
int scsi[7]={0,0,0,0,0,0,0};
struct List *adfs_list;
int adf[8]={0,0,0,0,0,0,0,0};

/* Timing frequency selector (50..120 MHz) -> cd[] index 0..14. */
struct List *timing_freqs_list;
int timing_freq_index = 0;
/* Timings Apply button enabled flag: mirrors the ARM apply_timings_button_enabled
 * (set by ztop_timings_recompute; a disabled button must not run its action). */
int apply_timings_button_enabled = 1;
/* Info: boot screen resolution / arm frequency chooser lists. */
struct List *screen_res_list;
struct List *arm_freq_list;
int screen_res_index = 0;
int arm_freq_index = 0;
int doubled_cursor_enabled = 0;

struct ConfigDev* zz_cd;
volatile UBYTE* zz_regs;

char txt_buf[64];
char window_title[64]="";

static BPTR ztop_log_fh = (BPTR)0;
/* #define DEBUG_ZTOP_LOG  (enable only for debugging) */
#ifdef DEBUG_ZTOP_LOG
#define ZTOP_LOG_PATH "Almacen:ZTop-gcc.log"

static void ztop_log_open(void)
{
   /* Recreate the log at startup. */
   ztop_log_fh = Open((STRPTR)ZTOP_LOG_PATH, MODE_NEWFILE);
   if (ztop_log_fh)
      Close(ztop_log_fh);
   ztop_log_fh = (BPTR)0;
}

static void ztop_log(const char *msg)
{
   /* Open-append-write-CLOSE per message: Flush() alone does not guarantee the
    * bytes reach the disk (handler cache), and we need them on disk before the
    * firmware resets the machine. Close() forces the write-through. */
   BPTR fh;
   if (!msg)
      return;
   fh = Open((STRPTR)ZTOP_LOG_PATH, MODE_READWRITE);
   if (!fh)
      return;
   Seek(fh, 0, OFFSET_END);
   FPuts(fh, (STRPTR)msg);
   FPuts(fh, (STRPTR)"\n");
   Close(fh);
}

static void ztop_log_close(void)
{
   ztop_log_fh = (BPTR)0;
}

static void ztop_log_ptr(const char *name, const void *ptr)
{
   char line[96];

   if (!name)
      return;
   snprintf(line, sizeof(line), "%s=%08lx", name, (ULONG)ptr);
   ztop_log(line);
}
#else
static void ztop_log_open(void) {}
static void ztop_log(const char *msg) {}
static void ztop_log_close(void) {}
static void ztop_log_ptr(const char *name, const void *ptr) {}
#endif

/* Send a string to the ARM debug console through REG_ZZ_DEBUG: the firmware sees
 * the register write and prints the pointed-to Amiga memory on its console.
 * This is the only debug channel that survives the hard_reboot the Apply buttons
 * trigger (a disk log stays in the handler's cache, RAM: is wiped by the reset).
 * Works without opening anything on disk, which also keeps it AmigaOS-toolchain
 * safe while debugging. Disabled unless DEBUG_ZTOP_DSTR is defined: the call
 * sites stay in the code (no-op) so they are ready to re-enable by flipping the
 * define. */
/* #define DEBUG_ZTOP_DSTR  (uncomment only for debugging) */
#ifdef DEBUG_ZTOP_DSTR
static void dstr(const char *msg)
{
   static char arm_message[160];
   char *p = arm_message;
   int n = 0;
   static int initialized = 0;
   ULONG msg_len;

   if (!initialized) {
      /* Magic the firmware uses to bring its debug channel up. */
      *((volatile uint32_t *)(zz_regs + REG_ZZ_DEBUG)) = 0xDB600001;
      initialized = 1;
   }
   if (msg != NULL)
      while (*msg && n < (int)sizeof(arm_message) - 2) { *p++ = *msg++; n++; }
   *p++ = 0;

   /* The ARM must see the bytes in memory: flush the cache over the buffer. */
   msg_len = (ULONG)(p - arm_message);
   CachePreDMA((APTR)arm_message, &msg_len, 0);
   *((volatile uint32_t *)(zz_regs + REG_ZZ_DEBUG)) = (ULONG)arm_message;
   CachePostDMA((APTR)arm_message, &msg_len, 0);
}
#else
static void dstr(const char *msg) { (void)msg; }
#endif

#define INFO_STR_WIDTH 60
#define PRESET_STR_WIDTH 50

enum
{
   GID_MAIN=0,
   GID_CLICKTAB,
   GID_PAGE,

   GID_ALIGN1,
   GID_ALIGN2_1,
   GID_ALIGN2_2,
   GID_ALIGN3_1,
   GID_ALIGN3_2,
   GID_ALIGN3_3,
   GID_ALIGN4_1,
   GID_ALIGN4_2,
   GID_ALIGN4_3,
   GID_ALIGN5,
   GID_ALIGN6_1,
   GID_ALIGN6_2,
   GID_ALIGN6_3,

   GID_PAGELAY1,
   GID_PAGELAY2,
   GID_PAGELAY3,
   GID_PAGELAY4,
   GID_PAGELAY5,
   GID_PAGELAY6,
   GID_PAGELAY_TIMINGS,

   GID_INFO_CPU_FREQ,
   GID_INFO_FWVER,
   GID_INFO_TEMP,
   GID_INFO_VAUX,
   GID_INFO_VINT,
   GID_INFO_LTC_TEMP,
   GID_INFO_LTC_V1,
   GID_INFO_LTC_V2,
   GID_INFO_LTC_060_TEMP,
   GID_INFO_BTN_HARDREBOOT,
   GID_INFO_BTN_TEST,
   GID_INFO_BTN_REFRESH,
   GID_INFO_JIT,
   GID_INFO_LPF,
   GID_INFO_MON_SWITCH_CTS,
   GID_INFO_MON_SWITCH_SEL,
   GID_INFO_CTS_ACT_LEVEL,
   GID_INFO_SEL_ACT_LEVEL,
   GID_INFO_BOOTSCREEN_RES,
   GID_INFO_DOUBLED_CURSOR,
   GID_INFO_ARM_FREQ,
   GID_INFO_BTN_APPLY_INFO,

   GID_BOOT_CPU_FREQ,
   GID_BOOT_LIST_BOOTMODE,
   GID_BOOT_SCSIBOOT,
   GID_BOOT_ENABLETEST,
   GID_CPURAM_ENABLE,
   GID_MOUNT_SD_0x76,
   GID_MOUNT_SD_ROOT,
   GID_BOOT_AUTOCONFIG_RAM,
   GID_BOOT_AUTOCONFIG_RTG,
   GID_BOOT_LIST_KICKSTART,
   GID_BOOT_LIST_EXT_KICKSTART,
   GID_BOOT_BTN_APPLY_BOOTMODE,
   GID_BOOT_BTN_APPLY_ALL,

   GID_SCSI0,
   GID_SCSI1,
   GID_SCSI2,
   GID_SCSI3,
   GID_SCSI4,
   GID_SCSI5,
   GID_SCSI6,
   GID_SCSI_BTN_APPLY_SCSI,
   GID_SCSI_BTN_APPLY_ALL,

   GID_ADF0,
   GID_ADF1,
   GID_ADF2,
   GID_ADF3,
   GID_ADF4,
   GID_ADF5,
   GID_ADF6,
   GID_ADF7,
   GID_ADF_BTN_APPLY_ADF,
   GID_ADF_BTN_APPLY_ALL,

   GID_MISC_MAC,
   GID_MISC_BPTON,
   GID_MISC_BPTOFF,
   GID_MISC_BTN_APPLY_MISC,
   GID_MISC_BTN_APPLY_ALL,


   GID_PRESET0,
   GID_PRESET1,
   GID_PRESET2,
   GID_PRESET3,
   GID_PRESET4,
   GID_PRESET5,
   GID_PRESET6,
   GID_PRESET7,
   GID_PRESET8,
   GID_PRESET_CB0,
   GID_PRESET_CB1,
   GID_PRESET_CB2,
   GID_PRESET_CB3,
   GID_PRESET_CB4,
   GID_PRESET_CB5,
   GID_PRESET_CB6,
   GID_PRESET_CB7,
   GID_PRESET_CB8,
   GID_PRESET_BTN_APPLY_PRESET,
   GID_PRESET_BTN_DELETE_PRESET,
   GID_PRESET_BTN_APPLY_ALL,

   GID_TIMING_INDEX,
   GID_TIMING_FREQ,
   GID_TIMING_M,
   GID_TIMING_D,
   GID_TIMING_BASE,
   GID_TIMING_PHASE_0,
   GID_TIMING_PHASE_1,
   GID_TIMING_PHASE_2,
   GID_TIMING_PHASE_3,
   GID_TIMING_PHASE_4,
   GID_TIMING_PHASE_5,
   GID_TIMING_NS_0,
   GID_TIMING_NS_1,
   GID_TIMING_NS_2,
   GID_TIMING_NS_3,
   GID_TIMING_NS_4,
   GID_TIMING_DIV_0,
   GID_TIMING_DIV_1,
   GID_TIMING_DIV_2,
   GID_TIMING_DIV_3,
   GID_TIMING_DIV_4,
   GID_TIMING_MHZ_0,
   GID_TIMING_MHZ_1,
   GID_TIMING_MHZ_2,
   GID_TIMING_MHZ_3,
   GID_TIMING_MHZ_4,
   GID_TIMING_BTN_APPLY,
   GID_TIMING_BTN_APPLY_ALL,

   GID_LAST
};
#define REFRESH_COUNT 18
int table_refresh[REFRESH_COUNT]={
   GID_INFO_CPU_FREQ,
   GID_INFO_FWVER,
   GID_INFO_TEMP,
   GID_INFO_VAUX,
   GID_INFO_VINT,
   GID_INFO_LTC_TEMP,
   GID_INFO_LTC_V1,
   GID_INFO_LTC_V2,
   GID_INFO_LTC_060_TEMP,
   GID_INFO_JIT,
   GID_INFO_LPF,
   GID_INFO_MON_SWITCH_CTS,
   GID_INFO_MON_SWITCH_SEL,
   GID_INFO_CTS_ACT_LEVEL,
   GID_INFO_SEL_ACT_LEVEL,
   /* The three Info choosers/flags need the repaint too: without it they keep
    * the item 0 painted at open (the value IS set with SetAttrs, but the widget
    * is not redrawn until something else forces it - moving the window or
    * switching tab). That was the "always 800x600 / 667 on open" bug. */
   GID_INFO_BOOTSCREEN_RES,
   GID_INFO_ARM_FREQ,
   GID_INFO_DOUBLED_CURSOR,
};
struct Gadget *gadgets[GID_LAST];

enum
{
   WID_MAIN=0,
   WID_LAST
};
struct Window *windows[WID_LAST];

enum
{
   OID_MAIN=0,
   OID_LAST
};

enum {
   MOBOCPU,
   CPU,
   MUSASHI,
   UAE_030,
   UAEJIT_030,
   UAE_040,
   UAEJIT_040,
   EMU68,              // index-aligned with the firmware BOOTMODE enums; append-only
   NUM_BOOTMODES
};
char bootmode_names[NUM_BOOTMODES][25]={
// "XXXXXXXXXXXXXXXXXXX",
   "Mother Board CPU",
   "060 real CPU    ",
   "030 MUSASHI emu ",
   "030 UAE emu     ",
   "030 UAE JIT emu ",
   "040 UAE emu     ",
   "040 UAE JIT emu ",
   "Emu68 68k JIT   ",
};

#define KS_CHARS "012345678901234567890123456789"
/* These catalogs are filled at startup by the load loops (x[i][j]=...), so the
 * elements must point at WRITABLE storage. They used to be arrays of pointers to
 * string literals; writing through them scribbled on the literals (SCSI's and
 * ADF's literals are identical and adjacent, so they corrupted each other ->
 * crossed labels between the SCSI and ADF tabs). Each element now points to its
 * own buffer, seeded with the placeholder label below. */
#define CATALOG_LEN 128

/* ⚠ MUST MATCH ADF_MAX / ADF_PATH_MAX / HDF_MAX / HDF_PATH_MAX in the firmware
 * (config_file.h). The drivers repo does not include that header, so they cannot be
 * shared: if the numbers change there, change them here too. A mismatch means the
 * Amiga ZTop reads the wrong list. */
#define ADF_MAX       32
#define ADF_PATH_MAX  128
#define HDF_MAX       32
#define HDF_PATH_MAX  128
#define KICK_MAX      32
#define KICK_PATH_MAX 150

char kickstarts_buf[KICK_MAX+1][CATALOG_LEN];
char *kickstarts[KICK_MAX+2];
char ext_kickstarts_buf[KICK_MAX+1][CATALOG_LEN];
char *ext_kickstarts[KICK_MAX+2];
char scsis_buf[HDF_MAX+1][CATALOG_LEN];
char *scsis[HDF_MAX+2];
char adfs_buf[ADF_MAX+1][CATALOG_LEN];
char *adfs[ADF_MAX+2];
char presets_buf[8][CATALOG_LEN];
char *presets[9];

/* Edit buffers for the string gadgets.
 *
 * On OS3.2 reaction.library's GetAttr(obj, STRINGA_TextVal, &ptr) hands back an
 * unstable pointer: reading it in the GADGETUP of the box just edited happens to
 * work, but any other time it returns garbage (GA_ID, CHOOSER_Selected,
 * CHECKBOX_Checked, SLIDER_Level all read fine -- only the text does not). The
 * RKM documents the reliable way to read a string gadget: give it your own
 * Buffer, "the input buffer is where data typed into the gadget is placed by
 * Intuition; the program can examine this buffer at any time". So every editable
 * string gadget gets its own STRINGA_Buffer and the code reads these buffers. */
char mac_buf[MAC_STR_LEN];
char tim_m_buf[16], tim_d_buf[16];
char tim_phase_buf[6][16], tim_div_buf[5][16];
char tim_ns_buf[5][16], tim_mhz_buf[5][16];
char tim_base_buf[32];

static void init_catalog(char *buf, char **ptrs, int n, const char *const *seeds)
{
   int i;
   for (i = 0; i < n; i++) {
      ptrs[i] = buf + (size_t)i * CATALOG_LEN;
      if (seeds[i]) { strncpy(ptrs[i], seeds[i], CATALOG_LEN - 1); ptrs[i][CATALOG_LEN - 1] = 0; }
      else ptrs[i][0] = 0;
   }
   ptrs[n] = NULL;
}
void init_catalogs(void)
{
   static const char *const ks_seed[KICK_MAX+1] = {
      "0" KS_CHARS "\0" KS_CHARS KS_CHARS, "1" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "2" KS_CHARS "\0" KS_CHARS KS_CHARS, "3" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "4" KS_CHARS "\0" KS_CHARS KS_CHARS, "5" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "6" KS_CHARS "\0" KS_CHARS KS_CHARS, "7" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "8" KS_CHARS "\0" KS_CHARS KS_CHARS, "9" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "10" KS_CHARS "\0" KS_CHARS KS_CHARS, "11" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "12" KS_CHARS "\0" KS_CHARS KS_CHARS, "13" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "14" KS_CHARS "\0" KS_CHARS KS_CHARS, "15" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "16" KS_CHARS "\0" KS_CHARS KS_CHARS, "17" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "18" KS_CHARS "\0" KS_CHARS KS_CHARS, "19" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "20" KS_CHARS "\0" KS_CHARS KS_CHARS, "21" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "22" KS_CHARS "\0" KS_CHARS KS_CHARS, "23" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "24" KS_CHARS "\0" KS_CHARS KS_CHARS, "25" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "26" KS_CHARS "\0" KS_CHARS KS_CHARS, "27" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "28" KS_CHARS "\0" KS_CHARS KS_CHARS, "29" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "30" KS_CHARS "\0" KS_CHARS KS_CHARS, "31" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "32" KS_CHARS "\0" KS_CHARS KS_CHARS, };
   static const char *const eks_seed[KICK_MAX+1] = {
      "00" KS_CHARS "\0" KS_CHARS KS_CHARS, "01" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "02" KS_CHARS "\0" KS_CHARS KS_CHARS, "03" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "04" KS_CHARS "\0" KS_CHARS KS_CHARS, "05" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "06" KS_CHARS "\0" KS_CHARS KS_CHARS, "07" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "08" KS_CHARS "\0" KS_CHARS KS_CHARS, "09" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "10" KS_CHARS "\0" KS_CHARS KS_CHARS, "11" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "12" KS_CHARS "\0" KS_CHARS KS_CHARS, "13" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "14" KS_CHARS "\0" KS_CHARS KS_CHARS, "15" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "16" KS_CHARS "\0" KS_CHARS KS_CHARS, "17" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "18" KS_CHARS "\0" KS_CHARS KS_CHARS, "19" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "20" KS_CHARS "\0" KS_CHARS KS_CHARS, "21" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "22" KS_CHARS "\0" KS_CHARS KS_CHARS, "23" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "24" KS_CHARS "\0" KS_CHARS KS_CHARS, "25" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "26" KS_CHARS "\0" KS_CHARS KS_CHARS, "27" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "28" KS_CHARS "\0" KS_CHARS KS_CHARS, "29" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "30" KS_CHARS "\0" KS_CHARS KS_CHARS, "31" KS_CHARS "\0" KS_CHARS KS_CHARS,
      "32" KS_CHARS "\0" KS_CHARS KS_CHARS, };
#define SCSI_CHARS "012345678901234567890123456789"
   static const char *const scsi_seed[HDF_MAX+1] = {
      "Disabled" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      " 0" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, " 1" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      " 2" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, " 3" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      " 4" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, " 5" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      " 6" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, " 7" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      " 8" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, " 9" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "10" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "11" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "12" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "13" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "14" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "15" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "16" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "17" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "18" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "19" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "20" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "21" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "22" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "23" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "24" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "25" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "26" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "27" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "28" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "29" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS,
      "30" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, "31" SCSI_CHARS "\0" SCSI_CHARS SCSI_CHARS, };
#define ADF_CHARS "012345678901234567890123456789"
   static const char *const adf_seed[ADF_MAX+1] = {
      "Disabled" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      " 0" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, " 1" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      " 2" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, " 3" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      " 4" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, " 5" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      " 6" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, " 7" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      " 8" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, " 9" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      "10" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, "11" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      "12" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, "13" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      "14" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, "15" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      "16" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, "17" ADF_CHARS "\0" ADF_CHARS ADF_CHARS,
      "18" ADF_CHARS "\0" ADF_CHARS ADF_CHARS, "19" ADF_CHARS "\0" ADF_CHARS ADF_CHARS };
#define PRESET_CHARS "012345678901234567890123456789"
   static const char *const preset_seed[8] = {
      " 0 " PRESET_CHARS, " 1 " PRESET_CHARS, " 2 " PRESET_CHARS, " 3 " PRESET_CHARS,
      " 4 " PRESET_CHARS, " 5 " PRESET_CHARS, " 6 " PRESET_CHARS, " 7 " PRESET_CHARS };

   init_catalog(&kickstarts_buf[0][0], kickstarts, KICK_MAX+1, ks_seed);
   init_catalog(&ext_kickstarts_buf[0][0], ext_kickstarts, KICK_MAX+1, eks_seed);
   init_catalog(&scsis_buf[0][0], scsis, HDF_MAX+1, scsi_seed);
   init_catalog(&adfs_buf[0][0], adfs, ADF_MAX+1, adf_seed);
   init_catalog(&presets_buf[0][0], presets, 8, preset_seed);
}

char *timing_freqs[] = {
   " 50 MHz",
   " 55 MHz",
   " 60 MHz",
   " 65 MHz",
   " 70 MHz",
   " 75 MHz",
   " 80 MHz",
   " 85 MHz",
   " 90 MHz",
   " 95 MHz",
   "100 MHz",
   "105 MHz",
   "110 MHz",
   "115 MHz",
   "120 MHz",
   NULL
};
#define NUM_TIMING_FREQS 15
char *screen_res_names[] = {
   "800x600",
   "1280x720",
   "1920x1080",
   NULL
};
#define NUM_SCREEN_RES 3
char *arm_freq_names[] = {
   "667",
   "767",
   "867",
   "900",
   "933",
   "967",
   "1000",
   "1033",
   "1067",
   "1100",
   "1133",
   "1167",
   "1200",
   "1233",
   "1267",
   "1300",
   NULL
};
#define NUM_ARM_FREQS 16
#define PRESET_CHARS "012345678901234567890123456789"
char *presets[] = {
   " 0 " PRESET_CHARS,
   " 1 " PRESET_CHARS,
   " 2 " PRESET_CHARS,
   " 3 " PRESET_CHARS,
   " 4 " PRESET_CHARS,
   " 5 " PRESET_CHARS,
   " 6 " PRESET_CHARS,
   " 7 " PRESET_CHARS,
   NULL
};

struct NewMenu mainmenu[] =
{
   { NM_TITLE, "Project " , 0  , 0, 0, 0},
   { NM_ITEM , "About..." , "?", 0, 0, 0},
   { NM_ITEM , NM_BARLABEL, 0  , 0, 0, 0},
   { NM_ITEM , "Quit..."  , "Q", 0, 0, 0},
   { NM_END  , ""         , 0  , 0, 0, 0}
};
/* Try opening the class library from a number of common places */
struct Library *openclass (STRPTR name, ULONG version)
{
 // struct ExecBase *SysBase = (*((struct ExecBase **) 4));
    struct Library *retval;
    UBYTE buffer[256];

    if ((retval = OpenLibrary (name, version)) == NULL)
    {
      snprintf(buffer, sizeof(buffer), ":classes/%s", name);
      if ((retval = OpenLibrary (buffer, version)) == NULL)
      {
          snprintf(buffer, sizeof(buffer), "classes/%s", name);
          retval = OpenLibrary (buffer, version);
      }
    }
    return retval;
}

static int ensure_reaction_bases(void)
{
   if (!ButtonBase)
      ButtonBase = openclass((STRPTR)"gadgets/button.gadget", 0);
   if (!CheckBoxBase)
      CheckBoxBase = openclass((STRPTR)"gadgets/checkbox.gadget", 0);
   if (!ChooserBase)
      ChooserBase = openclass((STRPTR)"gadgets/chooser.gadget", 0);
   if (!SliderBase)
      SliderBase = openclass((STRPTR)"gadgets/slider.gadget", 0);
   if (!ClickTabBase)
      ClickTabBase = openclass((STRPTR)"gadgets/clicktab.gadget", 0);
   if (!LabelBase)
      LabelBase = openclass((STRPTR)"images/label.image", 0);
   if (!LayoutBase)
      LayoutBase = openclass((STRPTR)"gadgets/layout.gadget", 0);
   if (!ListBrowserBase)
      ListBrowserBase = openclass((STRPTR)"gadgets/listbrowser.gadget", 0);
   if (!StringBase)
      StringBase = openclass((STRPTR)"gadgets/string.gadget", 0);
   if (!SpaceBase)
      SpaceBase = openclass((STRPTR)"gadgets/space.gadget", 0);
   if (!WindowBase)
      WindowBase = openclass((STRPTR)"window.class", 0);

   return ButtonBase && CheckBoxBase && ChooserBase && SliderBase &&
          ClickTabBase && LabelBase && LayoutBase && ListBrowserBase &&
          StringBase && SpaceBase && WindowBase;
}

void errorMessage(char* error)
{
   if (error) printf("Error: %s\n", error);
}
void Pop(char *fmt)
{
   if (!IntuitionBase) return;
   {
      struct EasyStruct es;

      es.es_StructSize = sizeof(struct EasyStruct);
      es.es_Flags = 0ul;
      es.es_Title = "Z3660 ZTop";
      es.es_TextFormat = (UBYTE *)fmt;
      es.es_GadgetFormat = "Ok";

      EasyRequestArgs(NULL, &es, NULL, NULL);
   }
}

uint32_t zz_get_reg(uint32_t offset)
{
   return *((volatile uint32_t*)(zz_regs+offset));
}

void zz_set_reg(uint32_t offset, uint32_t value)
{
   *((volatile uint32_t*)(zz_regs+offset)) = value;
}

double zz_get_temperature(void)
{
   double temp = (double)(zz_get_reg(REG_ZZ_TEMPERATURE));
   return temp*0.100;
}

double zz_get_voltage_aux(void)
{
   double vaux = (double)(zz_get_reg(REG_ZZ_VOLTAGE_AUX));
   return vaux*0.010;
}

double zz_get_voltage_int(void)
{
   double vint = (double)(zz_get_reg(REG_ZZ_VOLTAGE_INT));
   return vint*0.010;
}
double zz_get_ltc_temperature(void)
{
   double ltc_temp = (double)(zz_get_reg(REG_ZZ_LTC_TEMP));
   return ltc_temp*0.010;
}
double zz_get_ltc_v1(void)
{
   double ltc_v1 = (double)(zz_get_reg(REG_ZZ_LTC_V1));
   return ltc_v1*0.010;
}
double zz_get_ltc_v2(void)
{
   double ltc_v2 = (double)(zz_get_reg(REG_ZZ_LTC_V2));
   return ltc_v2*0.010;
}
double zz_get_ltc_060_temperature(void)
{
   double ltc_060_temp = (double)(zz_get_reg(REG_ZZ_LTC_060_TEMP));
   return ltc_060_temp*0.010;
}

uint32_t zz_get_jit_enable(void)
{
   return zz_get_reg(REG_ZZ_JIT_ENABLE);
}

uint32_t zz_get_scsiboot_enable(void)
{
   return zz_get_reg(REG_ZZ_SCSIBOOT_EN);
}

uint32_t zz_get_test_enable(void)
{
   return zz_get_reg(REG_ZZ_TEST_ENABLE);
}

uint32_t zz_get_cpuram_enable(void)
{
   return zz_get_reg(REG_ZZ_CPU_RAM_EN);
}

uint32_t zz_get_mount_sd_0x76(void)
{
   return zz_get_reg(REG_ZZ_MOUNT_SD_0x76);
}

uint32_t zz_get_mount_sd_root(void)
{
   return zz_get_reg(REG_ZZ_MOUNT_SD_ROOT);
}
uint32_t get_monitor_switch(void)
{
   uint32_t monitor_switch=0;
   int temp;
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_INFO_MON_SWITCH_CTS], (ULONG *)&temp);
   monitor_switch|=temp?0x01:0;
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_INFO_MON_SWITCH_SEL], (ULONG *)&temp);
   monitor_switch|=temp?0x02:0;
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_INFO_CTS_ACT_LEVEL], (ULONG *)&temp);
   monitor_switch|=temp?0x10:0;
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_INFO_SEL_ACT_LEVEL], (ULONG *)&temp);
   monitor_switch|=temp?0x20:0;
   return(monitor_switch);
}
uint32_t zz_get_monitor_switch(void)
{
   return zz_get_reg(REG_ZZ_MONITOR_SWITCH);
}

uint32_t zz_get_autoconfig_ram_enable(void)
{
   return zz_get_reg(REG_ZZ_AUTOC_RAM_EN);
}

uint32_t zz_get_autoconfig_rtg_enable(void)
{
   return zz_get_reg(REG_ZZ_AUTOC_RTG_EN);
}

uint32_t zz_get_emulation_used(void)
{
   return zz_get_reg(REG_ZZ_EMULATION_USED);
}
/* ax is always present :)
uint32_t zz_get_ax_present(void)
{
   return zz_get_reg(REG_ZZ_AUDIO_CONFIG);
}
*/
uint32_t zz_get_cpu_freq(void)
{
   return    zz_get_reg(REG_ZZ_CPU_FREQ);
}

uint32_t zz_get_selected_bootmode(void)
{
   return zz_get_reg(REG_ZZ_BOOTMODE);
}
/* ARM frequency chooser index (enum ARM_FREQUENCY: 0=667 .. 15=1300). The
 * firmware seeds REG_ZZ_ARM_FREQ from the config; the ARM app writes it. */
uint32_t zz_get_arm_freq(void)
{
   return zz_get_reg(REG_ZZ_ARM_FREQ);
}
/* Timing frequency chooser index (cd[] entry). The firmware seeds it from
 * get_clock_index(config.cpufreq) and re-seeds on every index write. */
uint32_t zz_get_timing_index(void)
{
   return zz_get_reg(REG_ZZ_TIMING_INDEX);
}
uint32_t zz_get_selected_kickstart(void)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_KS_SEL);
#else
   return(1);
#endif
}
uint32_t zz_get_selected_ext_kickstart(void)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_EXT_KS_SEL);
#else
   return(2);
#endif
}
uint32_t zz_get_selected_scsi(int scsi)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_SCSI_SEL_0+scsi*4);
#else
   return(scsi*2UL);
#endif
}
uint32_t zz_get_selected_adf(int adfval)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_ADF_SEL_0+adfval*4);
#else
   return(adfval*2UL);
#endif
}
uint32_t zz_get_bpton(void)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_BPTON);
#else
   return(1);
#endif
}

uint32_t zz_get_bptoff(void)
{
#ifndef UAETEST
   return zz_get_reg(REG_ZZ_BPTOFF);
#else
   return(1);
#endif
}

void zz_get_mac(char *mac)
{
   uint32_t data_hi=zz_get_reg(REG_ZZ_ETH_MAC_HI);
   uint32_t data_lo=zz_get_reg(REG_ZZ_ETH_MAC_LO);
   snprintf(mac, MAC_STR_LEN, "%02X:%02X:%02X:%02X:%02X:%02X", (data_hi>>8)&0xFF, (data_hi)&0xFF, (data_lo>>24)&0xFF, (data_lo>>16)&0xFF, (data_lo>>8)&0xFF, (data_lo)&0xFF);
}
/*
uint32_t zz_get_usb_status(void)
{
   return zz_get_reg(REG_ZZ_USB_STATUS);
}

uint32_t zz_get_usb_capacity(void)
{
   return zz_get_reg(REG_ZZ_USB_COUNT);
}
*/
void zz_set_jit_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_JIT_ENABLE, !!enable);
}

void zz_set_scsiboot_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_SCSIBOOT_EN, !!enable);
}

void zz_set_test_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_TEST_ENABLE, !!enable);
}

void zz_set_cpuram_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_CPU_RAM_EN, !!enable);
}

void zz_set_mount_sd_0x76(uint16_t enable)
{
   zz_set_reg(REG_ZZ_MOUNT_SD_0x76, !!enable);
}

void zz_set_mount_sd_root(uint16_t enable)
{
   zz_set_reg(REG_ZZ_MOUNT_SD_ROOT, !!enable);
}

void zz_set_monitor_switch(uint16_t value)
{
   zz_set_reg(REG_ZZ_MONITOR_SWITCH, value);
}

void zz_set_autoconfig_ram_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_AUTOC_RAM_EN, !!enable);
}

void zz_set_autoconfig_rtg_enabled(uint16_t enable)
{
   zz_set_reg(REG_ZZ_AUTOC_RTG_EN, !!enable);
}

void zz_set_lpf_freq(uint16_t freq)
{
   zz_set_reg(REG_ZZ_AUDIO_PARAM, 9);
   zz_set_reg(REG_ZZ_AUDIO_VAL, freq);
//   zz_set_reg(REG_ZZ_AUDIO_PARAM, 0);
}
void zz_set_bpton(uint16_t value)
{
   zz_set_reg(REG_ZZ_BPTON, value);
}

void zz_set_bptoff(uint16_t value)
{
   zz_set_reg(REG_ZZ_BPTOFF, value);
}

void zz_set_cpu_freq(uint16_t freq)
{
   zz_set_reg(REG_ZZ_CPU_FREQ, freq);
}

void zz_set_selected_bootmode(uint16_t bm)
{
   zz_set_reg(REG_ZZ_BOOTMODE, bm);
}
void zz_set_selected_preset(struct Window *win,int index)
{
   zz_set_reg(REG_ZZ_PRESET_SEL,index);
}

void zz_set_selected_kickstart_txt(uint16_t ks)
{
   zz_set_reg(REG_ZZ_KS_SEL_TXT, ks);
}
void zz_set_selected_ext_kickstart_txt(uint16_t ks)
{
   zz_set_reg(REG_ZZ_EXT_KS_SEL_TXT, ks);
}
void zz_set_selected_scsi_txt(uint16_t scsi)
{
   zz_set_reg(REG_ZZ_SCSI_SEL_TXT, scsi);
}
void zz_set_selected_adf_txt(uint16_t adfval)
{
   zz_set_reg(REG_ZZ_ADF_SEL_TXT, adfval);
}
void zz_set_selected_preset_txt(int index)
{
   zz_set_reg(REG_ZZ_PRESET_SEL_TXT,index);
}

void zz_set_hardreboot(void)
{
   zz_set_reg(REG_ZZ_APPLY_BOOTMODE, 0x5A5A); // ARM hard reboot
}
uint8_t hex2int(char c1, char c2)
{
   uint8_t data=0;
   if(c1>='a' && c1<='f') c1=c1-'a'+'A';
   if(c2>='a' && c2<='f') c2=c2-'a'+'A';

   if(c1>='0' && c1<='9')
      data|=(c1-'0')<<4;
   else if(c1>='A' && c1<='F')
      data|=(c1-'A'+10)<<4;

   if(c2>='0' && c2<='9')
      data|=c2-'0';
   else if(c2>='A' && c2<='F')
      data|=c2-'A'+10;
   return data;
}
uint32_t zz_get_selected_preset(void)
{
   return zz_get_reg(REG_ZZ_PRESET_SEL);
}

void 
zz_set_apply_preset(void)
{
   STRPTR name=NULL;
   int preset=zz_get_selected_preset();
   /* Read the preset's own gadget buffer (see the note where the buffers are
    * declared: GetAttr(STRINGA_TextVal) returns an unstable pointer). */
   if (preset >= 0 && preset < 8)
      name = presets_buf[preset];

#ifdef DEBUG_ZTOP_DSTR
   {
      char dbg[220];
      snprintf(dbg, sizeof(dbg),
               "apply_preset: preset=%d name='%s' (buf0='%s' buf1='%s')",
               preset, name ? (char *)name : "(null)",
               presets_buf[0], presets_buf[1]);
      dstr(dbg);
   }
#endif

   if(name!=NULL)
   {
      /* The SEL_*_TXT windows are READ-ONLY from the Amiga (the firmware serves
       * them), so strcpy() there never reached the other side: the firmware kept
       * reading back its own stale buffer. Send the ADDRESS of the name instead
       * (same channel as dstr/REG_ZZ_DEBUG) and the firmware copies it out of
       * Amiga memory in read_preset_name(). */
      zz_set_reg(REG_ZZ_SET_PRESET_NAME, (uint32_t)name);
   }
}

/* Phase 3: builds ztop_cfg_t from the ReAction widgets and emits the REG_ZZ_*
 * via the portable core — the SAME logic as the ARM (b_apply_all_via_core),
 * so that Amiga and ARM produce exactly the same register sequence. */
static void zz_reg_write_cb(uint32_t reg, uint32_t val, void *ctx)
{
   (void)ctx;
   zz_set_reg(reg, val);
}
/* Fills ztop_cfg_t from the ReAction widgets (a single source for the UI). */
static void zz_fill_cfg(ztop_cfg_t *cfg)
{
   int i;

   ztop_cfg_set_defaults(cfg);

   GetAttr(LISTBROWSER_Selected, (Object *)gadgets[GID_BOOT_LIST_BOOTMODE], (ULONG *)&cfg->boot_mode);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_BOOT_SCSIBOOT], (ULONG *)&cfg->scsiboot);
#ifdef DEBUG_ZTOP_DSTR
   {
      char db[220];
      snprintf(db,sizeof(db),"BASES: Int=%08lx Util=%08lx Gfx=%08lx | gadget=%08lx",
               (unsigned long)IntuitionBase,(unsigned long)UtilityBase,(unsigned long)GfxBase,
               (unsigned long)gadgets[GID_BOOT_SCSIBOOT]);
      dstr(db);
   }
#endif
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_BOOT_AUTOCONFIG_RAM], (ULONG *)&cfg->autoconfig_ram);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_BOOT_AUTOCONFIG_RTG], (ULONG *)&cfg->autoconfig_rtg);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_BOOT_ENABLETEST], (ULONG *)&cfg->enable_test);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_CPURAM_ENABLE], (ULONG *)&cfg->cpu_ram);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_MOUNT_SD_0x76], (ULONG *)&cfg->mount_sd_0x76);
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_MOUNT_SD_ROOT], (ULONG *)&cfg->mount_sd_root);
   GetAttr(SLIDER_Level, (Object *)gadgets[GID_BOOT_CPU_FREQ], (ULONG *)&cfg->cpufreq);
   GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_BOOT_LIST_KICKSTART], (ULONG *)&cfg->kickstart);
   GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_BOOT_LIST_EXT_KICKSTART], (ULONG *)&cfg->ext_kickstart);

   for (i = 0; i < 7; i++)
      GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_SCSI0 + i], (ULONG *)&cfg->scsi_num[i]);
   for (i = 0; i < 8; i++)
      GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_ADF0 + i], (ULONG *)&cfg->adf_num[i]);

   /* MAC: string "XX:XX:XX:XX:XX:XX" (hex2int) -> 6 bytes. Read from the
    * gadget's own buffer (see the note where the buffers are declared). */
   {
      for (i = 0; i < 6; i++)
         cfg->mac_address[i] = hex2int(mac_buf[i * 3], mac_buf[i * 3 + 1]);
   }

   GetAttr(SLIDER_Level, (Object *)gadgets[GID_MISC_BPTON], (ULONG *)&cfg->bp_ton);
   GetAttr(SLIDER_Level, (Object *)gadgets[GID_MISC_BPTOFF], (ULONG *)&cfg->bp_toff);

   cfg->monitor_switch = get_monitor_switch();

   /* Info tab (parity with ARM): boot screen res, doubled cursor, arm freq */
   GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_INFO_BOOTSCREEN_RES], (ULONG *)&screen_res_index);
   cfg->bootscreen_resolution = screen_res_index;
   GetAttr(CHECKBOX_Checked, (Object *)gadgets[GID_INFO_DOUBLED_CURSOR], (ULONG *)&doubled_cursor_enabled);
   cfg->doubled_cursor = doubled_cursor_enabled;
   GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_INFO_ARM_FREQ], (ULONG *)&arm_freq_index);
   cfg->arm_frequency = arm_freq_index;

   cfg->preset_selected = (int)zz_get_selected_preset();

   GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_TIMING_FREQ], (ULONG *)&timing_freq_index);
   cfg->timing_index = timing_freq_index;
   cfg->timing_m = atoi(tim_m_buf);
   cfg->timing_d = atoi(tim_d_buf);
   for (i = 0; i < 6; i++)
      cfg->timing_phases[i] = atoi(tim_phase_buf[i]);
   for (i = 0; i < 5; i++)
      cfg->timing_dividers[i] = atoi(tim_div_buf[i]);
}
/* Applies ONE group (tab) via the core — for the Apply X buttons. */
void zz_set_apply_grp(zt_grp_t grp)
{
   /* ztop_cfg_t is ~9 KB: it MUST NOT go on the stack. The Amiga default
    * stack is ~4 KB, so a local here overflows it and the app hangs/gurus. */
   static ztop_cfg_t cfg;
   zz_fill_cfg(&cfg);
#ifdef DEBUG_ZTOP_DSTR
   {
      char d[230];
      snprintf(d,sizeof(d),
         "fill: grp=%d preset=%d bm=%d scsi=%d autocR=%d autocT=%d cpuR=%d test=%d m76=%d mroot=%d ks=%d eks=%d fq=%d",
         (int)grp, cfg.preset_selected, cfg.boot_mode, cfg.scsiboot, cfg.autoconfig_ram,
         cfg.autoconfig_rtg, cfg.cpu_ram, cfg.enable_test, cfg.mount_sd_0x76,
         cfg.mount_sd_root, cfg.kickstart, cfg.ext_kickstart, cfg.cpufreq);
      dstr(d);
   }
#endif
   ztop_cfg_emit_group(&cfg, grp, zz_reg_write_cb, NULL);
}
void zz_set_apply_all_via_core(void)
{
   static ztop_cfg_t cfg;
   zz_fill_cfg(&cfg);
   ztop_cfg_emit_regs(&cfg, zz_reg_write_cb, NULL);
}

void zz_set_apply_all(void)
{
   /* Phase 3: same as the ARM b_apply_all_action -> b_apply_all_via_core,
    * we emit all the REG_ZZ_* from the portable core (a single source
    * of truth shared with the ARM). As the Amiga has no SD, the shell
    * keeps the write of the preset NAME (REG_ZZ_SEL_PRESET_TXT), just
    * as the ARM keeps its SD persistence (write_env_files). */
   zz_set_apply_all_via_core();
   zz_set_apply_preset();

   zz_set_reg(REG_ZZ_APPLY_ALL, 0x55AA);
}
typedef struct {
   float m;
   float m_old;
   float m_filt;
} Measure;
Measure t,vaux,vint,ltc_temp,ltc_v1,ltc_v2,ltc_060_temp;
void filter(Measure *measure)
{
   if (measure->m_old==0.)
      measure->m_filt=measure->m;
   else
      measure->m_filt=0.1*measure->m+0.9*measure->m_old;
   measure->m_old=measure->m_filt;
}
void init_measures(void)
{
   t.m_old=0;
   vaux.m_old=0;
   vint.m_old=0;
   ltc_temp.m_old=0;
   ltc_v1.m_old=0;
   ltc_v2.m_old=0;
   ltc_060_temp.m_old=0;

}
unsigned int num_kickstarts=0,num_ext_kickstarts=0;
unsigned int num_scsis=0;
unsigned int num_adfs=0;
void refresh_zz_info(struct Window *win)
{
   char dbg[128];
   int i;
   int emulation_used;
   int jit_enable;
   int cpu_freq;
   int bootmode;
   int scsiboot;
   int test_enable;
   int cpuram_enable;
   int mount_sd_0x76;
   int mount_sd_root;
   int monitor_switch;
   int autoconfig_ram;
   int autoconfig_rtg;
   int kickstart;
   int ext_kickstart;
   uint32_t beta,alfa;
   int bpton;
   int bptoff;
   int selected_preset;

   uint32_t fwrev = zz_get_reg(REG_ZZ_FW_VERSION);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: enter");
   #endif

   int fwrev_major = fwrev>>8;
   int fwrev_minor = fwrev&0xff;
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: fwrev ok");
   #endif
#ifdef UAETEST
   SetWindowTitles(win,Z3660_ZTOP_VERSION_MAJOR " UAETEST",(CONST_STRPTR)-1);
#else
   beta = zz_get_reg(REG_ZZ_FW_BETA);
   if(beta)
   {
      alfa = zz_get_reg(REG_ZZ_FW_ALFA);
      if(alfa)
      {
         snprintf(window_title, sizeof(window_title), Z3660_ZTOP_VERSION_MAJOR " (BETA %d ALFA %d)", beta, alfa);
      }
      else
      {
         snprintf(window_title, sizeof(window_title), Z3660_ZTOP_VERSION_MAJOR " (BETA %d FIRMWARE DETECTED)", beta);
      }
      SetWindowTitles(win,window_title,(CONST_STRPTR)-1);
      if(beta>Z3660_ZTOP_VERSION_MINOR)
      {
         static BOOL advice_shown=FALSE;
         if(advice_shown==FALSE)
         {
            Pop("You should update this ZTop app from the adf supplied with the BOOT.BIN (FPGA firmware)");
            advice_shown=TRUE;
         }
      }
      else if(beta<Z3660_ZTOP_VERSION_MINOR)
      {
         static BOOL advice_shown=FALSE;
         if(advice_shown==FALSE)
         {
            Pop("You should update the BOOT.BIN (FPGA firmware) before using this ZTop app");
            advice_shown=TRUE;
         }
      }
   }
#endif
   t.m = zz_get_temperature();
   vaux.m = zz_get_voltage_aux();
   vint.m = zz_get_voltage_int();
   ltc_temp.m = zz_get_ltc_temperature();
   ltc_v1.m = zz_get_ltc_v1();
   ltc_v2.m = zz_get_ltc_v2();
   ltc_060_temp.m = zz_get_ltc_060_temperature();
   emulation_used = zz_get_emulation_used();
   jit_enable = zz_get_jit_enable();
   cpu_freq=zz_get_cpu_freq();
   bootmode=zz_get_selected_bootmode();
   scsiboot=zz_get_scsiboot_enable();
   test_enable=zz_get_test_enable();
   cpuram_enable=zz_get_cpuram_enable();
   mount_sd_0x76=zz_get_mount_sd_0x76();
   mount_sd_root=zz_get_mount_sd_root();
   monitor_switch=zz_get_monitor_switch();
   autoconfig_ram=zz_get_autoconfig_ram_enable();
   autoconfig_rtg=zz_get_autoconfig_rtg_enable();
   kickstart=zz_get_selected_kickstart();
   ext_kickstart=zz_get_selected_ext_kickstart();
   /* REG_ZZ_SCSI_SEL_* holds the DISPLAY index (0="Disabled", 1=hdf0, ...),
    * exactly what the ARM writes (write_rtg_register(..., selected_item)).
    * Do NOT add +1 here or every selector shows one entry too high. */
   for(i=0;i<7;i++)
      scsi[i]=zz_get_selected_scsi(i);
   for(i=0;i<8;i++)
      adf[i]=zz_get_selected_adf(i);
   bpton=zz_get_bpton();
   bptoff=zz_get_bptoff();
   zz_get_mac(mac_buf);
   selected_preset=(int)zz_get_selected_preset();
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: basics read");
   #endif

#ifndef UAETEST
   for(i=0;i<KICK_MAX+1;i++)
   {
      int j=0;
      zz_set_selected_kickstart_txt(i);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: kickstarts start");
   #endif
      while(1)
      {
         uint32_t data=*((volatile uint32_t*)(zz_regs+REG_ZZ_SEL_KS_TXT+j));
         char hh=data>>24;
         char hl=data>>16;
         char lh=data>>8;
         char ll=data;
         kickstarts[i][j++]=hh;
         if(hh==0)
            break;
         kickstarts[i][j++]=hl;
         if(hl==0)
            break;
         kickstarts[i][j++]=lh;
         if(lh==0)
            break;
         kickstarts[i][j++]=ll;
         if(ll==0)
            break;
         /* Bounded: if the card's window has no NUL byte (firmware did not fill
          * it) the loop would run away and write past kickstarts[i]. */
         if(j>CATALOG_LEN-5) { kickstarts[i][CATALOG_LEN-1]=0; break; }
      }
      num_kickstarts=i;
//      printf(" / %s\n",kickstarts[i]);
      if(j==1)
      {
         kickstarts[i][j++]='\0';
         kickstarts[i][j++]='\0';
         kickstarts[i][j]='\0';
         i++;
         while(i<KICK_MAX+1)
         {
            kickstarts[i][0]='\0';
            kickstarts[i][1]='\0';
            kickstarts[i][2]='\0';
            kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==2)
      {
         kickstarts[i][j++]='\0';
         kickstarts[i][j]='\0';
         while(i<KICK_MAX+1)
         {
            kickstarts[i][0]='\0';
            kickstarts[i][1]='\0';
            kickstarts[i][2]='\0';
            kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==3)
      {
         kickstarts[i][j]='\0';
         while(i<KICK_MAX+1)
         {
            kickstarts[i][0]='\0';
            kickstarts[i][1]='\0';
            kickstarts[i][2]='\0';
            kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
   }
//   kickstarts[10][0]='\0';
//   kickstarts[10][1]='\0';
//   kickstarts[10][2]='\0';
//   kickstarts[10][3]='\0';
#else
   num_kickstarts=8;
//   kickstarts[8][0]='\0';
//   kickstarts[8][1]='\0';
//   kickstarts[8][2]='\0';
//   kickstarts[8][3]='\0';
#endif

#ifndef UAETEST
   for(i=0;i<KICK_MAX+1;i++)
   {
      int j=0;
      zz_set_selected_ext_kickstart_txt(i);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: ext_kickstarts start");
   #endif
      while(1)
      {
         uint32_t data=*((volatile uint32_t*)(zz_regs+REG_ZZ_SEL_KS_TXT+j));
         char hh=data>>24;
         char hl=data>>16;
         char lh=data>>8;
         char ll=data;
         ext_kickstarts[i][j++]=hh;
         if(hh==0)
            break;
         ext_kickstarts[i][j++]=hl;
         if(hl==0)
            break;
         ext_kickstarts[i][j++]=lh;
         if(lh==0)
            break;
         ext_kickstarts[i][j++]=ll;
         if(ll==0)
            break;
         if(j>CATALOG_LEN-5) { ext_kickstarts[i][CATALOG_LEN-1]=0; break; }
      }
      num_ext_kickstarts=i;
//      printf(" / %s\n",ext_kickstarts[i]);
      if(j==1)
      {
         ext_kickstarts[i][j++]='\0';
         ext_kickstarts[i][j++]='\0';
         ext_kickstarts[i][j]='\0';
         i++;
         while(i<KICK_MAX+1)
         {
            ext_kickstarts[i][0]='\0';
            ext_kickstarts[i][1]='\0';
            ext_kickstarts[i][2]='\0';
            ext_kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==2)
      {
         ext_kickstarts[i][j++]='\0';
         ext_kickstarts[i][j]='\0';
         i++;
         while(i<KICK_MAX+1)
         {
            ext_kickstarts[i][0]='\0';
            ext_kickstarts[i][1]='\0';
            ext_kickstarts[i][2]='\0';
            ext_kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==3)
      {
         ext_kickstarts[i][j]='\0';
         i++;
         while(i<KICK_MAX+1)
         {
            ext_kickstarts[i][0]='\0';
            ext_kickstarts[i][1]='\0';
            ext_kickstarts[i][2]='\0';
            ext_kickstarts[i][3]='\0';
            i++;
         }
         break;
      }
   }
//   ext_kickstarts[10][0]='\0';
//   ext_kickstarts[10][1]='\0';
//   ext_kickstarts[10][2]='\0';
//   ext_kickstarts[10][3]='\0';
#else
   num_ext_kickstarts=5;
//   ext_kickstarts[5][0]='\0';
//   ext_kickstarts[5][1]='\0';
//   ext_kickstarts[5][2]='\0';
//   ext_kickstarts[5][3]='\0';
#endif
//   printf("num_kickstarts %d num_ext_kickstarts %d\n",num_kickstarts,num_ext_kickstarts);
   scsis[0][0]='D';
   scsis[0][1]='i';
   scsis[0][2]='s';
   scsis[0][3]='a';
   scsis[0][4]='b';
   scsis[0][5]='l';
   scsis[0][6]='e';
   scsis[0][7]='d';
   scsis[0][8]='\0';
   scsis[0][9]='\0';
   scsis[0][10]='\0';
   scsis[0][11]='\0';
   adfs[0][0]='D';
   adfs[0][1]='i';
   adfs[0][2]='s';
   adfs[0][3]='a';
   adfs[0][4]='b';
   adfs[0][5]='l';
   adfs[0][6]='e';
   adfs[0][7]='d';
   adfs[0][8]='\0';
   adfs[0][9]='\0';
   adfs[0][10]='\0';
   adfs[0][11]='\0';
#ifndef UAETEST
   for(i=1;i<HDF_MAX+1;i++)
   {
      int j=0;
      zz_set_selected_scsi_txt(i-1);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: scsi start");
   #endif
      while(1)
      {
         uint32_t data=*((volatile uint32_t*)(zz_regs+REG_ZZ_SEL_SCSI_TXT+j));
         char hh=data>>24;
         char hl=data>>16;
         char lh=data>>8;
         char ll=data;
         scsis[i][j++]=hh;
         if(hh==0)
            break;
         scsis[i][j++]=hl;
         if(hl==0)
            break;
         scsis[i][j++]=lh;
         if(lh==0)
            break;
         scsis[i][j++]=ll;
         if(ll==0)
            break;
         if(j>CATALOG_LEN-5) { scsis[i][CATALOG_LEN-1]=0; break; }
      }
         num_scsis=i;
      if(j==1)
      {
         scsis[i][j++]='\0';
         scsis[i][j++]='\0';
         scsis[i][j]='\0';
         i++;
         while(i<HDF_MAX+1)
         {
            scsis[i][0]='\0';
            scsis[i][1]='\0';
            scsis[i][2]='\0';
            scsis[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==2)
      {
         scsis[i][j++]='\0';
         scsis[i][j]='\0';
         i++;
         while(i<HDF_MAX+1)
         {
            scsis[i][0]='\0';
            scsis[i][1]='\0';
            scsis[i][2]='\0';
            scsis[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==3)
      {
         scsis[i][j]='\0';
         i++;
         while(i<HDF_MAX+1)
         {
            scsis[i][0]='\0';
            scsis[i][1]='\0';
            scsis[i][2]='\0';
            scsis[i][3]='\0';
            i++;
         }
         break;
      }
   }
//   scsis[21][0]='\0';
//   scsis[21][1]='\0';
//   scsis[21][2]='\0';
//   scsis[21][3]='\0';
#else
   num_scsis=20;
//   scsis[21][0]='\0';
//   scsis[21][1]='\0';
//   scsis[21][2]='\0';
//   scsis[21][3]='\0';
#endif

#ifndef UAETEST
   for(i=1;i<ADF_MAX+1;i++) /* adfs[0] = "Disabled"; 1..ADF_MAX = the ADF list from the catalog */
   {
      int j=0;
      zz_set_selected_adf_txt(i-1);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: adf start");
   #endif
      while(1)
      {
         uint32_t data=*((volatile uint32_t*)(zz_regs+REG_ZZ_SEL_ADF_TXT+j));
         char hh=data>>24;
         char hl=data>>16;
         char lh=data>>8;
         char ll=data;
         adfs[i][j++]=hh;
         if(hh==0)
            break;
         adfs[i][j++]=hl;
         if(hl==0)
            break;
         adfs[i][j++]=lh;
         if(lh==0)
            break;
         adfs[i][j++]=ll;
         if(ll==0)
            break;
         if(j>CATALOG_LEN-5) { adfs[i][CATALOG_LEN-1]=0; break; }
      }
      num_adfs=i;
      if(j==1)
      {
         adfs[i][j++]='\0';
         adfs[i][j++]='\0';
         adfs[i][j]='\0';
         i++;
         while(i<ADF_MAX+1)
         {
            adfs[i][0]='\0';
            adfs[i][1]='\0';
            adfs[i][2]='\0';
            adfs[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==2)
      {
         adfs[i][j++]='\0';
         adfs[i][j]='\0';
         i++;
         while(i<ADF_MAX+1)
         {
            adfs[i][0]='\0';
            adfs[i][1]='\0';
            adfs[i][2]='\0';
            adfs[i][3]='\0';
            i++;
         }
         break;
      }
      else if(j==3)
      {
         adfs[i][j]='\0';
         i++;
         while(i<ADF_MAX+1)
         {
            adfs[i][0]='\0';
            adfs[i][1]='\0';
            adfs[i][2]='\0';
            adfs[i][3]='\0';
            i++;
         }
         break;
      }
   }
#else
   adfs[0][0]='D'; adfs[0][1]='i'; adfs[0][2]='s'; adfs[0][3]='a';
   adfs[0][4]='b'; adfs[0][5]='l'; adfs[0][6]='e'; adfs[0][7]='d';
   adfs[0][8]='\0';
#endif

#ifndef UAETEST
   for(i=0;i<8;i++)
   {
      int j=0;
      int k;
      zz_set_selected_preset_txt(i);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: presets start");
   #endif
      while(1)
      {
         uint32_t data=*((volatile uint32_t*)(zz_regs+REG_ZZ_SEL_PRESET_TXT+j));
         char hh=data>>24;
         char hl=data>>16;
         char lh=data>>8;
         char ll=data;
         presets[i][j++]=hh;
         if(hh==0)
            break;
         presets[i][j++]=hl;
         if(hl==0)
            break;
         presets[i][j++]=lh;
         if(lh==0)
            break;
         presets[i][j++]=ll;
         if(ll==0)
            break;
         if(j>CATALOG_LEN-5) { presets[i][CATALOG_LEN-1]=0; break; }
      }
      for(k=j;k<4;k++)
         presets[i][k]='\0';
   }
//   presets[8][0]='\0';
//   presets[8][1]='\0';
//   presets[8][2]='\0';
//   presets[8][3]='\0';
#else
//   presets[8][0]='\0';
//   presets[8][1]='\0';
//   presets[8][2]='\0';
//   presets[8][3]='\0';
#endif



   filter(&t);
   filter(&vaux);
   filter(&vint);
   filter(&ltc_temp);
   filter(&ltc_v1);
   filter(&ltc_v2);
   filter(&ltc_060_temp);

   snprintf(txt_buf, sizeof(txt_buf), "%d", (int)cpu_freq);
   SetAttrs(gadgets[GID_INFO_CPU_FREQ], STRINGA_TextVal, txt_buf, TAG_END);
   SetAttrs(gadgets[GID_BOOT_CPU_FREQ], SLIDER_Level, cpu_freq, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%d.%02d", fwrev_major, fwrev_minor);
   #ifdef DEBUG_ZTOP_DSTR
   dstr("rzi: widget updates start");
   #endif
   SetAttrs(gadgets[GID_INFO_FWVER], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.1f", t.m_filt);
   SetAttrs(gadgets[GID_INFO_TEMP], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.2f", vaux.m_filt);
   SetAttrs(gadgets[GID_INFO_VAUX], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.2f", vint.m_filt);
   SetAttrs(gadgets[GID_INFO_VINT], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.1f", ltc_temp.m_filt);
   SetAttrs(gadgets[GID_INFO_LTC_TEMP], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.2f", ltc_v1.m_filt);
   SetAttrs(gadgets[GID_INFO_LTC_V1], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.2f", ltc_v2.m_filt);
   SetAttrs(gadgets[GID_INFO_LTC_V2], STRINGA_TextVal, txt_buf, TAG_END);

   snprintf(txt_buf, sizeof(txt_buf), "%.1f", ltc_060_temp.m_filt);
   SetAttrs(gadgets[GID_INFO_LTC_060_TEMP], STRINGA_TextVal, txt_buf, TAG_END);

   if (emulation_used) {
      SetAttrs(gadgets[GID_INFO_JIT], CHECKBOX_Checked, jit_enable, TAG_END);
   } else {
      SetAttrs(gadgets[GID_INFO_JIT], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (scsiboot) {
      SetAttrs(gadgets[GID_BOOT_SCSIBOOT], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_BOOT_SCSIBOOT], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (test_enable) {
      SetAttrs(gadgets[GID_BOOT_ENABLETEST], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_BOOT_ENABLETEST], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (cpuram_enable) {
      SetAttrs(gadgets[GID_CPURAM_ENABLE], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_CPURAM_ENABLE], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (mount_sd_0x76) {
      SetAttrs(gadgets[GID_MOUNT_SD_0x76], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_MOUNT_SD_0x76], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (mount_sd_root) {
      SetAttrs(gadgets[GID_MOUNT_SD_ROOT], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_MOUNT_SD_ROOT], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (monitor_switch&0x01) {
      SetAttrs(gadgets[GID_INFO_MON_SWITCH_CTS], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_INFO_MON_SWITCH_CTS], CHECKBOX_Checked, FALSE, TAG_END);
   }
   if (monitor_switch&0x02) {
      SetAttrs(gadgets[GID_INFO_MON_SWITCH_SEL], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_INFO_MON_SWITCH_SEL], CHECKBOX_Checked, FALSE, TAG_END);
   }
   if (monitor_switch&0x10) {
      SetAttrs(gadgets[GID_INFO_CTS_ACT_LEVEL], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_INFO_CTS_ACT_LEVEL], CHECKBOX_Checked, FALSE, TAG_END);
   }
   if (monitor_switch&0x20) {
      SetAttrs(gadgets[GID_INFO_SEL_ACT_LEVEL], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_INFO_SEL_ACT_LEVEL], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (autoconfig_ram) {
      SetAttrs(gadgets[GID_BOOT_AUTOCONFIG_RAM], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_BOOT_AUTOCONFIG_RAM], CHECKBOX_Checked, FALSE, TAG_END);
   }

   if (autoconfig_rtg) {
      SetAttrs(gadgets[GID_BOOT_AUTOCONFIG_RTG], CHECKBOX_Checked, TRUE, TAG_END);
   } else {
      SetAttrs(gadgets[GID_BOOT_AUTOCONFIG_RTG], CHECKBOX_Checked, FALSE, TAG_END);
   }

   SetAttrs(gadgets[GID_BOOT_LIST_BOOTMODE], LISTBROWSER_Selected, bootmode, TAG_END);
   SetAttrs(gadgets[GID_BOOT_LIST_KICKSTART], CHOOSER_Selected, kickstart,
                                    CHOOSER_Labels, kickstarts_list,
                                              CHOOSER_MaxLabels, num_kickstarts,
                                              TAG_END);
   SetAttrs(gadgets[GID_BOOT_LIST_EXT_KICKSTART], CHOOSER_Selected, ext_kickstart,
                                       CHOOSER_Labels, ext_kickstarts_list,
                                                  CHOOSER_MaxLabels, num_ext_kickstarts,
                                                  TAG_END);

   SetAttrs(gadgets[GID_MISC_BPTON], SLIDER_Level, bpton, TAG_END);
   SetAttrs(gadgets[GID_MISC_BPTOFF], SLIDER_Level, bptoff, TAG_END);
   SetAttrs(gadgets[GID_MISC_MAC], STRINGA_TextVal, mac_buf, TAG_END);

#define SCSI_LABELS(A) SetAttrs(gadgets[GID_SCSI ## A], CHOOSER_Selected, scsi[A],\
                         CHOOSER_Labels, scsis_list,\
                                CHOOSER_MaxLabels, num_scsis,\
                                TAG_END);
   SCSI_LABELS(0);
   SCSI_LABELS(1);
   SCSI_LABELS(2);
   SCSI_LABELS(3);
   SCSI_LABELS(4);
   SCSI_LABELS(5);
   SCSI_LABELS(6);

   /* ADF selectors: same refresh as SCSI — without it the ADF choosers keep
    * their initial Active=0 and every ADF shows "Disabled". */
#define ADF_LABELS(A) SetAttrs(gadgets[GID_ADF ## A], CHOOSER_Selected, adf[A],\
                        CHOOSER_Labels, adfs_list,\
                               CHOOSER_MaxLabels, num_adfs,\
                               TAG_END);
   ADF_LABELS(0);
   ADF_LABELS(1);
   ADF_LABELS(2);
   ADF_LABELS(3);
   ADF_LABELS(4);
   ADF_LABELS(5);
   ADF_LABELS(6);
   ADF_LABELS(7);

   /* Info tab: the three Info widgets must reflect the values in use (read back
    * from the card's registers, seeded by the firmware from config), not stay
    * on their initial item 0 (800x600 / off / 667). */
   screen_res_index = (int)zz_get_reg(REG_ZZ_BOOTSCREEN_RES);
   SetAttrs(gadgets[GID_INFO_BOOTSCREEN_RES], CHOOSER_Selected, screen_res_index,
                                       CHOOSER_Labels, screen_res_list,
                                       CHOOSER_MaxLabels, NUM_SCREEN_RES,
                                       TAG_END);

   doubled_cursor_enabled = (int)zz_get_reg(REG_ZZ_DOUBLED_CURSOR);
   SetAttrs(gadgets[GID_INFO_DOUBLED_CURSOR], CHECKBOX_Checked,
                                       doubled_cursor_enabled ? TRUE : FALSE,
                                       TAG_END);

   arm_freq_index = (int)zz_get_arm_freq();
   SetAttrs(gadgets[GID_INFO_ARM_FREQ], CHOOSER_Selected, arm_freq_index,
                                       CHOOSER_Labels, arm_freq_list,
                                       CHOOSER_MaxLabels, NUM_ARM_FREQS,
                                       TAG_END);

   /* Timings tab: the frequency chooser must start on the timing in use
    * (REG_ZZ_TIMING_INDEX, seeded by the firmware from cd[]), not on item 0. */
   timing_freq_index = (int)zz_get_timing_index();
   SetAttrs(gadgets[GID_TIMING_FREQ], CHOOSER_Selected, timing_freq_index,
                                      CHOOSER_Labels, timing_freqs_list,
                                      CHOOSER_MaxLabels, NUM_TIMING_FREQS,
                                      TAG_END);

   switch(selected_preset)
   {
#define PRESET(A)   case A: \
                  SetAttrs(gadgets[GID_PRESET_CB ## A], CHECKBOX_Checked, TRUE, TAG_END); \
                  break
      PRESET(0);
      PRESET(1);
      PRESET(2);
      PRESET(3);
      PRESET(4);
      PRESET(5);
      PRESET(6);
      PRESET(7);
      default:
      PRESET(8);
   }
   SetAttrs(gadgets[GID_PRESET0], STRINGA_TextVal, presets[0], TAG_END);
   SetAttrs(gadgets[GID_PRESET1], STRINGA_TextVal, presets[1], TAG_END);
   SetAttrs(gadgets[GID_PRESET2], STRINGA_TextVal, presets[2], TAG_END);
   SetAttrs(gadgets[GID_PRESET3], STRINGA_TextVal, presets[3], TAG_END);
   SetAttrs(gadgets[GID_PRESET4], STRINGA_TextVal, presets[4], TAG_END);
   SetAttrs(gadgets[GID_PRESET5], STRINGA_TextVal, presets[5], TAG_END);
   SetAttrs(gadgets[GID_PRESET6], STRINGA_TextVal, presets[6], TAG_END);
   SetAttrs(gadgets[GID_PRESET7], STRINGA_TextVal, presets[7], TAG_END);

   if(win!=NULL)
   {
      for(i=0;i<REFRESH_COUNT;i++)
         RefreshGadgets(gadgets[table_refresh[i]], win, NULL);
   }
   #ifdef DEBUG_ZTOP_DSTR
   dstr("main: refresh_zz_info done");
   #endif
}

ULONG zz_perform_memtest(uint32_t offset, int rep)
{
   uint32_t errors=0;
   volatile uint32_t* bufferl = (volatile uint32_t*)((uint32_t)zz_cd->cd_BoardAddr+offset);
   volatile uint16_t* bufferw = (volatile uint16_t*)bufferl;
   uint32_t i;

   printf("zz_perform_memtest...\n");

   for (i=0; i<rep; i++) {
      uint32_t v2;
      uint32_t v = (i%2)?0xaaaa5555:0x33337777;
      uint16_t v4;
      uint16_t v3 = (i%2)?0xffff:0x0000;

      if ((i % 128) == 0) {
         printf("`-- Test %lx %6ld/%ld...\n", (uint32_t)zz_cd->cd_BoardAddr+offset, i, rep);
      }

      bufferl[i] = v;
      v2 = bufferl[i];

      if (v!=v2) {
         if (errors<100) printf("32-bit mismatch at %lx: 0x%08lx should be 0x%08lx\n",(uint32_t)&bufferl[i],v2,v);
         errors++;
      }

      bufferw[i] = v3;
      v4 = bufferw[i];

      if (v3!=v4) {
         if (errors<100) printf("16-bit mismatch at %lx: 0x%04x should be 0x%04x\n",(uint32_t)&bufferw[i],v4,v3);
         errors++;
      }
   }
   printf("Done zz_perform_memtest. %ld errors.\n", errors);
   return errors;
}

ULONG zz_perform_memtest_rand(uint32_t offset, int rep)
{
   uint32_t errors=0;
   int i,k;
   uint16_t* tbuf;
   const int sz = 16;
   volatile uint16_t* buffer = (volatile uint16_t*)((uint32_t)zz_cd->cd_BoardAddr+offset);

   printf("zz_perform_memtest_rand...\n");

   tbuf = malloc(2*sz);
   if (!tbuf) {
      printf("Error: Could not allocate memory for test buffer\n");
      return 1;
   }

   for (k = 0; k < rep; k++) {
      if ((k % 128) == 0) {
         printf("`-- Test %lx %3d/%d...\n", (uint32_t)zz_cd->cd_BoardAddr+offset, k, rep);
      }
      // step 1: fill buffer with random data
      for (i=0; i<sz; i++) {
         tbuf[i] = rand();
      }

      for (i=0; i<sz; i++) {
         buffer[i] = tbuf[i];
      }

      for (i=0; i<sz; i++) {
         uint16_t v = buffer[i];
         if (v != tbuf[i]) {
            if (errors<100) printf("Mismatch at %lx: 0x%04x should be 0x%04x\n",(uint32_t)&buffer[i],v,tbuf[i]);
            errors++;
         }
         else {
            if(k==0) printf("Match at %lx: 0x%04x\n",(uint32_t)&buffer[i],v);
         }
      }
   }

   free(tbuf);

   printf("Done zz_perform_memtest_rand. %ld errors.\n", errors);
   return errors;
}

#define TEST_32_32 0x001
#define TEST_32_16 0x002
#define TEST_32_8  0x004
#define TEST_16_32 0x008
#define TEST_16_16 0x010
#define TEST_16_8  0x020
#define TEST_8_32  0x040
#define TEST_8_16  0x080
#define TEST_8_8   0x100

ULONG zz_perform_memtest_cross(uint32_t offset, int size, int rounds, int aligned, int tests_actived)
{
   uint32_t errors=0,test_errors=0;
   int i,k;
   int step=1;
   volatile uint32_t * buffer32 = (volatile uint32_t *)(offset);
   volatile uint16_t * buffer16 = (volatile uint16_t *)(offset);
   volatile uint8_t  * buffer8  = (volatile uint8_t  *)(offset);

   if(tests_actived & TEST_32_32)
   {
      printf("zz_perform_memtest... address 0x%lx write32 read32\n",offset);
      if(aligned)
      {
         step=4;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }
         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer32)+i;
            uint32_t value = rand();
            uint32_t v;

            if(i%4==0 && aligned==0)
               continue;
            // write32
            *((volatile uint32_t *)dir)=value;
            //read32
            v = *((volatile uint32_t *)dir);
            if (v != value) {
               printf("XX %lx: %08lx %08lx diff %08lx %08lx %08lx \n",(uint32_t)dir,value,v,v^value,value&(v^value),(~value)&(v^value));
               test_errors++;
            }
            else
            {
               printf("OK %lx: %08lx\n",(uint32_t)dir,value);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_32_16)
   {
      printf("zz_perform_memtest... address 0x%lx write32 read16\n",offset);
      if(aligned)
      {
         step=4;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer32)+i;
            uint32_t value = rand();
            uint16_t vlow;
            uint16_t vhigh;
            uint32_t v;
            if(i%4==0 && aligned==0)
               continue;
            // write32
            *((volatile uint32_t *)dir)=value;
            //read16
            vhigh = *((volatile uint16_t *)(dir  ));
            vlow  = *((volatile uint16_t *)(dir+2));
            v=(vhigh<<16)|vlow;
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%08lx should be 0x%08lx\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%08lx\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_32_8)
   {
      printf("zz_perform_memtest... address 0x%lx write32 read8\n",offset);
      if(aligned)
      {
         step=4;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer32)+i;
            uint32_t value = rand();
            uint32_t vhh,vhl,vlh,vll,v;
            if(i%4==0 && aligned==0)
               continue;
            // write32
            *((volatile uint32_t *)dir)=value;
            //read8
            vhh = *((volatile uint8_t *)(dir));
            vhl = *((volatile uint8_t *)(dir+1));
            vlh = *((volatile uint8_t *)(dir+2));
            vll = *((volatile uint8_t *)(dir+3));
            v=(vhh<<24)|(vhl<<16)|(vlh<<8)|vll;
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%08lx should be 0x%08lx\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               if(k==0) printf("Match at %lx: 0x%08lx\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_16_32)
   {
      printf("zz_perform_memtest... address 0x%lx write16 read32\n",offset);
      if(aligned)
      {
         step=4;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer16)+i;
            uint16_t value1 = rand();
            uint16_t value2 = rand();
            uint32_t value=(value1<<16)|value2;
            uint32_t v;
            if(i%4==0 && aligned==0)
               continue;
            // write16
            *((volatile uint16_t *)(dir  ))=value1;
            *((volatile uint16_t *)(dir+2))=value2;
            //read32
            v = *((volatile uint32_t *)dir);
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%08lx should be 0x%08lx\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%08lx\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_16_16)
   {
      printf("zz_perform_memtest... address 0x%lx write16 read16\n",offset);
      if(aligned)
      {
         step=2;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer16)+i;
            uint16_t value = rand();
            uint16_t v;
            if(i%2==0 && aligned==0)
               continue;
            // write16
            *((volatile uint16_t *)dir)=value;
            //read16
            v = *((volatile uint16_t *)dir);
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%04x should be 0x%04x\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%04x\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_16_8)
   {
      printf("zz_perform_memtest... address 0x%lx write16 read8\n",offset);
      if(aligned)
      {
         step=2;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer16)+i;
            uint16_t value = rand();
            uint8_t vl,vh;
            uint16_t v;
            if(i%2==0 && aligned==0)
               continue;
            // write16
            *((volatile uint16_t *)dir)=value;
            //read8
            vh = *((volatile uint8_t *)(dir  ));
            vl = *((volatile uint8_t *)(dir+1));
            v=(vh<<8)|vl;
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%04x should be 0x%04x\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%04x\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_8_32)
   {
      printf("zz_perform_memtest... address 0x%lx write8 read32\n",offset);
      if(aligned)
      {
         step=4;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer8)+i;
            uint8_t value1 = rand();
            uint8_t value2 = rand();
            uint8_t value3 = rand();
            uint8_t value4 = rand();
            uint32_t value=(value1<<24)|(value2<<16)|(value3<<8)|value4;
            uint32_t v;
            if(i%4==0 && aligned==0)
               continue;
            // write8
            *((volatile uint8_t *)(dir  ))=value1;
            *((volatile uint8_t *)(dir+2))=value3;
            *((volatile uint8_t *)(dir+1))=value2;
            *((volatile uint8_t *)(dir+3))=value4;
            //read32
            v = *((volatile uint32_t *)dir);
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%08lx should be 0x%08lx\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%08lx\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_8_16)
   {
      printf("zz_perform_memtest... address 0x%lx write8 read16\n",offset);
      if(aligned)
      {
         step=2;
         printf("Aligned accesses\n");
      }
      else
         printf("Unaligned accesses\n");
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i+=step) {
            uint32_t dir=(uint32_t)(buffer8)+i;
            uint8_t value1 = rand();
            uint8_t value2 = rand();
            uint16_t value=(value1<<8)|value2;
            uint16_t v;
            if(i%2==0 && aligned==0)
               continue;
            // write8
            *((volatile uint8_t *)(dir+1))=value2;
            *((volatile uint8_t *)(dir  ))=value1;
            //read16
            v = *((volatile uint16_t *)dir);
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%04x should be 0x%04x\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               printf("Match at %lx: 0x%04x\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   if(tests_actived & TEST_8_8)
   {
      printf("zz_perform_memtest... address 0x%lx write8 read8\n",offset);
      for (k = 0; k < rounds; k++) {
         if ((k % 128) == 0) {
            printf("`-- Test 0x%lx %3d/%d...\n", offset, k+1, rounds);
         }

         for (i=0; i<size; i++) {
            uint32_t dir=(uint32_t)(buffer8)+i;
            uint8_t value = rand();
            uint8_t v;
            // write8
            *((volatile uint8_t *)dir)=value;
            //read16
            v = *((volatile uint8_t *)dir);
            if (v != value) {
               if (test_errors<100) printf("Mismatch at %lx: 0x%02x should be 0x%02x\n",(uint32_t)dir,v,value);
               test_errors++;
            }
            else {
               if(k==0) printf("Match at %lx: 0x%02x\n",(uint32_t)dir,v);
            }
         }
      }
      errors+=test_errors;
      test_errors=0;
   }
   printf("Done zz_perform_memtest_cross. %ld errors.\n", errors);
   return errors;
}

ULONG zz_perform_memtest_fpgareg(void) {
   int i;
   volatile uint16_t* d1 = (volatile uint16_t*)((uint32_t)zz_cd->cd_BoardAddr+0x1030);
   volatile uint16_t* d2 = (volatile uint16_t*)((uint32_t)zz_cd->cd_BoardAddr+0x1034);
   volatile uint16_t* dr = (volatile uint16_t*)((uint32_t)zz_cd->cd_BoardAddr+0x1030);

   printf("zz_perform_memtest_fpgareg...\n");

   *d2 = 1;
   for (i = 0; i < 0x100000*2; i++) {
      *d1 = i;
   }

   printf("Done zz_perform_memtest_fpgareg. Result: %x\n", *dr);

   return 0;
}

#define ALIGNED 1
#define UNALIGNED 0
#define SIZE 64
#define ROUNDS 1

ULONG zz_perform_memtest_multi(void) {
//   uint32_t offset = 0x07001000;
   uint32_t offset = 0x00001000;
   uint32_t errors=0;
   printf("Testing CPU access to Z3660 Memory...\n");
//   errors+=zz_perform_memtest(offset, 1024);
//   errors+=zz_perform_memtest_rand(offset, 1024);
   errors+=zz_perform_memtest_cross((uint32_t)zz_cd->cd_BoardAddr+offset, SIZE, ROUNDS, ALIGNED,
      TEST_32_32|
      TEST_32_16|
      TEST_32_8 |
      TEST_16_32|
      TEST_16_16|
      TEST_16_8 |
      TEST_8_32 |
      TEST_8_16 |
      TEST_8_8  |
      0
   );

   offset = 0x07000000;
   printf("Testing CPU access to Z3660 Memory...\n");
//   errors+=zz_perform_memtest(offset, 1024);
//   errors+=zz_perform_memtest_rand(offset, 1024);
   errors+=zz_perform_memtest_cross((uint32_t)zz_cd->cd_BoardAddr+offset, SIZE, ROUNDS, ALIGNED,
      TEST_32_32|
      TEST_32_16|
      TEST_32_8 |
      TEST_16_32|
      TEST_16_16|
      TEST_16_8 |
      TEST_8_32 |
      TEST_8_16 |
      TEST_8_8  |
      0
   );

/*
   errors+=zz_perform_memtest_cross((uint32_t)zz_cd->cd_BoardAddr+offset, SIZE, ROUNDS, UNALIGNED,
      TEST_32_32|
      TEST_32_16|
//      TEST_32_8 |
//      TEST_16_32|
//      TEST_16_16|
//      TEST_16_8 |
//      TEST_8_32 |
//      TEST_8_16 |
//      TEST_8_8  | // this case is always aligned, so no need to test it in unaligned mode
      0
   );
*/
/*
   offset = 0x00100000;
   printf("Testing CPU access to CHIP...\n");
   errors+=zz_perform_memtest_cross(offset, 1024, ROUNDS, 1,
      TEST_32_32|
      TEST_32_16|
      TEST_32_8 |
      TEST_16_32|
      TEST_16_16|
      TEST_16_8 |
      TEST_8_32 |
      TEST_8_16 |
      TEST_8_8  |
      0
   );
*/
   //zz_perform_memtest_fpgareg();
   printf("Bus Test finished with %ld total errors\n",errors);

   return 0;
}

/* Recompute the read-only ns / MHz columns of the Timings page, mirroring the
 * ARM ZTop ns_repaint(): base = 200*M/D; MHz[i]=base/div[i]; ns[i]=
 * 1000*div[i]/base/360*phase[i], shown only when valid (base 800..1600, each
 * freq < 200 MHz, phase_ns < 100). */
/* Timing values currently shown in the Timings tab (M/D/phase/divider). */

/* Fill the Timings widgets (M/D/phase/div) from the card's REG_ZZ_TIMING_*
 * registers. The firmware seeds them from its cd[] (at boot and whenever the
 * frequency index is written), so this mirrors the ARM ns_repaint()/textedits
 * which read their own cd[timing_selected]. */
void ztop_timings_load(struct Window *win)
{
   int i;
   uint32_t v;

   /* Write straight into each gadget's own STRINGA_Buffer so the class keeps
    * using that memory as the current value (the same storage the reads use). */
   v = zz_get_reg(REG_ZZ_TIMING_M);
   snprintf(tim_m_buf, sizeof(tim_m_buf), "%d", (int)v);
   SetGadgetAttrs(gadgets[GID_TIMING_M], win, NULL, STRINGA_TextVal, (ULONG)tim_m_buf, TAG_DONE);
   v = zz_get_reg(REG_ZZ_TIMING_D);
   snprintf(tim_d_buf, sizeof(tim_d_buf), "%d", (int)v);
   SetGadgetAttrs(gadgets[GID_TIMING_D], win, NULL, STRINGA_TextVal, (ULONG)tim_d_buf, TAG_DONE);

   for (i = 0; i < 6; i++) {
      v = zz_get_reg(REG_ZZ_TIMING_PHASE_0 + 4 * i);
      snprintf(tim_phase_buf[i], sizeof(tim_phase_buf[i]), "%d", (int)v);
      SetGadgetAttrs(gadgets[GID_TIMING_PHASE_0 + i], win, NULL,
                     STRINGA_TextVal, (ULONG)tim_phase_buf[i], TAG_DONE);
   }
   for (i = 0; i < 5; i++) {
      v = zz_get_reg(REG_ZZ_TIMING_DIV_0 + 4 * i);
      snprintf(tim_div_buf[i], sizeof(tim_div_buf[i]), "%d", (int)v);
      SetGadgetAttrs(gadgets[GID_TIMING_DIV_0 + i], win, NULL,
                     STRINGA_TextVal, (ULONG)tim_div_buf[i], TAG_DONE);
   }
}

/* Read the Timings M/D/phase/divider widgets into the card registers. Used by
 * the per-field GADGETUP handler. Reads the gadget buffers directly (a stable
 * read, see the note where the buffers are declared). */
void zz_fill_timings_from_widgets(void)
{
   int v, i;
   v = atoi(tim_m_buf); zz_set_reg(REG_ZZ_TIMING_M, v);
   v = atoi(tim_d_buf); zz_set_reg(REG_ZZ_TIMING_D, v);
   for (i = 0; i < 6; i++) {
      v = atoi(tim_phase_buf[i]);
      zz_set_reg(REG_ZZ_TIMING_PHASE_0 + 4 * i, v);
   }
   for (i = 0; i < 5; i++) {
      v = atoi(tim_div_buf[i]);
      zz_set_reg(REG_ZZ_TIMING_DIV_0 + 4 * i, v);
   }
}

void ztop_timings_recompute(struct Window *win)
{
   float base_MHz, phase_f;
   int m, d;
   /* Result / read-only columns are written straight into the gadgets' own
    * STRINGA_Buffer (a stable, always-valid string; see the buffers' note). */
   char *tbase = tim_base_buf;
   char (*tmhz)[16] = tim_mhz_buf;
   char (*tns)[16] = tim_ns_buf;
   int i;
   int base_ok = 1;
   int apply_ok = 1;

   m = atoi(tim_m_buf);
   d = atoi(tim_d_buf);

   if (d <= 0) { base_MHz = 0; base_ok = 0; }
   else {
      base_MHz = 200.0f * m / d;
      if (base_MHz < 800.0f || base_MHz > 1600.0f) { base_MHz = 0; base_ok = 0; }
   }

   if (base_ok) snprintf(tbase, sizeof(tim_base_buf), "= %5.2f MHz    ", base_MHz);
   else         strcpy(tbase, "= ----- MHz    ");
   /* Fixed width so the trailing spaces always wipe the previous value. */
   while (strlen(tbase) < 15) strcat(tbase, " ");
   SetGadgetAttrs(gadgets[GID_TIMING_BASE], win, NULL,
                  GA_Text, (ULONG)tbase, TAG_DONE);

   for (i = 0; i < 5; i++) {
      int phase, div;
      phase = atoi(tim_phase_buf[i]);
      div = atoi(tim_div_buf[i]);

      /* MHz column: no trailing spaces -- the box has its own buffer and the
       * whole string is replaced each time. Trailing spaces only made the text
       * wider than the cell, so it got clipped to "0.00". */
      if (base_ok && div > 0 && (base_MHz / div) < 200.0f)
         snprintf(tmhz[i], sizeof(tmhz[i]), "%5.2f", base_MHz / div);
      else
         snprintf(tmhz[i], sizeof(tmhz[i]), "-----");
      SetGadgetAttrs(gadgets[GID_TIMING_MHZ_0 + i], win, NULL,
                     STRINGA_TextVal, (ULONG)tmhz[i], TAG_DONE);

      /* ns column */
      if (base_ok) phase_f = 1000.0f * div / base_MHz / 360.0f * phase;
      else         phase_f = 1000.0f;
      if (phase_f < 100.0f && base_ok && div > 0 && (base_MHz / div) < 200.0f)
         snprintf(tns[i], sizeof(tns[i]), "%+5.1f", phase_f);
      else
         snprintf(tns[i], sizeof(tns[i]), "----");
      SetGadgetAttrs(gadgets[GID_TIMING_NS_0 + i], win, NULL,
                     STRINGA_TextVal, (ULONG)tns[i], TAG_DONE);
   }
   /* Enable the Apply Timings button only when every row is valid, mirroring the
    * ARM ns_repaint() (apply_timings_button_enabled). */
   for (i = 0; i < 5 && apply_ok; i++) {
      int phase, div;
      phase = atoi(tim_phase_buf[i]);
      div = atoi(tim_div_buf[i]);
      if (!base_ok || div <= 0 || (base_MHz / div) >= 200.0f)
         apply_ok = 0;
      else if ((1000.0f * div / base_MHz / 360.0f * phase) >= 100.0f)
         apply_ok = 0;
   }
   apply_timings_button_enabled = (base_ok && apply_ok);
}

VOID handleGadgetEvent(struct Window *win,int gad, UWORD code)
{
   switch (gad)
   {
      case GID_INFO_BTN_REFRESH: {
         refresh_zz_info(win);
         break;
      }
      case GID_INFO_BTN_TEST: {
         zz_perform_memtest_multi();
         break;
      }
      case GID_INFO_JIT: {
         if(zz_get_emulation_used())
            zz_set_jit_enabled(code);
         else
            SetGadgetAttrs(gadgets[GID_INFO_JIT],windows[WID_MAIN], NULL,
                                                 CHECKBOX_Checked, FALSE,
                                                 TAG_END);
         refresh_zz_info(win);
         break;
      }
      case GID_INFO_LPF: {
         zz_set_lpf_freq(code);
         break;
      }
      case GID_BOOT_CPU_FREQ: {
         int inc=(code%CPU_FREQ_STEP)>=CPU_FREQ_THRESHOLD?CPU_FREQ_STEP:0;
         code=(code/CPU_FREQ_STEP)*CPU_FREQ_STEP;
         code+=inc;
//         sprintf(txt_buf, "%d", (int)code);
//         SetAttrs(gadgets[GID_INFO_CPU_FREQ], STRINGA_TextVal, txt_buf, TAG_END);

         SetGadgetAttrs(gadgets[GID_BOOT_CPU_FREQ],windows[WID_MAIN], NULL,
                                                      SLIDER_Level, code,
                                                      TAG_DONE);
         zz_set_cpu_freq(code);
         break;
      }
      case GID_BOOT_LIST_BOOTMODE: {
         zz_set_selected_bootmode(code);
         break;
      }
      case GID_BOOT_LIST_KICKSTART: {
         if(code>=num_kickstarts)
            SetAttrs(gadgets[GID_BOOT_LIST_KICKSTART], CHOOSER_Selected, 0,
                                                       CHOOSER_MaxLabels, num_kickstarts,
                                                       TAG_END);
         break;
      }
      case GID_BOOT_LIST_EXT_KICKSTART: {
         if(code>=num_ext_kickstarts)
            SetAttrs(gadgets[GID_BOOT_LIST_EXT_KICKSTART], CHOOSER_Selected, 0,
                                                           CHOOSER_MaxLabels, num_ext_kickstarts,
                                                           TAG_END);
         break;
      }
      case GID_BOOT_BTN_APPLY_BOOTMODE: {
         zz_set_apply_grp(ZT_GRP_BOOT);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_BOOTMODE, 0x55AA);
         break;
      }
      case GID_INFO_BTN_HARDREBOOT: {
         zz_set_hardreboot();
         break;
      }
      case GID_SCSI_BTN_APPLY_SCSI: {
         zz_set_apply_grp(ZT_GRP_SCSI);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_SCSI, 0x55AA);
         break;
      }
      case GID_ADF_BTN_APPLY_ADF: {
         zz_set_apply_grp(ZT_GRP_ADF);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_ADF, 0x55AA);
         break;
      }
      case GID_MISC_BTN_APPLY_MISC: {
         zz_set_apply_grp(ZT_GRP_MISC);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_MISC, 0x55AA);
         break;
      }
      case GID_INFO_BTN_APPLY_INFO: {
         zz_set_apply_grp(ZT_GRP_INFO);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_INFO, 0x55AA);
         break;
      }
      case GID_PRESET_BTN_APPLY_PRESET: {
         zz_set_apply_grp(ZT_GRP_PRESET);
         zz_set_apply_preset();
         zz_set_reg(REG_ZZ_APPLY_PRESET, 0x55AA);
         break;
      }
      case GID_PRESET_BTN_DELETE_PRESET: {
         zz_set_reg(REG_ZZ_DELETE_PRESET, 0x55AA);
         break;
      }
      case GID_BOOT_BTN_APPLY_ALL:
      case GID_SCSI_BTN_APPLY_ALL:
      case GID_ADF_BTN_APPLY_ALL:
      case GID_MISC_BTN_APPLY_ALL:
      case GID_PRESET_BTN_APPLY_ALL: {
         zz_set_apply_all();
         break;
      }
      case GID_BOOT_SCSIBOOT: {
         zz_set_scsiboot_enabled(code);
         break;
      }
      case GID_BOOT_ENABLETEST: {
         zz_set_test_enabled(code);
         break;
      }
      case GID_CPURAM_ENABLE: {
         zz_set_cpuram_enabled(code);
         break;
      }
      case GID_MOUNT_SD_0x76: {
         zz_set_mount_sd_0x76(code);
         break;
      }
      case GID_MOUNT_SD_ROOT: {
         zz_set_mount_sd_root(code);
         break;
      }

      case GID_INFO_MON_SWITCH_CTS: {
         zz_set_monitor_switch((get_monitor_switch()&(~0x01))|(code?0x01:0));
         break;
      }
      case GID_INFO_MON_SWITCH_SEL: {
         zz_set_monitor_switch((get_monitor_switch()&(~0x02))|(code?0x02:0));
         break;
      }
      case GID_INFO_CTS_ACT_LEVEL: {
         zz_set_monitor_switch((get_monitor_switch()&(~0x10))|(code?0x10:0));
         break;
      }
      case GID_INFO_SEL_ACT_LEVEL: {
         zz_set_monitor_switch((get_monitor_switch()&(~0x20))|(code?0x20:0));
         break;
      }
      case GID_BOOT_AUTOCONFIG_RAM: {
         zz_set_autoconfig_ram_enabled(code);
         break;
      }
      case GID_BOOT_AUTOCONFIG_RTG: {
         zz_set_autoconfig_rtg_enabled(code);
         break;
      }
      case GID_MISC_MAC: {
//         zz_set_lpf_freq(code);
         break;
      }
      case GID_MISC_BPTON: {
//         code=code-(code%100);
//         SetAttrs( gadgets[GID_MISC_BPTON], SLIDER_Level,  code, TAG_DONE);
         if(code==0)
            SetAttrs( gadgets[GID_MISC_BPTON], SLIDER_LevelFormat,  " Disabled", TAG_DONE);
         else
            SetAttrs( gadgets[GID_MISC_BPTON], SLIDER_LevelFormat,  "%4ld.0 us", TAG_DONE);
         RefreshGadgets(gadgets[GID_MISC_BPTON], win, NULL);
         zz_set_bpton(code);
         break;
      }
      case GID_MISC_BPTOFF: {
         zz_set_bptoff(code);
         break;
      }
      /* --- ZTop timings: each change writes its REG_ZZ_TIMING_* immediately and
       * recomputes the ns / MHz columns (like the ARM ns_repaint). The Apply button
       * triggers REG_ZZ_APPLY_TIMINGS (the firmware applies). --- */
      case GID_TIMING_FREQ: {
         timing_freq_index = code;
         zz_set_reg(REG_ZZ_TIMING_INDEX, timing_freq_index);
         /* The firmware re-seeds the timing registers with the picked cd[] entry;
          * read them back to fill the M/D/phase/divider widgets (parity with the
          * ARM, which loads them from its own cd[]). */
         ztop_timings_load(win);
         ztop_timings_recompute(win);
         break;
      }
      case GID_TIMING_M:
      case GID_TIMING_D:
      case GID_TIMING_PHASE_0:
      case GID_TIMING_PHASE_1:
      case GID_TIMING_PHASE_2:
      case GID_TIMING_PHASE_3:
      case GID_TIMING_PHASE_4:
      case GID_TIMING_PHASE_5:
      case GID_TIMING_DIV_0:
      case GID_TIMING_DIV_1:
      case GID_TIMING_DIV_2:
      case GID_TIMING_DIV_3:
      case GID_TIMING_DIV_4: {
         zz_fill_timings_from_widgets();
         ztop_timings_recompute(win);
         break;
      }
      case GID_TIMING_BTN_APPLY: {
         if (apply_timings_button_enabled)
            zz_set_reg(REG_ZZ_APPLY_TIMINGS, 0x55AA);
         break;
      }
      case GID_TIMING_BTN_APPLY_ALL: {
         /* Mirrors the ARM b_apply_all_timings (disabled with Apply Timings). */
         if (apply_timings_button_enabled)
            zz_set_apply_all();
         break;
      }
      /* Tab change: the ClickTab already switches the ReAction page; we
       * only synchronize the portable navigation model (ztop_nav) with what
       * the user has selected. In the WMHI_GADGETUP event of a
       * ClickTab, `code` is the index of the pressed tab (0-based). Labels:
       * Info=0, Boot=1, SCSI=2, ADF=3, Misc=4, Preset=5, Timings=6, so
       * zt_tab_t (=1..7) = code + 1. */
      case GID_CLICKTAB: {
         zt_tab_t t = (zt_tab_t)(code + ZT_TAB_INFO); /* 0..6 -> 1..7 */
         if (ztop_nav_valid(t))
            ztop_nav_set(t);
         /* Entering the Timings tab: load the current timing values from the
          * card registers (seeded by the firmware from cd[]). */
         if (t == ZT_TAB_TIMINGS) {
            GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_TIMING_FREQ], (ULONG *)&timing_freq_index);
            zz_set_reg(REG_ZZ_TIMING_INDEX, timing_freq_index);
            ztop_timings_load(win);
            ztop_timings_recompute(win);
         }
         break;
      }
      case GID_PRESET_CB0:
      case GID_PRESET_CB1:
      case GID_PRESET_CB2:
      case GID_PRESET_CB3:
      case GID_PRESET_CB4:
      case GID_PRESET_CB5:
      case GID_PRESET_CB6:
      case GID_PRESET_CB7:
      case GID_PRESET_CB8: {
         int i;
         for(i=0;i<9;i++)
            SetAttrs( gadgets[i+GID_PRESET_CB0], CHECKBOX_Checked, FALSE, TAG_DONE);
         SetAttrs( gadgets[gad], CHECKBOX_Checked, TRUE, TAG_DONE);
         for(i=0;i<9;i++)
            RefreshGadgets(gadgets[i+GID_PRESET_CB0], win, NULL);
         zz_set_selected_preset(win, gad-GID_PRESET_CB0);
         refresh_zz_info(win);
         break;
      }
   }
}
VOID free_listview_list(struct List *list)
{
   struct Node *node, *nextnode;

   node = list->lh_Head;
   while (nextnode = node->ln_Succ)
   {
      FreeVec(node);
      node = nextnode;
   }
   NewList(list);
}

#include <intuition/intuition.h>
#include <intuition/screens.h>
 
#include <proto/exec.h>
#include <proto/dos.h>
#include <proto/intuition.h>

BOOL processMenus(UWORD menuNumber)
{
   UWORD menuNum;
   UWORD itemNum;
//   UWORD subNum;

   menuNum = MENUNUM(menuNumber);
   itemNum = ITEMNUM(menuNumber);
//   subNum  = SUBNUM(menuNumber);

   if(menuNum==0)
   {
      if(itemNum==0) // About
      {
         char message[100];
         if(Z3660_ZTOP_VERSION_MINOR>0)
            snprintf(message, sizeof(message), Z3660_ZTOP_VERSION_MAJOR " BETA %d", Z3660_ZTOP_VERSION_MINOR);
         else
            strcpy(message,Z3660_ZTOP_VERSION_MAJOR);
         Pop(message);
      }
      else if (itemNum==2) // Quit
      {
         return(TRUE);
      }
   }
   return(FALSE);
}
int main(void)
{
   int i;
   int font_height,font_width;
   struct MsgPort *AppPort;
   struct Screen *my_screen;
   struct DrawInfo *drinfo;
//#define NEWSCREEN__
#ifdef NEWSCREEN__
   uint16_t pens[] = { 0xFFFF };
   struct IntuitionIFace *IIntuition;
   struct Screen *new_screen;
#endif
   Object *objects[OID_LAST];

   ztop_log_open();
   ztop_log("main: start");

   /* Global bases required by reaction.lib (GetAttrsA/SetAttrsA reference
    * _IntuitionBase and _UtilityBase directly). SysBase is provided by exec. */
   if (!(UtilityBase = OpenLibrary((CONST_STRPTR)"utility.library", 0L))) {
      ztop_log("main: OpenLibrary utility.library failed");
      errorMessage("Requires utility.library");
      ztop_log_close();
      return 0;
   }
   if (!(IntuitionBase = (struct IntuitionBase *)OpenLibrary((CONST_STRPTR)"intuition.library", 0L))) {
      ztop_log("main: OpenLibrary intuition.library failed");
      errorMessage("Requires intuition.library");
      ztop_log_close();
      return 0;
   }
   if (!(GfxBase = (struct GfxBase *)OpenLibrary((CONST_STRPTR)"graphics.library", 0L))) {
      ztop_log("main: OpenLibrary graphics.library failed");
      errorMessage("Requires graphics.library");
      ztop_log_close();
      return 0;
   }
   ztop_log("main: intuition/utility/graphics opened");

   /* Point the catalog pointer arrays at their writable buffers (they are
    * filled by the load loops that run inside refresh_zz_info, before the
    * choosers are created). */
   init_catalogs();

   if (!(ExpansionBase = (struct Library*)OpenLibrary((CONST_STRPTR)"expansion.library",0L))) {
      ztop_log("main: OpenLibrary expansion.library failed");
      errorMessage("Requires expansion.library");
      ztop_log_close();
      return 0;
   }
   ztop_log("main: expansion.library opened");

   zz_cd = (struct ConfigDev*)FindConfigDev(zz_cd,0x144B,0x1);
   ztop_log(zz_cd ? "main: FindConfigDev found board" : "main: FindConfigDev miss");
   if (!zz_cd) {
//      CloseLibrary(ExpansionBase);
#ifndef UAETEST
      {
         struct ConfigDev *last_CD = NULL;
         struct ConfigDev *new_zz_cd = NULL;
//         errorMessage("Z3660 not found. Looking at $10000000 if it is there...\n");
         new_zz_cd = (struct ConfigDev*)malloc(sizeof(struct ConfigDev));
         memset(new_zz_cd, 0, sizeof(struct ConfigDev));
         while((last_CD=FindConfigDev(last_CD,-1L,-1L))) /* search for all ConfigDevs */
         {
            if(last_CD->cd_Node.ln_Succ==NULL)
            {
               break;
            }
         }
         new_zz_cd->cd_Node.ln_Type = NT_DEVICE;
         new_zz_cd->cd_Node.ln_Name = "Z3660";
         new_zz_cd->cd_Node.ln_Pri = 0;
         new_zz_cd->cd_Node.ln_Succ = NULL;
         new_zz_cd->cd_Node.ln_Pred = &last_CD->cd_Node;
         new_zz_cd->cd_Flags = 0;
         new_zz_cd->cd_BoardAddr=(APTR)0x10000000; /* where in memory the board was placed */
         new_zz_cd->cd_BoardSize=0x8000000;	/* 128MB size of board in bytes */
         new_zz_cd->cd_Rom.er_Type = ERT_ZORROIII | 2; // ZorroIII and 128 MB
         new_zz_cd->cd_Rom.er_Manufacturer = 0x144B;
         new_zz_cd->cd_Rom.er_Product = 0x1;
         new_zz_cd->cd_Rom.er_Flags = 0;
         new_zz_cd->cd_Rom.er_InitDiagVec = 0;
         //UWORD		cd_SlotAddr;	/* which slot number (PRIVATE) */
         //UWORD		cd_SlotSize;	/* number of slots (PRIVATE) */
         //APTR		cd_Driver;	/* pointer to node of driver */
         //struct ConfigDev *	cd_NextCD;	/* linked list of drivers to config */
         //ULONG		cd_Unused[4];	/* for whatever the driver wants */
         AddConfigDev(new_zz_cd);
         zz_cd = new_zz_cd;
         ztop_log("main: synthetic ConfigDev created");
      }
#endif
   }

   zz_regs = (UBYTE*)zz_cd->cd_BoardAddr;
   ztop_log("main: zz_regs assigned");

   {
      uint32_t fwrev = zz_get_reg(REG_ZZ_FW_VERSION);

      int fwrev_major = fwrev>>8;
      if(fwrev_major!=1)
      {
         ztop_log("main: firmware major mismatch");
         errorMessage("Z3660 not found.\n");
         CloseLibrary(ExpansionBase);
         ztop_log_close();
         exit(0);
      }
   } 
   ztop_log("main: firmware check ok");
   CloseLibrary(ExpansionBase);
   ztop_log("main: expansion.library closed");
   my_screen = ((struct IntuitionBase *)IntuitionBase)->FirstScreen;
   drinfo = GetScreenDrawInfo(my_screen);
   ztop_log(drinfo ? "main: GetScreenDrawInfo ok" : "main: GetScreenDrawInfo failed");

   font_height=drinfo->dri_Font->tf_YSize;
   font_width=drinfo->dri_Font->tf_XSize;
#ifdef NEWSCREEN__
   new_screen=NULL;

   if(my_screen->Width<500 || my_screen->Height<=200)
   {
      new_screen = OpenScreenTags(NULL,
         SA_Pens, pens,
         SA_Depth, 2,
         SA_Width, 640,
         SA_Height,480,
         SA_AutoScroll, TRUE,
         SA_OffScreenDragging, TRUE,
         TAG_END);
      if (new_screen != NULL)
      {
         /* screen successfully opened */
      }
   }
 #endif

   NewList(&dlist);
   ztop_log("main: NewList done");

   ztop_log("main: ensure_reaction_bases start");
   if (!ensure_reaction_bases())
   {
      if(!ButtonBase)
         errorMessage("gadget/button.gadget not found.\n");
      if(!CheckBoxBase)
         errorMessage("gadget/checkbox.gadget not found.\n");
      if(!ChooserBase)
         errorMessage("gadget/chooser.gadget not found.\n");
      if(!SliderBase)
         errorMessage("gadget/slider.gadget not found.\n");
      if(!ClickTabBase)
         errorMessage("gadget/clicktab.gadget not found.\n");
      if(!LabelBase)
         errorMessage("images/label.image not found.\n");
      if(!LayoutBase)
         errorMessage("gadget/layout.gadget not found.\n");
      if(!ListBrowserBase)
         errorMessage("gadget/listbrowser.gadget not found.\n");
      if(!StringBase)
         errorMessage("gadget/string.gadget not found.\n");
      if(!SpaceBase)
         errorMessage("gadget/space.gadget not found.\n");
      if(!WindowBase)
         errorMessage("window.class not found.\n");
      ztop_log("main: ensure_reaction_bases failed");
      ztop_log_close();
      return(30);
   }
   ztop_log("main: ensure_reaction_bases ok");

   ztop_log_ptr("main: ChooserBase", ChooserBase);

   ztop_log("main: before ChooserLabelsA kickstarts");

   kickstarts_list = ChooserLabelsA((STRPTR *)kickstarts);
   ztop_log_ptr("main: kickstarts_list", kickstarts_list);

   ztop_log("main: before ChooserLabelsA ext_kickstarts");
   ext_kickstarts_list = ChooserLabelsA((STRPTR *)ext_kickstarts);
   ztop_log_ptr("main: ext_kickstarts_list", ext_kickstarts_list);

   ztop_log("main: before ChooserLabelsA scsis");
   scsis_list = ChooserLabelsA((STRPTR *)scsis);
   adfs_list = ChooserLabelsA((STRPTR *)adfs);
   timing_freqs_list = ChooserLabelsA((STRPTR *)timing_freqs);
   screen_res_list = ChooserLabelsA((STRPTR *)screen_res_names);
   arm_freq_list = ChooserLabelsA((STRPTR *)arm_freq_names);
   ztop_log_ptr("main: scsis_list", scsis_list);
   ztop_log("main: chooser labels created");

   if ( AppPort = CreateMsgPort() )
   {
      ztop_log("main: AppPort created");
      struct List *tablabels = ClickTabs("Info","Boot","SCSI","ADF","Misc","Preset","Timings", NULL);
      if (tablabels)
      {
         ztop_log("main: tab labels created");
         /* Create the window object.
          */
         objects[OID_MAIN] = WindowObject,
//            WA_ScreenTitle, "Ztop 1.03",
            WA_Title, Z3660_ZTOP_VERSION_MAJOR,
            WA_Activate, TRUE,
            WA_DepthGadget, TRUE,
            WA_DragBar, TRUE,
            WA_CloseGadget, TRUE,
            WA_SizeGadget, FALSE,
#ifdef NEWSCREEN__
            WA_CustomScreen,   new_screen,
#endif
            WA_NewLookMenus, TRUE,
            WINDOW_NewMenu, mainmenu,
            WA_IDCMP, IDCMP_GADGETUP | IDCMP_CLOSEWINDOW | IDCMP_REFRESHWINDOW |
                      IDCMP_VANILLAKEY | IDCMP_RAWKEY | SLIDERIDCMP | STRINGIDCMP |
                      BUTTONIDCMP,
            WA_Flags, WFLG_SIMPLE_REFRESH,
            WINDOW_IconifyGadget, TRUE,
            WINDOW_IconTitle, "Z3660 Ztop",
            WINDOW_AppPort, AppPort,
            WINDOW_Position, WPOS_CENTERSCREEN,
            WINDOW_ParentGroup, gadgets[GID_MAIN] = VGroupObject,
               LAYOUT_DeferLayout, TRUE,
               LAYOUT_SpaceOuter, TRUE,
               LAYOUT_SpaceInner, TRUE,

               LAYOUT_AddChild,  gadgets[GID_CLICKTAB] = ClickTabObject,
                  GA_ID, GID_CLICKTAB,
                  GA_RelVerify, TRUE,
                  CLICKTAB_Labels, tablabels,

                  /* Embed the PageObject "inside" the Clicktab
                   * the clicktab's beveling will surround the page.
                   */
                  CLICKTAB_PageGroup, gadgets[GID_PAGE] = PageObject,
                     /* We will defer layout/render changing pages! */
                     LAYOUT_DeferLayout, TRUE,

                     PAGE_Add, gadgets[GID_PAGELAY1] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddChild, gadgets[GID_ALIGN2_1] = VLayoutObject,

                              LAYOUT_AddChild, gadgets[GID_INFO_FWVER] = StringObject,
                                 GA_ID, GID_INFO_FWVER,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"Firmware Version", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_VAUX] = StringObject,
                                 GA_ID, GID_INFO_VAUX,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"Aux Voltage (V)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_VINT] = StringObject,
                                 GA_ID, GID_INFO_VINT,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"Core Voltage (V)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_LTC_V1] = StringObject,
                                 GA_ID, GID_INFO_LTC_V1,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"LTC (3V3) Vdd (V)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_LTC_V2] = StringObject,
                                 GA_ID, GID_INFO_LTC_V2,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"LTC (5V) Vcc (V)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                           LayoutEnd,

                           SPACE,

                           LAYOUT_AddChild, gadgets[GID_ALIGN2_2] = VLayoutObject,

                              LAYOUT_AddChild, gadgets[GID_INFO_CPU_FREQ] = StringObject,
                                 GA_ID, GID_INFO_CPU_FREQ,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"CPU Frequency (MHz)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_TEMP] = StringObject,
                                 GA_ID, GID_INFO_TEMP,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"FPGA Core Temp (C)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_LTC_TEMP] = StringObject,
                                 GA_ID, GID_INFO_LTC_TEMP,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"LTC Temp (C)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, gadgets[GID_INFO_LTC_060_TEMP] = StringObject,
                                 GA_ID, GID_INFO_LTC_060_TEMP,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, 48,
                                 STRINGA_TextVal, "",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                                 StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"LTC (060 THERM) (C)", LabelEnd,
                              CHILD_MinWidth, INFO_STR_WIDTH,
                              CHILD_MaxWidth, INFO_STR_WIDTH+20,

                              LAYOUT_AddChild, HLayoutObject,
                                 SPACE,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_INFO_JIT] = CheckBoxObject,
                                    GA_ID, GID_INFO_JIT,
                                    GA_RelVerify, TRUE,
                                    GA_Text, "JIT Enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 SPACE,
                              LayoutEnd,


                           LayoutEnd,


                        LayoutEnd,

                        SPACE,
                        SPACE,

                        /* Info configuration (parity with ARM tab Info):
                           row 1: Boot Screen Res. + ARM Freq.
                           row 2: Doubled Cursor (with a filler label).
                           row 3: Mon. Switch CTS + CTS act. level
                           row 4: Mon. Switch SEL + SEL act. level
                           then the two Mon. Switch rows. */
                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_INFO_BOOTSCREEN_RES] = ChooserObject,
                              GA_ID, GID_INFO_BOOTSCREEN_RES,
                              GA_RelVerify, TRUE,
                              CHOOSER_Labels, screen_res_list,
                              CHOOSER_Selected, 0,
                              CHOOSER_PopUp, TRUE,
                              CHOOSER_DropDown, FALSE,
                              CHOOSER_AutoFit, FALSE,
                           ChooserEnd,
                           CHILD_NominalSize, TRUE,
                           CHILD_Label, LabelObject, LABEL_Text, "Boot Screen Res.", LabelEnd,
                           CHILD_WeightedHeight, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_INFO_ARM_FREQ] = ChooserObject,
                              GA_ID, GID_INFO_ARM_FREQ,
                              GA_RelVerify, TRUE,
                              CHOOSER_Labels, arm_freq_list,
                              CHOOSER_Selected, 0,
                              CHOOSER_PopUp, TRUE,
                              CHOOSER_DropDown, FALSE,
                              CHOOSER_AutoFit, FALSE,
                           ChooserEnd,
                           CHILD_NominalSize, TRUE,
                           CHILD_Label, LabelObject, LABEL_Text, "ARM Freq. (MHz)", LabelEnd,
                           CHILD_WeightedHeight, 0,
                        LayoutEnd,

                        SPACE,

                        /* Doubled Cursor on its own row; the filler label keeps it
                         * on the same column as Boot Screen Res. above. */
                        LAYOUT_AddChild, HGroupObject,
                           LAYOUT_AddChild, gadgets[GID_INFO_DOUBLED_CURSOR] = CheckBoxObject,
                              GA_ID, GID_INFO_DOUBLED_CURSOR,
                              GA_RelVerify, TRUE,
                              GA_Text, "  Doubled Cursor",
                              CHECKBOX_TextPlace, PLACETEXT_LEFT,
                           CheckBoxEnd,
                           CHILD_WeightedWidth, 0,
                        LayoutEnd,

                        LAYOUT_AddChild, HLayoutObject,

                           LAYOUT_AddChild, gadgets[GID_ALIGN3_1] = VLayoutObject,

                              LAYOUT_AddChild, gadgets[GID_ALIGN6_1] = HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_INFO_MON_SWITCH_CTS] = CheckBoxObject,
                                    GA_ID, GID_INFO_MON_SWITCH_CTS,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "Mon. Switch CTS",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, gadgets[GID_ALIGN6_2] = HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_INFO_MON_SWITCH_SEL] = CheckBoxObject,
                                    GA_ID, GID_INFO_MON_SWITCH_SEL,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "Mon. Switch SEL",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,
                           LayoutEnd,

                           LAYOUT_AddChild, gadgets[GID_ALIGN3_2] = VLayoutObject,
                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_INFO_CTS_ACT_LEVEL] = CheckBoxObject,
                                    GA_ID, GID_INFO_CTS_ACT_LEVEL,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "CTS act. level",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,
                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_INFO_SEL_ACT_LEVEL] = CheckBoxObject,
                                    GA_ID, GID_INFO_SEL_ACT_LEVEL,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "SEL act. level",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                                 LayoutEnd,
                                 CHILD_WeightedHeight, 0,

                           LayoutEnd,
                           LAYOUT_AddChild, gadgets[GID_ALIGN3_3] = VLayoutObject,
                              SPACE,
                           LayoutEnd,
                        LayoutEnd,

                        SPACE,
                        SPACE,

                        LAYOUT_AddChild, HGroupObject,

                           LAYOUT_AddChild, gadgets[GID_INFO_LPF] = SliderObject,
                              GA_ID, GID_INFO_LPF,
                              GA_RelVerify, TRUE,
                              SLIDER_Min,          0,
                              SLIDER_Max,      23900,
                              SLIDER_Level,    23900,
                              SLIDER_Orientation,  SLIDER_HORIZONTAL,
                              SLIDER_LevelPlace,   PLACETEXT_ABOVE,
                              SLIDER_LevelMaxLen,  8,
                              SLIDER_LevelFormat,  "%ld Hz",
                              SLIDER_Ticks,        25,
                              SLIDER_ShortTicks,   TRUE,
                           SliderEnd,
                           Label("Audio Lowpass Filter"),
                           CHILD_WeightedHeight, 0,
                           CHILD_MaxWidth, 280,
                        LayoutEnd,

                        SPACE,

                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           /* Apply Info sits just before Hard Reboot. */
                           LAYOUT_AddChild, gadgets[GID_INFO_BTN_APPLY_INFO] = ButtonObject,
                              GA_ID, GID_INFO_BTN_APPLY_INFO,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply Info",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_INFO_BTN_HARDREBOOT] = ButtonObject,
                              GA_ID, GID_INFO_BTN_HARDREBOOT,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Hard Reboot",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_INFO_BTN_TEST] = ButtonObject,
                              GA_ID, GID_INFO_BTN_TEST,
                              GA_RelVerify, TRUE,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Bus Test",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_INFO_BTN_REFRESH] = ButtonObject,
                              GA_ID, GID_INFO_BTN_REFRESH,
                              GA_RelVerify, TRUE,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Refresh",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,
                     PageEnd,

                     PAGE_Add, gadgets[GID_PAGELAY2] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

                        LAYOUT_AddChild,  HGroupObject,
                           LAYOUT_AddChild, VGroupObject,
                              LAYOUT_AddChild,  HGroupObject,
                                 SPACE,
                                 LAYOUT_AddImage, LabelObject,
                                    LABEL_Text,  "Boot Mode Selection",
                                 LabelEnd,  // Label
                                 SPACE,
                              LayoutEnd,
                              LAYOUT_AddChild,  HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_BOOT_LIST_BOOTMODE] = ListBrowserObject,
                                    GA_ID, GID_BOOT_LIST_BOOTMODE,
                                    GA_RelVerify, TRUE,
                                    LISTBROWSER_Labels, &dlist,
                                    LISTBROWSER_ShowSelected, TRUE,
                                    LISTBROWSER_VerticalProp, FALSE,
                                    LISTBROWSER_AutoFit, TRUE,
                                 LayoutEnd,
                                 CHILD_MinWidth,  (1+font_width)*15,
                                 CHILD_MaxWidth,  (1+font_width)*15,
                                 CHILD_MinHeight, (1+font_height)*NUM_BOOTMODES,
                                 CHILD_MaxHeight, (1+font_height)*NUM_BOOTMODES,
                                 SPACE,

                              LayoutEnd,

                              SPACE,
                              SPACE,
                              SPACE,

                              LAYOUT_AddChild, gadgets[GID_ALIGN4_1] = HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_MOUNT_SD_0x76] = CheckBoxObject,
                                    GA_ID, GID_MOUNT_SD_0x76,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "  MOUNT SD 0x76",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, gadgets[GID_ALIGN4_2] = HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_MOUNT_SD_ROOT] = CheckBoxObject,
                                    GA_ID, GID_MOUNT_SD_ROOT,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "  MOUNT SD ROOT",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,
                           LayoutEnd,
                           CHILD_WeightedHeight, 0,

                           LAYOUT_AddChild, VGroupObject,

                              LAYOUT_AddChild, gadgets[GID_BOOT_CPU_FREQ] = SliderObject,
                                 GA_ID, GID_BOOT_CPU_FREQ,
                                 GA_RelVerify, TRUE,
                                 SLIDER_Min,       50,
                                 SLIDER_Max,      120,
                                 SLIDER_Level,    120,
                                 SLIDER_Orientation,  SLIDER_HORIZONTAL,
                                 SLIDER_LevelPlace,   PLACETEXT_ABOVE,
                                 SLIDER_LevelMaxLen,  7,
                                 SLIDER_KnobDelta,     CPU_FREQ_STEP,
                                 SLIDER_LevelFormat,  "%ld MHz",
                                 SLIDER_Ticks,        (120-50)/5+1,
                                 SLIDER_ShortTicks,   TRUE,
                              SliderEnd,
                              Label("CPU Frequency"),
                              CHILD_WeightedHeight, 0,
                              /* Fixed width: without a cap the slider stretches to the
                               * whole page and widens the window. */
                              CHILD_MaxWidth, 200,

                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_BOOT_SCSIBOOT] = CheckBoxObject,
                                    GA_ID, GID_BOOT_SCSIBOOT,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "SCSI BOOT enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_BOOT_AUTOCONFIG_RAM] = CheckBoxObject,
                                    GA_ID, GID_BOOT_AUTOCONFIG_RAM,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "AUTOC RAM enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_BOOT_AUTOCONFIG_RTG] = CheckBoxObject,
                                    GA_ID, GID_BOOT_AUTOCONFIG_RTG,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "AUTOC RTG enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_BOOT_ENABLETEST] = CheckBoxObject,
                                    GA_ID, GID_BOOT_ENABLETEST,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "     TEST enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                              LAYOUT_AddChild, gadgets[GID_ALIGN5] = HGroupObject,
                                 SPACE,
                                 LAYOUT_AddChild, gadgets[GID_CPURAM_ENABLE] = CheckBoxObject,
                                    GA_ID, GID_CPURAM_ENABLE,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 24,
                                    GA_Text, "  CPU RAM enabled",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                                 SPACE,
                              LayoutEnd,
                              CHILD_WeightedHeight, 0,

                           LayoutEnd,
                           CHILD_WeightedHeight, 0,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,

                        LAYOUT_AddChild, HGroupObject,
                           LAYOUT_SpaceInner, TRUE,
                           LAYOUT_AddChild, gadgets[GID_BOOT_LIST_KICKSTART] = ChooserObject,
                              GA_ID, GID_BOOT_LIST_KICKSTART,
                              GA_RelVerify, TRUE,
                              CHOOSER_Labels, kickstarts_list,
                              CHOOSER_Selected, 0,
                              CHOOSER_PopUp, FALSE,
                              CHOOSER_DropDown, FALSE,
                              CHOOSER_AutoFit, FALSE,
                           ChooserEnd,
                           CHILD_NominalSize, TRUE,
                           CHILD_Label, LabelObject, LABEL_Text, "Kickstart ", LabelEnd,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        LAYOUT_AddChild, HGroupObject,
                           LAYOUT_SpaceInner, TRUE,
                           LAYOUT_AddChild, gadgets[GID_BOOT_LIST_EXT_KICKSTART] = ChooserObject,
                              GA_ID, GID_BOOT_LIST_EXT_KICKSTART,
                              GA_RelVerify, TRUE,
                              CHOOSER_Labels, ext_kickstarts_list,
                              CHOOSER_Selected, 0,
                              CHOOSER_PopUp, FALSE,
                              CHOOSER_DropDown, FALSE,
                              CHOOSER_AutoFit, FALSE,
                           ChooserEnd,
                           CHILD_NominalSize, TRUE,
                           CHILD_Label, LabelObject, LABEL_Text, "Ext Kicks.", LabelEnd,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,
                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_BOOT_BTN_APPLY_BOOTMODE] = ButtonObject,
                              GA_ID, GID_BOOT_BTN_APPLY_BOOTMODE,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply Boot Mode",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_BOOT_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_BOOT_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                     PageEnd,

                     PAGE_Add, gadgets[GID_PAGELAY3] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

#define SCSI_CHOOSER(A,B) LAYOUT_AddChild, HGroupObject,                      \
                           LAYOUT_SpaceInner, TRUE,                           \
                           LAYOUT_AddChild, gadgets[GID_SCSI ## A] = ChooserObject,\
                              GA_ID, GID_SCSI ## A,                           \
                              GA_RelVerify, TRUE,                             \
                              CHOOSER_Labels, scsis_list,                     \
                              CHOOSER_Active, scsi[A],                        \
                              /*CHOOSER_Selected, scsis[A],*/                 \
                              CHOOSER_PopUp, TRUE,                            \
                              CHOOSER_DropDown, FALSE,                        \
                              CHOOSER_AutoFit, FALSE,                         \
                           ChooserEnd,                                        \
                           CHILD_NominalSize, TRUE,                           \
                           CHILD_Label, LabelObject, LABEL_Text, B, LabelEnd, \
                        LayoutEnd,                                            \
                        CHILD_WeightedHeight, 0

                        SCSI_CHOOSER(0,"SCSI0"),
                        SCSI_CHOOSER(1,"SCSI1"),
                        SCSI_CHOOSER(2,"SCSI2"),
                        SCSI_CHOOSER(3,"SCSI3"),
                        SCSI_CHOOSER(4,"SCSI4"),
                        SCSI_CHOOSER(5,"SCSI5"),
                        SCSI_CHOOSER(6,"SCSI6"),

                        SPACE,
                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_SCSI_BTN_APPLY_SCSI] = ButtonObject,
                              GA_ID, GID_SCSI_BTN_APPLY_SCSI,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply SCSI",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_SCSI_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_SCSI_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,
                     PageEnd,

                     PAGE_Add, gadgets[GID_PAGELAY6] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

#define ADF_CHOOSER(A,B) LAYOUT_AddChild, HGroupObject,                       \
                           LAYOUT_SpaceInner, TRUE,                           \
                           LAYOUT_AddChild, gadgets[GID_ADF ## A] = ChooserObject,\
                              GA_ID, GID_ADF ## A,                            \
                              GA_RelVerify, TRUE,                             \
                              CHOOSER_Labels, adfs_list,                      \
                              CHOOSER_Active, adf[A],                         \
                              CHOOSER_PopUp, TRUE,                            \
                              CHOOSER_DropDown, FALSE,                        \
                              CHOOSER_AutoFit, FALSE,                         \
                           ChooserEnd,                                        \
                           CHILD_NominalSize, TRUE,                           \
                           CHILD_Label, LabelObject, LABEL_Text, B, LabelEnd, \
                        LayoutEnd,                                            \
                        CHILD_WeightedHeight, 0

                        ADF_CHOOSER(0,"ADF0"),
                        ADF_CHOOSER(1,"ADF1"),
                        ADF_CHOOSER(2,"ADF2"),
                        ADF_CHOOSER(3,"ADF3"),
                        ADF_CHOOSER(4,"ADF4"),
                        ADF_CHOOSER(5,"ADF5"),
                        ADF_CHOOSER(6,"ADF6"),
                        ADF_CHOOSER(7,"ADF7"),

                        SPACE,
                        LAYOUT_AddChild, HLayoutObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_ADF_BTN_APPLY_ADF] = ButtonObject,
                              GA_ID, GID_ADF_BTN_APPLY_ADF,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width, 40,
                              GA_Height, 14,
                              GA_Text, "Apply ADF",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_ADF_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_ADF_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width, 40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,
                     PageEnd,

                     PAGE_Add, gadgets[GID_PAGELAY4] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddChild, VLayoutObject,

                              LAYOUT_AddChild, gadgets[GID_MISC_MAC] = StringObject,
                                 GA_ID, GID_MISC_MAC,
                                 GA_RelVerify, TRUE,
                                 STRINGA_MaxChars, MAC_STR_LEN,
                                 STRINGA_Buffer, (ULONG)mac_buf,
                                 STRINGA_TextVal, "00:00:00:00:00:00",
                                 STRINGA_Justification, GACT_STRINGCENTER,
                              StringEnd,
                              CHILD_Label, LabelObject, LABEL_Text,"MAC Address", LabelEnd,
                              CHILD_MaxWidth, 150+16,

                              SPACE,

                              LAYOUT_AddChild, gadgets[GID_MISC_BPTON] = SliderObject,
                                 GA_ID, GID_MISC_BPTON,
                                 GA_RelVerify, TRUE,
                                 SLIDER_Min,          0,
                                 SLIDER_Max,       2000,
                                 SLIDER_Level,        0,
                                 SLIDER_Orientation,  SLIDER_HORIZONTAL,
                                 SLIDER_LevelPlace,   PLACETEXT_RIGHT,
                                 SLIDER_KnobDelta,  100,
                                 SLIDER_LevelMaxLen,  9,
                                 SLIDER_LevelFormat,  "%4ld.0 us",
                                 SLIDER_Ticks,       21,
                                 SLIDER_ShortTicks,   TRUE,
                              SliderEnd,
                              Label("Beeper Ton "),
                              CHILD_WeightedHeight, 0,
                              CHILD_MaxWidth, 280,

                              SPACE,

                              LAYOUT_AddChild, gadgets[GID_MISC_BPTOFF] = SliderObject,
                                 GA_ID, GID_MISC_BPTOFF,
                                 GA_RelVerify, TRUE,
                                 SLIDER_Min,          0,
                                 SLIDER_Max,         20,
                                 SLIDER_Level,        0,
                                 SLIDER_Orientation,  SLIDER_HORIZONTAL,
                                 SLIDER_LevelPlace,   PLACETEXT_RIGHT,
                                 SLIDER_KnobDelta,    1,
                                 SLIDER_LevelMaxLen,  9,
                                 SLIDER_LevelFormat,  "%4ld.0 ms",
                                 SLIDER_Ticks,       21,
                                 SLIDER_ShortTicks,   TRUE,
                              SliderEnd,
                              Label("Bepper Toff"),
                              CHILD_WeightedHeight, 0,
                              CHILD_MaxWidth, 280,

                           LayoutEnd,
                           CHILD_WeightedHeight, 0,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,
                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_MISC_BTN_APPLY_MISC] = ButtonObject,
                              GA_ID, GID_MISC_BTN_APPLY_MISC,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply Misc",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_MISC_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_MISC_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                     PageEnd,

                     PAGE_Add, gadgets[GID_PAGELAY5] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddChild, VLayoutObject,
#define PRESET_TEXT(A,B)      LAYOUT_AddChild, HLayoutObject,                                   \
                                 LAYOUT_AddChild, gadgets[GID_PRESET ## A] = StringObject,      \
                                    GA_ID, GID_PRESET ## A,                                      \
                                    GA_RelVerify, TRUE,                                         \
                                    STRINGA_MaxChars, 48,                                       \
                                    STRINGA_Buffer, (ULONG)presets_buf[A],                      \
                                    STRINGA_TextVal, "",                                        \
                                    STRINGA_Justification, GACT_STRINGLEFT,                     \
                                 StringEnd,                                                     \
                                 CHILD_Label, LabelObject, LABEL_Text, B, LabelEnd,             \
                                 CHILD_MinWidth, 280,                                           \
                                 /*SPACE,*/                                                     \
                                 LAYOUT_AddChild, gadgets[GID_PRESET_CB ## A] = CheckBoxObject, \
                                    GA_ID, GID_PRESET_CB ## A,                                  \
                                    GA_RelVerify, TRUE,                                         \
                                    GA_TabCycle, TRUE,                                          \
                                    STRINGA_MaxChars, 0,                                        \
                                    GA_Text, "",                                                \
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,                         \
                                 CheckBoxEnd,                                                   \
                                 CHILD_WeightedWidth, 0,                                        \
                              LayoutEnd

                                 PRESET_TEXT(0,"Preset 0 Name"),
                                 PRESET_TEXT(1,"Preset 1 Name"),
                                 PRESET_TEXT(2,"Preset 2 Name"),
                                 PRESET_TEXT(3,"Preset 3 Name"),
                                 PRESET_TEXT(4,"Preset 4 Name"),
                                 PRESET_TEXT(5,"Preset 5 Name"),
                                 PRESET_TEXT(6,"Preset 6 Name"),
                                 PRESET_TEXT(7,"Preset 7 Name"),

                              LAYOUT_AddChild, HLayoutObject,
                                 LAYOUT_AddChild, gadgets[GID_PRESET_CB8] = CheckBoxObject,
                                    GA_ID, GID_PRESET_CB8,
                                    GA_RelVerify, TRUE,
                                    GA_TabCycle, TRUE,
                                    STRINGA_MaxChars, 0,
                                    GA_Text, " No Preset (will use z3660cfg.txt file as default)",
                                    CHECKBOX_TextPlace, PLACETEXT_LEFT,
                                 CheckBoxEnd,
                                 CHILD_WeightedWidth, 0,
                              LayoutEnd,
                           LayoutEnd,
                           CHILD_WeightedHeight, 0,

                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,
                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_PRESET_BTN_APPLY_PRESET] = ButtonObject,
                              GA_ID, GID_PRESET_BTN_APPLY_PRESET,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply Preset",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_PRESET_BTN_DELETE_PRESET] = ButtonObject,
                              GA_ID, GID_PRESET_BTN_DELETE_PRESET,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Delete Preset",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_PRESET_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_PRESET_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                     PageEnd,

                     /* --- Timings page (last tab) --- */
                     PAGE_Add, gadgets[GID_PAGELAY_TIMINGS] = VGroupObject,
                        LAYOUT_SpaceOuter, TRUE,
                        LAYOUT_SpaceInner, TRUE,

                        /* Timing frequency selector (-> cd[] index). The weighted
                         * spacer behind it absorbs the extra width so the chooser
                         * stays at its nominal size instead of stretching. */
                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddChild, gadgets[GID_TIMING_FREQ] = ChooserObject,
                              GA_ID, GID_TIMING_FREQ,
                              GA_RelVerify, TRUE,
                              CHOOSER_Labels, timing_freqs_list,
                              CHOOSER_Selected, 0,
                              CHOOSER_PopUp, TRUE,
                              CHOOSER_DropDown, FALSE,
                              CHOOSER_AutoFit, FALSE,
                           ChooserEnd,
                           CHILD_NominalSize, TRUE,
                           CHILD_Label, LabelObject, LABEL_Text, "Timing Freq.", LabelEnd,
                           CHILD_WeightedHeight, 0,
                           CHILD_WeightedWidth, 1, SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,

                        /* Column widths shared by the M/D line, the header and the
                         * rows so every column lines up. */
#define TIM_W_NAME  (9*8+6)
#define TIM_W_PHASE 52
#define TIM_W_NS    56
#define TIM_W_DIV   60
#define TIM_W_MHZ   60
/* LEFT indentation of all the rows of the Timings grid. It must be a
 * FIXED width, identical in all of them: with an elastic SPACE each row shared out the
 * surplus according to its number of children and the whole grid ended up shifted (the
 * Phase/ns/... header did not fall over the boxes). */
#define TIM_X0      60

                        /* "Clock Base": title of the resulting-value column
                         * ("= 1200.00 MHz"). Instead of computing offsets (the SPACE,
                         * the one of the layout, and the padding made the label fall over
                         * the box [30]), the "200 MHz" row is REPLICATED EXACTLY:
                         * same sequence of children and same widths, with EMPTY labels
                         * where that row has boxes. This way the text falls on the SAME
                         * grid, without guessing any number. */
#define TIM_W_RESULT 112
                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_X0-40, CHILD_MaxWidth, TIM_X0-40,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, (font_width*4), CHILD_MaxWidth, (font_width*4),
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_NAME+8, CHILD_MaxWidth, TIM_W_NAME+8,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_PHASE, CHILD_MaxWidth, TIM_W_PHASE,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_NS, CHILD_MaxWidth, TIM_W_NS,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_DIV, CHILD_MaxWidth, TIM_W_DIV,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "Clock Base",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_RESULT, CHILD_MaxWidth, TIM_W_RESULT,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        /* "200 MHz *" [M] / [D] <result>, on the same column grid
                         * as the rows below. The leading blank label is a spacer so
                         * the M/D boxes line up with the boxes underneath. */
                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_X0-40, CHILD_MaxWidth, TIM_X0-40,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, (font_width*4), CHILD_MaxWidth, (font_width*4),
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "200 MHz * ", LabelEnd,
                           CHILD_MinWidth, TIM_W_NAME+8, CHILD_MaxWidth, TIM_W_NAME+8,
                           LAYOUT_AddChild, gadgets[GID_TIMING_M] = StringObject,
                              GA_ID, GID_TIMING_M,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 8,
                              STRINGA_Buffer, (ULONG)tim_m_buf,
                              STRINGA_TextVal, "0",
                              STRINGA_Justification, GACT_STRINGCENTER,
                           StringEnd, CHILD_MinWidth, TIM_W_PHASE, CHILD_MaxWidth, TIM_W_PHASE,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "/",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_NS, CHILD_MaxWidth, TIM_W_NS,
                           LAYOUT_AddChild, gadgets[GID_TIMING_D] = StringObject,
                              GA_ID, GID_TIMING_D,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 8,
                              STRINGA_Buffer, (ULONG)tim_d_buf,
                              STRINGA_TextVal, "0",
                              STRINGA_Justification, GACT_STRINGCENTER,
                           StringEnd, CHILD_MinWidth, TIM_W_DIV, CHILD_MaxWidth, TIM_W_DIV,
                           /* Clock base result: a read-only, bevel-less button acts
                            * as live text (labels are fixed images), always ending
                            * in "MHz    " so trailing spaces wipe the old value. */
                           LAYOUT_AddChild, gadgets[GID_TIMING_BASE] = ButtonObject,
                              GA_ID, GID_TIMING_BASE,
                              GA_ReadOnly, TRUE,
                              BUTTON_BevelStyle, BVS_NONE,
                              BUTTON_Transparent, TRUE,
                              GA_Text, "= ----- MHz  ",
                           ButtonEnd, CHILD_MinWidth, 112,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        SPACE,

                        /* Column headers: (name) / phase / ns / divider / MHz */
                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_X0, CHILD_MaxWidth, TIM_X0,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_NAME, CHILD_MaxWidth, TIM_W_NAME,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "Phase",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_PHASE,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "ns",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_NS,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "Divider",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_DIV,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "MHz",
                           LABEL_Justification, LJ_CENTRE, LabelEnd,
                           CHILD_MinWidth, TIM_W_MHZ,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,

                        /* 5 rows: pclk, clken, bclk, cpuclk, clk90 */
#define TIMING_ROW(A,NAME) LAYOUT_AddChild, HLayoutObject,                              \
                              LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,   \
                              CHILD_MinWidth, TIM_X0, CHILD_MaxWidth, TIM_X0,           \
                              LAYOUT_AddImage, LabelObject, LABEL_Text, NAME, LabelEnd, \
                              CHILD_MinWidth, TIM_W_NAME, CHILD_MaxWidth, TIM_W_NAME,   \
                              LAYOUT_AddChild, gadgets[GID_TIMING_PHASE_ ## A] = StringObject, \
                                 GA_ID, GID_TIMING_PHASE_ ## A,                         \
                                 GA_RelVerify, TRUE, STRINGA_MaxChars, 6,               \
                                 STRINGA_Buffer, (ULONG)tim_phase_buf[A],               \
                                 STRINGA_TextVal, "0",                                  \
                                 STRINGA_Justification, GACT_STRINGCENTER,              \
                              StringEnd, CHILD_MinWidth, TIM_W_PHASE, CHILD_MaxWidth, TIM_W_PHASE, \
                              LAYOUT_AddChild, gadgets[GID_TIMING_NS_ ## A] = StringObject, \
                                 GA_ID, GID_TIMING_NS_ ## A,                            \
                                 GA_RelVerify, TRUE, STRINGA_MaxChars, 8,               \
                                 STRINGA_Buffer, (ULONG)tim_ns_buf[A],                  \
                                 STRINGA_TextVal, "----",                               \
                                 STRINGA_Justification, GACT_STRINGCENTER,              \
                                 GA_ReadOnly, TRUE,                                     \
                              StringEnd, CHILD_MinWidth, TIM_W_NS, CHILD_MaxWidth, TIM_W_NS, \
                              LAYOUT_AddChild, gadgets[GID_TIMING_DIV_ ## A] = StringObject, \
                                 GA_ID, GID_TIMING_DIV_ ## A,                           \
                                 GA_RelVerify, TRUE, STRINGA_MaxChars, 6,               \
                                 STRINGA_Buffer, (ULONG)tim_div_buf[A],                 \
                                 STRINGA_TextVal, "0",                                  \
                                 STRINGA_Justification, GACT_STRINGCENTER,              \
                              StringEnd, CHILD_MinWidth, TIM_W_DIV, CHILD_MaxWidth, TIM_W_DIV, \
                              LAYOUT_AddChild, gadgets[GID_TIMING_MHZ_ ## A] = StringObject, \
                                 GA_ID, GID_TIMING_MHZ_ ## A,                           \
                                 GA_RelVerify, TRUE, STRINGA_MaxChars, 8,               \
                                 STRINGA_Buffer, (ULONG)tim_mhz_buf[A],                 \
                                 STRINGA_TextVal, "---",                                \
                                 STRINGA_Justification, GACT_STRINGCENTER,              \
                                 GA_ReadOnly, TRUE,                                     \
                              StringEnd, CHILD_MinWidth, TIM_W_MHZ, CHILD_MaxWidth, TIM_W_MHZ, \
                              LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,   \
                           LayoutEnd, CHILD_WeightedHeight, 0
                              TIMING_ROW(0,"pclk"),
                              TIMING_ROW(1,"clken"),
                              TIMING_ROW(2,"bclk"),
                              TIMING_ROW(3,"cpuclk"),
                              TIMING_ROW(4,"clk90"),

                        /* 6th row: emu_extra -- only the phase box (its value is not
                         * a nanosecond delay, so no ns/MHz columns). Filler labels
                         * keep its box on the same column as the rows above. */
                        LAYOUT_AddChild, HLayoutObject,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_X0, CHILD_MaxWidth, TIM_X0,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "emu__extra", LabelEnd,
                           CHILD_MinWidth, TIM_W_NAME, CHILD_MaxWidth, TIM_W_NAME,
                           LAYOUT_AddChild, gadgets[GID_TIMING_PHASE_5] = StringObject,
                              GA_ID, GID_TIMING_PHASE_5,
                              GA_RelVerify, TRUE, STRINGA_MaxChars, 6,
                              STRINGA_Buffer, (ULONG)tim_phase_buf[5],
                              STRINGA_TextVal, "0",
                              STRINGA_Justification, GACT_STRINGCENTER,
                           StringEnd, CHILD_MinWidth, TIM_W_PHASE, CHILD_MaxWidth, TIM_W_PHASE,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_NS, CHILD_MaxWidth, TIM_W_NS,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_DIV, CHILD_MaxWidth, TIM_W_DIV,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                           CHILD_MinWidth, TIM_W_MHZ, CHILD_MaxWidth, TIM_W_MHZ,
                           LAYOUT_AddImage, LabelObject, LABEL_Text, "", LabelEnd,
                        LayoutEnd, CHILD_WeightedHeight, 0,

                        SPACE,

                        LAYOUT_AddChild, HGroupObject,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_TIMING_BTN_APPLY] = ButtonObject,
                              GA_ID, GID_TIMING_BTN_APPLY,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply Timings",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                           LAYOUT_AddChild, gadgets[GID_TIMING_BTN_APPLY_ALL] = ButtonObject,
                              GA_ID, GID_TIMING_BTN_APPLY_ALL,
                              GA_RelVerify, TRUE,
                              STRINGA_MaxChars, 48,
                              GA_Width,  40,
                              GA_Height, 14,
                              GA_Text, "Apply ALL",
                           ButtonEnd,
                           CHILD_WeightedWidth, 0,
                           SPACE,
                        LayoutEnd,
                        CHILD_WeightedHeight, 0,
                     PageEnd,
                  ClickTabEnd,
               LayoutEnd,

            EndGroup,
         EndWindow;

           /*  Object creation sucessful?
            */
         if (objects[OID_MAIN])
         {
            ztop_log("main: window object created");
            /* Set up inter-group label pagement.
             */
            SetAttrs( gadgets[GID_ALIGN2_1], LAYOUT_AlignLabels, gadgets[GID_ALIGN2_2], TAG_DONE);
            SetAttrs( gadgets[GID_ALIGN3_1], LAYOUT_AlignLabels, gadgets[GID_ALIGN3_2], TAG_DONE);
            SetAttrs( gadgets[GID_ALIGN3_2], LAYOUT_AlignLabels, gadgets[GID_ALIGN3_3], TAG_DONE);
            SetAttrs( gadgets[GID_ALIGN4_1], LAYOUT_AlignLabels, gadgets[GID_ALIGN4_2], TAG_DONE);
            SetAttrs( gadgets[GID_ALIGN6_1], LAYOUT_AlignLabels, gadgets[GID_ALIGN6_2], TAG_DONE);

            for(i=0;i<NUM_BOOTMODES;i++)
            {
               LBAddNode(gadgets[GID_BOOT_LIST_BOOTMODE], NULL, NULL, (struct Node *)~0,
                        LBNCA_CopyText, TRUE,
                        LBNCA_Text, bootmode_names[i],
                        TAG_DONE);
            }
//            SetAttrs(gadgets[GID_BOOT_LIST_BOOTMODE], LISTBROWSER_Selected, bootmode, TAG_END);
//            SetAttrs(gadgets[GID_BOOT_LIST_KICKSTART], CHOOSER_Selected, kickstart, TAG_END);
//            SetAttrs(gadgets[GID_BOOT_LIST_EXT_KICKSTART], CHOOSER_Selected, ext_kickstart, TAG_END);

            init_measures();
//refresh_zz_info(windows[WID_MAIN]);

            /*  Open the window.
             */
            if (windows[WID_MAIN] = (struct Window *) RA_OpenWindow(objects[OID_MAIN]))
            {
               ztop_log("main: RA_OpenWindow ok");
               ULONG wait, signal, app = (1L << AppPort->mp_SigBit);
               ULONG done = FALSE;
               ULONG result;
               UWORD code;

               refresh_zz_info(windows[WID_MAIN]);
               /* Timings tab: seed the index and load the timing values from the
                * card (the firmware seeded the registers from cd[] at boot). */
               GetAttr(CHOOSER_Selected, (Object *)gadgets[GID_TIMING_FREQ], (ULONG *)&timing_freq_index);
               zz_set_reg(REG_ZZ_TIMING_INDEX, timing_freq_index);
               ztop_timings_load(windows[WID_MAIN]);
               ztop_timings_recompute(windows[WID_MAIN]);
                /* Obtain the window wait signal mask.
                */
               GetAttr(WINDOW_SigMask, objects[OID_MAIN], &signal);

               /* Input Event Loop
                */
               while (!done)
               {
                  wait = Wait( signal | SIGBREAKF_CTRL_C | app );

                  if ( wait & SIGBREAKF_CTRL_C )
                  {
                     done = TRUE;
                  }
                  else
                  {
                     while ( (result = RA_HandleInput(objects[OID_MAIN], &code) ) != WMHI_LASTMSG )
                     {
                        switch (result & WMHI_CLASSMASK)
                        {
                           case WMHI_CLOSEWINDOW:
                              windows[WID_MAIN] = NULL;
                              done = TRUE;
                              break;

//                           case WMHI_MOUSEMOVE:
                           case WMHI_GADGETUP:
                              handleGadgetEvent(windows[WID_MAIN],result & WMHI_GADGETMASK, code);
                              break;

                           /* Live recompute of the Timings ns/MHz columns while the
                            * user types into M/D/phase/divider fields. ReAction only
                            * sends GADGETUP on Enter, so we recompute on every raw
                            * key while the Timings tab is active. */
                           case WMHI_RAWKEY:
                              if (ztop_nav_current() == ZT_TAB_TIMINGS)
                              {
                                 zz_fill_timings_from_widgets();
                                 ztop_timings_recompute(windows[WID_MAIN]);
                              }
                              break;

                           case WMHI_ICONIFY:
                              RA_Iconify(objects[OID_MAIN]);
                              windows[WID_MAIN] = NULL;
                              break;

                           case WMHI_UNICONIFY:
                              windows[WID_MAIN] = (struct Window *) RA_OpenWindow(objects[OID_MAIN]);

                              if (windows[WID_MAIN])
                              {
                                 GetAttr(WINDOW_SigMask, objects[OID_MAIN], &signal);
                              }
                              else
                              {
                                 done = TRUE;   // error re-opening window!
                              }
                               break;
                           case WMHI_MENUPICK: { /* Test to see if a menu is selected */
                              struct Menu *menuStrip = windows[WID_MAIN]->MenuStrip;    /* Get address of which menu selected */
                              UWORD selection = code;
                              while ((selection != MENUNULL) && (done == FALSE))
                              {
                                 struct MenuItem *item = ItemAddress(menuStrip, selection); /* Get the menu item from the menu */
                                 done = processMenus(selection); /* Call a subroutine to process the item */
                                 if(done)
                                 {
                                    windows[WID_MAIN] = NULL;
                                    break;
                                 }
                                 selection = item->NextSelect;
                              }
                           }
                              break;
                        }
                     }
                  }
               }
            }
            else
            {
               ztop_log("main: RA_OpenWindow failed");
            }

            /* Disposing of the window object will also close the window if it is
             * already opened, and it will dispose of the layout object attached to it.
             */
            DisposeObject(objects[OID_MAIN]);
         }

         /* Free the click tab label list.
          */
         FreeClickTabs(tablabels);
         FreeChooserLabels(kickstarts_list);
         FreeChooserLabels(ext_kickstarts_list);
         FreeChooserLabels(scsis_list);
         FreeChooserLabels(adfs_list);
         FreeChooserLabels(timing_freqs_list);
         FreeChooserLabels(screen_res_list);
         FreeChooserLabels(arm_freq_list);
      }

      /* close/free the application port.
       */
      DeleteMsgPort(AppPort);
      ztop_log("main: AppPort deleted");
   }
   free_listview_list(&dlist);
   ztop_log("main: cleanup complete");
   ztop_log_close();

#ifdef NEWSCREEN__
   if(new_screen!=NULL)
      CloseScreen(new_screen);
#endif
   return(0);
}
