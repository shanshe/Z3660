#include "seed_regs.h"

#include <stdint.h>
#include <stdio.h>

#include "config_file.h"                  /* config, CONFIG */                  /* config, CONFIG */
#include "z3660_rtg_lib/zzregs.h"         /* REG_ZZ_* */
#include "z3660_rtg_lib/rtg_hal.h"        /* rtg_hal_write_value_to_reg/read */

/* FatFs (f_open/f_printf/FIL/FATFS...): provided by config_file.h on all three
 * platforms (the firmware includes <ff.h>; fs-uae and the host their shim). */
#include <ff.h>
#include "defines.h"                    /* DEFAULT_ROOT */
#include <string.h>                     /* memset, sprintf */

/* f_clk_mount is declared by the firmware in main.h (which is not portable).
 * Declared here to avoid pulling in main.h; fs-uae/host already define it. */
FRESULT f_clk_mount(FATFS *fs, const TCHAR *path, BYTE opt);

/* trim_equal: trims '=', tabs and trailing newlines (pure). Moved here from
 * config_clk.c because write_timings_ext is its only user, so fs-uae/host have
 * it without compiling the PLL file. */
void trim_equal(char *str)
{
   /* trailing white spaces */
   while (strlen(str) != 0 && (str[strlen(str) - 1] == '=' || str[strlen(str) - 1] == '\t' || str[strlen(str) - 1] == 0x0A || str[strlen(str) - 1] == 0x0D)) {
      str[strlen(str) - 1] = '\0';
   }
}

#include <stdio.h>

void write_rtg_register(uint32_t zaddr, uint32_t zdata);

/* ---------------------------------------------------------------------------
 * Timing table. It was in config_clk.c; moved here (pure data) so the
 * emulator/host also have it and can seed the registers.
 * ------------------------------------------------------------------------- */
