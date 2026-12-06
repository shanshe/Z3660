/*
 * config_file.c
 *
 *  Created on: 28 Feb 2023
 *      Author: shanshe
 */
#include <ff.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xil_exception.h"
#include "config_file.h"
#include "main.h"
#include "ARM_ztop/checkbox.h"
CONFIG config,default_config,temp_config;
extern SHARED *shared;
extern uint8_t EmacPsMAC[6];

/* Set while parsing. adf_fileN (numbered) and adf_file (wildcard) are two ways
 * of filling the same list, so the cfg is warned when both show up. Reset per
 * read. */
static int adf_fileN_used = 0;
static int adf_file_dir_used = 0;
const char *config_item_names[CONFITEM_NUM] = {
      "NONE",
      "bootmode",
      "kickstart",
      "ext_kickstart",
      "scsiboot",
      "hdf0",
      "hdf1",
      "hdf2",
      "hdf3",
      "hdf4",
      "hdf5",
      "hdf6",
      "hdf7",
      "hdf8",
      "hdf9",
      "hdf10",
      "hdf11",
      "hdf12",
      "hdf13",
      "hdf14",
      "hdf15",
      "hdf16",
      "hdf17",
      "hdf18",
      "hdf19",
      "iso0",
      "iso1",
      "iso2",
      "iso3",
      "iso4",
      "iso5",
      "iso6",
      "iso7",
      "iso8",
      "iso9",
      "iso10",
      "iso11",
      "iso12",
      "iso13",
      "iso14",
      "iso15",
      "iso16",
      "iso17",
      "iso18",
      "iso19",
      "scsi0",
      "scsi1",
      "scsi2",
      "scsi3",
      "scsi4",
      "scsi5",
      "scsi6",
      "adf_file0",
      "adf_file1",
      "adf_file2",
      "adf_file3",
      "adf_file4",
      "adf_file5",
      "adf_file6",
      "adf_file7",
      "adf_file8",
      "adf_file9",
      "adf_file10",
      "adf_file11",
      "adf_file12",
      "adf_file13",
      "adf_file14",
      "adf_file15",
      "adf_file16",
      "adf_file17",
      "adf_file18",
      "adf_file19",
      "adf0",
      "adf1",
      "adf2",
      "adf3",
      "adf4",
      "adf5",
      "adf6",
      "adf7",
      "autoconfig_ram",
      "autoconfig_rtg",
      "cpu_ram",
      "mount_sd_0x76",
      "mount_sd_root",
      "resistor",
      "temperature",
      "cpufreq",
      "kickstart0",
      "kickstart1",
      "kickstart2",
      "kickstart3",
      "kickstart4",
      "kickstart5",
      "kickstart6",
      "kickstart7",
      "kickstart8",
      "kickstart9",
      "kickstart10",
      "kickstart11",
      "kickstart12",
      "kickstart13",
      "kickstart14",
      "kickstart15",
      "kickstart16",
      "kickstart17",
      "kickstart18",
      "kickstart19",
      "kickstart20",
      "kickstart21",
      "kickstart22",
      "kickstart23",
      "kickstart24",
      "kickstart25",
      "kickstart26",
      "kickstart27",
      "kickstart28",
      "kickstart29",
      "kickstart30",
      "kickstart31",
      "ext_kickstart0",
      "ext_kickstart1",
      "ext_kickstart2",
      "ext_kickstart3",
      "ext_kickstart4",
      "ext_kickstart5",
      "ext_kickstart6",
      "ext_kickstart7",
      "ext_kickstart8",
      "ext_kickstart9",
      "ext_kickstart10",
      "ext_kickstart11",
      "ext_kickstart12",
      "ext_kickstart13",
      "ext_kickstart14",
      "ext_kickstart15",
      "ext_kickstart16",
      "ext_kickstart17",
      "ext_kickstart18",
      "ext_kickstart19",
      "ext_kickstart20",
      "ext_kickstart21",
      "ext_kickstart22",
      "ext_kickstart23",
      "ext_kickstart24",
      "ext_kickstart25",
      "ext_kickstart26",
      "ext_kickstart27",
      "ext_kickstart28",
      "ext_kickstart29",
      "ext_kickstart30",
      "ext_kickstart31",
      "sound_language",
      "enable_test",
      "bootscreen_resolution",
      "doubled_cursor",
      "mac_address",
      "bp_ton",
      "bp_toff",
      "boot_delay",
      "sd_clock",
      "monitor_switch",
      "adf_menu_key",
      "test_range0",
      "test_range1",
      "test_range2",
      "test_range3",
      "test_range4",
      "test_range5",
      "test_range6",
      "test_range7",
      "arm_frequency",
      "adf_file",
      "hdf_file",
      "iso_file",
      "kickstart_file",
      "ext_kickstart_file",
      "cpu_ram2",
      "amix_relocate",
};
const char *bootmode_names[BOOTMODE_NUM] = {
      "MOBOCPU",
      "CPU",
      "MUSASHI",
      "UAE_030",
      "UAEJIT_030",
      "UAE_040",
      "UAEJIT_040",
      "EMU68",
};
const char *yesno_names[YESNO_NUM] = {
      "NO",
      "YES",
};
const char *yesnomin_names[YESNOMIN_NUM] = {
      "NO",
      "YES",
      "MIN",
};
const char *resolution_names[RES_NUM] = {
      "800x600",
      "1280x720",
      "1920x1080",
};
const char *arm_frequency_names[FREQ_NUM] = {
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
};
/* Case-insensitive compare of two NUL-terminated strings. Used for the extension
 * filter and for the alphabetical sort. Written by hand instead of using
 * strcasecmp() so the bare-metal build needs no extra header. */
static int img_stricmp(const char *a, const char *b)
{
   for (;;) {
      unsigned char ca = (unsigned char)*a++;
      unsigned char cb = (unsigned char)*b++;
      if (ca >= 'A' && ca <= 'Z') ca = (unsigned char)(ca + 32);
      if (cb >= 'A' && cb <= 'Z') cb = (unsigned char)(cb + 32);
      if (ca != cb || ca == 0)
         return (int)ca - (int)cb;
   }
}

/* Names the filesystems leave lying around that must never become a disk image:
 * hidden files (".DS_Store", the macOS "._*" companions), Office lock files and
 * the usual temp/cache leftovers. The SD card is prepared on a Mac or a PC, so
 * this does happen in practice. */
static int img_name_is_junk(const char *name)
{
   static const char *const junk[] = { "thumbs.db", "desktop.ini", NULL };
   const char *dot;
   int i;

   if (name[0] == '.')
      return 1;                                 /* hidden */
   if (name[0] == '~' && name[1] == '$')
      return 1;                                 /* Office lock file */
   dot = strrchr(name, '.');
   if (dot != NULL && (img_stricmp(dot, ".tmp") == 0 || img_stricmp(dot, ".bak") == 0))
      return 1;
   for (i = 0; junk[i] != NULL; i++)
      if (img_stricmp(name, junk[i]) == 0)
         return 1;
   return 0;
}

/* Presets used to store the INDEX of the image inside the list, which breaks as soon
 * as a file is added or removed: with the wildcard listing the whole list shifts.
 * They store the PATH now, and this turns a path back into an index against the
 * list the cfg has just built. Returns -1 when the file is no longer listed.
 * The two formats are told apart by the root PREFIX, never by a leading digit:
 * "1:/adf/x.adf" starts with a digit too. */
static int img_path_to_index(char *list, int max, int path_max, const char *path)
{
   int k;

   for (k = 0; k < max; k++)
      if (list[k * path_max] != 0 && img_stricmp(list + k * path_max, path) == 0)
         return k;
   return -1;
}

/* A CD image is one whose name ends in .iso. The EXTENSION is the criterion, not
 * the config key it happened to be declared with: hdfN and isoN are interchangeable
 * now, both just fill the shared pool. */
int img_cd_target_from_ext(const char *path)
{
   size_t n = strlen(path);

   return (n > 4 && img_stricmp(path + n - 4, ".iso") == 0);
}

/* Core of the wildcard expander: it works on an array of POINTERS so the same code
 * serves both the flat image pools (config.adf, config.hdf) and the kickstart fields,
 * which are individual arrays rather than one block. path_max is the capacity of one
 * entry, used only to bound the copies.
 *
 * ext filters by extension, case-insensitive; NULL means any name. That NULL is what
 * the HDF pool needs (people name images .hdf, .hda, .hd0, ...) and also the
 * kickstarts, whose files turn up as .rom, .bin, .kick, ... Subdirectories and the
 * junk names are skipped always. tag is only used in the log.
 *
 * It APPENDS: starts after the last entry already filled, so the explicit adf_fileN /
 * hdfN / kickstartN lines keep their slot and the directory fills the rest. Sorts what
 * it wrote, clears the tail of the list, and skips names already present.
 * Returns how many entries were written. spec arrives with DEFAULT_ROOT applied. */
