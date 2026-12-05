#include "config_clk.h"
#include "seed_regs.h"      /* cd[] + seeds (portable, no longer live here) */
#include "config_file.h"
#include "main.h"
#include <stdio.h>
#include "version.h"
#include "alfa.txt"
#include "z3660_rtg_lib/zzregs.h"   /* REG_ZZ_TIMING_* */
#include "z3660_rtg_lib/rtg_hal.h"  /* rtg_hal_write_value_to_reg */
#include "xtime_l.h"                /* XTime / COUNTS_PER_SECOND (PLL lock timeout) */

#define PLL_LOCK_TIMEOUT_MS 1000    /* Abort the lock wait after 1 s */

void write_rtg_register(uint32_t zaddr, uint32_t zdata);

XClk_Wiz clkwiz0;
XClk_Wiz_Config conf0;
int timing_selected=0;
void print_hdmi_ln(int xpos, char *message, int line_inc);

/* The timings parser (enum TIMING_ITEMS, timing_item_names,
 * get_timing_item_type and read_timings) now lives in seed_regs.c: it is PORTABLE
 * (does not touch the PLL) and so fs-uae compiles it too. The firmware needs
 * nothing else: config_clk.h -> seed_regs.h already declares it. */

/* write_timings(): the portable implementation lives in seed_regs.c. Here only
 * the firmware pieces are wired (REVISION_* and print_hdmi_ln), so that
 * fs-uae/host use the SAME write without depending on version.h/alfa.txt. */
static void wt_print_cb(const char *msg) { print_hdmi_ln(0,(char*)msg,1); }
int write_timings(void)
{
   return write_timings_ext(REVISION_MAJOR, REVISION_MINOR,
                            REVISION_BETA, REVISION_ALFA, wt_print_cb);
}

void print_clkinfo(char * str,uint32_t base,uint32_t address)
{
   int32_t temp=XClk_Wiz_ReadReg(base, 0x200);
   float temp2=(float)((temp>>8)&0xff);
   if(((temp>>16)&0xFFFF)>=500)
      temp2+=0.5;
   float divider=temp2*200./(temp&0xff);
   temp=XClk_Wiz_ReadReg(base, address);
   float clk=divider/temp;
   temp=XClk_Wiz_ReadReg(base, address+4);
   float clk_phase=temp/1000.;
   temp=XClk_Wiz_ReadReg(base, address+8);
   float clk_dc=temp/1000.;
   printf("%s %06.2f MHz, PHASE %06.2f degrees, DC %06.2f%c\n",str,clk,clk_phase,clk_dc,'%');

}
uint32_t clken=1;
/* ZTop Timings tabs (Amiga) read their widgets back from the card's registers.
 * The firmware owns cd[]; seed REG_ZZ_TIMING_* with one entry so the Amiga can
 * show the timing currently in use (and re-seed when the user changes the index).
 * The index register is written with rtg_hal_write_value_to_reg (a plain store
 * that bypasses the dispatcher): using write_rtg_register here would re-enter
 * boot_timing_index_write -> seed_timing_registers -> endless recursion. */

