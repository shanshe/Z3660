/*
 * rtg.c
 *
 *  Created on: 26 jun. 2022
 *      Author: shanshe
 */
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>

#include "z3660_rtg_lib/zzregs.h"
#include "main.h"
#include "memorymap.h"
#include "z3660_rtg_lib/gfx.h"
#include "z3660_rtg_lib/rtg_hal.h"
#include "xil_cache.h"   /* Xil_L1DCacheFlushRange / Xil_L2CacheFlushRange */
#include "z3660_rtg_lib/zz_video_modes.h"
#include "video.h"
#include "interrupt.h"
#include "ethernet.h"
#include "adc.h"
#include "ax.h"
#include "math.h"
#include "config_file.h"
#include "scsi/scsi.h"
#include "floppy/floppy.h"
#include "ltc2990/ltc2990.h"
#include "config_clk.h"
#include "debug_console.h"
#include "z3660_rtg_lib/str_zzregs.h"
#include "lwip.h"
#include "ARM_ztop/slider.h"
#include "usb.h"
#include "z3660_debug_arm.h"
#include "usb/ehci.h"
#include "pt/pt.h"

/* --- PROFILE_ACK_REQUEST -----------------------------------------------
 * Diagnostic: times the READ_WRITE_ACK handshake and prints a line on the
 * serial console for every ack that takes longer than 100 us, split into
 * SetAck / ReadReg / ClearAck. Used to measure the real cost of the bus stall
 * the 68k suffers on every register access (rtg_thread below).
 *
 * It is off by default and ONLY adds printf output: it does not change any
 * behaviour. To measure, uncomment the define below and rebuild:
 *     make -C Z3660
 * See NOTES_blocking_regs.md. */
#define PROFILE_ACK_REQUEST // suggested by A4000Rebirth
#ifdef PROFILE_ACK_REQUEST
/* Defined in main.c; returns the CPU clock in Hz. Used to convert XTime ticks
 * to microseconds (XTime counts at half the CPU clock). */
uint32_t get_current_cpu_frequency(void);
#endif

#include "mpg/z3660_mpeg_handler.h"
#include "z3_map.h"
#include "mpg/libmpeg_arm/mpeg2dec_arm_comm_arm.h"
#include "xtime_l.h"
#include "usb_proxy.h"
#include "rtg_services_fw.h"
#include "z3660_rtg_lib/rtg_reg_dispatch.h"

/* PROFILE_HANDLER: times the register handler itself (not the ACK handshake).
 * This TU owns the implementation (PH_IMPL) so the counters and ph_report have
 * a single definition shared with cpu_emulator.c and the audio DSP hook.
 * See profile_handler.h and NOTES_blocking_regs.md. */
#define PH_TYPE XTime
#define PH_IMPL
#include "profile_handler.h"

extern arm_decoder_shared_arm_t *bridge_state_arm;
extern uint32_t fifo_read_index;
extern uint32_t fifo_write_index;

extern uint32_t mpeg_param_registers[5];
#define debug_printf(...) do{if(debug_console.debug_rtg) printf(__VA_ARGS__);}while(0)

typedef enum {
   MA_DECODE_INIT,
   MA_DECODE_RUN,
   MA_DECODE_CLEAR_FIFO,
   MA_DECODE_INIT_FIFO,
   MA_DECODE_NUM_PAPARAMS
} MA_DECODE_COMMAND;
/*
static const char ma_decode_command_str[MA_DECODE_NUM_PAPARAMS][30]={
      "MA_DECODE_INIT",
      "MA_DECODE_RUN",
      "MA_DECODE_CLEAR_FIFO",
      "MA_DECODE_INIT_FIFO",
};
*/
int delete_selected_preset(void);
int cached_videomode=-1;
int cached_colormode=-1;
int cached_scalemode=-1;

extern int overlay_is_enabled;
extern int16_t overlay_x;
extern int16_t overlay_y;
extern int16_t overlay_w;
extern int16_t overlay_h;
void enable_overlay(void);
void disable_overlay(void);

extern DEBUG_CONSOLE debug_console;
void DEBUG_AUDIO(const char *format, ...)
{
   if(debug_console.debug_audio==0)
      return;
   va_list args;
   va_start(args, format);
   vprintf(format,args);
   va_end(args);
}

#define inline

uint32_t cur_mem_offset = 0x03500000;
typedef struct {
   uint32_t Core_temp;
   uint32_t Aux_volt;
   uint32_t Core_volt;
   uint32_t LTC_temp;
   uint32_t LTC_3V3;
   uint32_t LTC_5V;
   uint32_t LTC_060_temp;
   uint32_t LTC_VCC;
} Measures;
Measures measures;

//#define XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_VIDEO_VIDEO_FORMATTER_0_BASEADDR 0x78C20000
#define VIDEO_FORMATTER_BASEADDR XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_VIDEO_VIDEO_FORMATTER_0_BASEADDR
void write_rtg_register(uint32_t zaddr,uint32_t zdata);
uint32_t read_rtg_register(uint32_t zaddr);
extern uint32_t revision_alfa;
uint32_t gpio=0;
uint16_t ack_request=0;
volatile uint32_t custom_vmode_param=0;
volatile uint32_t custom_video_mode=ZZVMODE_CUSTOM;
ENV_FILE_VARS env_file_vars_temp[9]; // really size 8
int preset_selected=-1;
//int bm=0,sb=0,ar=0,cr=0,ks=0,ext_ks=0;
void hard_reboot(void);