clock_data cd[]={
      {// 50 MHz
            .clk            = 50, .M            =     24, .D                =  3,
            .axi.divider    = 16, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 32, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 64, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 32, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 55 MHz
            .clk            = 55, .M            =     22, .D                =  5,
            .axi.divider    =  8, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 16, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 32, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 60 MHz
            .clk            = 60, .M            =     24, .D                =  5,
            .axi.divider    =  8, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 16, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 32, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 65 MHz
            .clk            = 65, .M            =     26, .D                =  5,
            .axi.divider    =  8, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 16, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 32, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 70 MHz
            .clk            = 70, .M            =     28, .D                =  5,
            .axi.divider    =  8, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 16, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 32, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 75 MHz
            .clk            = 75, .M            =     30, .D                =  5,
            .axi.divider    =  8, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 16, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 32, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 64, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 64, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 80 MHz
            .clk            = 80, .M            =     24, .D                =  5,
            .axi.divider    =  6, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 12, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 24, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 12, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 48, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 48, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 85 MHz
            .clk            = 85, .M            =     25, .D                =  5,
            .axi.divider    =  6, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 12, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 24, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 12, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 48, .cpuclk.phase = 180+60, .cpuclk.dutycycle = 50,
            .clk90.divider  = 48, .clk90.phase  = 270+60, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 90 MHz
            .clk            = 90, .M            =     27, .D                =  5,
            .axi.divider    =  6, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 12, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 24, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 12, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 48, .cpuclk.phase = 180+40, .cpuclk.dutycycle = 50,
            .clk90.divider  = 48, .clk90.phase  = 270+40, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {// 95 MHz
            .clk            = 95, .M            =     28, .D                =  5,
            .axi.divider    =  6, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 12, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 24, .clken.phase  =     40, .clken.dutycycle  = 50,
            .bclk.divider   = 12, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 48, .cpuclk.phase = 180+40, .cpuclk.dutycycle = 50,
            .clk90.divider  = 48, .clk90.phase  = 270+40, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {//100 MHz
            .clk            =100, .M            =     30, .D                =  5,
            .axi.divider    =  6, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   = 12, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 24, .clken.phase  =     40, .clken.dutycycle  = 50,
            .bclk.divider   = 12, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 48, .cpuclk.phase = 180+40, .cpuclk.dutycycle = 50,
            .clk90.divider  = 48, .clk90.phase  = 270+40, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {//105 MHz
            .clk            =105, .M            =     21, .D                =  5,
            .axi.divider    =  4, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   =  8, .pclk.phase   =    -20, .pclk.dutycycle   = 50,
            .clken.divider  = 16, .clken.phase  =     60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -20, .bclk.dutycycle   = 50,
            .cpuclk.divider = 32, .cpuclk.phase = 180+40, .cpuclk.dutycycle = 50,
            .clk90.divider  = 32, .clk90.phase  = 270+40, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {//110 MHz
            .clk            =110, .M            =     22, .D                =  5,
            .axi.divider    =  4, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   =  8, .pclk.phase   =    -25, .pclk.dutycycle   = 50,
            .clken.divider  = 16, .clken.phase  =    -60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -25, .bclk.dutycycle   = 50,
            .cpuclk.divider = 32, .cpuclk.phase =    240, .cpuclk.dutycycle = 50,
            .clk90.divider  = 32, .clk90.phase  =    330, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {//115 MHz
            .clk            =115, .M            =     23, .D                =  5,
            .axi.divider    =  4, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   =  8, .pclk.phase   =    -25, .pclk.dutycycle   = 50,
            .clken.divider  = 16, .clken.phase  =    -60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -25, .bclk.dutycycle   = 50,
            .cpuclk.divider = 32, .cpuclk.phase =    240, .cpuclk.dutycycle = 50,
            .clk90.divider  = 32, .clk90.phase  =    330, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
      {//120 MHz
            .clk            =120, .M            =     24, .D                =  5,
            .axi.divider    =  4, .axi.phase    =      0, .axi.dutycycle    = 50,
            .pclk.divider   =  8, .pclk.phase   =    -25, .pclk.dutycycle   = 50,
            .clken.divider  = 16, .clken.phase  =    -60, .clken.dutycycle  = 50,
            .bclk.divider   = 16, .bclk.phase   =    -25, .bclk.dutycycle   = 50,
            .cpuclk.divider = 32, .cpuclk.phase =    240, .cpuclk.dutycycle = 50,
            .clk90.divider  = 32, .clk90.phase  =    330, .clk90.dutycycle  = 50,
            .emu_extra_phase=  0},
};

/* ---------------------------------------------------------------------------
 * Register seeds (previously in config_clk.c). They only write registers from
 * config/cd[]: they do not program any PLL.
 * ------------------------------------------------------------------------- */
void seed_timing_registers(int index)
{
   if (index < 0 || index >= TIMING_CD_NUM)
      index = 0;
   rtg_hal_write_value_to_reg(REG_ZZ_TIMING_INDEX, (uint32_t)index);
   write_rtg_register(REG_ZZ_TIMING_M,     (uint32_t)cd[index].M);
   write_rtg_register(REG_ZZ_TIMING_D,     (uint32_t)cd[index].D);
   write_rtg_register(REG_ZZ_TIMING_PHASE_0, (uint32_t)cd[index].pclk.phase);
   write_rtg_register(REG_ZZ_TIMING_PHASE_1, (uint32_t)cd[index].clken.phase);
   write_rtg_register(REG_ZZ_TIMING_PHASE_2, (uint32_t)cd[index].bclk.phase);
   write_rtg_register(REG_ZZ_TIMING_PHASE_3, (uint32_t)cd[index].cpuclk.phase);
   write_rtg_register(REG_ZZ_TIMING_PHASE_4, (uint32_t)cd[index].clk90.phase);
   write_rtg_register(REG_ZZ_TIMING_PHASE_5, (uint32_t)cd[index].emu_extra_phase);
   write_rtg_register(REG_ZZ_TIMING_DIV_0, (uint32_t)cd[index].pclk.divider);
   write_rtg_register(REG_ZZ_TIMING_DIV_1, (uint32_t)cd[index].clken.divider);
   write_rtg_register(REG_ZZ_TIMING_DIV_2, (uint32_t)cd[index].bclk.divider);
   write_rtg_register(REG_ZZ_TIMING_DIV_3, (uint32_t)cd[index].cpuclk.divider);
   write_rtg_register(REG_ZZ_TIMING_DIV_4, (uint32_t)cd[index].clk90.divider);
}

/* Seed the SCSI/ADF selection registers with the values from the active config
 * so the Amiga ZTop SCSI/ADF tabs (which read the card's registers) show the
 * configured mapping instead of "Disabled". The register holds the DISPLAY
 * index (0="Disabled", 1=hdf0, ...) = config index + 1, exactly what the ARM
 * app writes. */
void seed_sel_registers(void)
{
   int i;
   for (i = 0; i < 7; i++)
      rtg_hal_write_value_to_reg(REG_ZZ_SCSI_SEL_0 + 4 * i,
                                 (uint32_t)(config.scsi_num[i] + 1));
   for (i = 0; i < 8; i++)
      rtg_hal_write_value_to_reg(REG_ZZ_ADF_SEL_0 + 4 * i,
                                 (uint32_t)(config.adf_num[i] + 1));
}

/* Seed the Info-tab registers (ARM frequency, boot screen res, doubled cursor)
 * from the active config so the Amiga ZTop Info tab shows the values in use
 * instead of defaulting to item 0 (667 / 800x600 / off). Same class of fix as
 * seed_timing_registers/seed_sel_registers: the ARM app writes these registers,
 * the firmware owns the config, and the Amiga only reads them back. */
void seed_info_registers(void)
{
   rtg_hal_write_value_to_reg(REG_ZZ_ARM_FREQ,
                              (uint32_t)config.arm_frequency);
   rtg_hal_write_value_to_reg(REG_ZZ_BOOTSCREEN_RES,
                              (uint32_t)config.bootscreen_resolution);
   rtg_hal_write_value_to_reg(REG_ZZ_DOUBLED_CURSOR,
                              (uint32_t)config.doubled_cursor);
}

/* ---------------------------------------------------------------------------
 * Index in cd[] of the requested frequency (MHz). PURE (no hardware): moved
 * here so the emulator/host can also seed the timings.
 * ------------------------------------------------------------------------- */
unsigned int get_clock_index(int clk)
{
   unsigned int ind;

   if(clk>115)      ind=14;
   else if(clk>110) ind=13;
   else if(clk>105) ind=12;
   else if(clk>100) ind=11;
   else if(clk>95)  ind=10;
   else if(clk>90)  ind=9;
   else if(clk>85)  ind=8;
   else if(clk>80)  ind=7;
   else if(clk>75)  ind=6;
   else if(clk>70)  ind=5;
   else if(clk>65)  ind=4;
   else if(clk>60)  ind=3;
   else if(clk>55)  ind=2;
   else if(clk>50)  ind=1;
   else             ind=0;
   return ind;
}


/* Parser helpers, defined in config_file.c (present on all 3 platforms).
 * Declared here to avoid pulling in config_file.h in full. */
void trim_whitespace(char *str);
void get_next_string(char *str, char *str_out, int *strpos, char separator);
int get_int_type(char *cmd);

enum TIMING_ITEMS{
   NONE,
   INDEX,
   GLOBAL_MULTIPLIER,
   GLOBAL_DIVIDER,
   PCLK_PHASE,
   CLKEN_PHASE,
   BCLK_PHASE,
   CPUCLK_PHASE,
   CLK90_PHASE,
   PCLK_DIVIDER,
   CLKEN_DIVIDER,
   BCLK_DIVIDER,
   CPUCLK_DIVIDER,
   CLK90_DIVIDER,
   EMU_EXTRA_PHASE,
   TIMING_ITEMS_NUM
};
const char *timing_item_names[TIMING_ITEMS_NUM] = {
      "NONE",
      "index",
      "global.multiplier",
      "global.divider",
      "pclk.phase",
      "clken.phase",
      "bclk.phase",
      "cpuclk.phase",
      "clk90.phase",
      "pclk.divider",
      "clken.divider",
      "bclk.divider",
      "cpuclk.divider",
      "clk90.divider",
      "emu_extra_phase",
};
int get_timing_item_type(char *cmd) {
   for (int i = 0; i < TIMING_ITEMS_NUM; i++) {
      if (strcmp(cmd, timing_item_names[i]) == 0) {
         return i;
      }
   }
   return NONE;
}

int read_timings(void)
{
   char Filename[]=DEFAULT_ROOT "timings/timings.txt";
   char timings_filename[100];
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   int ret;
   ret=f_open(&fil,Filename, FA_OPEN_EXISTING | FA_READ);
   if(ret==FR_OK)
   {
      printf("Reading %s file \n",Filename);
      char temp[40];
      memset(timings_filename, 0x00, sizeof(timings_filename));
      memset(temp, 0x00, sizeof(temp));
      f_gets(temp, (s32)sizeof(temp), &fil);
      f_close(&fil);
      sprintf(timings_filename,"%stimings/%s",DEFAULT_ROOT,temp);
      trim_equal(timings_filename);
      ret=f_open(&fil,timings_filename, FA_OPEN_EXISTING | FA_READ);
      if(ret==FR_OK)
      {
//#define debug_printf printf
#define debug_printf(...)
         int cur_line = 1;
         char line[512];
         char cur_cmd[128];
         int index=0;
         printf("Reading %s file \n",timings_filename);
         while(!f_eof(&fil))
         {
            int str_pos = 0;
            memset(line, 0x00, sizeof(line));
            f_gets(line, (s32)sizeof(line), &fil);

            if (strlen(line) <= 2 || line[0] == '#')
               goto skip_line;

            trim_whitespace(line);

            get_next_string(line, cur_cmd, &str_pos, ' ');
            int item=get_timing_item_type(cur_cmd);
            switch(item){
            case INDEX:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               index=get_int_type(cur_cmd);
               debug_printf("index %d\n",index);
               break;
            case GLOBAL_MULTIPLIER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].M=get_int_type(cur_cmd);
               debug_printf("    global.multiplier   = %d\n",cd[index].M);
               break;
            case GLOBAL_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].D=get_int_type(cur_cmd);
               debug_printf("    global.divider   = %d\n",cd[index].D);
               break;
            case PCLK_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].pclk.phase=get_int_type(cur_cmd);
               debug_printf("    pclk.phase   = %d\n",cd[index].pclk.phase);
               break;
            case CLKEN_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].clken.phase=get_int_type(cur_cmd);
               debug_printf("    clken.phase  = %d\n",cd[index].clken.phase);
               break;
            case BCLK_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].bclk.phase=get_int_type(cur_cmd);
               debug_printf("    bclk.phase   = %d\n",cd[index].bclk.phase);
               break;
            case CPUCLK_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].cpuclk.phase=get_int_type(cur_cmd);
               debug_printf("    cpuclk.phase = %d\n",cd[index].cpuclk.phase);
               break;
            case CLK90_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].clk90.phase=get_int_type(cur_cmd);
               debug_printf("    clk90.phase  = %d\n",cd[index].clk90.phase);
               break;
            case PCLK_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].pclk.divider=get_int_type(cur_cmd);
               cd[index].axi.divider=cd[index].pclk.divider/2;
               debug_printf("    pclk.divider   = %d\n",cd[index].pclk.divider);
               break;
            case CLKEN_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].clken.divider=get_int_type(cur_cmd);
               debug_printf("    clken.divider  = %d\n",cd[index].clken.divider);
               break;
            case BCLK_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].bclk.divider=get_int_type(cur_cmd);
               debug_printf("    bclk.divider   = %d\n",cd[index].bclk.divider);
               break;
            case CPUCLK_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].cpuclk.divider=get_int_type(cur_cmd);
               debug_printf("    cpuclk.divider = %d\n",cd[index].cpuclk.divider);
               break;
            case CLK90_DIVIDER:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].clk90.divider=get_int_type(cur_cmd);
               debug_printf("    clk90.divider  = %d\n",cd[index].clk90.divider);
               break;
            case EMU_EXTRA_PHASE:
               get_next_string(line, cur_cmd, &str_pos, ' ');
               get_next_string(line, cur_cmd, &str_pos, ' ');
               cd[index].emu_extra_phase=get_int_type(cur_cmd);
               debug_printf("    emu_extra_phase = %d\n",cd[index].emu_extra_phase);
               break;
            case NONE:
            default:
               (void)cur_line;
               debug_printf("[TIM] Unknown timing setting %s on line %d.\n", cur_cmd, cur_line);
               break;
            }
            skip_line:
            cur_line++;
         }
         f_close(&fil);
         return(1);
      }
   }
   return(0);
}