void configure_clk(int clk, int verbose, int emu)
{
#ifndef CPU_FIXED_FREQUENCY
   if(clk>CPUFREQ_MAX)
      clk=CPUFREQ_MAX;
   else if(clk<CPUFREQ_MIN)
      clk=CPUFREQ_MIN;

   // unstable frequencies: mapped to stable ones
   unsigned int ind;
   ind=get_clock_index(clk);
   timing_selected=ind;

   clk=cd[ind].clk;

   if(verbose)
      printf("Clock index %d\n",ind);

   XClk_Wiz_CfgInitialize(&clkwiz0, &conf0, XPAR_CLK_WIZ_0_BASEADDR);
   /*
   uint32_t clkbase_remainder=((cd[ind].clkbase&1)*500L)<<16;
   uint32_t clkbase=(cd[ind].clkbase<<7)&0xFF00; // clkbase is divided by 2, because the result must be under 64 !!!!
    */
   uint32_t clkbase_remainder=0;
   uint32_t M=((uint32_t)cd[ind].M)*256;
   uint32_t D=cd[ind].D;

   // force CLKEN to 0
   //   cd[ind].clken.dutycycle=0;
   int emu_div=1, extra_phase=0;

   if(emu)
   {
      emu_div=2;
      extra_phase=cd[ind].emu_extra_phase;
   }

   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x200, (clkbase_remainder)+ M + D); // M=8 D=1 -> 8*200 / 1 -> 1600MHz VCO
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x208,(uint32_t)( cd[ind].axi.divider                   )); //   5h= 5 -> 200 MHz AXI
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x20C,(uint32_t)( cd[ind].axi.phase                *1000)); //                    PHASE 0
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x210,(uint32_t)( cd[ind].axi.dutycycle            *1000)); //                    DC 50%
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x214,(uint32_t)( cd[ind].pclk.divider*emu_div          )); //   Ah=10 -> 100 MHz PCLK
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x218,(uint32_t)( cd[ind].pclk.phase               *1000)); //                    PHASE 30
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x21C,(uint32_t)( cd[ind].pclk.dutycycle           *1000)); //                    DC 50%
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x220,(uint32_t)( cd[ind].clken.divider*emu_div         )); //  14h=20 ->  50 MHz CLKEN
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x224,(uint32_t)( cd[ind].clken.phase              *1000)); //                    PHASE 60
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x228,(uint32_t)( cd[ind].clken.dutycycle*clken    *1000)); //                    DC 50%

   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x22C,(uint32_t)( cd[ind].bclk.divider                  )); //  28h=40 ->  25 MHz BCLK
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x230,(uint32_t)( cd[ind].bclk.phase               *1000)); //                    PHASE 40
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x234,(uint32_t)( cd[ind].bclk.dutycycle           *1000)); //                    DC 50%
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x238,(uint32_t)( cd[ind].clk90.divider                 )); //   Ah=10 -> 100 MHz CLK90
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x23C,(uint32_t)((cd[ind].clk90.phase+extra_phase) *1000)); //                    PHASE 290
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x240,(uint32_t)( cd[ind].clk90.dutycycle          *1000)); //                    DC 50%
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x244,(uint32_t)( cd[ind].cpuclk.divider                )); //  14h=20 ->  50 MHz CPUCLK
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x248,(uint32_t)((cd[ind].cpuclk.phase+extra_phase)*1000)); //                    PHASE 200
   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x24C,(uint32_t)( cd[ind].cpuclk.dutycycle         *1000)); //                    DC 50%

   XClk_Wiz_WriteReg(XPAR_CLK_WIZ_0_BASEADDR, 0x25C, 0x00000003);

   /* Wait for the MMCM/clock-wizard to lock, but NEVER unbounded: a bare
    * `while(read(0x004)==0);` hangs the ARM forever if the PLL does not lock
    * (bad M/D/divider combination, or the register block not responding),
    * with no UART output at all - exactly the "silent stop after the previous
    * debug line" symptom. Time out after PLL_LOCK_TIMEOUT_MS and shout in red. */
   {
      XTime t_start, t_now;
      XTime_GetTime(&t_start);
      while (XClk_Wiz_ReadReg(XPAR_CLK_WIZ_0_BASEADDR, 0x004) == 0)
      {
         XTime_GetTime(&t_now);
         if ((t_now - t_start) >
             ((XTime)COUNTS_PER_SECOND * PLL_LOCK_TIMEOUT_MS / 1000))
         {
            printf("\e[30m\e[101m[CLK] PLL LOCK TIMEOUT after %d ms "
                   "(clk=%d MHz, index=%d, M=%lu D=%lu, STATUS=0x%08lX) "
                   "- continuing anyway\e[0m\n",
                   PLL_LOCK_TIMEOUT_MS, clk, (int)ind,
                   (unsigned long)cd[ind].M, (unsigned long)cd[ind].D,
                   (unsigned long)XClk_Wiz_ReadReg(XPAR_CLK_WIZ_0_BASEADDR, 0x004));
            break;
         }
      }
   }

#else
   printf("Clk config bypassed ...\n");
   verbose=1;
#endif
   if(verbose)
   {
      print_clkinfo("AXICLK",XPAR_CLK_WIZ_0_BASEADDR,0x208);
      print_clkinfo("  PCLK",XPAR_CLK_WIZ_0_BASEADDR,0x214);
      print_clkinfo("_CLKEN",XPAR_CLK_WIZ_0_BASEADDR,0x220);
      print_clkinfo("  BCLK",XPAR_CLK_WIZ_0_BASEADDR,0x22C);
      print_clkinfo("CPUCLK",XPAR_CLK_WIZ_0_BASEADDR,0x244);
      print_clkinfo(" CLK90",XPAR_CLK_WIZ_0_BASEADDR,0x238);
   }
}