// ethernet state
uint32_t ethernet_send_result = 0;
uint32_t eth_backlog_nag_counter=0;
int interrupt_enabled_ethernet = 0;
uint32_t last_interrupt=-1;
uint32_t current_interrupt=0;
// audio state (ZZ9000AX)
int audio_buffer_collision = 0;
uint32_t audio_scale = 48000/50;
uint32_t audio_offset = 0;
int interrupt_enabled_audio = 0;
int interrupt_enabled_audio_fake = 0;
// audio parameters (buffer locations)

uint32_t audio_params[ZZ_NUM_AUDIO_PARAMS];
int audio_param = 0; // selected parameter
int audio_request_init = 0;

// decoder parameters (mp3 etc)
#define ZZ_NUM_DECODER_PARAMS 4
uint32_t decoder_params[ZZ_NUM_DECODER_PARAMS];
int decoder_param = 0; // selected parameter
int decoder_bytes_decoded = 0;
int max_samples = 0;
int frfb=0;

// blitter etc
uint16_t rect_x1 = 0;
uint16_t rect_x2 = 0;
uint16_t rect_x3 = 0;
uint16_t rect_y1 = 0;
uint16_t rect_y2 = 0;
uint16_t rect_y3 = 0;
uint16_t blitter_user1 = 0;
uint16_t blitter_user2 = 0;
uint16_t blitter_user3 = 0;
uint16_t blitter_user4 = 0;
uint16_t blitter_src_pitch = 0;
uint16_t blitter_dst_pitch = 0;
uint32_t rect_rgb = 0;
uint32_t rect_rgb2 = 0;
uint32_t debug_lowlevel = 0;
uint16_t original_w = 0;
uint16_t original_h = 0;

uint32_t blitter_src_offset = 0;
uint32_t blitter_dst_offset = 0;
uint32_t blitter_colormode = MNTVA_COLOR_32BIT;
uint32_t blitter_colormode_hibyte = 0;
inline void video_formatter_valign(void) {
   // vertical alignment
   Xil_Out32(VIDEO_FORMATTER_BASEADDR+(MNTVF_OP_VSYNC<<2),0); // OP_VSYNC
}

#define VF_DLY ;

inline void video_formatter_write(uint32_t data, uint16_t op) {
   Xil_Out32(VIDEO_FORMATTER_BASEADDR+(op<<2),data);
}
inline uint32_t video_formatter_read(uint16_t op)
{
   return (Xil_In32(VIDEO_FORMATTER_BASEADDR+(op<<2)));
}

inline void set_palette(uint32_t zdata,uint16_t op_palette)
{
/*
   uint32_t data;
   uint8_t idx;
   idx=(uint8_t)((zdata>>24)&0xFF);
   data=zdata&0x00FFFFFF;
   printf("set_palette(%d) idx=%d color=%08lx\n",op_palette==19,idx,data);
*/
   Xil_ExceptionDisable();
   video_formatter_write(zdata, op_palette);
   Xil_ExceptionEnable();
}
void read_preset_name(void)
{
   if(preset_selected>=0 && preset_selected<=7)
   {
      uint32_t name_ptr = rtg_reg_get_preset_name_ptr();
      if(name_ptr != 0 && name_ptr >= 0x08000000 && name_ptr <= 0x20000000)
      {
         /* The Amiga sends the ADDRESS of the name: the SEL_*_TXT windows are
          * read-only from its side (the firmware serves them), so a strcpy
          * there never reached us. Copy straight out of Amiga memory, as the
          * debug channel does. */
         strncpy(env_file_vars_temp[preset_selected].preset_name,(char*)name_ptr,SEL_TXT_MAX-1);
         env_file_vars_temp[preset_selected].preset_name[SEL_TXT_MAX-1]=0;
      }
      else
      {
         int j=0;
         char c=-1;
         /* Legacy path: bounded copy of the SEL_PRESET_TXT window. */
         while(c!=0 && j<SEL_TXT_MAX-1)
         {
            c=*(char*)(RTG_BASE+REG_ZZ_SEL_PRESET_TXT+j);
            env_file_vars_temp[preset_selected].preset_name[j]=c;
            j++;
         }
         env_file_vars_temp[preset_selected].preset_name[j]=0;
      }
   }
   printf("Apply PRESET %d name %s\n",preset_selected,env_file_vars_temp[preset_selected].preset_name);
}
ZZ_VIDEO_STATE* video_state;
void rtg_init(void)
{
   printf("RTG init...\n");
   /* Register the hardware services table in the library (dispatcher). */
   rtg_services_fw_register();
   video_state->framebuffer_pan_offset=0;

   ethernet_send_result = 0;
   frfb=0;
   eth_backlog_nag_counter = 0;
   interrupt_enabled_ethernet=0;
   interrupt_enabled_audio=0;

   amiga_interrupt_clear(0xFFFFFFFF);
   audio_set_tx_buffer((uint8_t*)(AUDIO_TX_BUFFER_ADDRESS));
/*
   int16_t* adata = (int16_t *)(((void*)AUDIO_TX_BUFFER_ADDRESS));
   memset((void*)AUDIO_TX_BUFFER_ADDRESS, 0, AUDIO_TX_BUFFER_SIZE);
   float f=1;
   for(int i=0;i<AUDIO_TX_BUFFER_SIZE/2;i++)
   {
      adata[i] = (sin((float)i/200.0)*65536)*f;
      f-=0.0001;
   }
*/
   audio_adau_set_lpf_params(23900);
   for(int i=0;i<10;i++)
      audio_adau_set_eq_gain(i,50);

   *(uint32_t *)(RTG_BASE+REG_ZZ_SEL_KS_TXT)=0;
   *(uint32_t *)(RTG_BASE+REG_ZZ_SEL_SCSI_TXT)=0;
   *(uint32_t *)(RTG_BASE+REG_ZZ_SEL_ADF_TXT)=0;
   *(uint32_t *)(RTG_BASE+REG_ZZ_SEL_PRESET_TXT)=0;
      
   // Initialize MPEG handler system
//   printf("Initializing Z3660 MPEG handler...\n");
   z3660_mpeg_handler_init();
}
uint32_t op_data=0;

