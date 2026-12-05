/*
 * cpu_emulator.c
 *
 *  Created on: 3 dic. 2022
 *      Author: shanshe
 *
 *  Just a simple wrapper for Musashi
 */

#include <stdio.h>
#include <stdlib.h>
#include "main.h"
#include "cpu_emulator.h"
#include "config_file.h"
#include "xscuwdt.h"
#include "scsi/scsi.h"
#include "floppy/floppy.h"
#include "video.h"
#include "xtime_l.h"

/* PROFILE_HANDLER: times the register handler itself (not the ACK handshake),
 * shared with rtg.c (which owns the implementation) so the 060 and emulator
 * paths report the same way.
 * See profile_handler.h and NOTES_blocking_regs.md. */
#define PH_TYPE XTime
#include "profile_handler.h"

/* --- PROFILE_EMU_ACK ----------------------------------------------------
 * Same idea as PROFILE_ACK_REQUEST in rtg/rtg.c, but for the EMULATOR path:
 * the Core 1 (emulated 68k) publishes a request in shared memory and spins on
 * `while(shared->write_rtg==1){NOP;}` until Core 0 serves it below. That spin
 * is what pins the CPU at 100% in emulator mode -- the equivalent of the bus
 * stall a real 68060 suffers. This block times how long Core 0 takes to serve
 * each request, so both paths report the same way.
 *
 * Only printf; no behaviour change. See NOTES_blocking_regs.md. */
#define PROFILE_EMU_ACK
/* Minimum wall time between two EMU-ACK report lines. The console is slow and
 * the report runs inside the ACK window (68k stalled), so flooding it costs
 * real time and can distort the measurement. Raise/lower as needed. */
#define EMU_ACK_MIN_GAP_MS 2000
#ifdef PROFILE_EMU_ACK
uint32_t get_current_cpu_frequency(void);

/* Shared histogram, same format/scale as rtg.c so the numbers are comparable.
 * Receives RAW XTime ticks; converts to us here so max is tracked consistently. */
static void emu_ack_report(XTime ticks)
{
    static uint32_t h[4] = {0,0,0,0};   /* <10us <50us <100us >=100us */
    static XTime max_ticks = 0;
    static uint32_t n = 0;
    /* Per-slot gate: at most one line every EMU_ACK_MIN_GAP_MS of wall time.
     * The old rule (report every 2000 OR on any >=100us sample) flooded the
     * UART from inside the ACK window, where every character printed is time
     * spent with the 68k stalled -- it could both hide and distort the very
     * latency being measured. Histogram and max keep accumulating across the
     * gate, so the numbers stay valid: they are just reported less often. */
    static XTime last_report = 0;
    uint32_t div = get_current_cpu_frequency() / 2000000;
    XTime d;
    if (div == 0) div = 333;
    d = ticks / div;
    if (ticks > max_ticks) max_ticks = ticks;
    if      (d <  10) h[0]++;
    else if (d <  50) h[1]++;
    else if (d < 100) h[2]++;
    else              h[3]++;
    n++;
    {
        XTime now; XTime_GetTime(&now);
        /* EMU_ACK_MIN_GAP_MS * 1000 us -> ticks (div converts ticks to us). */
        XTime gap_ticks = (XTime)(EMU_ACK_MIN_GAP_MS * 1000) * div;
        if (n >= 2000 && (XTime)(now - last_report) >= gap_ticks) {
            last_report = now;
            printf("EMU-ACK: <10us=%lu <50us=%lu <100us=%lu >=100us=%lu | max=%lluus (div=%lu)%s\n",
                   (unsigned long)h[0], (unsigned long)h[1], (unsigned long)h[2],
                   (unsigned long)h[3], (uint64_t)(max_ticks / div), (unsigned long)div,
                   ((uint64_t)(max_ticks / div) >= 100) ? "  <-- LONG" : "");
            n = 0; h[0]=h[1]=h[2]=h[3]=0; max_ticks = 0;
        }
    }
}
#endif

void write_rtg_register(uint32_t zaddr,uint32_t zdata);
uint32_t read_rtg_register(uint32_t zaddr);
void reset_run(int cpu_boot_mode,int counter, int counter_max,int long_int);
void reset_init(void);