void set_default_timings(void)
{
#define SET_DEFAULT_CD(A,_CLK,_M,_D,  \
                           _AD,_AP,   \
                           _PD,_PP,   \
                           _CED,_CEP, \
                           _BD,_BP,   \
                           _CD,_CP,   \
                           _C9D,_C9P, \
                           _EE)       \
   do{                                \
      cd[A].clk              = _CLK;  \
      cd[A].M                =   _M;  \
      cd[A].D                =   _D;  \
      cd[A].axi.divider      =  _AD;  \
      cd[A].axi.phase        =  _AP;  \
      cd[A].axi.dutycycle    =   50;  \
      cd[A].pclk.divider     =  _PD;  \
      cd[A].pclk.phase       =  _PP;  \
      cd[A].pclk.dutycycle   =   50;  \
      cd[A].clken.divider    = _CED;  \
      cd[A].clken.phase      = _CEP;  \
      cd[A].clken.dutycycle  =   50;  \
      cd[A].bclk.divider     =  _BD;  \
      cd[A].bclk.phase       =  _BP;  \
      cd[A].bclk.dutycycle   =   50;  \
      cd[A].cpuclk.divider   =  _CD;  \
      cd[A].cpuclk.phase     =  _CP;  \
      cd[A].cpuclk.dutycycle =  50;   \
      cd[A].clk90.divider    = _C9D;  \
      cd[A].clk90.phase      = _C9P;  \
      cd[A].clk90.dutycycle  =   50;  \
      cd[A].emu_extra_phase  =  _EE;  \
   }while(0)
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   0,   50,  4, 1,
                  // Div  Phase
                      8,     0, // axi
                     16,   -50, // pclk
                     32,    50, // clken
                     64,   -40, // bclk
                     64,   190, // cpuclk
                     64,   280, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   1,   55, 22, 5,
                  // Div  Phase
                      8,     0, // axi
                     16,   -50, // pclk
                     32,    50, // clken
                     64,   -20, // bclk
                     64,   220, // cpuclk
                     64,   310, // clk90
                     20         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   2,   60, 24, 5,
                  // Div  Phase
                      8,     0, // axi
                     16,   -50, // pclk
                     32,    50, // clken
                     64,   -20, // bclk
                     64,   180, // cpuclk
                     64,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   3,  65, 26, 5,
                  // Div  Phase
                      8,     0, // axi
                     16,   -45, // pclk
                     32,    45, // clken
                     64,   -50, // bclk
                     64,   180, // cpuclk
                     64,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   4,   70, 56, 10,
                  // Div  Phase
                      8,     0, // axi
                     16,   -45, // pclk
                     32,    45, // clken
                     64,   -40, // bclk
                     64,   180, // cpuclk
                     64,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   5,   75, 30, 5,
                  // Div  Phase
                      8,     0, // axi
                     16,   -40, // pclk
                     32,    40, // clken
                     64,    50, // bclk
                     64,   180, // cpuclk
                     64,   270, // clk90
                     40         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   6,   80, 28, 5,
                  // Div  Phase
                      7,     0, // axi
                     14,   -40, // pclk
                     28,    40, // clken
                     56,    50, // bclk
                     56,   180, // cpuclk
                     56,   270, // clk90
                     40         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   7,   85, 21, 5,
                  // Div  Phase
                      5,     0, // axi
                     10,   -45, // pclk
                     20,    45, // clken
                     40,    70, // bclk
                     40,   180, // cpuclk
                     40,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   8,   90, 27, 5,
                  // Div  Phase
                      6,     0, // axi
                     12,   -45, // pclk
                     24,    45, // clken
                     48,    80, // bclk
                     48,   180, // cpuclk
                     48,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(   9,   95, 19, 4,
                  // Div  Phase
                      5,     0, // axi
                     10,   -45, // pclk
                     20,    45, // clken
                     40,    90, // bclk
                     40,   180, // cpuclk
                     40,   270, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(  10,  100, 25, 5,
                  // Div  Phase
                      5,     0, // axi
                     10,   -45, // pclk
                     20,    45, // clken
                     40,    60, // bclk
                     40,   190, // cpuclk
                     40,   280, // clk90
                     60         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(  11,  105, 21, 5,
                  // Div  Phase
                      4,     0, // axi
                      8,   -20, // pclk
                     16,    40, // clken
                     32,    60, // bclk
                     32,   200, // cpuclk
                     32,   290, // clk90
                     30         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(  12,  110, 22, 5,
                  // Div  Phase
                      4,     0, // axi
                      8,   -10, // pclk
                     16,    50, // clken
                     32,    60, // bclk
                     32,   240, // cpuclk
                     32,   330, // clk90
                      0         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(  13,  115, 23, 5,
                  // Div  Phase
                      4,     0, // axi
                      8,   -10, // pclk
                     16,    50, // clken
                     32,    60, // bclk
                     32,   250, // cpuclk
                     32,   340, // clk90
                      0         // emu_extra_phase
                  );
//                Index FREQ  M   D 
   SET_DEFAULT_CD(  14,  120, 30, 5,
                  // Div  Phase
                      5,     0, // axi
                     10,   -40, // pclk
                     20,    40, // clken
                     40,    60, // bclk
                     40,   180, // cpuclk
                     40,   270, // clk90
                     40         // emu_extra_phase
                  );
   write_timings();
}