uint32_t eth_backlog_nag_counter_max=ETH_BACKLOG_NAG_COUNTER_MAX_060;
#ifdef CPU_EMULATOR
#define IDLE_TASK_COUNT_MAX 300000
#else
#define IDLE_TASK_COUNT_MAX 3000000
#endif
int idle_task_count_max=IDLE_TASK_COUNT_MAX;
long int task_counter=0;
#include "../pt/pt.h"
extern uint32_t ticks;
uint32_t last_ticks=-1;
void load_preset_to_config(void)
{
   if(preset_selected>0 && preset_selected<=7)
   {
      temp_config.boot_mode=env_file_vars_temp[preset_selected].boot_mode;
      temp_config.scsiboot=env_file_vars_temp[preset_selected].scsiboot;
      temp_config.autoconfig_ram=env_file_vars_temp[preset_selected].autoconfig_ram;
      temp_config.autoconfig_rtg=env_file_vars_temp[preset_selected].autoconfig_rtg;
      temp_config.enable_test=env_file_vars_temp[preset_selected].enable_test;
      temp_config.cpu_ram=env_file_vars_temp[preset_selected].cpu_ram;
      temp_config.mount_sd_0x76=env_file_vars_temp[preset_selected].mount_sd_0x76;
      temp_config.mount_sd_root=env_file_vars_temp[preset_selected].mount_sd_root;
      temp_config.cpufreq=env_file_vars_temp[preset_selected].cpufreq;
      temp_config.kickstart=env_file_vars_temp[preset_selected].kickstart;
      temp_config.ext_kickstart=env_file_vars_temp[preset_selected].ext_kickstart;
      temp_config.bootscreen_resolution=env_file_vars_temp[preset_selected].bootscreen_resolution;
      temp_config.arm_frequency=env_file_vars_temp[preset_selected].arm_frequency;
      temp_config.doubled_cursor=env_file_vars_temp[preset_selected].doubled_cursor;
      for(int i=0;i<7;i++)
      {
         temp_config.scsi_num[i]=env_file_vars_temp[preset_selected].scsi_num[i];
      }
      for(int i=0;i<8;i++)
      {
         temp_config.adf_num[i]=env_file_vars_temp[preset_selected].adf_num[i];
      }
      for(int i=0;i<6;i++)
         temp_config.mac_address[i]=env_file_vars_temp[preset_selected].mac_address[i];

      temp_config.bp_ton=env_file_vars_temp[preset_selected].bp_ton;
      temp_config.bp_toff=env_file_vars_temp[preset_selected].bp_toff;
      temp_config.monitor_switch=env_file_vars_temp[preset_selected].monitor_switch;
   }
   else
   {
      memcpy(&temp_config,&default_config,sizeof(CONFIG));
   }
}

int interrupt_thread(struct pt *pt)
{
   PT_BEGIN(pt);
   while(1)
   {
      PT_WAIT_UNTIL(pt,last_interrupt!=(current_interrupt=amiga_interrupt_get()));
      last_interrupt=current_interrupt;
      *((uint32_t *)(RTG_BASE+REG_ZZ_INT_STATUS))=swap32(current_interrupt);
      //      Xil_DCacheFlushRange(RTG_BASE+REG_ZZ_INT_STATUS,4);
   }
   PT_END(pt);
}
int ethernet_thread(struct pt *pt)
//void rtg_loop(void)
{
   PT_BEGIN(pt);
   while(1)
   {
      if(interrupt_enabled_ethernet && ethernet_get_backlog()>0)
      {
         eth_backlog_nag_counter++;
      }
         // check for queued up ethernet frames and interrupt amiga
      PT_WAIT_UNTIL(pt,eth_backlog_nag_counter > eth_backlog_nag_counter_max);
      eth_backlog_nag_counter = 0;
//               if((amiga_interrupt_get()&AMIGA_INTERRUPT_ETH)==0)
//               {
      amiga_interrupt_set(AMIGA_INTERRUPT_ETH);
//               }
//            }
//         }
//         else if(ethernet_backlog == 0)
//         {
//            if((amiga_interrupt_get()&AMIGA_INTERRUPT_ETH)!=0)
//               amiga_interrupt_clear(AMIGA_INTERRUPT_ETH);
//         }
//      }

   }
   PT_END(pt);

}
extern int usb_read_pending;
extern int usb_write_pending;
extern int usb_proxy_pending;
extern int usb_proxy_status;
extern uint16_t usb_status;
extern uint32_t usb_read_write_num_blocks;