/* ---------------------------------------------------------------------------
 * Persisting the timings to the SD. It used to live in config_clk.c (next to
 * the PLL), which is why fs-uae did not have it and the timings were not saved
 * in the emulator. It is pure file + cd[]: moved here to share it.
 *
 * The version (REVISION_*) and the on-screen message (print_hdmi_ln) are from
 * the firmware: they come in as parameters to avoid depending on
 * version.h/alfa.txt.
 * ------------------------------------------------------------------------- */
int write_timings_ext(int revision_major, int revision_minor,
                      int revision_beta, int revision_alfa,
                      void (*print_cb)(const char *msg))
{
   /* DBG: trace of who calls it and with which cd[] it enters
   {
      static int n=0;
      printf("[DBG wte #%d] cd[6].M=%d D=%d | cd[0].M=%d\n",
             ++n, cd[6].M, cd[6].D, cd[0].M);
   } */
   char Filename[]=DEFAULT_ROOT "timings/timings.txt";
   char timings_filename[100];
   static FIL fil;      /* File object */
   static FATFS fatfs;

   TCHAR *Path = DEFAULT_ROOT;

   f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   int ret;
   ret=f_open(&fil,Filename, FA_OPEN_EXISTING | FA_READ);
   if(ret!=FR_OK)
   {
      /* the timings index has to be recreated from scratch */
      f_mkdir(DEFAULT_ROOT "timings");
      ret=f_open(&fil,Filename, FA_CREATE_ALWAYS | FA_WRITE);
      f_printf(&fil,"default_timings.txt\n");
      f_close(&fil);
      ret=f_open(&fil,Filename, FA_OPEN_EXISTING | FA_READ);
   }
   {
      char temp[40];
      memset(timings_filename, 0x00, sizeof(timings_filename));
      memset(temp, 0x00, sizeof(temp));
      f_gets(temp, (s32)sizeof(temp), &fil);
      f_close(&fil);
      sprintf(timings_filename,"%stimings/%s",DEFAULT_ROOT,temp);
      trim_equal(timings_filename);
      ret=f_open(&fil,timings_filename, FA_CREATE_ALWAYS | FA_WRITE);
      if(ret==FR_OK)
      {
         char message[100];
         sprintf(message,"Writing %s file",timings_filename);
         if (print_cb) print_cb(message);
         printf("%s\n",message);
         f_printf(&fil,"# %s\n",timings_filename);
         if(revision_beta > 0)
         {
            if(revision_alfa > 0)
               f_printf(&fil,"# Generated by version %d.%02d BETA %d ALFA %d\n",revision_major,revision_minor,revision_beta,revision_alfa);
            else
               f_printf(&fil,"# Generated by version %d.%02d BETA %d\n",revision_major,revision_minor,revision_beta);
         }
         else
            f_printf(&fil,"# Generated by version %d.%02d\n",revision_major,revision_minor);
         for(unsigned int i=0;i<TIMING_CD_NUM;i++)
         {
            f_printf(&fil,"index %d\n",i);
            f_printf(&fil,"# %d MHz\n",cd[i].clk);
            f_printf(&fil,"    global.multiplier = %3d\n", cd[i].M);
            f_printf(&fil,"    global.divider    = %3d\n", cd[i].D);
            f_printf(&fil,"    pclk.phase   = %3d\n", cd[i].pclk.phase);
            f_printf(&fil,"    clken.phase  = %3d\n", cd[i].clken.phase);
            f_printf(&fil,"    bclk.phase   = %3d\n", cd[i].bclk.phase);
            f_printf(&fil,"    cpuclk.phase = %3d\n", cd[i].cpuclk.phase);
            f_printf(&fil,"    clk90.phase  = %3d\n", cd[i].clk90.phase);
            f_printf(&fil,"    pclk.divider   = %3d\n", cd[i].pclk.divider);
            f_printf(&fil,"    clken.divider  = %3d\n", cd[i].clken.divider);
            f_printf(&fil,"    bclk.divider   = %3d\n", cd[i].bclk.divider);
            f_printf(&fil,"    cpuclk.divider = %3d\n", cd[i].cpuclk.divider);
            f_printf(&fil,"    clk90.divider  = %3d\n", cd[i].clk90.divider);
            f_printf(&fil,"    emu_extra_phase = %3d\n", cd[i].emu_extra_phase);
         }
         f_close(&fil);
         return(1);
      }
   }
   return(0);
}