static int img_expand_dir_ptrs(char **ptrs, int max, int path_max, const char *spec,
                               int first_index, const char *ext, const char *tag)
{
   DIR dir;
   FILINFO fno;
   FRESULT res;
   char base[ADF_PATH_MAX + 32];
   char tmp[ADF_PATH_MAX];
   char *star;
   int count = 0, dropped = 0, skipped = 0, i, j;

   snprintf(base, sizeof(base), "%s", spec);
   star = strrchr(base, '*');
   if (star == NULL) {
      printf("[CFG] %s %s: no wildcard, ignored\n", tag, spec);
      return 0;
   }
   *star = 0;                        /* keep the directory part only */

   {
      int start = first_index;

      for (i = first_index; i < max; i++)
         if (ptrs[i][0] != 0)
            start = i + 1;
      first_index = start;
   }

   res = f_opendir(&dir, base);
   if (res != FR_OK) {
      printf("[CFG] %s %s: cannot open directory (%d)\n", tag, base, res);
      return 0;
   }

   for (;;) {
      res = f_readdir(&dir, &fno);
      if (res != FR_OK || fno.fname[0] == 0)
         break;                      /* read error, or end of directory */
      if (fno.fattrib & (AM_DIR | 0x08))
         continue;                   /* subdirectory, or the volume label: FatFs
                                      * exposes the label as a pseudo-entry */
      if (img_name_is_junk(fno.fname))
         continue;
      if (ext != NULL) {
         size_t nl = strlen(fno.fname), ne = strlen(ext);

         if (nl < ne || img_stricmp(fno.fname + nl - ne, ext) != 0)
            continue;                /* not the wanted extension */
      }
      {
         char full[ADF_PATH_MAX];
         int dup = 0, k, n;

         /* The return value is checked, not discarded: it is the only way to know the
          * name did not fit, and it is also what tells the compiler the truncation is
          * handled (ignored, -Wformat-truncation fires). */
         n = snprintf(full, sizeof(full), "%s%s", base, fno.fname);
         if (n < 0 || (size_t)n >= sizeof(full))
            printf("[CFG] %s: path too long (%d chars, room for %d), TRUNCATED: %s\n",
                   tag, n, (int)sizeof(full) - 1, full);
         /* Do not add what is already listed: an explicit numbered line may name
          * a file the directory also holds, and a duplicate shows up twice. */
         for (k = 0; k < max; k++) {
            if (ptrs[k][0] != 0 && img_stricmp(ptrs[k], full) == 0) {
               dup = 1;
               break;
            }
         }
         if (dup) {
            skipped++;
            continue;
         }
         if (count >= max - first_index) {
            dropped++;
            continue;
         }
         if (strlen(full) >= (size_t)path_max)
            printf("[CFG] %s: path too long (%u chars, room for %d), TRUNCATED: %s\n",
                   tag, (unsigned)strlen(full), path_max - 1, full);
         snprintf(ptrs[first_index + count], path_max, "%s", full);
      }
      count++;
   }
   f_closedir(&dir);

   /* Insertion sort by name, inside the range we just wrote. */
   for (i = first_index + 1; i < first_index + count; i++) {
      snprintf(tmp, sizeof(tmp), "%s", ptrs[i]);
      for (j = i - 1; j >= first_index && img_stricmp(ptrs[j], tmp) > 0; j--)
         snprintf(ptrs[j + 1], path_max, "%s", ptrs[j]);
      snprintf(ptrs[j + 1], path_max, "%s", tmp);
   }

   /* Clear the tail: an explicit line may have filled a slot this listing does
    * not reach, and a stale name there would show as a phantom entry. */
   for (i = first_index + count; i < max; i++)
      ptrs[i][0] = 0;

   if (dropped || skipped)
      printf("[CFG] %s %s: %d entries%s%s (max=%d)\n", tag, base, count,
             first_index > 0 ? ", appended to the existing list" : "",
             dropped ? ", some dropped (list full)" : (skipped ? ", duplicates skipped" : ""),
             max);
   else if (first_index > 0)
      printf("[CFG] %s %s: %d entries, appended after %d already listed\n",
             tag, base, count, first_index);
   else
      printf("[CFG] %s %s: %d entries\n", tag, base, count);
   return count;
}

/* Front end for the flat pools: config.adf and config.hdf are [max][path_max]
 * blocks, so the pointers are just a walk over the block. */
#define IMG_EXPAND_MAX 32
static int img_expand_dir(char *list, int max, int path_max, const char *spec,
                          int first_index, const char *ext, const char *tag)
{
   char *ptrs[IMG_EXPAND_MAX];
   int i;

   if (max > IMG_EXPAND_MAX) {
      printf("[CFG] %s: list of %d does not fit the expander (%d)\n", tag, max, IMG_EXPAND_MAX);
      return 0;
   }
   for (i = 0; i < max; i++)
      ptrs[i] = list + i * path_max;
   return img_expand_dir_ptrs(ptrs, max, path_max, spec, first_index, ext, tag);
}