int usb_thread(struct pt *pt)
{
   PT_BEGIN(pt);
   while(1)
   {
      PT_WAIT_UNTIL(pt,usb_proxy_pending);

      if (usb_proxy_pending) {
//         Xil_L1DCacheFlush();
         volatile struct ZZUSBCommand *proxy_cmd =
            (volatile struct ZZUSBCommand *)USB_DATA_ADDRESS;
         uint8_t *proxy_data = (uint8_t *)USB_DATA_ADDRESS + ZZUSB_DATA_OFFSET;
//         u32 proxy_buf_size = 24576;
         usb_proxy_pending = 0;
//         Xil_DCacheInvalidateRange((u32)proxy_cmd, proxy_buf_size);
//         __asm__ __volatile__("dsb" ::: "memory");

         uint16_t result = usb_proxy_handle_command(proxy_cmd, proxy_data);
// We don't need this because we have this zone covered by MMU with NOCACHE
//         Xil_DCacheFlushRange((u32)proxy_data, proxy_buf_size - ZZUSB_DATA_OFFSET);
//         __asm__ __volatile__("dsb" ::: "memory");
//         Xil_DCacheFlushRange((u32)proxy_cmd + 16, 8);
//         __asm__ __volatile__("dsb" ::: "memory");

         put_be16(proxy_cmd->status, result);
//         Xil_DCacheFlushRange((u32)proxy_cmd, 32);
//         __asm__ __volatile__("dsb" ::: "memory");

         usb_proxy_status = 0;
      }

   }
   PT_END(pt);
      // CRITICAL: Process pending ASYNC USB interrupt requests
   // This checks for ASYNC requests waiting for data and completes them when ready

}

