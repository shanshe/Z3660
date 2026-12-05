
#define DEBUG_CONSOLE_ENABLED 1
#ifdef DEBUG_CONSOLE_ENABLED
#include "debug_console.h"
#include "main.h"
#include <xil_printf.h>
#include <xparameters.h>
#include "xuartps_hw.h"
#include "config_clk.h"
#include "config_file.h"
#include <stdlib.h>
#include "z3660_rtg_lib/zzregs.h"
#include "video.h"
#include "xil_cache.h"

/* -------------------------------------------------------------------------------------------
 * The console is SHARED with Core 1: the emulator firmware prints through the same PS UART1,
 * and Core 1 serialises its own messages on shared->uart_semaphore. The BSP's printf does not,
 * so a Core 1 line lands character by character *inside* ours and both logs become unreadable -
 * which is exactly what happened the first time Emu68 (the ARM 68k JIT) came up on Core 1 while
 * core0 was still printing its GIC/EMAC init. Override the BSP's outbyte() so every byte goes
 * out with the lock held: the two logs then interleave at line granularity, never mid-word.
 *
 * The lock lives at 0xFFFF001C (SHARED.uart_semaphore) and is used literally, not through the
 * `shared` pointer, because this runs from the very first printf, before that pointer is set
 * up. The guard keeps a dead Core 1 from hanging the console forever.
 * ------------------------------------------------------------------------------------------- */
#define SHARED_UART_SEMAPHORE (*(volatile uint32_t *)0xFFFF001Cu)

/* Held from the first byte of a line to its newline, so a whole line is atomic against Core 1.
   Taking and releasing it per byte instead (what this used to do) left the lock free between every
   two bytes, so Core 1 grabbed it mid-line and the two logs came out shredded character by
   character - which is what a boot log full of "74FfF05rbgfseep yaedl" is. */
static volatile int uart_line_open;

/* Held from the first byte of a line to its newline, so a whole line is atomic against Core 1.
   Taking and releasing it per byte instead (what this used to do) left the lock free between every
   two bytes, so Core 1 grabbed it mid-line and the two logs came out shredded character by
   character - which is what a boot log full of "74FfF05rbgfseep yaedl" is.

   NOT an atomic exchange. The OCM is mapped NORM_NONCACHE (main.c: SetTlbAttributes(0xFFFF0000)), and
   on ARMv7 exclusive accesses to non-shareable memory are not guaranteed to synchronise between
   cores: STREX can fail for ever, and GCC's __atomic_exchange_n retries its own ldrex/strex pair
   without ever returning, so the guard around it cannot save us. Measured on the board: the console
   stopped dead on the first line after the change and never came back. A two-core protocol built
   from plain loads and stores with dsb() (Dekker) is the way to make this airtight, not exclusives. */
static volatile int uart_line_open;

void outbyte(char c)
{
   if (!uart_line_open) {
      for (uint32_t guard = 2000000u; guard && SHARED_UART_SEMAPHORE != 0u; guard--)
         ;
      SHARED_UART_SEMAPHORE = 1u;
      uart_line_open = 1;
   }
   XUartPs_SendByte(STDOUT_BASEADDRESS, c);
   if (c == '\n') {
      SHARED_UART_SEMAPHORE = 0u;
      uart_line_open = 0;
   }
}

/* Soft3D and RTG debug flags of the RTG library (see rtg_log.h). */
extern int rtg_soft3d_debug;
extern int rtg_debug;

void debug_console_help(void);
void dump_mmu(void);
uint32_t read_rtg_register(uint32_t zaddr);
void write_rtg_register(uint32_t zaddr, uint32_t zdata);
int write_timings(void);
void enable_overlay(void);
void disable_overlay(void);

DEBUG_CONSOLE debug_console;
extern SHARED *shared;
extern int eth_backlog_nag_counter_max;
typedef enum {
   A,

   DRTG,    DEBUG_RTG,
   DUSB,    DEBUG_USB,
   DSCSI,   DEBUG_SCSI,
   DAUDIO,  DEBUG_AUDIO,
   DI2C,    DEBUG_I2C,
   DENET,   DEBUG_ENET,
   DSOFT3D, DEBUG_SOFT3D,
   DKEY,    DEBUG_KEY,
   H,       HELP,
   SD,      STOP_DEBUG,
   DMMU,    DUMP_MMU,
   DM,      DUMP_MEM,
   DMS,     DUMP_MEM_SWAP,
   DT,      DUMP_TASK,
   S,       STEP,
   INW,     INC_NOPS_WRITE,
   DNW,     DEC_NOPS_WRITE,
   INR,     INC_NOPS_READ,
   DNR,     DEC_NOPS_READ,
   INE,     INC_NAG_ETH,
   DNE,     DEC_NAG_ETH,
   DIS,     DISASSEMBLE,
   DISS,    DISASSEMBLE_STEP,
   DISR,    DISASSEMBLE_RUN,
   RSTE,    RESET_EMULATOR,
   SI2C,    STOP_I2C,
   TRB,     TOGGLE_READ_BURST,
   TWB,     TOGGLE_WRITE_BURST,
   CCP,     CHANGE_CLOCK_PHASE,
   DCP,     CHANGE_DUTY_CYCLE,
   CCF,     CHANGE_CLOCK_FREQ,
   RCPLD,   RESET_CPLD,
   RFPGA,   RESET_FPGA,
   RAMIGA,  RESET_AMIGA,
   RARM,    RESET_ARM,
   JIT,     TOGGLE_JIT,
   SCT,     SAVE_CURRENT_TIMINGS,
   PHD,     PRINT_HIST_DATAABORT,
   PHE,     PRINT_HIST_EXCEPTION,
   PHS,     SAMPLE_PC,
   VMR,     VIDEO_MODE_RESET,
   OVL,     TOGGLE_OVERLAY,

   NUM_COMMANDS
} COMMANDS;
const char *command_names[NUM_COMMANDS] = {
      "A",

      "DRTG",    "DEBUG RTG",
      "DUSB",    "DEBUG USB",
      "DSCSI",   "DEBUG SCSI",
      "DAUDIO",  "DEBUG AUDIO",
      "DI2C",    "DEBUG I2C",
      "DENET",   "DEBUG ENET",
      "DSOFT3D", "DEBUG SOFT3D",
      "DKEY",    "DEBUG KEY",
      "H",       "HELP",
      "SD",      "STOP DEBUG",
      "DMMU",    "DUMP MMU",
      "DM",      "DUMP MEM",
      "DMS",     "DUMP MEM SWAP",
      "DT",      "DUMP TASK",
      "S",       "STEP",
      "INW",     "INC NOPS WRITE",
      "DNW",     "DEC NOPS WRITE",
      "INR",     "INC NOPS READ",
      "DNR",     "DEC NOPS READ",
      "INE",     "INC NAG ETH",
      "DNE",     "DEC NAG ETH",
      "DIS",     "DISASEMBLE",
      "DISS",    "DISASEMBLE STEP",
      "DISR",    "DISASEMBLE RUN",
      "RSTE",    "RESET EMULATOR",
      "SI2C",    "STOP I2C",
      "TRB",     "TOGGLE READ BURST",
      "TWB",     "TOGGLE WRITE BURST",
      "CCP",     "CHANGE CLOCK PHASE",
      "DCP",     "CHANGE DUTY CYCLE",
      "CCF",     "CHANGE CLOCK FREQ",
      "RCPLD",   "RESET CPLD",
      "RFPGA",   "RESET FPGA",
      "RAMIGA",  "RESET AMIGA",
      "RARM",    "RESET ARM",
      "JIT",     "TOOGGLE_JIT",
      "SCT",     "SAVE_CURRENT_TIMINGS",
      "PHD",     "PRINT_HIST_DATAABORT",
      "PHE",     "PRINT_HIST_EXCEPTION",
      "PHS",     "SAMPLE_PC",
      "VMR",     "VIDEO_MODE_RESET",
      "OVL",     "TOGGLE_OVERLAY",
};
extern clock_data cd[];
extern CONFIG config;