void print_line(FIL *fil, char* line_in, ...)
{
   va_list args;
   UINT NumBytesWritten;
   va_start(args, line_in);
   /* arm64 (fs-uae and the host) has va_list as a STRUCT and also sprintf
    * overflows a buffer of 100: a roomy buffer with vsnprintf is needed.
    * arm32 (firmware) uses va_list pointer and the original sprintf is fine. A single
    * file for the three platforms: it is linked from fs-uae/host. */
#if defined(__aarch64__)
   {
      char line[512];
      vsnprintf(line, sizeof(line), line_in, args);
      f_write(fil, line, strlen(line), &NumBytesWritten);
   }
#else
   {
      char line[100];
      sprintf(line, line_in, args);
      f_write(fil, line, strlen(line), &NumBytesWritten);
   }
#endif
   va_end(args);
}
void load_default_config(void)
{
   config.boot_mode=UAEJIT_040;
   for(int i=0;i<HDF_MAX;i++)
      config.hdf[i][0]=0;
   for(int i=0;i<ADF_MAX;i++)
      config.adf[i][0]=0;
   for(int i=0;i<7;i++)
      config.scsi_num[i]=-1;
   for(int i=0;i<8;i++)
      config.adf_num[i]=-1;
   for(int i=0;i<HDF_MAX;i++)
      config.is_iso[i]=0;
   config.scsiboot=0;
   config.autoconfig_ram=0;
   config.autoconfig_rtg=0;
   config.cpu_ram=1;
   config.cpu_ram2=0;
   config.amix_relocate=0;
   config.mount_sd_0x76=0;
   config.mount_sd_root=0;
   config.resistor=800.0;
   config.temperature=27.0;
   config.cpufreq=CPUFREQ_MIN;
   config.kickstart=0;
   for(int i=0;i<KICK_MAX;i++) config.kickstart_file[i][0]=0;
   config.ext_kickstart=0;
   for(int i=0;i<KICK_MAX;i++) config.ext_kickstart_file[i][0]=0;
   strcpy(config.sound_language,"eng");
   config.enable_test=0;
   config.bootscreen_resolution=RES_800x600;
   config.doubled_cursor=0;
   for(int i=0;i<6;i++)
      config.mac_address[i]=EmacPsMAC[i];
   config.bp_ton=0;
   config.bp_toff=0;
   config.boot_delay=2;
   config.sd_clock=50;
   memcpy(&default_config,&config,sizeof(CONFIG));
   config.monitor_switch=0;
   config.arm_frequency=FREQ_667;
   /* ADF disk-change menu magic key. Default AMIGA+F10; "NONE" disables it.
    * Kept with monitor_switch/arm_frequency so it survives into config (the
    * preset files may override it, but a fresh z3660cfg.txt gets this). */
   strcpy(config.adf_menu_key,"AMIGA+F10");
}
void write_config_file(char *filename)
{
   static FIL fil;      /* File object */
   f_open(&fil,filename, FA_OPEN_ALWAYS | FA_WRITE);
   load_default_config();
   print_line(&fil,"## Z3660 config file ##\n");
   print_line(&fil,"\n");
   print_line(&fil,"##General Configuration\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select boot mode:  \"MOBOCPU\" for Mother Board CPU, \"CPU\" for 060 CPU, \"MUSASHI\" \"UAE\" or \"UAEJIT\" for emulator, \"EMU68\" for the Emu68 68k JIT\n");
   print_line(&fil,"#bootmode MOBOCPU\n");
   print_line(&fil,"#bootmode CPU\n");
   print_line(&fil,"#bootmode MUSASHI\n");
   print_line(&fil,"#bootmode UAE\n");
   print_line(&fil,"#bootmode EMU68\n");
   print_line(&fil,"bootmode UAEJIT\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select 060 CPU frequency in MHz\n");
   print_line(&fil,"cpufreq 80\n");
   print_line(&fil,"\n");
   print_line(&fil,"## Emulation Configuration\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Declare up to 31 kickstarts files (slots 1-31; slot 0 is the motherboard one).\n");
   print_line(&fil,"kickstart1 kicks/A4kOS322.rom\n");
   print_line(&fil,"kickstart2 kicks/DiagROM.rom\n");
   print_line(&fil,"kickstart3 kicks/A4kOS31.rom\n");
   print_line(&fil,"kickstart4 kicks/A4kOS321.rom\n");
   print_line(&fil,"# Or declare a whole folder instead: kickstart_file kicks/* lists every\n");
   print_line(&fil,"# file in it (any extension: .rom, .bin, .kick, ...) into slots 1-31,\n");
   print_line(&fil,"# sorted by name. Slots already used by kickstartN keep theirs.\n");
   print_line(&fil,"kickstart_file kicks/*\n");
   print_line(&fil,"# Select one: the slot (1-31), the file name, or 0 to use the installed kickstart on your Amiga\n");
   print_line(&fil,"kickstart 1\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Declare up to 31 extended kickstarts files (slots 1-31).\n");
   print_line(&fil,"ext_kickstart1 kicks/kick060.rom\n");
   print_line(&fil,"ext_kickstart_file kicks/*\n");
   print_line(&fil,"# Select one: the slot (1-31), the file name, or 0 to use the installed extended kickstart (if any)\n");
   print_line(&fil,"ext_kickstart 1\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Load scsi ROM on boot (boot from SCSI hdf files on SD)\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"scsiboot NO\n");
   print_line(&fil,"#scsiboot YES\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select your hdf files (from hdf0 to hdf19). Use isoX instead of hdfX to use ISO CD ROM files.\n");
   print_line(&fil,"#hdf0 hdf/A4000.hdf\n");
   print_line(&fil,"#hdf1 hdf/ZDH0.hdf\n");
   print_line(&fil,"#hdf2 hdf/Programs.hdf\n");
   print_line(&fil,"# Select the scsi number (scsi0 to scsi6) to assign one of the above hdf files\n");
   print_line(&fil,"scsi0 0\n");
   print_line(&fil,"scsi1 1\n");
   print_line(&fil,"#scsi2 2\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Declare your adf files. The preferred form is the wildcard, which\n");
   print_line(&fil,"# lists every .adf of that directory alphabetically (no subfolders):\n");
   print_line(&fil,"#adf_file adf/*\n");
   print_line(&fil,"# The explicit form still works if you want a specific order:\n");
   print_line(&fil,"#adf_file0 adf/Install3.2.adf\n");
   print_line(&fil,"#adf_file1 adf/Classes3.2.adf\n");
   print_line(&fil,"#adf_file2 adf/Locale.adf\n");
   print_line(&fil,"# Select the adf number (adf0 to adf7) to assign one of the above adf files\n");
   print_line(&fil,"adf0 0\n");
   print_line(&fil,"adf1 1\n");
   print_line(&fil,"# adf2 2\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Autoconfig RAM Enable (256 MB Zorro III RAM)\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"autoconfig_ram NO\n");
   print_line(&fil,"#autoconfig_ram YES\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Autoconfig RTG Enable (128 MB Zorro III space)\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"autoconfig_rtg NO\n");
   print_line(&fil,"#autoconfig_rtg YES\n");
   print_line(&fil,"\n");
   print_line(&fil,"# CPU RAM Enable (128 MB CPU RAM)\n");
   print_line(&fil,"# IMPORTANT NOTE: disabling CPU RAM, will also disable SCSIBOOT\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"#cpu_ram NO\n");
   print_line(&fil,"cpu_ram YES\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Second CPU RAM range at $10000000-$17FFFFFF (128 MB more, e.g. for Amiga UNIX)\n");
   print_line(&fil,"# WHDLoad does not run with it (YES or NO, in capitals)\n");
   print_line(&fil,"cpu_ram2 NO\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Amiga UNIX: a loader may move the Z3 RAM and the RTG below $40000000\n");
   print_line(&fil,"# (real 060 only, needs autoconfig_ram YES and autoconfig_rtg YES)\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"amix_relocate NO\n");
   print_line(&fil,"\n");
   print_line(&fil,"# MOUNT SD 0x76 partition\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"#mount_sd_0x76 YES\n");
   print_line(&fil,"mount_sd_0x76 NO\n");
   print_line(&fil,"\n");
   print_line(&fil,"# MOUNT SD ROOT partition\n");
   print_line(&fil,"# (YES or NO, in capitals)\n");
   print_line(&fil,"#mount_sd_root YES\n");
   print_line(&fil,"mount_sd_root NO\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Temperature sensor calibration (THERM)\n");
   print_line(&fil,"# Theoretical value 780 Ohms @ 25 Celsius, but every 060 has a random offset.\n");
   print_line(&fil,"# Resistor R30 (measured from R30 right pad to ground, with 060 cooled to room temperature) in Ohms\n");
   print_line(&fil,"resistor 800.0\n");
   print_line(&fil,"# Room temperature in Celsius\n");
   print_line(&fil,"temperature 27.0\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select Test Amiga CHIP RAM access on start (it uses the ARM, not the CPU)\n");
   print_line(&fil,"enable_test YES\n");
   print_line(&fil,"#enable_test NO\n");
   print_line(&fil,"#enable_test MIN\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select a boot screen resolution (1920x1080, 1280x720 or 800x600)\n");
   print_line(&fil,"bootscreen_resolution 1920x1080\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select if you want a doubled cursor size or not (YES or NO)\n");
   print_line(&fil,"doubled_cursor YES\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select a mac address for Ethernet\n");
   print_line(&fil,"mac_address 00:80:10:00:01:00\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Set the BEEPER time on/off to simulate SCSI activity noise\n");
   print_line(&fil,"bp_ton 0.001\n");
   print_line(&fil,"bp_toff 0.010\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Set the reset sound language directory name (exFAT:/sound/XXX)\n");
   print_line(&fil,"sound_language eng\n");
   print_line(&fil,"#sound_language spa\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Set the selected boot delay (in seconds)\n");
   print_line(&fil,"boot_delay 2\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Set the selected sd clock (25 or 50 (MHz))\n");
   print_line(&fil,"sd_clock 50\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Set the selected monitor switch config (as a sum of values): 1 CTS, 2 SEL, 16 CTS level, 32 SEL level\n");
   print_line(&fil,"monitor_switch 17\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Select a frequency in MHz for the ARM system (667, 767, 867, 900, 933, 967, 1000, 1033, 1067, 1100, 1133, 1167, 1200, 1233, 1267, 1300)\n");
   print_line(&fil,"arm_frequency 667\n");
   print_line(&fil,"\n");
   print_line(&fil,"# Magic key that opens the ADF disk-change menu (RTG only).\n");
   print_line(&fil,"# Modifiers AMIGA, LAMIGA, RAMIGA, CTRL, LCTRL, RCTRL, ALT, LALT, RALT,\n");
   print_line(&fil,"# combined with '+', then the key. AMIGA/CTRL/ALT accept either side.\n");
   print_line(&fil,"# Example keys: F1..F10, ESC, HELP or a letter. \"NONE\" disables the menu.\n");
   print_line(&fil,"adf_menu_key AMIGA+F10\n");
   print_line(&fil,"\n");
   f_close(&fil);

   printf("File %s written OK\n",filename);
}
void trim_whitespace(char *str) {
   //trailing white spaces
  while (strlen(str) != 0 && (str[strlen(str) - 1] == ' ' || str[strlen(str) - 1] == '\t' || str[strlen(str) - 1] == 0x0A || str[strlen(str) - 1] == 0x0D)) {
    str[strlen(str) - 1] = '\0';
  }
}
void get_next_string(char *str, char *str_out, int *strpos, char separator) {
   int str_pos = 0, out_pos = 0, startquote = 0, endstring = 0;

   if (!str_out)
      return;

   if (strpos)
      str_pos = *strpos;

   while ((str[str_pos] == ' ' || str[str_pos] == '\t') && str_pos < (int)strlen(str)) {
      str_pos++;
   }

   if (str[str_pos] == '\"') {
      str_pos++;
      startquote = 1;
   }

   for (int i = str_pos; i < (int)strlen(str); i++) {
      str_out[out_pos] = str[i];

      if (startquote) {
         if (str[i] == '\"')
            endstring = 1;
      } else {
         if ((separator == ' ' && (str[i] == ' ' || str[i] == '\t')) || str[i] == separator) {
            endstring = 1;
         }
      }

      if (endstring) {
         str_out[out_pos] = '\0';
         if (strpos) {
            *strpos = i + 1;
         }
         break;
      }

      out_pos++;
      if (i + 1 == (int)strlen(str) && strpos) {
         *strpos = i + 1;
         str_out[out_pos] = '\0';
      }
   }
}
int get_config_item_type(char *cmd) {
   for (int i = 0; i < CONFITEM_NUM; i++) {
      if (strcmp(cmd, config_item_names[i]) == 0) {
         return i;
      }
   }
   return CONFITEM_NONE;
}
int get_bootmode_type(char *cmd) {
   for (int i = 0; i < BOOTMODE_NUM; i++) {
      if (strcmp(cmd, bootmode_names[i]) == 0) {
         return i;
      }
   }
   if (strcmp(cmd, "UAE") == 0)
      return(UAE_040);
   if (strcmp(cmd, "EMU68") == 0)
      return(EMU68);
   if (strcmp(cmd, "UAEJIT") == 0)
      return(UAEJIT_040);
   return UAEJIT_040;
}
int get_yesno_type(char *cmd) {
   for (int i = 0; i < YESNO_NUM; i++) {
      if (strcmp(cmd, yesno_names[i]) == 0) {
         return i;
      }
   }
   printf("\e[31m\e[103mERROR YES/NO expected, but got \"%s\"\e[0m\n",cmd);
   return NO;
}
int get_yesnomin_type(char *cmd) {
   for (int i = 0; i < YESNOMIN_NUM; i++) {
      if (strcmp(cmd, yesnomin_names[i]) == 0) {
         return i;
      }
   }
   return NO;
}
int get_resolution_type(char *cmd) {
   for (int i = 0; i < RES_NUM; i++) {
      if (strcmp(cmd, resolution_names[i]) == 0) {
         return i;
      }
   }
   return RES_800x600;
}
int get_arm_frequency_type(char *cmd) {
   for (int i = 0; i < FREQ_NUM; i++) {
      if (strcmp(cmd, arm_frequency_names[i]) == 0) {
         return i;
      }
   }
   return FREQ_667;
}
static int hex_nibble(char c) {
   if(c>='0' && c<='9') return(c-'0');
   if(c>='a' && c<='f') return(c-'a'+10);
   if(c>='A' && c<='F') return(c-'A'+10);
   return(-1);
}
int get_mac_address_type(char *cmd) {
   uint8_t mac[6];
   if(cmd[2]!=':')
      return(0);
   if(cmd[5]!=':')
      return(0);
   if(cmd[8]!=':')
      return(0);
   if(cmd[11]!=':')
      return(0);
   if(cmd[14]!=':')
      return(0);
   for (int i = 0; i < 6; i++) {
      int hi=hex_nibble(cmd[0+i*3]);
      int lo=hex_nibble(cmd[1+i*3]);
      if(hi<0 || lo<0)
         return(0);
      mac[i]=hi*16+lo;
   }
   for (int i = 0; i < 6; i++)
      config.mac_address[i]=mac[i];
   return(1);
}
float get_float_type(char *cmd) {
   return atof(cmd);
}
uint32_t hextoi(char *str);
uint32_t get_hex_type(char *cmd) {
   return hextoi(cmd);
}
int get_int_type(char *cmd) {
   return atoi(cmd);
}
uint32_t get_intbytes_type(char *cmd) {
   uint32_t div=1;
   unsigned int i;
   char div_str[3]="", cmd2[30];
//   printf("get_intbytes()\n");
   div_str[0]=cmd[strlen(cmd)-2];
   div_str[1]=cmd[strlen(cmd)-1];
   div_str[2]=0;
//   printf("div_str %s\n",div_str);
   for(i=0;i<strlen(cmd)-2;i++)
      cmd2[i]=cmd[i];
   cmd2[i]=0;
//   printf("cmd2 %s\n",cmd2);
   if(strcmp(div_str,"KB")==0)
   {
      div=1024;
   }
   else if(strcmp(div_str,"MB")==0)
   {
      div=1024*1024;
   }
   else // bytes?
   {
      return atoi(cmd);
   }
   return atoi(cmd2)*div;
}

void read_config_file(int verbose)
{
   char Filename[]=DEFAULT_ROOT "z3660cfg.txt";
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   Xil_ExceptionDisable();

   int ret;
retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      if(verbose) printf("Error opening SD media\nRetry in 5 seconds\n");
      sleep(5);
      goto retry;
   }
   ret=f_open(&fil,Filename, FA_OPEN_EXISTING | FA_READ);
   if(ret!=0)
   {
//      if(verbose) printf("Error opening file \"%s\"\nCreating default file...\n",Filename);
//      write_config_file(Filename);
//      ret=f_open(&fil,Filename, FA_OPEN_EXISTING | FA_READ);
//      if(ret!=0)
      {
         if(verbose) printf("Error opening config file %s\nHALT!!!\n",Filename);
         while(1);
      }
   }
   if(verbose) printf("Reading %s file \n",Filename);
   int cur_line = 1;
   char parse_line[512];
   char cur_cmd[128];
   memset(&config, 0x00, sizeof(CONFIG));
//   sprintf(config.kickstart,""); // this produces a warning O_O
   config.boot_mode=UAEJIT_040;
   for(int i=0;i<KICK_MAX;i++) config.kickstart_file[i][0]=0;
   for(int i=0;i<KICK_MAX;i++) config.ext_kickstart_file[i][0]=0;
   strcpy(config.sound_language,"eng");
   /* ADF disk-change menu magic key. It is set here, BEFORE parsing, so that
    * an old z3660cfg.txt (without the adf_menu_key line) does not leave the field
    * at zero and the menu silently disabled. A file that DOES carry the
    * line overwrites it when parsed. */
   strcpy(config.adf_menu_key,"AMIGA+F10");
   for(int i=0;i<HDF_MAX;i++)
      config.hdf[i][0]=0;
   for(int i=0;i<HDF_MAX;i++)
      config.is_iso[i]=0;
   for(int i=0;i<ADF_MAX;i++)
      config.adf[i][0]=0;
   adf_fileN_used = 0;
   adf_file_dir_used = 0;
   for(int i=0;i<7;i++)
      config.scsi_num[i]=-1;
   for(int i=0;i<8;i++)
      config.adf_num[i]=-1;
   config.bootscreen_resolution=RES_800x600;
   config.doubled_cursor=0;
   for(int i=0;i<6;i++)
      config.mac_address[i]=EmacPsMAC[i];

   config.resistor=800.0;
   config.temperature=27.0;

   config.scsiboot=0;
   config.autoconfig_ram=0;
   config.autoconfig_rtg=0;
   config.cpu_ram=1;
   config.cpu_ram2=0;
   config.amix_relocate=0;
   config.mount_sd_0x76=0;
   config.mount_sd_root=0;
   config.resistor=800.0;
   config.temperature=27.0;
   config.cpufreq=CPUFREQ_MIN;
   config.kickstart=0;
   config.ext_kickstart=0;
   config.enable_test=0;
   config.bp_ton=0;
   config.bp_toff=0;
   config.boot_delay=2;
   config.sd_clock=50;
   config.monitor_switch=0;
   config.arm_frequency=FREQ_667;

   while (!f_eof(&fil))
   {
      int str_pos = 0;
      memset(parse_line, 0x00, 512);
      f_gets(parse_line, (s32)512, &fil);

      if (strlen(parse_line) <= 2 || parse_line[0] == '#' || parse_line[0] == '/')
         goto skip_line;

      trim_whitespace(parse_line);

      get_next_string(parse_line, cur_cmd, &str_pos, ' ');
      int item=get_config_item_type(cur_cmd);
      switch (item) {
      case CONFITEM_BOOTMODE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.boot_mode=get_bootmode_type(cur_cmd);
         if(verbose) printf("[CFG] Boot mode %s.\n", bootmode_names[config.boot_mode]);
         shared->cfg_emu=config.boot_mode;
         shared->jit_enabled=config.boot_mode==UAEJIT_030 || config.boot_mode==UAEJIT_040?1:0;
         break;

      case CONFITEM_KICKSTART:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         /* A NAME (one of the declared kickstarts) or a slot number. The name is
          * told apart by the root prefix, never by a leading digit: "1:/x" starts
          * with a digit too. A name that is no longer declared falls back to the
          * motherboard kickstart instead of silently selecting another file. */
         if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
         {
            int n=img_path_to_index((char *)config.kickstart_file,KICK_MAX,KICK_PATH_MAX,cur_cmd);

            config.kickstart=(n<0)?0:n;
            if(verbose)
            {
               if(n<0) printf("[CFG] kickstart \"%s\" is not declared -> motherboard kickstart.\n", cur_cmd);
               else printf("[CFG] Kickstart file selected: %s.\n", cur_cmd);
            }
         }
         else
         {
            config.kickstart=get_int_type(cur_cmd);
            if(config.kickstart==0)
            {
               if(verbose) printf("[CFG] Kickstart file selected: mobo kickstart.\n");
            }
            else
            {
               if(verbose) printf("[CFG] Kickstart file selected: number %d.\n", config.kickstart);
            }
         }
         break;

      case CONFITEM_EXT_KICKSTART:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
         {
            int n=img_path_to_index((char *)config.ext_kickstart_file,KICK_MAX,KICK_PATH_MAX,cur_cmd);

            config.ext_kickstart=(n<0)?0:n;
            if(verbose)
            {
               if(n<0) printf("[CFG] ext kickstart \"%s\" is not declared -> motherboard extended kickstart.\n", cur_cmd);
               else printf("[CFG] Extended Kickstart file selected: %s.\n", cur_cmd);
            }
            break;
         }
         config.ext_kickstart=get_int_type(cur_cmd);
         if(config.ext_kickstart==0)
         {
            if(verbose) printf("[CFG] Extended Kickstart file selected: mobo extended kickstart (if any).\n");
         }
         else
         {
            if(verbose) printf("[CFG] Extended Kickstart file selected: number %d.\n", config.ext_kickstart);
         }
         break;

      case CONFITEM_SCSI_BOOT_ENABLE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.scsiboot=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] SCSI Boot %s.\n", yesno_names[config.scsiboot]);
         break;

      case CONFITEM_ENABLE_TEST:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.enable_test=get_yesnomin_type(cur_cmd);
         if(verbose) printf("[CFG] Enable Test %s.\n", yesnomin_names[config.enable_test]);
         break;

      case CONFITEM_SCSI0:
      case CONFITEM_SCSI1:
      case CONFITEM_SCSI2:
      case CONFITEM_SCSI3:
      case CONFITEM_SCSI4:
      case CONFITEM_SCSI5:
      case CONFITEM_SCSI6: {
         int index=item-CONFITEM_SCSI0;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.scsi_num[index]=get_int_type(cur_cmd);
         if(config.scsi_num[index]>=0)
            if(verbose) printf("[CFG] SCSI%d assigned to %s\n",index,config.hdf[config.scsi_num[index]]);
         break;
      }
      case CONFITEM_ADF0:
      case CONFITEM_ADF1:
      case CONFITEM_ADF2:
      case CONFITEM_ADF3:
      case CONFITEM_ADF4:
      case CONFITEM_ADF5:
      case CONFITEM_ADF6:
      case CONFITEM_ADF7: {
         int index=item-CONFITEM_ADF0;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.adf_num[index]=get_int_type(cur_cmd);
         if(config.adf_num[index]>=0)
            if(verbose) printf("[CFG] ADF%d assigned to %s\n",index,config.adf[config.adf_num[index]]);
         break;
      }
      case CONFITEM_HDF0:
      case CONFITEM_HDF1:
      case CONFITEM_HDF2:
      case CONFITEM_HDF3:
      case CONFITEM_HDF4:
      case CONFITEM_HDF5:
      case CONFITEM_HDF6:
      case CONFITEM_HDF7:
      case CONFITEM_HDF8:
      case CONFITEM_HDF9:
      case CONFITEM_HDF10:
      case CONFITEM_HDF11:
      case CONFITEM_HDF12:
      case CONFITEM_HDF13:
      case CONFITEM_HDF14:
      case CONFITEM_HDF15:
      case CONFITEM_HDF16:
      case CONFITEM_HDF17:
      case CONFITEM_HDF18:
      case CONFITEM_HDF19: {
         int index=item-CONFITEM_HDF0;
         int n;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         /* Bounded, like the ADF one: config.hdf[] is a contiguous array, so an
          * overlong path used to run over the next entry. Truncate and say so. */
         n = snprintf(config.hdf[index], sizeof(config.hdf[index]), "%s%s", DEFAULT_ROOT, cur_cmd);
         if (n < 0 || (size_t)n >= sizeof(config.hdf[index]))
            printf("[CFG] hdf%d: path too long (%d chars, room for %d), TRUNCATED: %s\n",
                   index, n, (int)sizeof(config.hdf[index]) - 1, config.hdf[index]);
         if(verbose) printf("[CFG] hdf%d file %s\n", index, config.hdf[index]);
         config.is_iso[index]=0; // a later hdfN replaces an earlier isoN in the same slot
         break;
      }
      case CONFITEM_ISO0:
      case CONFITEM_ISO1:
      case CONFITEM_ISO2:
      case CONFITEM_ISO3:
      case CONFITEM_ISO4:
      case CONFITEM_ISO5:
      case CONFITEM_ISO6:
      case CONFITEM_ISO7:
      case CONFITEM_ISO8:
      case CONFITEM_ISO9:
      case CONFITEM_ISO10:
      case CONFITEM_ISO11:
      case CONFITEM_ISO12:
      case CONFITEM_ISO13:
      case CONFITEM_ISO14:
      case CONFITEM_ISO15:
      case CONFITEM_ISO16:
      case CONFITEM_ISO17:
      case CONFITEM_ISO18:
      case CONFITEM_ISO19: {
         int index=item-CONFITEM_ISO0;
         int n;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         /* Same pool as the HDF images (config.hdf[]), and now the same thing: isoN
          * and hdfN are interchangeable, because whether a slot is a CD is decided by
          * the .iso extension, not by which key listed it. Kept bounded like hdfN. */
         n = snprintf(config.hdf[index], sizeof(config.hdf[index]), "%s%s", DEFAULT_ROOT, cur_cmd);
         if (n < 0 || (size_t)n >= sizeof(config.hdf[index]))
            printf("[CFG] iso%d: path too long (%d chars, room for %d), TRUNCATED: %s\n",
                   index, n, (int)sizeof(config.hdf[index]) - 1, config.hdf[index]);
         /*
          * NOTE for the ISO/CD-ROM boot work (docs/iso-cdrom-pendiente.md): there WAS a
          * real failure of this kind, and it belongs to the Kickstart boot-node chain,
          * not to this code. From the 3.1 sources, dos/doslib.asm:
          *
          *     LEA.L   eb_MountList(A2),A0
          *     MOVE.L  LH_HEAD(A0),A0
          *     TST.L   LN_SUCC(A0) / TST.L bn_DeviceNode(A0)
          *     BEQ.S   BootLink_Done    ; if the FIRST boot node has no DeviceNode,
          *                              ; NOTHING gets linked
          *
          * and startup() returns NULL in silence for a node with no handler for its
          * partition ("no se arranca NADA, en silencio"). So ONE node without a
          * filesystem in that chain stops every node behind it -- the "AddBootNode
          * stops accepting more nodes" that was measured. An ISO (a CD with no
          * filesystem handler available at boot) is exactly such a node.
          *
          * It does not bite today because the drivers no longer create DosNodes/boot
          * nodes for the images at boot (the PartitionLoop test is still disabled): the
          * ADFs are mounted on demand, so there is no chain to break. Remember this
          * BEFORE re-enabling boot-time node creation for CDs.
          *
          * Tested on hardware (2026-10-11): an HDF mounted behind an ISO works fine. */
         if(verbose) printf("[CFG] iso%d file %s\n", index, config.hdf[index]);
         break;
      }
      case CONFITEM_ADF_FILE0:
      case CONFITEM_ADF_FILE1:
      case CONFITEM_ADF_FILE2:
      case CONFITEM_ADF_FILE3:
      case CONFITEM_ADF_FILE4:
      case CONFITEM_ADF_FILE5:
      case CONFITEM_ADF_FILE6:
      case CONFITEM_ADF_FILE7:
      case CONFITEM_ADF_FILE8:
      case CONFITEM_ADF_FILE9:
      case CONFITEM_ADF_FILE10:
      case CONFITEM_ADF_FILE11:
      case CONFITEM_ADF_FILE12:
      case CONFITEM_ADF_FILE13:
      case CONFITEM_ADF_FILE14:
      case CONFITEM_ADF_FILE15:
      case CONFITEM_ADF_FILE16:
      case CONFITEM_ADF_FILE17:
      case CONFITEM_ADF_FILE18:
      case CONFITEM_ADF_FILE19: {
         int index=item-CONFITEM_ADF_FILE0;
         int n;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         /* Bounded: with sprintf, a path longer than the array was written
          * OVER the next entry (config.adf[] is contiguous). Truncate and say
          * so, instead of corrupting the list silently. The snprintf return is
          * what reports the truncation: comparing lengths afterwards left the
          * value unused and -Wformat-truncation fired. */
         n = snprintf(config.adf[index], sizeof(config.adf[index]), "%s%s", DEFAULT_ROOT, cur_cmd);
         if (n < 0 || (size_t)n >= sizeof(config.adf[index]))
            printf("[CFG] adf_file%d: path too long (%d chars, room for %d), TRUNCATED: %s\n",
                   index, n, (int)sizeof(config.adf[index]) - 1, config.adf[index]);
         if (adf_file_dir_used)
            printf("[CFG] adf_file%d: the cfg also uses adf_file (wildcard); this entry "
                   "overwrites slot %d\n", index, index);
         adf_fileN_used = 1;
         if(verbose) printf("[CFG] adf_file%d file %s\n", index, config.adf[index]);
         break;
      }
      case CONFITEM_ADF_FILE_DIR: {
         /* adf_file <spec>: a wildcard (a directory plus "*") lists that directory.
          * It APPENDS, so a cfg that mixes it with adf_fileN lines works: the
          * numbered entries claim their slot and the directory fills the rest. */
         char spec[ADF_PATH_MAX + 32];
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(spec, sizeof(spec), "%s%s", DEFAULT_ROOT, cur_cmd);
         if (adf_fileN_used)
            printf("[CFG] adf_file %s: the cfg also uses adf_fileN; those entries keep "
                   "their slot and this listing goes after them\n", spec);
         adf_file_dir_used = 1;
         img_expand_dir((char *)config.adf, ADF_MAX, ADF_PATH_MAX, spec, 0, ".adf", "adf_file");
         break;
      }
      case CONFITEM_HDF_FILE_DIR: {
         /* hdf_file <spec>: lists that directory into the shared HDD/CD pool.
          * NO extension filter on purpose: people name their images .hdf, .hda,
          * .hd0, ... so filtering by extension would leave them out. */
         char spec[ADF_PATH_MAX + 32];
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(spec, sizeof(spec), "%s%s", DEFAULT_ROOT, cur_cmd);
         img_expand_dir((char *)config.hdf, HDF_MAX, HDF_PATH_MAX, spec, 0, NULL, "hdf_file");
         break;
      }
      case CONFITEM_ISO_FILE_DIR: {
         /* iso_file <spec>: the same pool, only *.iso. The slots are NOT marked
          * here: whether a slot is a CD is decided by the extension when the target
          * is mapped, so an .iso declared with hdfN is a CD too. */
         char spec[ADF_PATH_MAX + 32];
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(spec, sizeof(spec), "%s%s", DEFAULT_ROOT, cur_cmd);
         img_expand_dir((char *)config.hdf, HDF_MAX, HDF_PATH_MAX, spec, 0, ".iso", "iso_file");
         break;
      }
      case CONFITEM_KICKSTART_FILE_DIR: {
         /* kickstart_file <spec>: lists that directory into kickstart1..31.
          * NO extension filter on purpose: these files turn up as .rom, .bin, .kick,
          * ... so filtering by extension would leave most of them out.
          * It starts at slot 1 because slot 0 is RESERVED for the motherboard
          * kickstart (0 means "use the internal one"), which has no path. */
         char spec[ADF_PATH_MAX + 32];

         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(spec, sizeof(spec), "%s%s", DEFAULT_ROOT, cur_cmd);
         img_expand_dir((char *)config.kickstart_file, KICK_MAX, KICK_PATH_MAX, spec, 1, NULL, "kickstart_file");
         break;
      }
      case CONFITEM_EXT_KICKSTART_FILE_DIR: {
         /* ext_kickstart_file <spec>: the same, for ext_kickstart1..31. */
         char spec[ADF_PATH_MAX + 32];

         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(spec, sizeof(spec), "%s%s", DEFAULT_ROOT, cur_cmd);
         img_expand_dir((char *)config.ext_kickstart_file, KICK_MAX, KICK_PATH_MAX, spec, 1, NULL, "ext_kickstart_file");
         break;
      }

      case CONFITEM_AUTOCONFIG_RAM_ENABLE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.autoconfig_ram=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] AutoConfig RAM %s.\n", yesno_names[config.autoconfig_ram]);
         break;

      case CONFITEM_AUTOCONFIG_RTG_ENABLE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.autoconfig_rtg=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] AutoConfig RTG %s.\n", yesno_names[config.autoconfig_rtg]);
         break;

      case CONFITEM_CPU_RAM_ENABLE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.cpu_ram=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] CPU RAM %s.\n", yesno_names[config.cpu_ram]);
         break;

      case CONFITEM_MOUNT_SD_0x76:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.mount_sd_0x76=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] MOUNT SD 0x76 %s.\n", yesno_names[config.mount_sd_0x76]);
         break;

      case CONFITEM_MOUNT_SD_ROOT:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.mount_sd_root=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] MOUNT SD ROOT %s.\n", yesno_names[config.mount_sd_root]);
         break;

      case CONFITEM_RESISTOR:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.resistor=get_float_type(cur_cmd);
         if(verbose) printf("[CFG] Calibrated Resistor %.1f.\n", config.resistor);
         break;

      case CONFITEM_TEMPERATURE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.temperature=get_float_type(cur_cmd);
         if(verbose) printf("[CFG] Calibrated Temperature %.1f.\n", config.temperature);
         break;

      case CONFITEM_CPUFREQ:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.cpufreq=(get_int_type(cur_cmd)/5)*5; // 5 MHz steps
         if(verbose) printf("[CFG] 060 CPU Frequency %d MHz\n", config.cpufreq);
         break;

      case CONFITEM_KICKSTART0:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         if(verbose) printf("[CFG] WARNING!!! Kickstart file 0 is reserved to internal kickstart!!!.\n");
         break;

      case CONFITEM_KICKSTART1:
      case CONFITEM_KICKSTART2:
      case CONFITEM_KICKSTART3:
      case CONFITEM_KICKSTART4:
      case CONFITEM_KICKSTART5:
      case CONFITEM_KICKSTART6:
      case CONFITEM_KICKSTART7:
      case CONFITEM_KICKSTART8:
      case CONFITEM_KICKSTART9:
      case CONFITEM_KICKSTART10:
      case CONFITEM_KICKSTART11:
      case CONFITEM_KICKSTART12:
      case CONFITEM_KICKSTART13:
      case CONFITEM_KICKSTART14:
      case CONFITEM_KICKSTART15:
      case CONFITEM_KICKSTART16:
      case CONFITEM_KICKSTART17:
      case CONFITEM_KICKSTART18:
      case CONFITEM_KICKSTART19:
      case CONFITEM_KICKSTART20:
      case CONFITEM_KICKSTART21:
      case CONFITEM_KICKSTART22:
      case CONFITEM_KICKSTART23:
      case CONFITEM_KICKSTART24:
      case CONFITEM_KICKSTART25:
      case CONFITEM_KICKSTART26:
      case CONFITEM_KICKSTART27:
      case CONFITEM_KICKSTART28:
      case CONFITEM_KICKSTART29:
      case CONFITEM_KICKSTART30:
      case CONFITEM_KICKSTART31:
      {
         /* One body for the whole range: the slot is the enum offset, exactly like
          * the SCSI destinations. Slot 0 never gets here (it is handled above). */
         int x=item-CONFITEM_KICKSTART0;

         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(config.kickstart_file[x], KICK_PATH_MAX, "%s%s", DEFAULT_ROOT, cur_cmd);
         if(verbose) printf("[CFG] kickstart%d file %s\n", x, config.kickstart_file[x]);
         break;
      }

      case CONFITEM_EXT_KICKSTART0:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         if(verbose) printf("[CFG] WARNING!!! Extended Kickstart file 0 is reserved to internal extended kickstart!!!.\n");
         break;

      case CONFITEM_EXT_KICKSTART1:
      case CONFITEM_EXT_KICKSTART2:
      case CONFITEM_EXT_KICKSTART3:
      case CONFITEM_EXT_KICKSTART4:
      case CONFITEM_EXT_KICKSTART5:
      case CONFITEM_EXT_KICKSTART6:
      case CONFITEM_EXT_KICKSTART7:
      case CONFITEM_EXT_KICKSTART8:
      case CONFITEM_EXT_KICKSTART9:
      case CONFITEM_EXT_KICKSTART10:
      case CONFITEM_EXT_KICKSTART11:
      case CONFITEM_EXT_KICKSTART12:
      case CONFITEM_EXT_KICKSTART13:
      case CONFITEM_EXT_KICKSTART14:
      case CONFITEM_EXT_KICKSTART15:
      case CONFITEM_EXT_KICKSTART16:
      case CONFITEM_EXT_KICKSTART17:
      case CONFITEM_EXT_KICKSTART18:
      case CONFITEM_EXT_KICKSTART19:
      case CONFITEM_EXT_KICKSTART20:
      case CONFITEM_EXT_KICKSTART21:
      case CONFITEM_EXT_KICKSTART22:
      case CONFITEM_EXT_KICKSTART23:
      case CONFITEM_EXT_KICKSTART24:
      case CONFITEM_EXT_KICKSTART25:
      case CONFITEM_EXT_KICKSTART26:
      case CONFITEM_EXT_KICKSTART27:
      case CONFITEM_EXT_KICKSTART28:
      case CONFITEM_EXT_KICKSTART29:
      case CONFITEM_EXT_KICKSTART30:
      case CONFITEM_EXT_KICKSTART31:
      {
         int x=item-CONFITEM_EXT_KICKSTART0;

         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         snprintf(config.ext_kickstart_file[x], KICK_PATH_MAX, "%s%s", DEFAULT_ROOT, cur_cmd);
         if(verbose) printf("[CFG] Extended kickstart%d file %s\n", x, config.ext_kickstart_file[x]);
         break;
      }

      case CONFITEM_SOUND_LANGUAGE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         sprintf(config.sound_language,"%s", cur_cmd);
         if(verbose) printf("[CFG] Sound Language: %s\n",config.sound_language);
         break;

      case CONFITEM_BOOTSCREEN_RESOLUTION:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.bootscreen_resolution=get_resolution_type(cur_cmd);
         if(verbose) printf("[CFG] Boot Screen Resolution %s\n", resolution_names[config.bootscreen_resolution]);
         break;

      case CONFITEM_DOUBLED_CURSOR:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.doubled_cursor=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] Doubled cursor %s\n", yesno_names[config.doubled_cursor]);
         break;

      case CONFITEM_MAC_ADDRESS:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         if(get_mac_address_type(cur_cmd)) {
            if(verbose) printf("[CFG] Mac Address %02X:%02X:%02X:%02X:%02X:%02X\n", config.mac_address[0],
                  config.mac_address[1],config.mac_address[2],
                  config.mac_address[3],config.mac_address[4],config.mac_address[5]);
            for(int i=0;i<6;i++)
               EmacPsMAC[i]=config.mac_address[i];
         }
         else
            if(verbose) printf("[CFG] BAD Mac Address %s\n",cur_cmd);
         break;
      case CONFITEM_BP_TON:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.bp_ton=get_float_type(cur_cmd);
         if(verbose) printf("[CFG] Beeper Ton %f\n", config.bp_ton);
         break;
      case CONFITEM_BP_TOFF:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.bp_toff=get_float_type(cur_cmd);
         if(verbose) printf("[CFG] Beeper Toff %f\n", config.bp_toff);
         break;
      case CONFITEM_BOOT_DELAY:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.boot_delay=get_int_type(cur_cmd);
         if(config.boot_delay<2) config.boot_delay=2;
         if(verbose) printf("[CFG] Boot Delay %d seconds\n", config.boot_delay);
         break;

      case CONFITEM_SD_CLOCK:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.sd_clock=get_int_type(cur_cmd);
         if(config.sd_clock<50)
            config.sd_clock=25;
         else
            config.sd_clock=50;
         if(verbose) printf("[CFG] SD Clock %d MHz\n", config.sd_clock);
         break;

      case CONFITEM_MONITOR_SWITCH:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.monitor_switch=get_int_type(cur_cmd);
         if(verbose) printf("[CFG] Monitor Switch 0x%02X\n", config.monitor_switch);
         break;

      case CONFITEM_ADF_MENU_KEY:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         strncpy(config.adf_menu_key, cur_cmd, ADF_MENU_KEY_MAX-1);
         config.adf_menu_key[ADF_MENU_KEY_MAX-1]=0;
         if(verbose) printf("[CFG] ADF menu key \"%s\"\n", config.adf_menu_key);
         break;

      case CONFITEM_TEST_RANGE0:
      case CONFITEM_TEST_RANGE1:
      case CONFITEM_TEST_RANGE2:
      case CONFITEM_TEST_RANGE3:
      case CONFITEM_TEST_RANGE4:
      case CONFITEM_TEST_RANGE5:
      case CONFITEM_TEST_RANGE6:
      case CONFITEM_TEST_RANGE7: {
         int index=item-CONFITEM_TEST_RANGE0;
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.test_range[index].start=get_hex_type(cur_cmd);
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.test_range[index].length=get_intbytes_type(cur_cmd);
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         strcpy(config.test_range[index].name,cur_cmd);
         // minimum unit 1 KB
         if(config.test_range[index].length<1024)
            config.test_range[index].length=1024;
//         if(config.test_range[index].length>=0) // always true
         {
            // Round to KB
            config.test_range[index].length&=~1023L;
            char div_str[3]="KB";
            int div=1024;
            if( config.test_range[index].length>1024*1024 &&   // if > 1MB
               (config.test_range[index].length&(1024*1024L-1))==0) // and has not remaining KBs
            {
               strcpy(div_str,"MB");
               div=1024*1024;
            }
            if(verbose) printf("[CFG] Test Range %d: start 0x%" PRIX32 ", length %" PRId32 " %s (\"%s\")\n",index,
                  config.test_range[index].start,
                  config.test_range[index].length/div,div_str,
                  config.test_range[index].name);
         }
         break;
      }

      case CONFITEM_ARM_FREQUENCY:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.arm_frequency=get_arm_frequency_type(cur_cmd);
         if(verbose) printf("[CFG] ARM Frequency %s Mhz\n", arm_frequency_names[config.arm_frequency]);
         break;

      case CONFITEM_CPU_RAM2:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.cpu_ram2=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] CPU RAM2 %s.\n", yesno_names[config.cpu_ram2]);
         break;

      case CONFITEM_AMIX_RELOCATE:
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         config.amix_relocate=get_yesno_type(cur_cmd);
         if(verbose) printf("[CFG] AMIX relocate %s.\n", yesno_names[config.amix_relocate]);
         break;

      case CONFITEM_NONE:
      default:
         if(verbose) printf("[CFG] Unknown config item %s on line %d.\n", cur_cmd, cur_line);
         break;
      }

      skip_line:
      cur_line++;
   }
   goto load_successful;
