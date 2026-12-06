/*
 * config_file.h
 *
 *  Created on: 28 feb. 2023
 *      Author: shanshe
 */

#ifndef SRC_CONFIG_FILE_H_
#define SRC_CONFIG_FILE_H_

/* Max length of the *_SEL_TXT item strings (kickstart/hdf/adf/preset names).
 * The SEL_*_TXT RTG zones are 64 bytes wide; keep the copy bounded to
 * SEL_TXT_MAX-1 so a non-null-terminated source can never overflow. */
#define SEL_TXT_MAX 50

/* Kickstarts: how many declarable slots, and the capacity of each stored path.
 *
 * KICK_MAX is the number of slots in kickstart_file[][] / ext_kickstart_file[][]:
 * slots 1..KICK_MAX-1 are the user's files and slot 0 is RESERVED (0 = "use the
 * motherboard kickstart", it has no path). A wildcard listing therefore only ever
 * fills 1..KICK_MAX-1.
 * KICK_PATH_MAX mirrors the 150-byte fields, which predate the 128 used by the ADF
 * and HDF pools -- the fields are not resized here to keep the change small. */
#define KICK_MAX 32
#define KICK_PATH_MAX 150

/* ------------------------------------------------------------------------
 * How many ADFs fit in the list, and how long a stored path may be.
 *
 * ADF_MAX: entries the list accepts (was 20, implicit in the array size).
 * ADF_PATH_MAX: bytes of ONE stored path, including the "1:/" prefix.
 *
 * 128 comes from measuring real TOSEC-style names, which is what actually
 * shows up on an Amiga SD card: the longest in the sample was 82 characters,
 * so 128 leaves room. It also matches CATALOG_LEN, which the Amiga ZTop
 * already uses, to avoid having two numbers where one will do.
 *
 * The value is NOT free: the RTG register window that carries the name to the
 * Amiga ZTop is 40 registers x 4 bytes = 160 bytes, so the _Static_assert
 * below prevents raising it past that. If a longer name is ever needed, the
 * window must be widened in the register map, and the assert forces that to be
 * a conscious change instead of silent truncation. */
#define ADF_MAX       32
#define ADF_PATH_MAX  128

/* HDF and CD images share ONE pool (config.hdf[]): an isoN entry is stored there too,
 * and cd_target[] decides whether a slot is a hard disk or a CD-ROM.   follows
 * ADF_MAX on purpose -- only 7 SCSI targets can be used at once, the list is just the
 * pool to choose from. */
#define HDF_MAX       32
#define HDF_PATH_MAX  128

_Static_assert(HDF_PATH_MAX <= ADF_PATH_MAX,
               "HDF_PATH_MAX must not exceed ADF_PATH_MAX (img_expand_dir locals are sized with it)");
_Static_assert(ADF_PATH_MAX + 1 <= 160,
               "ADF_PATH_MAX does not fit in the REG_ZZ_SEL_ADF_TXT window (160 B)");
/* Max length of the adf_menu_key string ("AMIGA+F10", "CTRL+AMIGA+M", ...).
 * Parsed from z3660cfg.txt; empty or "NONE" disables the disk-change menu. */
#define ADF_MENU_KEY_MAX 24

enum BOOTMODE{
   MOBOCPU,
   CPU,
   MUSASHI,
   UAE_030,
   UAEJIT_030,
   UAE_040,
   UAEJIT_040,
   EMU68,          /* Emu68-A964: the ARMv7/BE8 68k JIT, with its own Core 1 firmware */
   BOOTMODE_NUM
};

/* Is this boot mode an emulator (i.e. no real 68k is driving the Amiga bus)? It decides the FPGA
   bits, the PLL and the console's behaviour, and it used to be spelled out as the same five-way
   if-chain in eight different places (main.c, debug_console.c, rtg_services_fw.c). One place now,
   so adding a mode is adding it here. */
static inline int bootmode_is_emulator(int bm)
{
   return bm == MUSASHI || bm == UAE_030 || bm == UAEJIT_030
       || bm == UAE_040 || bm == UAEJIT_040 || bm == EMU68;
}