void other_tasks(void)
{
   static int idle_task_count=0;
#if 0
   static int usb_check_count=0;
   static int usb_status_check_count=0;
   // Check USB interrupt status every 5000 calls (less frequent than missed interrupt check)
   if(++usb_status_check_count > 5000) {
      usb_status_check_count = 0;
//      check_usb_interrupt_status("Periodic check in other_tasks");
   }

   // Check for missed USB interrupts every 50000 calls (greatly reduced frequency)
   if(++usb_check_count > 5000) {
      usb_check_count = 0;
      
      // Check if USB is initialized and online
      extern int z3660_usb_is_offline(void);
      if (!z3660_usb_is_offline()) {
         // Check EHCI registers for pending interrupts
         extern struct ehci_ctrl ehcic[];
         struct ehci_ctrl *ehci_ctrl = &ehcic[0];
         if (ehci_ctrl && ehci_ctrl->hcor) {
            uint32_t usbsts = ehci_readl(&ehci_ctrl->hcor->or_usbsts);
            uint32_t usbintr = ehci_readl(&ehci_ctrl->hcor->or_usbintr);
            uint32_t pending = usbsts & usbintr;
            
            if (pending) {
               static int missed_count = 0;
               printf("[USB CHECK] *** MISSED USB INTERRUPT DETECTED! #%d ***\n", ++missed_count);
               printf("[USB CHECK] USBSTS=0x%08lx USBINTR=0x%08lx PENDING=0x%08lx\n",
                      (unsigned long)usbsts, (unsigned long)usbintr, (unsigned long)pending);
               
               // Manually call the USB ISR to handle the missed interrupt
               printf("[USB CHECK] Manually calling isr_usb to handle missed interrupt...\n");
               extern void isr_usb(void *dummy);
               isr_usb(NULL);
            }
         }
      }
   }
#endif

   // Temporary: Process MPEG progressive decoding to diagnose interrupt system
//   static int debug_call_count = 0;
//   debug_call_count++;
//   if (debug_call_count % 2 == 0)
   {
//      printf("[RTG DEBUG] Calling pl_mpeg_arm_decode_progressive #%d\n", debug_call_count);
      int pl_mpeg_arm_decode_progressive(void);
      pl_mpeg_arm_decode_progressive();
   }

   if(idle_task_count++> idle_task_count_max)
   {
      idle_task_count=0;
      ethernet_task();
   }

   if(audio_request_init) {
      audio_debug_timer(0);
      audio_silence();
      audio_init_i2s();
      audio_request_init = 0;
      audio_debug_timer(1);
   }

   if(interrupt_enabled_ethernet && ethernet_get_backlog()>0)
   {
      eth_backlog_nag_counter++;
   }

}
#define WAIT_COUNTER PT_WAIT_UNTIL(pt,task_counter>=10000000);task_counter=0
inline float __fsat(float X,float XMAX, float XMIN)
{
   if(X<XMIN)X=XMIN;
   else if(X>XMAX) X=XMAX;
   return(X);
}
int measures_thread(struct pt *pt)
{
   PT_BEGIN(pt);
   while(1)
   {
      static float value3=0;
      WAIT_COUNTER;
      measures.Core_temp=(uint32_t)(xadc_get_temperature()*10.0);
      PT_WAIT_UNTIL(pt,iic_write_ltc2990(LTC_TRIGGER_REG,0)); // any value trigger a conversion
      float value=xadc_get_aux_voltage();
      value=__fsat(value,200,0);
      measures.Aux_volt=(uint32_t)(value*100.0);
      WAIT_COUNTER;
      value=xadc_get_int_voltage();
      value=__fsat(value,200,0);
      measures.Core_volt=(uint32_t)(value*100.0);
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_TINT_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x1F)<<8) | ReadBuffer_ltc2990[1];
         value=data_in*0.0625;
         value=__fsat(value,200,0);
         measures.LTC_temp=(uint32_t)(value*100.0);

      }
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_V1_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x7F)<<8) | ReadBuffer_ltc2990[1];
         value=data_in*(305.8e-6)*10.;
         value=__fsat(value,200,0);
         measures.LTC_3V3=(uint32_t)(value*100.0);
      }
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_V2_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x7F)<<8) | ReadBuffer_ltc2990[1];
         value=data_in*(305.8e-6)*10.;
         value=__fsat(value,200,0);
         measures.LTC_5V=(uint32_t)(value*100.0);
      }
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_V3_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x7F)<<8) | ReadBuffer_ltc2990[1];
         value3=data_in*(305.8e-6);
      }
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_V4_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x7F)<<8) | ReadBuffer_ltc2990[1];
         float value4=data_in*(305.8e-6)*10.;
         // resistor calculation
         value=value3/(value4-value3)*9000.;
         float real_resistor_calibrated=config.resistor*9000/(9000-config.resistor);
         float offset=real_resistor_calibrated*((float)(1./2.8))-config.temperature;
         value=value*((float)(1./2.8))-offset;
         if(value>10000) value=0; // higher values overflow
         value=__fsat(value,200,0);
         measures.LTC_060_temp=(uint32_t)(value*100.);
      }
      WAIT_COUNTER;
      PT_WAIT_UNTIL(pt,iic_read_ltc2990(LTC_VCC_MSB));
      {
         int data_in = ((ReadBuffer_ltc2990[0]&0x7F)<<8) | ReadBuffer_ltc2990[1];
         value=(2.5+data_in*305.18e-6);
         value=__fsat(value,200,0);
         measures.LTC_VCC=(uint32_t)(value*100.0);
      }
   }
   PT_END(pt);
}
int rtg_thread(struct pt *pt)
//void rtg_loop(void)
{
   PT_BEGIN(pt);
   while(1)
   {

      PT_WAIT_UNTIL(pt,((gpio=read_reg_s01(REG1))&0xC0000000)!=0);
      if((gpio&0x80000000)!=0) //write
      {
         if((gpio&0xF80000)==0xF80000)
         {
            //write to ROM!!!!
            uint32_t *address=(uint32_t *)(gpio&0xFFFFFC);
            printf("Write ROM 0x%08lX gpio 0x%08lX\n",(uint32_t)address,gpio);
         }
         else
         {
            uint32_t *address=(uint32_t *)((gpio&0x1FFFFF) + RTG_BASE);
            uint32_t zaddr=gpio&0x1FFFFF;
            uint32_t zdata=0;
            if(zaddr>=0x1000 && zaddr<0x2000) // Test area
            {
               zdata=swap32(*address);
               printf("gpio 0x%08lX write to test area 0x%08lX 0x%08lX\n",gpio,zaddr,zdata);
            }
            else if(zaddr<0x2000)
            {
               /* The value must come from REG4 (published by the FPGA together with the event),
                * not from DDR: the FPGA AXI write of this same value is not visible yet when
                * this event is seen, so re-reading *address can fetch the previous register
                * value. See NOTES_blocking_regs.md / PR "write landed at the previous request's
                * position". The FPGA stores D040 byte-swapped (BS), so swap32 recovers the
                * 68k's big-endian value exactly as *address used to. */
               zdata=swap32(read_reg_s01(REG4));
               int add_bits=gpio&0x3;
               if(add_bits && zaddr<0x700 && zaddr>=0x800)
                  printf("write RTG regs add 0x%08lX\n",zaddr);
#ifdef PROFILE_HANDLER
               { XTime _ph0; XTime_GetTime(&_ph0);
                 write_rtg_register(zaddr,zdata);
                 { XTime _ph1; XTime_GetTime(&_ph1); ph_report(PH_RTG, _ph1-_ph0); } }
#else
               write_rtg_register(zaddr,zdata);
#endif
            }
            else
            {
#define SCSI_ADDR_MAX 0x6000 //0x80000 //0x6000
               if(zaddr<SCSI_ADDR_MAX)
               {
                  int add_bits=gpio&0x3;
                  if(add_bits)
                     printf("write SCSI add 0x%08lX\n",zaddr);
                  zaddr-=0x2000;
                  int type=OP_TYPE_BYTE;
                  if(((gpio&0x30000000)==0x00000000)  //long
                        ||((gpio&0x30000000)==0x30000000)) //line
                  {
                     type=OP_TYPE_LONGWORD;
                     zdata=swap32(read_reg_s01(REG4)); // published by the FPGA, ordered with the event
                  }
                  else if((gpio&0x30000000)==0x20000000) //word
                  {
                     type=OP_TYPE_WORD;
                     zdata=swap16(*(uint16_t*)address);
                     /* REG4 carries byte-swapped D040, whose valid half depends on the 68k's
                      * access alignment, so only the longword path uses it. Flag it: the
                      * driver is expected to do 32-bit register writes. */
                     printf("WARN unaligned WORD write to reg 0x%08lX (gpio 0x%08lX, DDR 0x%04lX, REG4 0x%08lX)\n",
                            zaddr,gpio,zdata,read_reg_s01(REG4));
                  }
                  else // byte
                  {
                     zdata=*(uint8_t*)address;
                     printf("WARN unaligned BYTE write to reg 0x%08lX (gpio 0x%08lX, DDR 0x%02lX, REG4 0x%08lX)\n",
                            zaddr,gpio,zdata,read_reg_s01(REG4));
                  }
//                  printf("writex address 0x%08lX\n",zaddr);
#ifdef PROFILE_HANDLER
                  XTime _ph0; XTime_GetTime(&_ph0);
#endif
                  /* The register map is long-aligned: the low two bits of the
                   * bus address are LANE SELECT, not part of the register number.
                   *
                   * A 68k write that should be a long can arrive here as a word or
                   * a byte access (the same thing that produced "0xA7" where
                   * STATUS at 0xA4 was meant on the SCSI read path). Left raw, the
                   * switch below compares 0x48E or 0x48F against cases spelled
                   * 0x48C, 0x49C, ... and matches NONE of them, so the write is
                   * silently dropped.
                   *
                   * The emulator already does this - main.cpp:390 normalises with
                   * & 0xFFFC before its switch, and that is why the same driver
                   * works there. The 060 path never did. The SCSI READ path in
                   * this same file does mask (handle_piscsi_read(zaddr & 0x1FFFFC,
                   * 2)); only the write side was left unmasked.
                   *
                   * Mask to the register, and remember the lane bits separately so
                   * a genuinely misaligned access can still be flagged. */
                  uint32_t lane = zaddr & 0x3;
                  zaddr &= 0x1FFFFC;
                  if(lane)
                     printf("WARN unaligned write, lane %lu, reg 0x%08lX (gpio 0x%08lX)\n",
                            (unsigned long)lane, zaddr, gpio);
                  if(zaddr<0x400 || zaddr>=0x600)
                     handle_piscsi_reg_write(zaddr, zdata, type);
                  else
                     handle_pifloppy_reg_write(zaddr, zdata, type);
#ifdef PROFILE_HANDLER
                  { XTime _ph1; XTime_GetTime(&_ph1);
                    ph_report((zaddr<0x400 || zaddr>=0x600) ? PH_SCSI : PH_FLOPPY, _ph1-_ph0); }
#endif
               }
#define SCSI_ROM_MAX (SCSI_NO_DMA_ADDRESS-rtg_base)
               else if(zaddr>=SCSI_ROM_MAX)
               {
                  int add_bits=gpio&0x3;
                  if(add_bits)
                     printf("write SCSI add 0x%08lX\n",zaddr);
                  //                  printf("Write to zaddr= 0x%08lX\n",zaddr);
                  zdata=swap32(*address);
               }
               else
               {
                  printf("write SCSI ROM add 0x%08lX\n",zaddr);
               }
            }
         }
         ack_request=1;
      }
      else if((gpio&0x40000000)!=0) //read
      {
         if((gpio&0xF80000)==0xF80000)
         {
            uint32_t *address=(uint32_t *)(gpio&0xFFFFFC);
            uint32_t zdata=swap32(*address);
            write_reg_s01(REG5,zdata);
         }
         else
         {
            uint32_t zaddr=gpio&0x1FFFFF;
            uint32_t zdata=0;
            if((zaddr>=0x1000 && zaddr<0x2000)) // Test area
            {
//               return(zdata);
               if((gpio&0x30000000)==0) // long read
               {
                  zdata=swap32(*(uint32_t *)(RTG_BASE+(zaddr&0xFFFC)));
                  write_reg_s01(REG5,zdata);
                  printf("gpio 0x%08lX read from test area 0x%08lX 0x%08lX 0x%08lX\n",gpio,zaddr,zdata,read_reg_s01(REG5));
               }
               else if((gpio&0x30000000)==0x20000000) // word read
               {
                  zdata=swap16(*(uint16_t *)(RTG_BASE+zaddr));
                  write_reg_s01(REG5,((zdata&0xFFFF)<<16)|(zdata&0xFFFF));
                  printf("gpio 0x%08lX read from test area 0x%08lX 0x%08lX\n",gpio,zaddr,zdata);
               }
               else if((gpio&0x30000000)==0x10000000) // byte read
               {
                  zdata=*(uint8_t *)(RTG_BASE+zaddr);
                  write_reg_s01(REG5,((zdata&0xFF)<<24)|((zdata&0xFF)<<16)|((zdata&0xFF)<<8)|(zdata&0xFF));
                  printf("gpio 0x%08lX read from test area 0x%08lX 0x%08lX\n",gpio,zaddr,zdata);
               }
               else
               {
                  zdata=swap32(*(uint32_t *)(RTG_BASE+zaddr));
                  write_reg_s01(REG5,zdata);
                  printf("gpio 0x%08lX read from test area 0x%08lX 0x%08lX\n",gpio,zaddr,zdata);
               }
            }
            else if(zaddr<0x2000)
            {
#ifdef PROFILE_HANDLER
               XTime _ph0; XTime_GetTime(&_ph0);
#endif
               zdata=read_rtg_register(zaddr);
#ifdef PROFILE_HANDLER
               { XTime _ph1; XTime_GetTime(&_ph1); ph_report(PH_RTG, _ph1-_ph0); }
#endif
//               zdata=swap32(*address);
/*
               int add_bits=gpio&0x3;
               if(add_bits)
                  printf("read RTG add 0x%08lX\n",zaddr);
*/
               write_reg_s01(REG5,zdata);
            }
            else
            {
               if(zaddr<SCSI_ADDR_MAX)
               {
                  zaddr-=0x2000;
                  /* The register map is long-aligned: the low two bits of the
                   * offset are bus lane select, not part of the register
                   * number. The firmware masks them (hence the & below), but a
                   * real 060 should never produce them: it emits aligned long
                   * cycles. Warn if it ever does, so a desync between driver
                   * and firmware cannot hide here the way 0xA7 (STATUS lane 3)
                   * hid in the emulator until the enum was fixed. */
                  if(zaddr & 0x3)
                  {
                     /* Not an error, and no longer worth a line per hit.
                      *
                      * The register map is long-aligned: the low two bits are bus
                      * lane select, not part of the register number, and the mask
                      * a few lines below normalises them. Registers with no
                      * cache-maintenance case land here by design - e.g.
                      * PISCSI_CMD_STATUS = 0xA4, which the v1.6 driver reads after
                      * every data command, and which the bus can hand over as
                      * 0xA7 (byte access, lane 3).
                      *
                      * This warning did its job: it made visible on the 060 a
                      * divergence that the mask used to hide. It has been seen
                      * (0xA7 shows up here too). Now it becomes the same silent
                      * counter the EMU path uses (Z3660_emu/src/main.cpp,
                      * read_scsi_register): speaks the first time and then every
                      * 10000, so a genuinely unknown register can still be spotted
                      * without flooding the console on every SCSI command. */
                     static uint32_t unaligned_hits = 0;
                     if(++unaligned_hits == 1 || (unaligned_hits % 10000) == 0)
                        printf("WARN unaligned SCSI read: %lu lane-normalised (last 0x%08lX)\n",
                               (unsigned long)unaligned_hits, zaddr);
                  }
#ifdef PROFILE_HANDLER
                  XTime _ph0; XTime_GetTime(&_ph0);
#endif
                  if(zaddr<0x400 || zaddr>=0x600)
                     zdata=handle_piscsi_read(zaddr&0x1FFFFC, 2);
                  else
                     zdata=handle_pifloppy_read(zaddr&0x1FFFFC, 2);
#ifdef PROFILE_HANDLER
                  { XTime _ph1; XTime_GetTime(&_ph1);
                    ph_report((zaddr<0x400 || zaddr>=0x600) ? PH_SCSI : PH_FLOPPY, _ph1-_ph0); }
#endif
                  write_reg_s01(REG5,zdata);
               }
               else
               {
/*
                  int size_bits=(gpio>>28)&0x3;
                  int add_bits=gpio&0x3;
                  if(add_bits)
                     printf("read add 0x%08lX\n",zaddr);
*/
                  zdata=swap32(*((uint32_t *)(RTG_BASE+(zaddr&0x1FFFFC))));
                  write_reg_s01(REG5,zdata);
               }
            }
         }
         dsb();
         ack_request=1;
      }

#ifdef PROFILE_ACK_REQUEST
      if(ack_request==1)
      {
   XTime start, end, t1, t2;
   uint32_t cnt = 0;
   XTime_GetTime(&start);
#endif
//         DiscreteSet(REG0,READ_WRITE_ACK);
         int32_t rw_no_ack_cached=read_reg_s01(REG0);
         int32_t rw_ack_cached=rw_no_ack_cached|READ_WRITE_ACK;
         dsb();
         write_reg_s01(REG0,rw_ack_cached);
         dsb();
#ifdef PROFILE_ACK_REQUEST
   XTime_GetTime(&t1);
#endif
         while(read_reg_s01(REG1)!=0)
         {
//            DiscreteClear(REG0,READ_WRITE_ACK);
//            DiscreteSet(REG0,READ_WRITE_ACK);
            dsb();
            write_reg_s01(REG0,rw_no_ack_cached);
            dsb();
            write_reg_s01(REG0,rw_ack_cached);
            dsb();
#ifdef PROFILE_ACK_REQUEST
            cnt++;
#endif
         }
#ifdef PROFILE_ACK_REQUEST
         XTime_GetTime(&t2);
#endif
//         DiscreteClear(REG0,READ_WRITE_ACK);
         write_reg_s01(REG0,rw_no_ack_cached);
         dsb();
         ack_request=0;
#ifdef PROFILE_ACK_REQUEST
         XTime_GetTime(&end);
         /* XTime counts at half the CPU clock. The old divisor assumed 1100MHz
          * (fixed 550), which over-reports by ~1.65x on a 667MHz part and made
          * the >100us threshold effectively >165us. Use the real frequency. */
         uint32_t us_per_tick_div = (get_current_cpu_frequency() / 2000000);
         if (us_per_tick_div == 0) us_per_tick_div = 333;
         XTime d  = (end - start) / us_per_tick_div;
         XTime d1 = (t1 - start) / us_per_tick_div;
         XTime d2 = (t2 - t1)    / us_per_tick_div;
         XTime d3 = (end - t2)   / us_per_tick_div;
         /* Histogram + max instead of a 100us filter: with the old threshold
          * NOTHING was printed, which could mean "fast" or "instrument not
          * running". These counters always print, so absence of output can no
          * longer be confused with a silent failure. */
         {
            static uint32_t h[4] = {0,0,0,0};   /* <10, <50, <100, >=100 us */
            static XTime    max_d = 0, max_d2 = 0;
            static uint32_t max_ticks = 0;
            if (d  > max_d)  max_d  = d;
            if (d2 > max_d2) max_d2 = d2;
            if (cnt > max_ticks) max_ticks = cnt;
            if      (d <  10) h[0]++;
            else if (d <  50) h[1]++;
            else if (d < 100) h[2]++;
            else              h[3]++;

            static uint32_t n = 0;
            if (++n >= 2000) {   /* report every 2000 acks: bounded console load */
               n = 0;
               printf("ACK: <10us=%lu <50us=%lu <100us=%lu >=100us=%lu | "
                      "max=%lluus maxReadReg=%lluus maxCnt=%lu (div=%lu)\n",
                      (unsigned long)h[0], (unsigned long)h[1],
                      (unsigned long)h[2], (unsigned long)h[3],
                      max_d, max_d2, (unsigned long)max_ticks,
                      (unsigned long)us_per_tick_div);
               h[0]=h[1]=h[2]=h[3]=0; max_d=0; max_d2=0; max_ticks=0;
            }
            if (d > 100)
               printf("Ack tooo long: %lluus, cnt=%lu - SetAck: %lluus; ReadReg: %lluus; ClearAck: %lluus\n",
                      d, (unsigned long)cnt, d1, d2, d3);
         }
#endif
      }
   }
   PT_END(pt);
}
uint32_t read_rtg_register(uint32_t zaddr)
{
   /* Stage 3c: the switch was consolidated into the portable library dispatcher
    * (rtg_reg_dispatch.c). Service registers delegate to the rtg_services_t
    * callbacks (implemented in rtg_services_fw.c). */
   uint32_t data;
   if(z3map_read_reg(zaddr&0x1FFFFC,&data))   // AMIX mode registers (only with amix_relocate YES)
      return(data);
   return rtg_reg_read(zaddr);
}
void write_rtg_register(uint32_t zaddr, uint32_t zdata)
{
   /* Stage 3c: the switch was consolidated into the portable library dispatcher
    * (rtg_reg_dispatch.c). Service registers delegate to the rtg_services_t
    * callbacks (implemented in rtg_services_fw.c). */
   if(z3map_write_reg(zaddr&0x1FFFFC,zdata))   // AMIX mode registers (only with amix_relocate YES)
      return;
   rtg_reg_write(zaddr,zdata);
}