// this will never be executed
//load_failed:;
   if(verbose) printf("Error loading config file %s\n",Filename);
   if(verbose) printf("Loading default config\n");
   load_default_config();
load_successful:;

   f_close(&fil);
   f_umount(Path);
   if(verbose) printf("Config file read OK\n");

   memcpy(&default_config,&config,sizeof(CONFIG));
   memcpy(&temp_config,&config,sizeof(CONFIG));

   for(int i=0;i<8;i++)
   {
#define COPY_DEFAULT(A) env_file_vars_temp[i].A=default_config.A
      COPY_DEFAULT(boot_mode);
      COPY_DEFAULT(scsiboot);
      COPY_DEFAULT(autoconfig_ram);
      COPY_DEFAULT(autoconfig_rtg);
      COPY_DEFAULT(cpu_ram);
      COPY_DEFAULT(mount_sd_0x76);
      COPY_DEFAULT(mount_sd_root);
      COPY_DEFAULT(kickstart);
      COPY_DEFAULT(ext_kickstart);
      COPY_DEFAULT(enable_test);
      COPY_DEFAULT(cpufreq);
      for(int j=0;j<7;j++)
         COPY_DEFAULT(scsi_num[j]);
      for(int j=0;j<8;j++)
         COPY_DEFAULT(adf_num[j]);
      for(int j=0;j<6;j++)
         COPY_DEFAULT(mac_address[j]);
      COPY_DEFAULT(bp_ton);
      COPY_DEFAULT(bp_toff);
      env_file_vars_temp[i].preset_name[0]=0;
      COPY_DEFAULT(monitor_switch);
      COPY_DEFAULT(arm_frequency);
   }

   Xil_ExceptionEnable();
}
void read_env_files(int verbose)
{
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   Xil_ExceptionDisable();

   int ret;
retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      if(verbose) printf("Error opening SD media\nRetry in 5 seconds\n");
      sleep(5);
      goto retry;
   }
   int cur_line = 1;
   char parse_line[512];
   char cur_cmd[128];