SHARED *shared;
void init_shared(void)
{
   shared=(SHARED *)0xFFFF0000;
}

void other_tasks(void);
extern CONFIG config;
extern ENV_FILE_VARS env_file_vars_temp[9]; // really size 8
//extern int bm,sb,ar,cr,ks,ext_ks,*scsi_num;

int load_rom(void)
{
   //#define DUMP_ROM
#define MAP_ROM
#ifdef MAP_ROM
   static FIL fil;      /* File object */
   static FATFS fatfs;
   uint8_t *ROM=(uint8_t *)shared->load_rom_addr;
   TCHAR *Path = DEFAULT_ROOT;
   Xil_ExceptionDisable();
   int ret;

   retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      printf("Error opening SD media\nRetry in 5 seconds\n");
      usleep(5000000);
      goto retry;
   }
   char *kickstart_pointer=0;
   if(config.kickstart==0)
   {
      f_umount(Path);
      return(2);
   }
   if(config.kickstart<0 || config.kickstart>=KICK_MAX)
   {
      printf("Error: index %d -> kickstart is not loaded\n",config.kickstart);
      f_umount(Path);
      return(2);
   }
   kickstart_pointer=&config.kickstart_file[config.kickstart][0];
   if(config.kickstart!=0)
   {
      ret=f_open(&fil,kickstart_pointer, FA_OPEN_EXISTING | FA_READ);
      if(ret!=0)
      {
         printf("Error opening file \"%s\"\n",kickstart_pointer);
         f_umount(Path);
         return(2);
      }
      unsigned int NumBytesRead;
      int total_bytes_to_read=512*1024; // 512 KB
      total_bytes_to_read=f_size(&fil);
      if((total_bytes_to_read==512*1024) || (total_bytes_to_read==256*1024))
      {
         printf("ROM filesize %d bytes\n",total_bytes_to_read);
      }
      else
      {
         printf("ROM filesize %d is NOT 256KB or 512KB\n",total_bytes_to_read);
      }
      printf("Loading Kickstart at address: 0x%08lX length %d KB\n",(uint32_t)ROM,total_bytes_to_read/1024);
      printf("Reading %s file:\n[----------------]\n\033[F",kickstart_pointer);
#define BYTES_TO_READ 128
      for(int i=0,j=0,k=2;i<total_bytes_to_read;i+=BYTES_TO_READ,j+=BYTES_TO_READ)
      {
         if(j==(total_bytes_to_read/16))
         {
            j=0;
            printf("%.*s\n\033[F",(int)++k,"[================]");
         }
         f_read(&fil, ROM+i, BYTES_TO_READ,&NumBytesRead);
         if(NumBytesRead!=BYTES_TO_READ)
         {
            printf("\nError reading at file offset 0x%08x\nHALT!!!",i);
            f_umount(Path);
            return(2);
         }
      }
      f_close(&fil);
      printf("\nFile read OK\n");
   }
   else
   {
      f_umount(Path);
      return(2);
   }
   Xil_L1DCacheFlush();
   Xil_L2CacheFlush();
   f_umount(Path);
   //   while(1);
#endif
#ifdef DUMP_ROM
   char Filename[]=DEFAULT_ROOT "DiagROM11.rom";
   static FIL fil;      /* File object */
   static FATFS fatfs;
   TCHAR *Path = DEFAULT_ROOT;
   f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   //   f_open(&fil,Filename, FA_OPEN_ALWAYS | FA_READ);
   f_open(&fil,Filename, FA_OPEN_ALWAYS | FA_WRITE);
   //   f_lseek(&fil, 4);
   //   UINT NumBytesRead;
   UINT NumBytesWritten;
   printf("Dumping %s file:\n[----------]\n\033[F",Filename);
   for(int i=0,j=0,k=0;i<0x80000;i+=4,j+=4)
   {
      if(j==512*1024/10)
      {
         j=0;
         printf("%.*s\n\033[F",(int)++k,"[==========]");
      }
      uint32_t data=arm_read_amiga_map(i,LONG);
      uint8_t buff[4];
      buff[0]=(data>>24)&0xFF;
      buff[1]=(data>>16)&0xFF;
      buff[2]=(data>> 8)&0xFF;
      buff[3]=(data    )&0xFF;
      f_write(&fil, buff, 4,&NumBytesWritten);
   }
   f_close(&fil);
   f_umount(Path);
   printf("\nFile written OK\n");
   while(1);