void debug_console_init(void)
{
   debug_console.cmd_pointer=0;
   debug_console.debug_rtg=0;
   rtg_debug=0;
   debug_console.debug_usb=0;
   debug_console.subcmd=0;
   debug_console.debug_scsi=0;
   shared->debug_scsi=0;
   debug_console.debug_audio=0;
   debug_console.debug_ethernet=0;
   debug_console.debug_soft3d=0;
   rtg_soft3d_debug=0;
   debug_console.debug_key=0;
   debug_console.debug_i2c=0;
   debug_console.stop_i2c=0;
   debug_console.step=0;
   debug_console.hist_pointer=0;
   debug_console.hist_pointer_top=0;
   for(int i=0;i<MAX_HIST;i++)
      debug_console.cmd_hist[i][0]=0;
   debug_console.toggle_read_burst=1;
   debug_console.toggle_write_burst=1;
   int ind=get_clock_index(config.cpufreq);
   debug_console.clocks.clk_index=ind;
   int clkbase=200*cd[ind].M/cd[ind].D;
#define CLKCONFIG(A,a)                                \
      debug_console.clocks.A.clk      =clkbase/cd[ind].a.divider; \
      debug_console.clocks.A.phase    =        cd[ind].a.phase;   \
      debug_console.clocks.A.dutycycle=        cd[ind].a.dutycycle

   CLKCONFIG(AXICLK,axi);
   CLKCONFIG(  PCLK,pclk);
   CLKCONFIG( CLKEN,clken);
   CLKCONFIG(  BCLK,bclk);
   CLKCONFIG(CPUCLK,cpuclk);
   CLKCONFIG( CLK90,clk90);
   debug_console.clocks.emu_etra_phase=cd[ind].emu_extra_phase;

   debug_console.reset_cpld=0;
   debug_console.reset_fpga=0;
   debug_console.overlay_enabled=0;
}
uint32_t hextoi(char *str)
{
   int index=0;
   uint32_t data=0;
   if(str[0]=='0' && (str[1]=='x' || str[1]=='X'))
      index=2;
   if(str[0]=='h')
      index=1;
   while(str[index]!=0)
   {
      char c=str[index++];
      if(c>='A' && c<='F') c=c-'A'+10;
      else if(c>='a' && c<='f') c=c-'a'+10;
      else if(c>='0' && c<='9') c=c-'0';
      else break; // not a hex digit (\r, \n, space, ...): the field ends here
      data=(data<<4)+c;
   }
   return(data);
}
void dump_mem(uint32_t address, uint32_t length, int swap)
{
   /* Guest RAM is mapped write-back on Core 0: without this we would print what Core 0
    * happens to have cached, not what the 68k / Core 1 wrote. Invalidate the range first,
    * so DM/DMS can be trusted for anything inside the guest's Fast RAM. */
   if(address >= 0x08000000 && address < 0x20000000)
      Xil_DCacheInvalidateRange((INTPTR)address, length);

   if(swap==0)
   {
      for(uint32_t i=0;i<length;i+=4*8)
      {
         printf("0x%08lX ",address+i);
         for(uint32_t j=0;j<4*8;j+=4)
         {
            printf("%08lX ",*((uint32_t *)(address+i+j)));
         }
         printf("\n");
      }
   }
   else
   {
      for(uint32_t i=0;i<length;i+=4*8)
      {
         printf("0x%08lX ",address+i);
         for(uint32_t j=0;j<4*8;j+=4)
         {
            printf("%08lX ",__builtin_bswap32(*((uint32_t *)(address+i+j))));
         }
         printf("\n");
      }
   }
}
#define ESC 27
#include "pt/pt.h"
/* --- DUMP TASK: turn the pointer a recoverable alert prints ("Task: 081C3AA8") into
 * something readable. The 68k keeps its longwords big-endian, so each field is read
 * through bswap32/bswap16 and the bytes are used as they are. Guest RAM is mapped
 * write-back on Core 0, so invalidate before reading or the dump can show stale DDR.
 * The struct is also validated (ln_Type must be NT_TASK/NT_PROCESS): a pointer whose
 * block was freed and reused prints as "not a Task" instead of misleading fields. */