//   for(int preset=0;preset<8;preset++)
//      memset(&env_file_vars_temp[preset], 0x00, sizeof(ENV_FILE_VARS));

   ret=f_open(&fil,DEFAULT_ROOT "presets/preset.txt", FA_OPEN_EXISTING | FA_READ);
   if(ret==0)
   {
      preset_selected=-1;
      while (!f_eof(&fil))
      {
         int str_pos = 0;
         memset(parse_line, 0x00, 512);
         f_gets(parse_line, (s32)512, &fil);
         if (strlen(parse_line) <= 2 || parse_line[0] == '#' || parse_line[0] == '/')
            goto skip_line_preset;
         trim_whitespace(parse_line);
         get_next_string(parse_line, cur_cmd, &str_pos, ' ');
         if (strcmp(cur_cmd, "preset") == 0) {
            get_next_string(parse_line, cur_cmd, &str_pos, ' ');
            preset_selected=get_int_type(cur_cmd);
            if(preset_selected>=0 && preset_selected<PRESET_CB_MAX-1)
            {
               if(verbose) printf("[ENV] Preset %d selected\n",preset_selected);
            }
            else
            {
               preset_selected=PRESET_CB_MAX-1;
               if(verbose) printf("[ENV] Default preset selected (z3660cfg.txt file)\n");
            }
            break;
         }
         skip_line_preset:
         cur_line++;
         if(preset_selected==-1)
         {
            preset_selected=PRESET_CB_MAX-1;
            if(verbose) printf("[ENV] WARNING!!! preset NOT selected/loaded\n");
            f_close(&fil);
            return;
         }
      }
   }
   else
   {
      if(verbose) printf("[ENV] Warning!!! Can't open presets/preset.txt file\n");
       return;
   }
   char text[50];
   // Try to read all files
   for(int preset=0;preset<PRESET_CB_MAX-1;preset++)
   {
      cur_line = 1;
      sprintf(text,DEFAULT_ROOT "presets/preset%d.txt",preset);

      ret=f_open(&fil,text, FA_OPEN_EXISTING | FA_READ);
      if(ret==0)
      {
         memset(parse_line, 0x00, 512);
         f_gets(parse_line, (s32)512, &fil);
         if(parse_line[0] == '#')
         {
            int str_pos = 1;
            trim_whitespace(parse_line);
            get_next_string(parse_line, cur_cmd, &str_pos, ' ');
            char name[50];
            if (strcmp(cur_cmd,"preset_name") == 0)
            {
               get_next_string(parse_line, cur_cmd, &str_pos, ' ');
               strcpy(name,cur_cmd);
               if(strcmp(name,"")==0)
                  sprintf(name,"preset%d default name",preset);
            }
            else
            {
               sprintf(name,"preset%d default name",preset);
            }
            strcpy(env_file_vars_temp[preset].preset_name,name);
            goto skip_line;
         }
         while (!f_eof(&fil))
         {
            int str_pos = 0;
            memset(parse_line, 0x00, 512);
            f_gets(parse_line, (s32)512, &fil);
            if (strlen(parse_line) <= 2 || parse_line[0] == '#' || parse_line[0] == '/')
               goto skip_line;

            trim_whitespace(parse_line);

            get_next_string(parse_line, cur_cmd, &str_pos, ' ');
            int item=get_config_item_type(cur_cmd);

            switch (item) {
               case CONFITEM_BOOTMODE:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].boot_mode=get_bootmode_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Boot mode %s.\e[0m\n", bootmode_names[env_file_vars_temp[preset].boot_mode]);
                  break;
               case CONFITEM_KICKSTART:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  /* New format: the NAME of a declared kickstart. Old format: the
                   * slot number. Recognised by the root prefix, never by a digit.
                   * A file that is gone falls back to the motherboard kickstart. */
                  if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
                  {
                     int n=img_path_to_index((char *)config.kickstart_file,KICK_MAX,KICK_PATH_MAX,cur_cmd);

                     env_file_vars_temp[preset].kickstart=(n<0)?0:n;
                     if(n<0 && preset==preset_selected && verbose)
                        printf("\e[31m[ENV] preset %d: kickstart \"%s\" is not declared any more -> motherboard kickstart\e[0m\n",
                               preset, cur_cmd);
                  }
                  else
                     env_file_vars_temp[preset].kickstart=get_int_type(cur_cmd);
                  if(preset==preset_selected)
                  {
                     if(env_file_vars_temp[preset].kickstart==0)
                     {
                        if(verbose) printf("\e[30m\e[103m[ENV] Kickstart file selected: mobo kickstart.\e[0m\n");
                     }
                     else
                     {
                        if(verbose) printf("\e[30m\e[103m[ENV] kickstart selected: number %d\e[0m\n", env_file_vars_temp[preset].kickstart);
                     }
                  }
                  break;
               case CONFITEM_EXT_KICKSTART:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
                  {
                     int n=img_path_to_index((char *)config.ext_kickstart_file,KICK_MAX,KICK_PATH_MAX,cur_cmd);

                     env_file_vars_temp[preset].ext_kickstart=(n<0)?0:n;
                     if(n<0 && preset==preset_selected && verbose)
                        printf("\e[31m[ENV] preset %d: ext kickstart \"%s\" is not declared any more -> motherboard extended kickstart\e[0m\n",
                               preset, cur_cmd);
                  }
                  else
                     env_file_vars_temp[preset].ext_kickstart=get_int_type(cur_cmd);
                  if(preset==preset_selected)
                  {
                     if(env_file_vars_temp[preset].ext_kickstart==0)
                     {
                        if(verbose) printf("\e[30m\e[103m[ENV] Extended kickstart selected: mobo extended kickstart (if any).\e[0m\n");
                     }
                     else
                     {
                        if(verbose) printf("\e[30m\e[103m[ENV] Extended kickstart selected: number %d\e[0m\n", env_file_vars_temp[preset].ext_kickstart);
                     }
                  }
                  break;
               case CONFITEM_SCSI_BOOT_ENABLE:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].scsiboot=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] SCSI Boot %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].scsiboot]);
                  break;
               case CONFITEM_ENABLE_TEST:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].enable_test=get_yesnomin_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Enable Test %s.\e[0m\n", yesnomin_names[env_file_vars_temp[preset].enable_test]);
                  break;
               case CONFITEM_SCSI0:
               case CONFITEM_SCSI1:
               case CONFITEM_SCSI2:
               case CONFITEM_SCSI3:
               case CONFITEM_SCSI4:
               case CONFITEM_SCSI5:
               case CONFITEM_SCSI6: {
                  int index=item-CONFITEM_SCSI0;
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  int num;
                  /* New format: the PATH. Old format: a plain index. A path is
                   * recognised by the root prefix, not by its first character. */
                  if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
                  {
                     num=img_path_to_index((char *)config.hdf,HDF_MAX,HDF_PATH_MAX,cur_cmd);
                     if(num<0 && verbose)
                        printf("\e[31m[ENV] preset %d: scsi%d \"%s\" is not in the list any more -> left empty\e[0m\n",
                               preset,index,cur_cmd);
                  }
                  else
                     num=get_int_type(cur_cmd);
                  if(num>=-1 && num<=HDF_MAX-1)
                     env_file_vars_temp[preset].scsi_num[index]=num;
                  else
                     if(verbose) printf("\e[31m\e[103mERROR SCSI%d assigned to %d\e[0m\n", index,num);
                  if(preset==preset_selected)
                  {
                     if(num>=0 && num<=HDF_MAX-1)
                        if(verbose) printf("\e[30m\e[103m[ENV] SCSI%d assigned to %s.\e[0m\n", index,config.hdf[env_file_vars_temp[preset].scsi_num[index]]);
                  }
                  break;
               }
               case CONFITEM_ADF0:
               case CONFITEM_ADF1:
               case CONFITEM_ADF2:
               case CONFITEM_ADF3:
               case CONFITEM_ADF4:
               case CONFITEM_ADF5:
               case CONFITEM_ADF6:
               case CONFITEM_ADF7: {
                  int index=item-CONFITEM_ADF0;
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  int num;
                  /* Same as the SCSI case above: path in the new format, plain
                   * index in the old one. */
                  if(strncmp(cur_cmd,DEFAULT_ROOT,strlen(DEFAULT_ROOT))==0)
                  {
                     num=img_path_to_index((char *)config.adf,ADF_MAX,ADF_PATH_MAX,cur_cmd);
                     if(num<0 && verbose)
                        printf("\e[31m[ENV] preset %d: adf%d \"%s\" is not in the list any more -> left empty\e[0m\n",
                               preset,index,cur_cmd);
                  }
                  else
                     num=get_int_type(cur_cmd);
                  if(num>=-1 && num<=ADF_MAX-1)
                     env_file_vars_temp[preset].adf_num[index]=num;
                  else
                     if(verbose) printf("\e[31m\e[103mERROR ADF%d assigned to %d\e[0m\n", index,num);
                  if(preset==preset_selected)
                  {
                     if(num>=0 && num<=ADF_MAX-1)
                        if(verbose) printf("\e[30m\e[103m[ENV] ADF%d assigned to %s.\e[0m\n", index,config.adf[env_file_vars_temp[preset].adf_num[index]]);
                  }
                  break;
               }
               case CONFITEM_AUTOCONFIG_RAM_ENABLE:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].autoconfig_ram=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                  {
                     if(verbose) printf("\e[30m\e[103m[ENV] AutoConfig Ram %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].autoconfig_ram]);
                  }
                  break;
               case CONFITEM_AUTOCONFIG_RTG_ENABLE:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].autoconfig_rtg=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                  {
                     if(verbose) printf("\e[30m\e[103m[ENV] AutoConfig RTG %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].autoconfig_rtg]);
                  }
                  break;
               case CONFITEM_CPU_RAM_ENABLE:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].cpu_ram=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] CPU Ram %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].cpu_ram]);
                  break;
               case CONFITEM_MOUNT_SD_0x76:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].mount_sd_0x76=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] MOUNT SD 0x76 %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].mount_sd_0x76]);
                  break;
               case CONFITEM_MOUNT_SD_ROOT:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].mount_sd_root=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] MOUNT SD ROOT %s.\e[0m\n", yesno_names[env_file_vars_temp[preset].mount_sd_root]);
                  break;
               case CONFITEM_CPUFREQ:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].cpufreq=(get_int_type(cur_cmd)/5)*5; // 5 MHz steps
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] 060 CPU Frequency %d MHz\e[0m\n", env_file_vars_temp[preset].cpufreq);
                  break;
               case CONFITEM_BOOTSCREEN_RESOLUTION:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].bootscreen_resolution=get_resolution_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Boot Screen Resolution %s\e[0m\n", resolution_names[env_file_vars_temp[preset].bootscreen_resolution]);
                  break;
               case CONFITEM_DOUBLED_CURSOR:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].doubled_cursor=get_yesno_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Doubled Cursor %s\e[0m\n", yesno_names[env_file_vars_temp[preset].doubled_cursor]);
                  break;
               case CONFITEM_MAC_ADDRESS:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  if(get_mac_address_type(cur_cmd)) {
                     for(int i=0;i<6;i++)
                        EmacPsMAC[i]=env_file_vars_temp[preset].mac_address[i]=config.mac_address[i];
                     if(preset==preset_selected)
                        if(verbose) printf("\e[30m\e[103m[ENV] Mac Address %02X:%02X:%02X:%02X:%02X:%02X\e[0m\n", config.mac_address[0],
                        config.mac_address[1],config.mac_address[2],
                        config.mac_address[3],config.mac_address[4],config.mac_address[5]);
                  }
                  else
                  {
                     if(preset==preset_selected)
                        if(verbose) printf("\e[30m\e[103m[ENV] BAD Mac Address %s\e[0m\n",cur_cmd);
                  }
                  break;
               case CONFITEM_BP_TON:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].bp_ton=get_float_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Beeper Ton %f\e[0m\n", env_file_vars_temp[preset].bp_ton);
                  break;
               case CONFITEM_BP_TOFF:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].bp_toff=get_float_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Beeper Toff %f\e[0m\n", env_file_vars_temp[preset].bp_toff);
                  break;
               case CONFITEM_MONITOR_SWITCH:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].monitor_switch=get_int_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] Monitor Switch 0x%02X\e[0m\n", env_file_vars_temp[preset].monitor_switch);
                  break;
               case CONFITEM_ARM_FREQUENCY:
                  get_next_string(parse_line, cur_cmd, &str_pos, ' ');
                  env_file_vars_temp[preset].arm_frequency=get_arm_frequency_type(cur_cmd);
                  if(preset==preset_selected)
                     if(verbose) printf("\e[30m\e[103m[ENV] ARM Frequency %s MHz\e[0m\n", arm_frequency_names[env_file_vars_temp[preset].arm_frequency]);
                  break;
               case CONFITEM_NONE:
               default:
                  if(verbose) printf("\e[30m\e[103m[ENV] Unknown config item %s on line %d. (file %s)\e[0m\n", cur_cmd, cur_line,text);
                  break;
            }

            skip_line:
            cur_line++;
         }
      }
      f_close(&fil);
   }
   // Finally, set the presets we are going to use... (preset_selected)
   if(preset_selected<PRESET_CB_MAX-1)
   {
      config.boot_mode=env_file_vars_temp[preset_selected].boot_mode;
      shared->cfg_emu=config.boot_mode;
      shared->jit_enabled=config.boot_mode==UAEJIT_030 || config.boot_mode==UAEJIT_040?1:0;
      config.kickstart=env_file_vars_temp[preset_selected].kickstart;
      config.ext_kickstart=env_file_vars_temp[preset_selected].ext_kickstart;
      config.scsiboot=env_file_vars_temp[preset_selected].scsiboot;
      config.enable_test=env_file_vars_temp[preset_selected].enable_test;
      for(int i=0;i<7;i++)
         config.scsi_num[i]=env_file_vars_temp[preset_selected].scsi_num[i];
      for(int i=0;i<8;i++)
         config.adf_num[i]=env_file_vars_temp[preset_selected].adf_num[i];
      config.autoconfig_ram=env_file_vars_temp[preset_selected].autoconfig_ram;
      config.autoconfig_rtg=env_file_vars_temp[preset_selected].autoconfig_rtg;
      config.cpu_ram=env_file_vars_temp[preset_selected].cpu_ram;
      config.mount_sd_0x76=env_file_vars_temp[preset_selected].mount_sd_0x76;
      config.mount_sd_root=env_file_vars_temp[preset_selected].mount_sd_root;
      config.cpufreq=env_file_vars_temp[preset_selected].cpufreq;
      config.bootscreen_resolution=env_file_vars_temp[preset_selected].bootscreen_resolution;
      config.doubled_cursor=env_file_vars_temp[preset_selected].doubled_cursor;
      for(int i=0;i<6;i++)
         EmacPsMAC[i]=config.mac_address[i]=env_file_vars_temp[preset_selected].mac_address[i];
      config.bp_ton=env_file_vars_temp[preset_selected].bp_ton;
      config.bp_toff=env_file_vars_temp[preset_selected].bp_toff;
      config.monitor_switch=env_file_vars_temp[preset_selected].monitor_switch;
      config.arm_frequency=env_file_vars_temp[preset_selected].arm_frequency;
      memcpy(&temp_config,&config,sizeof(CONFIG));
   }

   f_umount(Path);
   Xil_ExceptionEnable();
}
int write_env_files(ENV_FILE_VARS *env_file)
{
   static FIL fil;      /* File object */
   static FATFS fatfs;
   TCHAR text[50];
   TCHAR *Path = DEFAULT_ROOT;
   delete_env_files();
   Xil_ExceptionDisable();

   int ret;
retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      printf("Error opening SD media\nRetry in 5 seconds\n");
      sleep(5);
      goto retry;
   }
   sprintf(text,DEFAULT_ROOT "presets");
   ret=f_stat(text,NULL);
   if(ret==FR_NO_FILE)
   {
      if(f_mkdir(text)==FR_OK)
         printf("Created directory %s\n",text);
      else
      {
         printf("Can't create directory %s\n",text);
         Xil_ExceptionEnable();
         return(0);
      }
   }
   sprintf(text,DEFAULT_ROOT "presets/preset.txt");
   ret=f_open(&fil,text, FA_CREATE_ALWAYS | FA_WRITE);
   if(ret==FR_OK)
   {
      f_printf(&fil,"preset %d\n",preset_selected);
      f_close(&fil);
   }
   else
   {
      printf("[Config] ERROR Write file presets/preset.txt\n");
      Xil_ExceptionEnable();
      return(0);
   }
   if(preset_selected<PRESET_CB_MAX-1) // if default preset selected, don't write the preset
   {
      sprintf(text,DEFAULT_ROOT "presets/preset%d.txt",preset_selected);
      printf("writing to file %s name %s\n",text,env_file->preset_name);
      ret=f_open(&fil,text, FA_CREATE_ALWAYS | FA_WRITE);
      if(ret==FR_OK)
      {
         env_file->preset_name[49]=0; // 50 max length
         /* Clamp enum-valued fields before they are used as array indices below
          * (resolution_names / arm_frequency_names). A value out of range (e.g.
          * garbage read back for the default preset) would index past the array
          * and crash the ARM, which leaves the Amiga hanging (guru). */
         if (env_file->bootscreen_resolution < 0 ||
             env_file->bootscreen_resolution >= RES_NUM)
             env_file->bootscreen_resolution = RES_800x600;
         if (env_file->arm_frequency < 0 ||
             env_file->arm_frequency >= FREQ_NUM)
             env_file->arm_frequency = FREQ_667;
         if (env_file->doubled_cursor < 0 || env_file->doubled_cursor > 1)
             env_file->doubled_cursor = 0;
         f_printf(&fil,"#preset_name \"%s\"\n",env_file->preset_name);

         /* INFO goes FIRST (it is the first tab of ZTop) and with its own
          * header, like BOOT. Before, bootscreen_resolution hung off the BOOT
          * block and doubled_cursor/monitor_switch/arm_frequency off the end of MISC. */
         f_printf(&fil,"#############\n");
         f_printf(&fil,"# INFO options\n");
         f_printf(&fil,"#############\n");
         f_printf(&fil,"bootscreen_resolution %s\n",resolution_names[env_file->bootscreen_resolution]);
         f_printf(&fil,"doubled_cursor %s\n",yesno_names[env_file->doubled_cursor]);
         f_printf(&fil,"monitor_switch %d\n",env_file->monitor_switch);
         f_printf(&fil,"arm_frequency %s\n",arm_frequency_names[env_file->arm_frequency]);
         f_printf(&fil,"\n");

         f_printf(&fil,"#############\n");
         f_printf(&fil,"#BOOT options\n");
         f_printf(&fil,"#############\n");
         f_printf(&fil,"bootmode %s\n",bootmode_names[env_file->boot_mode]);
         f_printf(&fil,"scsiboot %s\n",yesno_names[env_file->scsiboot]);
         f_printf(&fil,"autoconfig_ram %s\n",yesno_names[env_file->autoconfig_ram]);
         f_printf(&fil,"autoconfig_rtg %s\n",yesno_names[env_file->autoconfig_rtg]);
         f_printf(&fil,"cpu_ram %s\n",yesno_names[env_file->cpu_ram]);
         f_printf(&fil,"mount_sd_0x76 %s\n",yesno_names[env_file->mount_sd_0x76]);
         f_printf(&fil,"mount_sd_root %s\n",yesno_names[env_file->mount_sd_root]);
         f_printf(&fil,"cpufreq %d\n",env_file->cpufreq);
         /* Write the NAME, not the slot: the slot shifts as soon as a file is added
          * or removed from the listing. Slot 0 is the motherboard kickstart and has
          * no name, so it keeps the number. */
         {
            int n=env_file->kickstart;

            if(n>0 && n<KICK_MAX && config.kickstart_file[n][0]!=0)
               f_printf(&fil,"kickstart %s\n",config.kickstart_file[n]);
            else
               f_printf(&fil,"kickstart %d\n",n);
         }
         {
            int n=env_file->ext_kickstart;

            if(n>0 && n<KICK_MAX && config.ext_kickstart_file[n][0]!=0)
               f_printf(&fil,"ext_kickstart %s\n",config.ext_kickstart_file[n]);
            else
               f_printf(&fil,"ext_kickstart %d\n",n);
         }
         f_printf(&fil,"enable_test %s\n",yesno_names[env_file->enable_test]);

         f_printf(&fil,"#############\n");
         f_printf(&fil,"#SCSI options\n");
         f_printf(&fil,"#############\n");
         for(int i=0;i<7;i++)
         {
            /* Write the PATH, not the index: an index shifts as soon as a file is
             * added or removed. Fall back to the number when there is nothing
             * valid to name (-1 = disabled). */
            int n=env_file->scsi_num[i];
            if(n>=0 && n<HDF_MAX && config.hdf[n][0]!=0)
               f_printf(&fil,"scsi%d %s\n",i,config.hdf[n]);
            else
               f_printf(&fil,"scsi%d %d\n",i,n);
         }

         f_printf(&fil,"#############\n");
         f_printf(&fil,"# ADF options\n");
         f_printf(&fil,"#############\n");
         for(int i=0;i<8;i++)
         {
            int n=env_file->adf_num[i];
            if(n>=0 && n<ADF_MAX && config.adf[n][0]!=0)
               f_printf(&fil,"adf%d %s\n",i,config.adf[n]);
            else
               f_printf(&fil,"adf%d %d\n",i,n);
         }

         f_printf(&fil,"#############\n");
         f_printf(&fil,"#MISC options\n");
         f_printf(&fil,"#############\n");
         f_printf(&fil,"mac_address %02X:%02X:%02X:%02X:%02X:%02X\n",env_file->mac_address[0],
               env_file->mac_address[1],env_file->mac_address[2],
               env_file->mac_address[3],env_file->mac_address[4],env_file->mac_address[5]);
         f_printf(&fil,"bp_ton %f\n",env_file->bp_ton);
         f_printf(&fil,"bp_toff %f\n",env_file->bp_toff);

         f_printf(&fil,"\n"); // we really need this at the end of file...
         f_close(&fil);
      }
      else
      {
         printf("[Config] ERROR Write file presets/preset%d.txt\n",preset_selected);
         Xil_ExceptionEnable();
         return(0);
      }
   }
   usleep(10000);
   f_umount(Path);
   Xil_ExceptionEnable();
   usleep(10000);
   return(1);
}
/* ---------------------------------------------------------------------------
 * Per-tab persistence.
 *
 * PHILOSOPHY (the ARM's, which is the reference):
 *   env_file_vars_temp[preset] is the preset DRAFT: what you are editing.
 *   When Apply X is pressed, ONLY what that tab put into the draft is
 *   persisted, leaving the rest as it was.
 *
 * The per-tab filtering is NOT done here: it is done by WHOEVER FILLS THE DRAFT.
 *   - The Amiga (ZTop.c) writes only the registers of its group
 *     (ztop_cfg_emit_group(ZT_GRP_X)); the firmware stores them in the draft.
 *   - The ARM calls load_config_from_ztop(), which fills the whole draft from
 *     its UI (so the ARM persists the whole state: its own behaviour).
 * Therefore these functions only WRITE the draft they are given.
 *
 * WARNING: before, there was a table here that copied config -> env_file. It was WRONG:
 * it overwrote with the LIVE config (old values) the new values that the Amiga
 * had just left in the draft, so the changes were never saved.
 * ------------------------------------------------------------------------- */