/* ---------------------------------------------------------------------------
 * Implementation of the RTG library HAL (rtg_hal.h).
 * The RTG library does not access physical memory directly; it uses these functions.
 * In the firmware they delegate to write_rtg_register()/read_rtg_register().
 * An emulator would implement its own version.
 * ------------------------------------------------------------------------- */
void rtg_hal_write_reg(uint32_t addr, uint32_t val)
{
    write_rtg_register(addr, val);
}
/* The 3D engine draws straight into the bitmap and answers nothing until it is done, so anything
 * that is about to touch those pixels has to have the picture finished first. A blit is the usual
 * one: without this the blitter reads the bitmap while the core is still writing it, which is what
 * a menu with text drawn through blits looks like when it is half updated. */
extern void rix3d_sync(void);

void rtg_hal_write_value_to_reg(uint32_t addr, uint32_t val)
{
   if (addr == (uint32_t)REG_ZZ_BLITTER_DMA_OP)
   {
      rix3d_sync();
   }
   *(uint32_t*)(rtg_base + addr)=val;
}
uint32_t rtg_hal_read_value_from_reg(uint32_t addr)
{
   return *(uint32_t*)(rtg_base + addr);
}

uint32_t rtg_hal_read_reg(uint32_t addr)
{
    return read_rtg_register(addr);
}