static uint32_t rd32s(uint32_t address)
{
   return __builtin_bswap32(*(volatile uint32_t *)(uintptr_t)address);
}
static uint16_t rd16s(uint32_t address)
{
   return __builtin_bswap16(*(volatile uint16_t *)(uintptr_t)address);
}
/* Task states, exec/tasks.h */
static const char *task_state_name(uint8_t state)
{
   switch(state)
   {
   case 0:  return "TS_INVALID";
   case 1:  return "TS_ADDED";
   case 2:  return "TS_RUN";
   case 3:  return "TS_READY";
   case 4:  return "TS_WAIT";
   case 5:  return "TS_EXCEPT";
   case 6:  return "TS_REMOVED";
   default: return "?";
   }
}
/* Signal bits, exec/execbase.h: the first ones have names, the rest are printed as bitN. */
static void print_signals(const char *which, uint32_t sig)
{
   static const char *const names[10] = {
      "ABORT", "CHILD", "BLIT", "SINGLE", "INTUITION", "NET", "DOS", "AUDIO", "STRINGS", "NEWFILE" };
   printf("  %s 0x%08lX", which, (unsigned long)sig);
   if(sig)
   {
      printf("  [");
      for(int i = 0; i < 32; i++)
         if(sig & (1u << i))
            (i < 10) ? printf("%s ", names[i]) : printf("bit%d ", i);
      printf("]");
   }
   printf("\n");
}
/* BSTR: BPTR (dirección >> 2) a un byte de longitud seguido del texto. */
static void print_bstr(uint32_t bptr)
{
   if(bptr == 0)
   {
      printf("(none)");
      return;
   }
   uint32_t addr = bptr << 2;
   if(addr < 0x08000000 || addr >= 0x20000000 - 0x40)
   {
      printf("(bad BPTR 0x%08lX)", (unsigned long)bptr);
      return;
   }
   Xil_DCacheInvalidateRange((INTPTR)addr, 64);
   int len = *(volatile uint8_t *)(uintptr_t)addr;
   if(len > 60) len = 60;
   printf("\"");
   for(int i = 0; i < len; i++)
   {
      char c = *(volatile char *)(uintptr_t)(addr + 1 + i);
      printf("%c", (c >= 0x20 && c < 0x7F) ? c : '.');
   }
   printf("\"");
}
void dump_task(uint32_t address)
{
   if(address < 0x08000000 || address > 0x20000000 - 0xD0)
   {
      printf("0x%08lX is not a guest RAM address\n", (unsigned long)address);
      return;
   }
   Xil_DCacheInvalidateRange((INTPTR)address, 0x100);

   uint32_t succ = rd32s(address + 0x00);
   uint32_t pred = rd32s(address + 0x04);
   /* exec Node: ln_Type is a BYTE at +0x08, ln_Pri at +0x09 and ln_Name a pointer at
    * +0x0A (it is NOT at +0x08: the two bytes in between are the type and the
    * priority, so reading the name from +0x08 gives a plausible-looking pointer made
    * of the type/pri bytes and the top of the real one). */
   uint8_t  lntype = *(volatile uint8_t *)(uintptr_t)(address + 0x08);
   int8_t   lnpri  = *(volatile int8_t *)(uintptr_t)(address + 0x09);
   uint32_t name = rd32s(address + 0x0A);

   printf("Task 0x%08lX\n", (unsigned long)address);
   printf("  ln_Type 0x%02X  ln_Pri %d  ln_Succ 0x%08lX  ln_Pred 0x%08lX\n",
          lntype, (int)lnpri, (unsigned long)succ, (unsigned long)pred);
   /* Node types (exec/nodes.h): 01 = NT_TASK, 0D = NT_PROCESS */
   if(lntype != 0x01 && lntype != 0x0D)
      printf("  ** NOT a Task/Process (expected 01 or 0D): stale, reused or wrong address **\n");

   if(name >= 0x08000000 && name < 0x20000000)
   {
      char nm[41];
      int i;
      Xil_DCacheInvalidateRange((INTPTR)name, 64);
      for(i = 0; i < 40; i++)
      {
         char c = *(volatile char *)(uintptr_t)(name + i);
         if(c == 0) break;
         nm[i] = (c >= 0x20 && c < 0x7F) ? c : '.';
      }
      nm[i] = 0;
      printf("  ln_Name 0x%08lX \"%s\"\n", (unsigned long)name, nm);
   }
   else
      printf("  ln_Name 0x%08lX (not in guest RAM)\n", (unsigned long)name);

   printf("  tc_Flags 0x%02X  tc_State 0x%02X (%s)  IDNest %d  TDNest %d\n",
          *(volatile uint8_t *)(uintptr_t)(address + 0x0E),
          *(volatile uint8_t *)(uintptr_t)(address + 0x0F),
          task_state_name(*(volatile uint8_t *)(uintptr_t)(address + 0x0F)),
          (int)*(volatile int8_t *)(uintptr_t)(address + 0x10),
          (int)*(volatile int8_t *)(uintptr_t)(address + 0x11));
   print_signals("SigAlloc ", rd32s(address + 0x12));
   print_signals("SigWait  ", rd32s(address + 0x16));
   print_signals("SigRecvd ", rd32s(address + 0x1A));
   print_signals("SigExcept", rd32s(address + 0x1E));
   printf("  TrapAlloc 0x%04X  TrapAble 0x%04X\n",
          rd16s(address + 0x22), rd16s(address + 0x24));
   printf("  SPReg 0x%08lX  SPLower 0x%08lX  SPUpper 0x%08lX\n",
          (unsigned long)rd32s(address + 0x36),
          (unsigned long)rd32s(address + 0x3A),
          (unsigned long)rd32s(address + 0x3E));

   uint32_t mh = rd32s(address + 0x4A); /* tc_MemEntry.lh_Head */
   if(mh >= 0x08000000 && mh < 0x20000000)
      printf("  tc_MemEntry head 0x%08lX  mh_First 0x%08lX\n",
             (unsigned long)mh, (unsigned long)rd32s(mh + 0x10));
   else
      printf("  tc_MemEntry head 0x%08lX\n", (unsigned long)mh);

   /* A Process carries the CLI it is running in pr_CLI (BPTR to a
    * CommandLineInterface) and the whole command line in pr_Arguments. When a
    * recoverable alert names a process, this is the interesting part: it says
    * WHICH command was running when the alert was raised.
    * Offsets: pr_Task (Task) is 0x5C, pr_MsgPort is 0x22 (34 bytes, NOT 20 - easy
    * way to get every field after it wrong by 0x12), so pr_CLI lands at 0xAC and
    * pr_Arguments at 0xCC. Inside the CLI, cli_CommandName is a BSTR at +0x10. */
   if(lntype == 0x0D)
   {
      uint32_t pr_cli = rd32s(address + 0xAC);
      uint32_t pr_arguments = rd32s(address + 0xCC);

      printf("  pr_CLI 0x%08lX  cmd ", (unsigned long)pr_cli);
      if(pr_cli != 0)
      {
         uint32_t cli = pr_cli << 2;
         if(cli >= 0x08000000 && cli < 0x20000000 - 0x40)
         {
            Xil_DCacheInvalidateRange((INTPTR)cli, 64);
            print_bstr(rd32s(cli + 0x10));
         }
         else
            printf("(CLI 0x%08lX outside guest RAM)", (unsigned long)cli);
      }
      else
         printf("(not a shell process)");
      printf("\n");

      if(pr_arguments >= 0x08000000 && pr_arguments < 0x20000000)
      {
         /* Command lines can be long (LoadModule with a dozen modules), so print up
          * to 200 characters instead of the 60 a name needs. */
         char args[201];
         int i;
         Xil_DCacheInvalidateRange((INTPTR)pr_arguments, 200);
         for(i = 0; i < 200; i++)
         {
            char c = *(volatile char *)(uintptr_t)(pr_arguments + i);
            if(c == 0) break;
            args[i] = (c >= 0x20 && c < 0x7F) ? c : '.';
         }
         args[i] = 0;
         printf("  pr_Arguments 0x%08lX \"%s\"\n", (unsigned long)pr_arguments, args);
      }
   }
}