/* Each Apply X persists the preset it is given. The choice of what has
 * been updated was made by whoever filled the draft (see above). */
int write_env_files_boot(ENV_FILE_VARS *env_file)      { return write_env_files(env_file); }
int write_env_files_scsi(ENV_FILE_VARS *env_file)      { return write_env_files(env_file); }
int write_env_files_adf(ENV_FILE_VARS *env_file)       { return write_env_files(env_file); }
int write_env_files_bootscres(ENV_FILE_VARS *env_file) { return write_env_files(env_file); }
int write_env_files_misc(ENV_FILE_VARS *env_file)      { return write_env_files(env_file); }
int write_env_files_preset(ENV_FILE_VARS *env_file)    { return write_env_files(env_file); }

int remove_preset_file(void)
{
   static FIL fil;
   f_unlink(DEFAULT_ROOT "presets/preset.txt");
   f_open(&fil,DEFAULT_ROOT "presets/preset.txt", FA_CREATE_ALWAYS | FA_WRITE);
   f_close(&fil);
   return(0);
}
int delete_env_files(void)
{
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   Xil_ExceptionDisable();

   int ret;
retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      printf("Error opening SD media\nRetry in 5 seconds\n");
      sleep(5);
      goto retry;
   }

#define DELETE_FILE(X) ret=f_unlink(DEFAULT_ROOT X);                         \
                       if(ret==FR_OK)                                        \
                       {                                                     \
                          printf("[Config] Delete file " X "\n");      \
                          f_close(&fil);                                     \
                       }                                                     \
                       else                                                  \
                       {                                                     \
                          /*printf("[Config] Can't Delete file " X "\n");*/\
                       }

   DELETE_FILE("env/bootmode")
   DELETE_FILE("env/scsiboot");
   DELETE_FILE("env/autoconfig_ram");
   DELETE_FILE("env/autoconfig_rtg");
   DELETE_FILE("env/cpu_ram");
   DELETE_FILE("env/cpufreq");
   DELETE_FILE("env/kickstart");
   DELETE_FILE("env/ext_kickstart");
   DELETE_FILE("env/scsi");
   DELETE_FILE("env/enabletest");
   DELETE_FILE("env/bootscres");
   DELETE_FILE("env/macaddress");

   usleep(10000);
   f_umount(Path);
   Xil_ExceptionEnable();
   usleep(10000);
   return(1);
}
int delete_selected_preset(void)
{
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   Xil_ExceptionDisable();

   int ret;
retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      printf("Error opening SD media\nRetry in 5 seconds\n");
      sleep(5);
      goto retry;
   }

   char file[50];
   sprintf(file,DEFAULT_ROOT "presets/preset%d.txt",preset_selected);

   ret=f_unlink(file);
   if(ret==FR_OK)
   {
      printf("[Config] Delete file %s\n",file);
      f_close(&fil);
   }
   else
   {
      printf("[Config] Can't Delete file %s\n",file);
      return(0);
   }
   usleep(10000);
   f_umount(Path);
   Xil_ExceptionEnable();
   usleep(10000);
   return(1);
}