#endif
#ifdef SERIAL_DUMP_ROM
   for(int i=0x00F80000-0x00F80000;i<0x01000000-0x00F80000;)
   {
      printf("%08lX: ",i);
      for(int j=0;j<8;j++,i+=4)
         printf("%08lX ",arm_read_amiga_map(i,LONG));
      printf("\n");
   }
   while(1);
#endif
   Xil_ExceptionEnable();
   return(1);
}
void dumphex(const char *label, const uint8_t *data, size_t size)
{
   printf("%s:\n", label);
   for (size_t i = 0; i < size; i++) {
      if (i % 16 == 0)
         printf("%08zx: ", i);
      printf("%02X ", data[i]);
      if ((i + 1) % 16 == 0 || i + 1 == size)
         printf("\n");
   }
}
int load_romext(void)
{
//#define DUMP_ROMEXT
#define MAP_ROMEXT
#ifdef MAP_ROMEXT
   static FIL fil;      /* File object */
   static FATFS fatfs;
   uint8_t *EXT_ROM=(uint8_t *)shared->load_ext_rom_addr;
   TCHAR *Path = DEFAULT_ROOT;
   Xil_ExceptionDisable();
   int ret;

   retry:
   ret=f_clk_mount(&fatfs, Path, 1); // 1 mount immediately
   if(ret!=0)
   {
      printf("Error opening SD media\nRetry in 5 seconds\n");
      usleep(5000000);
      goto retry;
   }
   char *ext_kickstart_pointer=0;
   if(config.ext_kickstart==0)
   {
      f_umount(Path);
      return(2);
   }
   if(config.ext_kickstart<0 || config.ext_kickstart>=KICK_MAX)
   {
      printf("Error: index %d -> extended kickstart is not loaded\n",config.kickstart);
      f_umount(Path);
      return(2);
   }
   ext_kickstart_pointer=&config.ext_kickstart_file[config.ext_kickstart][0];
   if(config.ext_kickstart!=0)
   {
      ret=f_open(&fil,ext_kickstart_pointer, FA_OPEN_EXISTING | FA_READ);
      if(ret!=0)
      {
         printf("Error opening file \"%s\"\n",ext_kickstart_pointer);
         f_umount(Path);
         return(2);
      }
      printf("Loading Extended Kickstart at address: 0x%08lX\n",(uint32_t)EXT_ROM);
      unsigned int NumBytesRead;
      unsigned int size=fil.obj.objsize;
      printf("Extended Kickstart file size: 0x%08lX\n",(uint32_t)size);
      f_read(&fil, EXT_ROM, size,&NumBytesRead);
      f_close(&fil);
      printf("File read OK\n");
   }
   Xil_L1DCacheFlush();
   Xil_L2CacheFlush();
   f_umount(Path);
//   while(1);
#endif
   Xil_ExceptionEnable();
   return(1);
}
int last_irq=-1;
#define IRQ_FIFO_MAX 100
int irq_fifo[IRQ_FIFO_MAX];
unsigned int irq_rd=0;
unsigned int irq_wr=0;
void cpu_emulator_reset(void)
{
//   mux.nbr_arm=0;
   CPLD_RESET_ARM(0);

   DiscreteSet(REG0, FPGA_RESET);
   usleep(1000);
   DiscreteClear(REG0, FPGA_RESET);
   usleep(1000);
   CPLD_RESET_ARM(1);
//   printf("Resetting...\n");
}