int debug_thread(struct pt *pt)
{
   PT_BEGIN(pt);

   while(1)
   {
      PT_WAIT_UNTIL(pt,XUartPs_IsReceiveData(STDIN_BASEADDRESS));
      char c = XUartPs_ReadReg(STDIN_BASEADDRESS, XUARTPS_FIFO_OFFSET);
      if(debug_console.subcmd==0)
      {
         if(c>='a' && c<='z') c+='A'-'a';
         if((c>='A' && c<='Z')||
               (c==' ')||(c==8)||(c==ESC)||
               (c>='0' && c<='9'))
         {
            if(c==ESC)
            {
               while(XUartPs_IsReceiveData(STDIN_BASEADDRESS)==0);
               c=XUartPs_ReadReg(STDIN_BASEADDRESS, XUARTPS_FIFO_OFFSET);
               if(c=='[')
               {
                  while(XUartPs_IsReceiveData(STDIN_BASEADDRESS)==0);
                  c=XUartPs_ReadReg(STDIN_BASEADDRESS, XUARTPS_FIFO_OFFSET);
                  if(c=='A')
                  {
                     // UP
                     while(debug_console.cmd_pointer>0)
                     {
                        XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                        XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                        XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                        debug_console.cmd_pointer--;
                     }
                     debug_console.cmd_buf[debug_console.cmd_pointer]=0;
                     int i=0;
                     if(debug_console.hist_pointer>0)
                        debug_console.hist_pointer--;
                     else
                        debug_console.hist_pointer=MAX_HIST-1;
                     strcpy(debug_console.cmd_buf,debug_console.cmd_hist[debug_console.hist_pointer]);
                     while(debug_console.cmd_hist[debug_console.hist_pointer][i]!=0)
                     {
                        XUartPs_SendByte(STDOUT_BASEADDRESS, debug_console.cmd_hist[debug_console.hist_pointer][i++]);
                        debug_console.cmd_pointer++;
                     }
                  }
                  else if(c=='B')
                  {
                     // DOWN
                     while(debug_console.cmd_pointer>0)
                     {
                        XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                        XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                        XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                        debug_console.cmd_pointer--;
                     }
                     debug_console.cmd_buf[debug_console.cmd_pointer]=0;
                     int i=0;
                     debug_console.hist_pointer++;
                     if(debug_console.hist_pointer>=MAX_HIST) debug_console.hist_pointer=0;
                     if(debug_console.hist_pointer!=debug_console.hist_pointer_top)
                     {
                        strcpy(debug_console.cmd_buf,debug_console.cmd_hist[debug_console.hist_pointer]);
                        while(debug_console.cmd_hist[debug_console.hist_pointer][i]!=0)
                        {
                           XUartPs_SendByte(STDOUT_BASEADDRESS, debug_console.cmd_hist[debug_console.hist_pointer][i++]);
                           debug_console.cmd_pointer++;
                        }
                     }
                  }
                  else
                  {
                     debug_console.cmd_buf[debug_console.cmd_pointer]=0;
                  }
               }
               else
               {
                  debug_console.cmd_buf[debug_console.cmd_pointer]=0;
               }
            }
            else
            {
               XUartPs_SendByte(STDOUT_BASEADDRESS, c);
               if(c==8) // backspace
               {
                  if(debug_console.cmd_pointer>0)
                  {
                     XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                     XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                     debug_console.cmd_pointer--;
                  }
                  debug_console.cmd_buf[debug_console.cmd_pointer]=0;
               }
               else
               {
                  debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
                  if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
               }
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            strcpy(debug_console.cmd_hist[debug_console.hist_pointer_top++],debug_console.cmd_buf);
            if(debug_console.hist_pointer_top>=MAX_HIST) debug_console.hist_pointer_top=0;
            debug_console.hist_pointer=debug_console.hist_pointer_top;
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\r');
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\n');
            uint8_t command_found=0;
            for(int i=0;i<NUM_COMMANDS;i++)
            {
               if(strcmp(debug_console.cmd_buf,command_names[i])==0)
               {
                  command_found=1;
                  switch(i)
                  {
                  case A:
                     xil_printf("test 'A' command\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DRTG:
                  case DEBUG_RTG:
                     debug_console.debug_rtg=!debug_console.debug_rtg;
                     rtg_debug=debug_console.debug_rtg;
                     if(debug_console.debug_rtg)
                        xil_printf("DEBUG RTG ON\r\n");
                     else
                        xil_printf("DEBUG RTG OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DUSB:
                  case DEBUG_USB:
                     debug_console.debug_usb=!debug_console.debug_usb;
                     if(debug_console.debug_usb)
                        xil_printf("DEBUG USB ON\r\n");
                     else
                        xil_printf("DEBUG USB OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DSCSI:
                  case DEBUG_SCSI:
                     debug_console.debug_scsi=!debug_console.debug_scsi;
                     shared->debug_scsi=debug_console.debug_scsi;   /* Core1 trace gate */
                     if(debug_console.debug_scsi)
                        xil_printf("DEBUG SCSI ON\r\n");
                     else
                        xil_printf("DEBUG SCSI OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DKEY:
                  case DEBUG_KEY:
                     debug_console.debug_key=!debug_console.debug_key;
                     if(debug_console.debug_key)
                        xil_printf("DEBUG KEY ON\r\n");
                     else
                        xil_printf("DEBUG KEY OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DAUDIO:
                  case DEBUG_AUDIO:
                     debug_console.debug_audio=!debug_console.debug_audio;
                     if(debug_console.debug_audio)
                        xil_printf("DEBUG AUDIO ON\r\n");
                     else
                        xil_printf("DEBUG AUDIO OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DENET:
                  case DEBUG_ENET:
                     debug_console.debug_ethernet=!debug_console.debug_ethernet;
                     if(debug_console.debug_ethernet)
                        xil_printf("DEBUG ETHERNET ON\r\n");
                     else
                        xil_printf("DEBUG ETHERNET OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DSOFT3D:
                  case DEBUG_SOFT3D:
                     debug_console.debug_soft3d=!debug_console.debug_soft3d;
                     rtg_soft3d_debug=debug_console.debug_soft3d;
                     if(debug_console.debug_soft3d)
                        xil_printf("DEBUG SOFT3D ON\r\n");
                     else
                        xil_printf("DEBUG SOFT3D OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DI2C:
                  case DEBUG_I2C:
                     debug_console.debug_i2c=!debug_console.debug_i2c;
                     if(debug_console.debug_i2c)
                        xil_printf("DEBUG I2C ON\r\n");
                     else
                        xil_printf("DEBUG I2C OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case H:
                  case HELP:
                     debug_console_help();
                     debug_console.subcmd=0;
                     break;
                  case SD:
                  case STOP_DEBUG:
                     debug_console.debug_rtg=0;
                     rtg_debug=0;
                     debug_console.debug_usb=0;
                     debug_console.debug_scsi=0;
                     shared->debug_scsi=0;
                     debug_console.debug_audio=0;
                     debug_console.debug_ethernet=0;
                     debug_console.debug_soft3d=0;
                     rtg_soft3d_debug=0;
                     debug_console.debug_key=0;
                     debug_console.debug_i2c=0;
                     xil_printf("ALL DEBUG STOPPED\r\n");
                     debug_console.subcmd=0;
                     break;
                  case DMMU:
                  case DUMP_MMU:
                     dump_mmu();
                     debug_console.subcmd=0;
                     break;
                  case DM:
                  case DUMP_MEM:
                     xil_printf("Address (hex): ");
                     debug_console.subcmd=1;
                     debug_console.cmd=DM;
                     break;
                  case DMS:
                  case DUMP_MEM_SWAP:
                     xil_printf("Address (hex): ");
                     debug_console.subcmd=1;
                     debug_console.cmd=DMS;
                     break;
                  case DT:
                  case DUMP_TASK:
                     xil_printf("Task address (hex): ");
                     debug_console.subcmd=1;
                     debug_console.cmd=DT;
                     break;
                  case S:
                  case STEP:
                     debug_console.subcmd=0;
                     debug_console.step=1;
                     break;
                  case INW:
                  case INC_NOPS_WRITE:
                     shared->nops_write+=1;
                     xil_printf("NOPS WRITE %d\r\n",shared->nops_write);
                     debug_console.subcmd=0;
                     break;
                  case DNW:
                  case DEC_NOPS_WRITE:
                     shared->nops_write-=1;
                     xil_printf("NOPS WRITE %d\r\n",shared->nops_write);
                     debug_console.subcmd=0;
                     break;
                  case INR:
                  case INC_NOPS_READ:
                     shared->nops_read+=1;
                     xil_printf("NOPS READ %d\r\n",shared->nops_read);
                     debug_console.subcmd=0;
                     break;
                  case DNR:
                  case DEC_NOPS_READ:
                     shared->nops_read-=1;
                     xil_printf("NOPS READ %d\r\n",shared->nops_read);
                     debug_console.subcmd=0;
                     break;
                  case INE:
                  case INC_NAG_ETH:
                     eth_backlog_nag_counter_max+=100;
                     xil_printf("NAG ETH %d\r\n",eth_backlog_nag_counter_max);
                     debug_console.subcmd=0;
                     break;
                  case DNE:
                  case DEC_NAG_ETH:
                     eth_backlog_nag_counter_max-=100;
                     if(eth_backlog_nag_counter_max<0) eth_backlog_nag_counter_max=1;
                     xil_printf("NAG ETH %d\r\n",eth_backlog_nag_counter_max);
                     debug_console.subcmd=0;
                     break;
                  case DIS:
                  case DISASSEMBLE:
                     shared->disassemble=!shared->disassemble;
                     if(shared->disassemble)
                        xil_printf("DISASSEMBLE ON\r\n");
                     else
                        xil_printf("DISASSEMBLE OFF\r\n");
                     shared->musashi_step=1;
                     debug_console.subcmd=0;
                     break;
                  case DISS:
                  case DISASSEMBLE_STEP:
                     xil_printf("DISASSEMBLE STEP\r\n");
                     shared->disassemble=1;
                     shared->musashi_step=1;
                     debug_console.subcmd=0;
                     break;
                  case DISR:
                  case DISASSEMBLE_RUN:
                     xil_printf("DISASSEMBLE RUN\r\n");
                     shared->disassemble=1;
                     shared->musashi_step=0xFFFFFFFF;
                     debug_console.subcmd=0;
                     break;
                  case RSTE:
                  case RESET_EMULATOR:
                     xil_printf("RESET EMULATOR\r\n");
                     shared->reset_emulator_dis=1;
                     shared->disassemble=1;
                     shared->musashi_step=1;
                     debug_console.subcmd=0;
                     break;
                  case SI2C:
                  case STOP_I2C:
                     debug_console.stop_i2c=!debug_console.stop_i2c;
                     if(debug_console.stop_i2c)
                        xil_printf("STOP I2C ON\r\n");
                     else
                        xil_printf("STOP I2C OFF\r\n");
                     debug_console.subcmd=0;
                     break;
                  case TRB:
                  case TOGGLE_READ_BURST:
                     debug_console.toggle_read_burst=!debug_console.toggle_read_burst;
                     if(debug_console.toggle_read_burst)
                     {
                        ENABLE_BURST_READ_FPGA;
                        xil_printf("READ BURST ON\r\n");
                     }
                     else
                     {
                        DISABLE_BURST_READ_FPGA;
                        xil_printf("READ BURST OFF\r\n");
                     }
                     debug_console.subcmd=0;
                     break;
                  case TWB:
                  case TOGGLE_WRITE_BURST:
                     debug_console.toggle_write_burst=!debug_console.toggle_write_burst;
                     if(debug_console.toggle_write_burst)
                     {
                        ENABLE_BURST_WRITE_FPGA;
                        xil_printf("WRITE BURST ON\r\n");
                     }
                     else
                     {
                        DISABLE_BURST_WRITE_FPGA;
                        xil_printf("WRITE BURST OFF\r\n");
                     }
                     debug_console.subcmd=0;
                     break;
                  case CCP:
                  case CHANGE_CLOCK_PHASE:
                     xil_printf("PCLK PHASE [%d]: ",debug_console.clocks.PCLK.phase);
                     debug_console.subcmd=3;
                     debug_console.cmd=0;
                     break;
                  case DCP:
                  case CHANGE_DUTY_CYCLE:
                     xil_printf("PCLK DUTY CYCLE [%d]: ",debug_console.clocks.PCLK.dutycycle);
                     debug_console.subcmd=10;
                     debug_console.cmd=0;
                     break;
                  case CCF:
                  case CHANGE_CLOCK_FREQ:
                     xil_printf("PCLK FREQ [%d]: ",config.cpufreq);
                     debug_console.subcmd=9;
                     debug_console.cmd=0;
                     break;
                  case RCPLD:
                  case RESET_CPLD:
                     debug_console.reset_cpld=!debug_console.reset_cpld;
                     if(debug_console.reset_cpld)
                     {
                        xil_printf("RESET CPLD ON\r\n");
                        CPLD_RESET_ARM(0);
                     }
                     else
                     {
                        xil_printf("RESET CPLD OFF\r\n");
                        CPLD_RESET_ARM(1);
                     }
                     debug_console.subcmd=0;
                     break;
                  case RFPGA:
                  case RESET_FPGA:
                     debug_console.reset_fpga=!debug_console.reset_fpga;
                     if(debug_console.reset_fpga)
                     {
                        xil_printf("RESET FPGA ON\r\n");
                        DiscreteSet(REG0, FPGA_RESET);
                     }
                     else
                     {
                        xil_printf("RESET FPGA OFF\r\n");
                        DiscreteClear(REG0, FPGA_RESET);
                     }
                     debug_console.subcmd=0;
                     break;
                  case RAMIGA:
                  case RESET_AMIGA:
                     xil_printf("RESET CPLD ON\r\n");
                     CPLD_RESET_ARM(0);
                     usleep(50000);
                     xil_printf("RESET FPGA ON\r\n");
                     DiscreteSet(REG0, FPGA_RESET);
                     usleep(50000);
                     xil_printf("RESET FPGA OFF\r\n");
                     DiscreteClear(REG0, FPGA_RESET);
                     usleep(50000);
                     // it will be off later
//                     xil_printf("RESET CPLD OFF\r\n");
//                     CPLD_RESET_ARM(1);
//                     usleep(500000);
                     debug_console.subcmd=0;
                     break;
                  case RARM:
                  case RESET_ARM:
                     hard_reboot();
                     debug_console.subcmd=0;
                     break;
                  case JIT:
                  case TOGGLE_JIT:
                     /* Write shared->jit_enabled directly. The REG_ZZ_JIT_ENABLE
                      * path (rtg_reg_dispatch -> boot_jit_enable_write) ends up in
                      * the same variable but config_file.c overwrites it from
                      * boot_mode on every apply; and it is only meaningful in the
                      * UAE emulator, never in the Musashi one. */
                     shared->jit_enabled=!shared->jit_enabled;
                     printf("JIT %s\n",shared->jit_enabled?"ON":"OFF");
                     break;
                  case SCT:
                  case SAVE_CURRENT_TIMINGS:
                     write_timings();
                     break;
                  case PHD:
                  case PRINT_HIST_DATAABORT:
                     shared->printhist_dataabort=1;
                     break;
                  case PHE:
                  case PRINT_HIST_EXCEPTION:
                     shared->printhist_exception=1;
                     break;
                  case PHS:
                  case SAMPLE_PC:
                     shared->sample_pc=16;
                     printf("Sampling guest PC (16 samples, one per maintenance turn)...\n");
                     break;
                  case VMR:
                  case VIDEO_MODE_RESET:
                     printf("Video mode reset...\n");
                     video_mode_reset();
                     break;
                  case OVL:
                  case TOGGLE_OVERLAY:
                     debug_console.overlay_enabled=!debug_console.overlay_enabled;
                     if(debug_console.overlay_enabled)
                     {
                        enable_overlay();
                        xil_printf("OVERLAY ENABLED\r\n");
                     }
                     else
                     {
                        disable_overlay();
                        xil_printf("OVERLAY DISABLED\r\n");
                     }
                     debug_console.subcmd=0;
                     break;
                  default:
                     xil_printf("Not defined command '%s'. Type 'help' or 'h' for help.\r\n",debug_console.cmd_buf);
                     debug_console.subcmd=0;
                  }
                  break;
               }
            }
            if(command_found==0)
            {
               xil_printf("Unknown command '%s'. Type 'help' or 'h' for help.\r\n",debug_console.cmd_buf);
               debug_console.subcmd=0;
            }
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
      }
      else if(debug_console.subcmd==1)
      {
         if(c>='a' && c<='z') c+='A'-'a';
         if((c>='0' && c<='9')||(c>='A' && c<='F')||
               (c=='H' && debug_console.cmd_pointer==0)||
               (c=='X' && debug_console.cmd_pointer==1)||(c==8))
         {
            if(c=='X') c='x';
            if(c=='H') c='h';
            XUartPs_SendByte(STDOUT_BASEADDRESS, c);
            if(c==8) // backspace
            {
               if(debug_console.cmd_pointer>0)
               {
                  XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                  XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                  debug_console.cmd_pointer--;
               }
               debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            }
            else
            {
               debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
               if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\r');
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\n');
            debug_console.data1=hextoi(debug_console.cmd_buf);
            if(debug_console.cmd==DT)
            {
               /* DT takes only the address: print the decoded Task and return to the
                * top level, no Length prompt. */
               uint32_t task_addr=debug_console.data1;
               debug_console.cmd=0;
               debug_console.subcmd=0;
               debug_console.cmd_buf[0]=0;
               debug_console.cmd_pointer=0;
               dump_task(task_addr);
            }
            else
            {
               xil_printf("Length (hex): ");
               debug_console.subcmd=2;
               debug_console.cmd_buf[0]=0;
               debug_console.cmd_pointer=0;
            }
         }
      }
      else if(debug_console.subcmd==2)
      {
         if(c>='a' && c<='z') c+='A'-'a';
         if((c>='0' && c<='9')||(c>='A' && c<='F')||
               (c=='H' && debug_console.cmd_pointer==0)||
               (c=='X' && debug_console.cmd_pointer==1)||(c==8))
         {
            if(c=='X') c='x';
            if(c=='H') c='h';
            XUartPs_SendByte(STDOUT_BASEADDRESS, c);
            if(c==8) // backspace
            {
               if(debug_console.cmd_pointer>0)
               {
                  XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                  XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                  debug_console.cmd_pointer--;
               }
               debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            }
            else
            {
               debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
               if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\r');
            XUartPs_SendByte(STDOUT_BASEADDRESS, '\n');
            debug_console.data2=hextoi(debug_console.cmd_buf);
            if(debug_console.cmd==DM)
            {
               debug_console.cmd=0;
               debug_console.subcmd=0;
               debug_console.cmd_buf[0]=0;
               debug_console.cmd_pointer=0;
               dump_mem(debug_console.data1,debug_console.data2,0);
            }
            else if(debug_console.cmd==DMS)
            {
               debug_console.cmd=0;
               debug_console.subcmd=0;
               debug_console.cmd_buf[0]=0;
               debug_console.cmd_pointer=0;
               dump_mem(debug_console.data1,debug_console.data2,1);
            }
         }
      }
      else if(debug_console.subcmd>=3 && debug_console.subcmd<=8)
      {
         if((c>='0' && c<='9')||
               (c=='-' && debug_console.cmd_pointer==0)||(c==8))
         {
            XUartPs_SendByte(STDOUT_BASEADDRESS, c);
            if(c==8) // backspace
            {
               if(debug_console.cmd_pointer>0)
               {
                  XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                  XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                  debug_console.cmd_pointer--;
               }
               debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            }
            else
            {
               debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
               if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer==0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            switch(debug_console.subcmd-3)
            {
            case 0:
               xil_printf("\r\nCLKEN PHASE [%d]: ",debug_console.clocks.CLKEN.phase);
               debug_console.subcmd++;
               break;
            case 1:
               xil_printf("\r\nBCLK PHASE [%d]: ",debug_console.clocks.BCLK.phase);
               debug_console.subcmd++;
               break;
            case 2:
               xil_printf("\r\nCPUCLK PHASE [%d]: ",debug_console.clocks.CPUCLK.phase);
               debug_console.subcmd++;
               break;
            case 3:
               xil_printf("\r\nCLK90 PHASE [%d]: ",debug_console.clocks.CLK90.phase);
               debug_console.subcmd++;
               break;
            case 4:
               xil_printf("\r\nEMU EXTRA PHASE [%d]: ",debug_console.clocks.emu_etra_phase);
               debug_console.subcmd++;
               break;
            case 5: {
               debug_console.cmd=0;
               debug_console.subcmd=0;
               int emu;
               emu = bootmode_is_emulator(config.boot_mode);
               configure_clk(config.cpufreq,1,emu);
               }
               break;
            }
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            switch(debug_console.subcmd-3)
            {
            case 0:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.PCLK.phase=debug_console.sdata1;
               debug_console.clocks.clk_index=get_clock_index(config.cpufreq);
//               xil_printf("\r\nCLK INDEX %d",debug_console.clocks.clk_index);
               cd[debug_console.clocks.clk_index].pclk.phase=debug_console.sdata1;
               xil_printf("\r\nCLKEN PHASE [%d]: ",debug_console.clocks.CLKEN.phase);
               debug_console.subcmd++;
               break;
            case 1:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CLKEN.phase=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].clken.phase=debug_console.sdata1;
               xil_printf("\r\nBCLK PHASE [%d]: ",debug_console.clocks.BCLK.phase);
               debug_console.subcmd++;
               break;
            case 2:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.BCLK.phase=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].bclk.phase=debug_console.sdata1;
               xil_printf("\r\nCPUCLK PHASE [%d]: ",debug_console.clocks.CPUCLK.phase);
               debug_console.subcmd++;
               break;
            case 3:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CPUCLK.phase=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].cpuclk.phase=debug_console.sdata1;
               xil_printf("\r\nCLK90 PHASE [%d]: ",debug_console.clocks.CLK90.phase);
               debug_console.subcmd++;
               break;
            case 4:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CLK90.phase=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].clk90.phase=debug_console.sdata1;
               xil_printf("\r\nEMU EXTRA PHASE [%d]: ",debug_console.clocks.emu_etra_phase);
               debug_console.subcmd++;
               break;
            case 5: {
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.emu_etra_phase=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].emu_extra_phase=debug_console.sdata1;
               debug_console.cmd=0;
               debug_console.subcmd=0;
               int emu;
               emu = bootmode_is_emulator(config.boot_mode);
               configure_clk(config.cpufreq,1,emu);
               }
               break;
            }
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
      }
      else if(debug_console.subcmd==9)
      {
         if((c>='0' && c<='9')||
            (c==8))
         {
            XUartPs_SendByte(STDOUT_BASEADDRESS, c);
            if(c==8) // backspace
            {
               if(debug_console.cmd_pointer>0)
               {
                  XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                  XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                  debug_console.cmd_pointer--;
               }
               debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            }
            else
            {
               debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
               if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer==0)
         {
            //Do nothing
            debug_console.cmd=0;
            debug_console.subcmd=0;
            int emu;
            emu = bootmode_is_emulator(config.boot_mode);
            configure_clk(config.cpufreq,1,emu);
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            debug_console.sdata1=atoi(debug_console.cmd_buf);
            config.cpufreq=debug_console.sdata1;
            debug_console.cmd=0;
            debug_console.subcmd=0;
            int emu;
            emu = bootmode_is_emulator(config.boot_mode);
            configure_clk(config.cpufreq,1,emu);
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
      }
      else if(debug_console.subcmd>=10 && debug_console.subcmd<=14)
      {
         if((c>='0' && c<='9')||
               (c=='-' && debug_console.cmd_pointer==0)||(c==8))
         {
            XUartPs_SendByte(STDOUT_BASEADDRESS, c);
            if(c==8) // backspace
            {
               if(debug_console.cmd_pointer>0)
               {
                  XUartPs_SendByte(STDOUT_BASEADDRESS, ' ');
                  XUartPs_SendByte(STDOUT_BASEADDRESS, 8);
                  debug_console.cmd_pointer--;
               }
               debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            }
            else
            {
               debug_console.cmd_buf[debug_console.cmd_pointer++]=c;
               if(debug_console.cmd_pointer>90) debug_console.cmd_pointer=90;
            }
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer==0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            switch(debug_console.subcmd-10)
            {
            case 0:
               xil_printf("\r\nCLKEN Duty Cycle [%d]: ",debug_console.clocks.CLKEN.dutycycle);
               debug_console.subcmd++;
               break;
            case 1:
               xil_printf("\r\nBCLK Duty Cycle [%d]: ",debug_console.clocks.BCLK.dutycycle);
               debug_console.subcmd++;
               break;
            case 2:
               xil_printf("\r\nCPUCLK Duty Cycle [%d]: ",debug_console.clocks.CPUCLK.dutycycle);
               debug_console.subcmd++;
               break;
            case 3:
               xil_printf("\r\nCLK90 Duty Cycle [%d]: ",debug_console.clocks.CLK90.dutycycle);
               debug_console.subcmd++;
               break;
            case 4: {
               debug_console.cmd=0;
               debug_console.subcmd=0;
               int emu;
               emu = bootmode_is_emulator(config.boot_mode);
               configure_clk(config.cpufreq,1,emu);
               }
               break;
            }
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
         else if((c=='\r' || c=='\n') && debug_console.cmd_pointer>0)
         {
            debug_console.cmd_buf[debug_console.cmd_pointer]=0;
            switch(debug_console.subcmd-10)
            {
            case 0:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.PCLK.dutycycle=debug_console.sdata1;
               debug_console.clocks.clk_index=get_clock_index(config.cpufreq);
               cd[debug_console.clocks.clk_index].pclk.dutycycle=debug_console.sdata1;
               xil_printf("\r\nCLKEN Duty Cycle [%d]: ",debug_console.clocks.CLKEN.dutycycle);
               debug_console.subcmd++;
               break;
            case 1:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CLKEN.dutycycle=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].clken.dutycycle=debug_console.sdata1;
               xil_printf("\r\nBCLK Duty Cycle [%d]: ",debug_console.clocks.BCLK.dutycycle);
               debug_console.subcmd++;
               break;
            case 2:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.BCLK.dutycycle=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].bclk.dutycycle=debug_console.sdata1;
               xil_printf("\r\nCPUCLK Duty Cycle [%d]: ",debug_console.clocks.CPUCLK.dutycycle);
               debug_console.subcmd++;
               break;
            case 3:
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CPUCLK.dutycycle=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].cpuclk.dutycycle=debug_console.sdata1;
               xil_printf("\r\nCLK90 Duty Cycle [%d]: ",debug_console.clocks.CLK90.dutycycle);
               debug_console.subcmd++;
               break;
            case 4: {
               debug_console.sdata1=atoi(debug_console.cmd_buf);
               debug_console.clocks.CLK90.dutycycle=debug_console.sdata1;
               cd[debug_console.clocks.clk_index].clk90.dutycycle=debug_console.sdata1;
               debug_console.cmd=0;
               debug_console.subcmd=0;
               int emu;
               emu = bootmode_is_emulator(config.boot_mode);
               configure_clk(config.cpufreq,1,emu);
               }
               break;
            }
            debug_console.cmd_buf[0]=0;
            debug_console.cmd_pointer=0;
         }
      }
   }
   PT_END(pt);
}
void debug_console_help(void)
{
   xil_printf("Commands:\r\n");
   xil_printf("'H'       or 'HELP' for this help.\r\n");
   xil_printf("'DRTG'    or 'DEBUG RTG' for toggling debug RTG reads/writes.\r\n");
   xil_printf("'DUSB'    or 'DEBUG USB' for toggling debug USB reads/writes.\r\n");
   xil_printf("'DSCSI'   or 'DEBUG SCSI' for toggling debug SCSI commands.\r\n");
   xil_printf("'DAUDIO'  or 'DEBUG AUDIO' for toggling debug AHI/MHI commands.\r\n");
   xil_printf("'DI2C'    or 'DEBUG I2C' for toggling debug i2c (LTC2990)\r\n");
   xil_printf("'DENET'   or 'DEBUG ENET' for toggling debug ETHERNET commands.\r\n");
   xil_printf("'DKEY'    or 'DEBUG KEY' for tracing the CIA keyboard bytes seen by Core1 (ADF menu).\r\n");
   xil_printf("'DSOFT3D' or 'DEBUG SOFT3D' for toggling debug SOFT3D commands.\r\n");
   xil_printf("'SD'      or 'STOP DEBUG' for stop all debugging.\r\n");
   xil_printf("'DMMU'    or 'DUMP MMU' for dumping Core0 MMU content.\r\n");
   xil_printf("'DM'      or 'DUMP MEM' for dumping Core0 MEM content.\r\n");
   xil_printf("'DMS'     or 'DUMP MEM SWAP' for dumping Core0 MEM content with swap32.\r\n");
   xil_printf("'S'       or 'STEP' for debugging RTG commands step by step.\r\n"
              "                   'C' cancels step mode, and any other key makes a step\r\n");
   xil_printf("'INW'     or 'INC NOPS WRITE' increments EMU write delay\r\n");
   xil_printf("'DNW'     or 'DEC NOPS WRITE' decrements EMU write delay\r\n");
   xil_printf("'INR'     or 'INC NOPS READ' increments EMU read delay\r\n");
   xil_printf("'DNR'     or 'DEC NOPS READ' decrements EMU read delay\r\n");
   xil_printf("'INE'     or 'INC NAG ETH' increments Ethernet nag counter\r\n");
   xil_printf("'DNE'     or 'DEC NAG ETH' decrements Ethernet nag counter\r\n");
   xil_printf("'DIS'     or 'DISASSEMBLE' enable disassemble (Musashi only)\r\n");
   xil_printf("'DISS'    or 'DISASSEMBLE STEP' step disassemble (Musashi only)\r\n");
   xil_printf("'DISR'    or 'DISASSEMBLE RUN' run disassemble (Musashi only)\r\n");
   xil_printf("'RSTE'    or 'RESET EMULATOR' reset emulator (Musashi only)\r\n");
   xil_printf("'SI2C'    or 'STOP I2C' for toggling stop i2c (LTC2990)\r\n");
   xil_printf("'TRB'     or 'TOGGLE READ BURST' for toggling Read Burst\r\n");
   xil_printf("'TWB'     or 'TOGGLE WRITE BURST' for toggling Write Burst\r\n");
   xil_printf("'CCP'     or 'CHANGE CLOCK PHASE' for changing clock phases\r\n");
   xil_printf("'DCP'     or 'CHANGE DUTY CYCLE' for changing clock duty cycles\r\n");
   xil_printf("'CCF'     or 'CHANGE CLOCK FREQ' for changing clock fequency\r\n");
   xil_printf("'RCPLD'   or 'RESET CPLD' for toggling reset CPLD\r\n");
   xil_printf("'RFPGA'   or 'RESET FPGA' for toggling reset FPGA\r\n");
   xil_printf("'RAMIGA'  or 'RESET AMIGA' for resetting the AMIGA (sequence of the two above)\r\n");
   xil_printf("'RARM'    or 'RESET ARM' for resetting the ARM (reboot the entire system)\r\n");
   xil_printf("'JIT'     or 'TOGGLE_JIT' for toggling ON/OFF JIT CPU emulation\r\n");
   xil_printf("'SCT'     or 'SAVE_CURRENT_TIMINGS' for saving current timings on the timings file\r\n");
   xil_printf("'PHD'     or 'PRINT_HIST_DATAABORT' for printing the data abort histogram (EMU only)\r\n");
   xil_printf("'PHE'     or 'PRINT_HIST_EXCEPTION' for printing the 68k exception histogram (EMU only)\r\n");
   xil_printf("'PHS'     or 'SAMPLE_PC' for 16 samples of the guest PC + spcflags + bank (EMU only)\r\n");
   xil_printf("'VMR'     or 'VIDEO_MODE_RESET' for reseting vdma\r\n");
   xil_printf("'OVL'     or 'TOGGLE_OVERLAY' for toggling the debug overlay\r\n");
}
#endif