enum YESNO{
   NO,
   YES,
   YESNO_NUM
};
enum YESNOMIN{
   _NO,
   _YES,
   _MIN,
   YESNOMIN_NUM
};
enum BOOTSCREEN_RES{
   RES_800x600,
   RES_1280x720,
   RES_1920x1080,
   RES_NUM
};
enum ARM_FREQUENCY{
   FREQ_667,
   FREQ_767,
   FREQ_867,
   FREQ_900,
   FREQ_933,
   FREQ_967,
   FREQ_1000,
   FREQ_1033,
   FREQ_1067,
   FREQ_1100,
   FREQ_1133,
   FREQ_1167,
   FREQ_1200,
   FREQ_1233,
   FREQ_1267,
   FREQ_1300,
   FREQ_NUM
};
extern const char *arm_frequency_names[FREQ_NUM];
typedef struct {
   uint32_t start;
   uint32_t length;
   char name[150];
} range;

typedef struct {
   int boot_mode;
   int scsiboot;
   int kickstart;
   int ext_kickstart;
   int scsi_num[7];
   int is_iso[HDF_MAX];     // per IMAGE SLOT, parallel to hdf[]: is_iso[n]!=0 => slot n was set by "isoN" and is
                       // presented as a read-only 2048-byte CD-ROM (pdt 0x05) on whichever target "scsiM n" assigns it to.
   int adf_num[8];
   char hdf[HDF_MAX][HDF_PATH_MAX];   /* shared pool: HDD images and CD (.iso) images */
   char adf[ADF_MAX][ADF_PATH_MAX];
   int autoconfig_ram;
   int autoconfig_rtg;
   int cpu_ram;
   int mount_sd_0x76;
   int mount_sd_root;
   float resistor;
   float temperature;
   int cpufreq;
   /* Kickstart paths: one pool per list, indexed by SLOT. Slot 0 is reserved for
    * the motherboard kickstart, which has no path, so only 1..KICK_MAX-1 are ever
    * filled. Named *_file to keep it apart from the int `kickstart` selection. */
   char kickstart_file[KICK_MAX][KICK_PATH_MAX];
   char ext_kickstart_file[KICK_MAX][KICK_PATH_MAX];
   char sound_language[150];
   int enable_test;
   int bootscreen_resolution;
   int doubled_cursor;
   uint8_t mac_address[6];
   uint8_t pad[2];
   float bp_ton;
   float bp_toff;
   int boot_delay;
   int sd_clock;
   int monitor_switch;
   char adf_menu_key[ADF_MENU_KEY_MAX]; // Magic key that opens the ADF disk-change menu ("AMIGA+F10", "NONE" = disabled)
   range test_range[8];
   int arm_frequency;
   int cpu_ram2;        // CPU RAM also at 0x10000000-0x17FFFFFF (FPGA REG0 bit 15); WHDLoad does not run with it
   int amix_relocate;   // a loader may move the Z3 RAM and the RTG (REG_ZZ_AMIX_*, z3_map.c)
} CONFIG;
typedef struct {
   int boot_mode;
   int scsiboot;
   int autoconfig_ram;
   int autoconfig_rtg;
   int cpu_ram;
   int mount_sd_0x76;
   int mount_sd_root;
   int kickstart;
   int ext_kickstart;
   int enable_test;
   int cpufreq;
   int bootscreen_resolution;
   int doubled_cursor;
   int scsi_num[7];
   int adf_num[8];
   uint8_t mac_address[6];
   char pad[2];
   float bp_ton;
   float bp_toff;
   char preset_name[50];
   int monitor_switch;
   range test_range[8];
   int arm_frequency;
} ENV_FILE_VARS;