void hard_reboot(void)
{
   printf("[Core0] hard_reboot\n");
   usleep(10000);
   //   cpu_emulator_reset();
   CPLD_RESET_ARM(0);
#define PS_RST_CTRL_REG  (XPS_SYS_CTRL_BASEADDR + 0x200)
#define PS_RST_MASK      0x1  /**< PS software reset */
   Xil_Out32(PS_RST_CTRL_REG, PS_RST_MASK);
   usleep(100);
   Xil_Out32(PS_RST_CTRL_REG, PS_RST_MASK);
   XScuWdt_Config *config=XScuWdt_LookupConfig(XPAR_SCUWDT_0_DEVICE_ID);
   XScuWdt instance;
   XScuWdt_CfgInitialize(&instance,config,config->BaseAddr);
   XScuWdt_LoadWdt(&instance,0xFF);
   XScuWdt_Start(&instance);
   XScuWdt_SetWdMode(&instance);
   while(1);
}
extern int no_init;
#include "pt/pt.h"
int emulator_thread(struct pt *pt)
{
   PT_BEGIN(pt);

   while(1)
   {
      PT_WAIT_UNTIL(pt,shared->shared_data==1);
      shared->shared_data=0;
      if(shared->write_rtg==1)
      {
         uint32_t addr=shared->write_rtg_addr;
         uint32_t data=shared->write_rtg_data;
#ifdef PROFILE_EMU_ACK
         XTime _t0; XTime_GetTime(&_t0);
#endif
#ifdef PROFILE_HANDLER
         XTime _h0; XTime_GetTime(&_h0);
#endif
         write_rtg_register(addr,data);
#ifdef PROFILE_HANDLER
         { XTime _h1; XTime_GetTime(&_h1); ph_report(PH_RTG, _h1-_h0); }
#endif
         dsb();
         shared->write_rtg=0;
#ifdef PROFILE_EMU_ACK
         { XTime _t1; XTime_GetTime(&_t1);
           emu_ack_report(_t1 - _t0); }
#endif
      }
      else if(shared->read_rtg==1)
      {
         uint32_t addr=shared->read_rtg_addr;
         uint32_t data;
#ifdef PROFILE_HANDLER
         XTime _h0; XTime_GetTime(&_h0);
#endif
         data=read_rtg_register(addr);
#ifdef PROFILE_HANDLER
         { XTime _h1; XTime_GetTime(&_h1); ph_report(PH_RTG, _h1-_h0); }
#endif
         shared->read_rtg_data=data;
         dsb();
         shared->read_rtg=0;
      }
      else if(shared->write_scsi==1)
      {
         int type=shared->write_scsi_type;
         uint32_t addr=shared->write_scsi_addr;
         uint32_t data=shared->write_scsi_data;
#ifdef PROFILE_HANDLER
         XTime _h0; XTime_GetTime(&_h0);
#endif
         handle_piscsi_reg_write(addr,data,type);
#ifdef PROFILE_HANDLER
         { XTime _h1; XTime_GetTime(&_h1); ph_report(PH_SCSI, _h1-_h0); }
#endif
         dsb();
         shared->write_scsi=0;
//         shared->write_scsi_in_progress=1;
//         handle_piscsi_write(addr,data,type);
//         shared->write_scsi_in_progress=0;
//         shared->write_scsi=0;
      }
      else if(shared->read_scsi==1)
      {
         int type=shared->read_scsi_type;
         uint32_t addr=shared->read_scsi_addr;
#ifdef PROFILE_HANDLER
         XTime _h0; XTime_GetTime(&_h0);
#endif
         shared->read_scsi_data=handle_piscsi_read(addr,type);
#ifdef PROFILE_HANDLER
         { XTime _h1; XTime_GetTime(&_h1); ph_report(PH_SCSI, _h1-_h0); }
#endif
         dsb();
         shared->read_scsi=0;
      }
      else if(shared->write_floppy==1)
      {
         int type=shared->write_floppy_type;
         uint32_t addr=shared->write_floppy_addr;
         uint32_t data=shared->write_floppy_data;
         handle_pifloppy_reg_write(addr,data,type);
         dsb();
         shared->write_floppy=0;
      }
      else if(shared->read_floppy==1)
      {
         int type=shared->read_floppy_type;
         uint32_t addr=shared->read_floppy_addr;
         shared->read_floppy_data=handle_pifloppy_read(addr,type);
         dsb();
         shared->read_floppy=0;
      }
      else if(shared->reset_emulator==1)
      {
         /* TEMPORARY: count these and say what they cost. cpu_emulator_reset() pulls CPLD_RESET_ARM
          * down, which resets the whole PS - that is why a guest reset shows up as "reason 0x46
          * (POR)" at startup with no Core 0 crash line anywhere. If this counter climbs, the guest
          * is asking for resets and the loop is on its side, not ours. */
         {
            static uint32_t n_reset_req;
            printf("[Core0] RESET-REQ #%lu: CPLD_RESET_ARM down, the PS restarts from the top\n",
                   (unsigned long)++n_reset_req);
            usleep(20000);   /* let the line leave the UART before the reset follows it */
         }
         cpu_emulator_reset();
         dsb();
         shared->reset_emulator=0;
      }
      else if(shared->core0_hold==1)
      {
         shared->core0_hold_ack=1;
         do
         {
            usleep(1000);
         }while(shared->core0_hold==1);
         dsb();
         shared->core0_hold_ack=0;
      }
   }
   PT_END(pt);
}
extern volatile int read_reset;
int emulator_reset_thread(struct pt *pt)
{
   PT_BEGIN(pt);
   while(1)
   {
//      PT_WAIT_UNTIL(pt,read_reset);
//      PT_WAIT_UNTIL(pt,XGpioPs_ReadPin(&GpioPs, n040RSTI)==0);
      PT_WAIT_UNTIL(pt,(((*(volatile uint32_t*)(XPAR_PS7_GPIO_0_BASEADDR+XGPIOPS_DATA_RO_OFFSET))>>(n040RSTI))&1)==0);
      {
//         piscsi_shutdown();
         printf("[Core0] Reset active (DOWN)...\n");
         /* TEMPORARY: 20 ms so the line above actually leaves the UART before the ARM is pulled down.
          * The reset used to follow it by 1 ms and a console line takes ~2 ms at 115200, so the one
          * piece of evidence we need could die half-written. */
         usleep(20000);
         reset_init();
         CPLD_RESET_ARM(0);
         DiscreteSet(REG0, FPGA_RESET);
         usleep(1000);
         CPLD_RESET_ARM(1);
         DiscreteClear(REG0, FPGA_RESET);

         int reset_time_counter=0;
         int reset_time_counter_max=60*4; // 4 seconds
         int long_reset=0;
         while(XGpioPs_ReadPin(&GpioPs, n040RSTI)==0)
         {
            reset_run(env_file_vars_temp[preset_selected].boot_mode,reset_time_counter,reset_time_counter_max,long_reset);
            reset_time_counter++;
            if(reset_time_counter==60) // 60 -> 1 sec
               no_init=1;
            if(reset_time_counter==reset_time_counter_max) // 60 -> reset_run waits for vblank;
            {
               //               no_init=1;
               if(long_reset==0)
               {
                  long_reset=1;
                  reset_time_counter=0;
                  reset_time_counter_max=60*4; // 4 seconds
                  env_file_vars_temp[preset_selected].boot_mode++;
                  if(env_file_vars_temp[preset_selected].boot_mode>=BOOTMODE_NUM)
                     env_file_vars_temp[preset_selected].boot_mode=0;
                  write_env_files(&env_file_vars_temp[preset_selected]);
                  for(int i=0;i<env_file_vars_temp[preset_selected].boot_mode+1;i++)
                  {
                     DiscreteSet(REG0,FPGA_BP);
                     usleep(10000);
                     DiscreteClear(REG0,FPGA_BP);
                     usleep(100000);
                  }
               }
               else // long_reset==1
               {
                  //delete_env_files();
                  remove_preset_file();
                  for(int i=0;i<5+1;i++)
                  {
                     DiscreteSet(REG0,FPGA_BP); // beep
                     usleep(10000);
                     DiscreteClear(REG0,FPGA_BP);
                     usleep(100000);
                  }
                  DiscreteSet(REG0,FPGA_BP); // beep
                  usleep(30000);
                  DiscreteClear(REG0,FPGA_BP);
                  hard_reboot(); //
               }
            }
         }
         video_reset();
         audio_reset();
         ethernet_init();

         usleep(100000);
//         read_reset=0;

      }
   }
   PT_END(pt);
}