void *rtg_hal_mem_ptr(uintptr_t offset)
{
    return (void *)(rtg_base + offset);
}

void *rtg_hal_amiga_ptr(uint32_t amiga_addr)
{
    /* ARM32 firmware: the 32-bit Amiga pointer IS the ARM address (same
     * address space). No translation. */
    return (void *)(uintptr_t)amiga_addr;
}

uint32_t rtg_hal_amiga_ptr_inv(const void *ptr)
{
    /* ARM32 firmware: identity (the ARM pointer is the Amiga address). */
    return (uint32_t)(uintptr_t)ptr;
}

void rtg_hal_invalidate_cache(uintptr_t addr, uint32_t len)
{
    /* The GPU writes through HP3, which shares the L2 with the ARM: a read without dropping the
     * cached lines returns whatever the CPU had before the GPU wrote. */
    Xil_DCacheInvalidateRange(addr, len);
}

void rtg_hal_flush_cache(uintptr_t addr, uint32_t len)
{
    /* Flush L1 and L2 so the VDMA (which reads the framebuffer via AXI) sees the
     * CPU writes. The RTG framebuffer is mapped write-through, but L2 can retain
     * dirty lines that the scanout would not see. */
    Xil_L1DCacheFlushRange(addr, len);
    Xil_L2CacheFlushRange(addr, len);
}