enum CONFITEM {
   CONFITEM_NONE,
   CONFITEM_BOOTMODE,
   CONFITEM_KICKSTART,
   CONFITEM_EXT_KICKSTART,
   CONFITEM_SCSI_BOOT_ENABLE,
   CONFITEM_HDF0,
   CONFITEM_HDF1,
   CONFITEM_HDF2,
   CONFITEM_HDF3,
   CONFITEM_HDF4,
   CONFITEM_HDF5,
   CONFITEM_HDF6,
   CONFITEM_HDF7,
   CONFITEM_HDF8,
   CONFITEM_HDF9,
   CONFITEM_HDF10,
   CONFITEM_HDF11,
   CONFITEM_HDF12,
   CONFITEM_HDF13,
   CONFITEM_HDF14,
   CONFITEM_HDF15,
   CONFITEM_HDF16,
   CONFITEM_HDF17,
   CONFITEM_HDF18,
   CONFITEM_HDF19,
   CONFITEM_ISO0,
   CONFITEM_ISO1,
   CONFITEM_ISO2,
   CONFITEM_ISO3,
   CONFITEM_ISO4,
   CONFITEM_ISO5,
   CONFITEM_ISO6,
   CONFITEM_ISO7,
   CONFITEM_ISO8,
   CONFITEM_ISO9,
   CONFITEM_ISO10,
   CONFITEM_ISO11,
   CONFITEM_ISO12,
   CONFITEM_ISO13,
   CONFITEM_ISO14,
   CONFITEM_ISO15,
   CONFITEM_ISO16,
   CONFITEM_ISO17,
   CONFITEM_ISO18,
   CONFITEM_ISO19,
   CONFITEM_SCSI0,
   CONFITEM_SCSI1,
   CONFITEM_SCSI2,
   CONFITEM_SCSI3,
   CONFITEM_SCSI4,
   CONFITEM_SCSI5,
   CONFITEM_SCSI6,
   CONFITEM_ADF_FILE0,
   CONFITEM_ADF_FILE1,
   CONFITEM_ADF_FILE2,
   CONFITEM_ADF_FILE3,
   CONFITEM_ADF_FILE4,
   CONFITEM_ADF_FILE5,
   CONFITEM_ADF_FILE6,
   CONFITEM_ADF_FILE7,
   CONFITEM_ADF_FILE8,
   CONFITEM_ADF_FILE9,
   CONFITEM_ADF_FILE10,
   CONFITEM_ADF_FILE11,
   CONFITEM_ADF_FILE12,
   CONFITEM_ADF_FILE13,
   CONFITEM_ADF_FILE14,
   CONFITEM_ADF_FILE15,
   CONFITEM_ADF_FILE16,
   CONFITEM_ADF_FILE17,
   CONFITEM_ADF_FILE18,
   CONFITEM_ADF_FILE19,
   CONFITEM_ADF0,
   CONFITEM_ADF1,
   CONFITEM_ADF2,
   CONFITEM_ADF3,
   CONFITEM_ADF4,
   CONFITEM_ADF5,
   CONFITEM_ADF6,
   CONFITEM_ADF7,
   CONFITEM_AUTOCONFIG_RAM_ENABLE,
   CONFITEM_AUTOCONFIG_RTG_ENABLE,
   CONFITEM_CPU_RAM_ENABLE,
   CONFITEM_MOUNT_SD_0x76,
   CONFITEM_MOUNT_SD_ROOT,
   CONFITEM_RESISTOR,
   CONFITEM_TEMPERATURE,
   CONFITEM_CPUFREQ,
   CONFITEM_KICKSTART0,
   CONFITEM_KICKSTART1,
   CONFITEM_KICKSTART2,
   CONFITEM_KICKSTART3,
   CONFITEM_KICKSTART4,
   CONFITEM_KICKSTART5,
   CONFITEM_KICKSTART6,
   CONFITEM_KICKSTART7,
   CONFITEM_KICKSTART8,
   CONFITEM_KICKSTART9,
   CONFITEM_KICKSTART10,
   CONFITEM_KICKSTART11,
   CONFITEM_KICKSTART12,
   CONFITEM_KICKSTART13,
   CONFITEM_KICKSTART14,
   CONFITEM_KICKSTART15,
   CONFITEM_KICKSTART16,
   CONFITEM_KICKSTART17,
   CONFITEM_KICKSTART18,
   CONFITEM_KICKSTART19,
   CONFITEM_KICKSTART20,
   CONFITEM_KICKSTART21,
   CONFITEM_KICKSTART22,
   CONFITEM_KICKSTART23,
   CONFITEM_KICKSTART24,
   CONFITEM_KICKSTART25,
   CONFITEM_KICKSTART26,
   CONFITEM_KICKSTART27,
   CONFITEM_KICKSTART28,
   CONFITEM_KICKSTART29,
   CONFITEM_KICKSTART30,
   CONFITEM_KICKSTART31,
   CONFITEM_EXT_KICKSTART0,
   CONFITEM_EXT_KICKSTART1,
   CONFITEM_EXT_KICKSTART2,
   CONFITEM_EXT_KICKSTART3,
   CONFITEM_EXT_KICKSTART4,
   CONFITEM_EXT_KICKSTART5,
   CONFITEM_EXT_KICKSTART6,
   CONFITEM_EXT_KICKSTART7,
   CONFITEM_EXT_KICKSTART8,
   CONFITEM_EXT_KICKSTART9,
   CONFITEM_EXT_KICKSTART10,
   CONFITEM_EXT_KICKSTART11,
   CONFITEM_EXT_KICKSTART12,
   CONFITEM_EXT_KICKSTART13,
   CONFITEM_EXT_KICKSTART14,
   CONFITEM_EXT_KICKSTART15,
   CONFITEM_EXT_KICKSTART16,
   CONFITEM_EXT_KICKSTART17,
   CONFITEM_EXT_KICKSTART18,
   CONFITEM_EXT_KICKSTART19,
   CONFITEM_EXT_KICKSTART20,
   CONFITEM_EXT_KICKSTART21,
   CONFITEM_EXT_KICKSTART22,
   CONFITEM_EXT_KICKSTART23,
   CONFITEM_EXT_KICKSTART24,
   CONFITEM_EXT_KICKSTART25,
   CONFITEM_EXT_KICKSTART26,
   CONFITEM_EXT_KICKSTART27,
   CONFITEM_EXT_KICKSTART28,
   CONFITEM_EXT_KICKSTART29,
   CONFITEM_EXT_KICKSTART30,
   CONFITEM_EXT_KICKSTART31,
   CONFITEM_SOUND_LANGUAGE,
   CONFITEM_ENABLE_TEST,
   CONFITEM_BOOTSCREEN_RESOLUTION,
   CONFITEM_DOUBLED_CURSOR,
   CONFITEM_MAC_ADDRESS,
   CONFITEM_BP_TON,
   CONFITEM_BP_TOFF,
   CONFITEM_BOOT_DELAY,
   CONFITEM_SD_CLOCK,
   CONFITEM_MONITOR_SWITCH,
   CONFITEM_ADF_MENU_KEY,
   CONFITEM_TEST_RANGE0,
   CONFITEM_TEST_RANGE1,
   CONFITEM_TEST_RANGE2,
   CONFITEM_TEST_RANGE3,
   CONFITEM_TEST_RANGE4,
   CONFITEM_TEST_RANGE5,
   CONFITEM_TEST_RANGE6,
   CONFITEM_TEST_RANGE7,
   CONFITEM_ARM_FREQUENCY,
   CONFITEM_ADF_FILE_DIR,  /* "adf_file <spec>": wildcard; expands to the whole list */
   CONFITEM_HDF_FILE_DIR,  /* "hdf_file <spec>": wildcard; same, into the HDD/CD pool */
   CONFITEM_ISO_FILE_DIR,  /* "iso_file <spec>": wildcard for *.iso into that same pool */
   CONFITEM_KICKSTART_FILE_DIR,      /* "kickstart_file <spec>": wildcard into kickstart1..31 */
   CONFITEM_EXT_KICKSTART_FILE_DIR,  /* "ext_kickstart_file <spec>": same, for ext_kickstart1..31 */
   CONFITEM_CPU_RAM2,
   CONFITEM_AMIX_RELOCATE,
   CONFITEM_NUM
};
#define CPUFREQ_MIN 50
#define CPUFREQ_MAX 120

void read_config_file(int verbose);
void read_env_files(int verbose);
extern const char *bootmode_names[];
int img_cd_target_from_ext(const char *path);   /* 1 if the path ends in .iso */
int write_env_files(ENV_FILE_VARS *env_file);
int write_env_files_boot(ENV_FILE_VARS *env_file);
int write_env_files_scsi(ENV_FILE_VARS *env_file);
int write_env_files_adf(ENV_FILE_VARS *env_file);
int write_env_files_misc(ENV_FILE_VARS *env_file);
int write_env_files_bootscres(ENV_FILE_VARS *env_file);
int write_env_files_preset(ENV_FILE_VARS *env_file);
int delete_env_files(void);
int remove_preset_file(void);
extern CONFIG config,default_config,temp_config;
extern ENV_FILE_VARS env_file_vars_temp[9]; // really size 8
extern int preset_selected;
#endif /* SRC_CONFIG_FILE_H_ */
