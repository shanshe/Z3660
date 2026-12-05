/*
 * main.h
 *
 *  Created on: 8 jun. 2022
 *      Author: shanshe
 */

#ifndef SRC_MAIN_H_
#define SRC_MAIN_H_

#include "version.h"

#define INT_IPL_ON_THIS_CORE 0

#define NO_ARM_RESET_ON_AMIGA_RESET
//#define CPU_FIXED_FREQUENCY

#define M_PI 3.14159265358979323846

#include "platform.h"
#include "xgpiops.h"
#include "xil_io.h"
#include "xscugic.h"

#include "xil_cache.h"
#include "xil_cache_l.h"
#include "xil_exception.h"
//#define sleep sleep_seconds
//#define usleep sleep_microseconds
#include "xclk_wiz.h"
//#undef sleep
//#undef usleep
#include "xadcps.h"
#include "xuartps.h"

#include <ff.h>

#include "xaxivdma.h"
#include "sii9022_init/sii9022_init.h"
#include "xil_types.h"
#include "z3660_rtg_lib/zz_video_modes.h"

//#include "z3660_rtg_lib/gfx.h"
//#include "video.h"
#include "ethernet.h"
#include "interrupt.h"
#include "adc.h"
#include "ax.h"
#include "usb.h"
#include "xpseudo_asm.h"
#include <xparameters.h>

#define ETH_BACKLOG_NAG_COUNTER_MAX_060 1500
#define ETH_BACKLOG_NAG_COUNTER_MAX_EMU 1500

// comment out if you don't want to compile CPU emulators (Musashi and UAE)
#define CPU_EMULATOR

#define PS_MIO_0      0 // MIO  0
#define PS_MIO_4      4 // MIO  4
#define PS_MIO_5      5 // MIO  5
#define PS_MIO_8      8 // MIO  8
#define PS_MIO_9      9 // MIO  9
#define PS_MIO_10    10 // MIO 10
#define PS_MIO_11    11 // MIO 11
#define PS_MIO_12    12 // MIO 12
#define PS_MIO_13    13 // MIO 13
#define PS_MIO_15    15 // MIO 15
#define PS_MIO_50    50 // MIO 50
#define PS_MIO_51    51 // MIO 51

typedef struct {
   volatile uint32_t shared_data;         // 0xFFFF0000
   volatile uint32_t write_rtg;           // 0xFFFF0004
   volatile uint32_t write_rtg_addr;      // 0xFFFF0008
   volatile uint32_t write_rtg_data;      // 0xFFFF000C
   volatile uint32_t core0_hold;          // 0xFFFF0010
   volatile uint32_t core0_hold_ack;      // 0xFFFF0014
   volatile uint32_t irq;                 // 0xFFFF0018
   volatile uint32_t uart_semaphore;      // 0xFFFF001C
   volatile uint32_t jit_enabled;         // 0xFFFF0020
   volatile uint32_t reset_emulator;      // 0xFFFF0024
   volatile uint32_t load_rom_emu;        // 0xFFFF0028
   volatile uint32_t load_rom_addr;       // 0xFFFF002C
   volatile uint32_t int_available;       // 0xFFFF0030
   volatile uint32_t cfg_emu;             // 0xFFFF0034
   volatile uint32_t write_scsi;          // 0xFFFF0038
   volatile uint32_t write_scsi_addr;     // 0xFFFF003C
   volatile uint32_t write_scsi_data;     // 0xFFFF0040
   volatile uint32_t write_scsi_type;     // 0xFFFF0044
   volatile uint32_t read_scsi;           // 0xFFFF0048
   volatile uint32_t read_scsi_addr;      // 0xFFFF004C
   volatile uint32_t read_scsi_data;      // 0xFFFF0050
   volatile uint32_t read_scsi_type;      // 0xFFFF0054
   volatile uint32_t scsiboot_rom_loaded; // 0xFFFF0058
   volatile uint32_t write_scsi_in_progress; // 0xFFFF005C
   volatile uint32_t read_rtg;            // 0xFFFF0060
   volatile uint32_t read_rtg_addr;       // 0xFFFF0064
   volatile uint32_t read_rtg_data;       // 0xFFFF0068
   volatile uint32_t mmu_core1_add;       // 0xFFFF006C
   volatile uint32_t z3_enabled;          // 0xFFFF0070
   volatile uint32_t load_ext_rom_addr;   // 0xFFFF0074
   volatile uint32_t load_romext_emu;     // 0xFFFF0078
   volatile uint32_t nops_write;          // 0xFFFF007C
   volatile uint32_t nops_read;           // 0xFFFF0080
   volatile uint32_t disassemble;         // 0xFFFF0084
   volatile uint32_t musashi_step;        // 0xFFFF0088
   volatile uint32_t reset_emulator_dis;  // 0xFFFF008C
   volatile uint32_t z2_enabled;          // 0xFFFF0090
   volatile uint32_t printhist_dataabort; // 0xFFFF0094
   volatile uint32_t arm_freq_code;       // 0xFFFF0098
   volatile uint32_t write_floppy;        // 0xFFFF009C
   volatile uint32_t write_floppy_addr;   // 0xFFFF00A0
   volatile uint32_t write_floppy_data;   // 0xFFFF00A4
   volatile uint32_t write_floppy_type;   // 0xFFFF00A8
   volatile uint32_t read_floppy;         // 0xFFFF00AC
   volatile uint32_t read_floppy_addr;    // 0xFFFF00B0
   volatile uint32_t read_floppy_data;    // 0xFFFF00B4
   volatile uint32_t read_floppy_type;    // 0xFFFF00B8
   volatile uint32_t debug_scsi;          // 0xFFFF00BC: Core1 trace of SCSI/floppy regs (console 'DSCSI')

   /* --- CIA-A keyboard observed by the Core 1 memory bank (ADF menu) ---
    * Core 1 COPIES the raw CIA byte here as it serves the guest; it does NOT
    * handshake, so the emulation hot path is untouched. Core 0 polls kbd_seq
    * and processes on change. kbd_seq is a MONOTONIC counter, not a flag: a
    * one-shot flag can be lost if Core 0 reads it between Core 1's write and
    * its own clear, while "!= last seen" on a counter survives skipped polls.
    * Core 0 is the only decider, same as the 060 path will be (there the raw
    * byte comes from an FPGA-readable register instead). */
   volatile uint32_t kbd_seq;             // 0xFFFF00C0: monotonic counter (0 = no key yet)
   volatile uint32_t kbd_raw;             // 0xFFFF00C4: last raw byte of $BFEC01 (CIA-A SDR = the keyboard)
   volatile uint32_t kbd_reg;             // 0xFFFF00C8: last CIA register the guest touched ($BFEC01 SDR / $BFED01 ICR)

   /* FIFO of key events, so a burst between two Core 0 polls is not collapsed.
    * kbd_raw alone is a SINGLE value: if two bytes arrive before Core 0 looks
    * (entirely possible: it polls once per main-loop turn, and a modifier press
    * plus a key press can land in the same window), the first is LOST and the
    * detector sees only the last. The measured symptom was a hotkey firing on
    * the Amiga key alone and the trace showing an out-of-order sequence.
    * Core 1 pushes (byte) and advances kbd_wr; Core 0 drains up to its own
    * kbd_rd. Power of two so the wrap is a mask. */
   volatile uint32_t kbd_wr;              // 0xFFFF00CC: producer index (Core 1)
   volatile uint32_t kbd_rd;              // 0xFFFF00D0: consumer index (Core 0)
   volatile uint32_t kbd_fifo[16];        // 0xFFFF00D4..0xFFFF0110: raw bytes, 16 deep
   /* 'PHE': Core 0 asks Core 1 for the 68k exception histogram (one counter per vector).
    * Written by the console, cleared by Core 1 when it has printed it, exactly like
    * printhist_dataabort. Appended at the END on purpose: adding it anywhere else would shift
    * every offset above it, and Core 0 and Core 1 must agree on the layout byte for byte. */
   volatile uint32_t printhist_exception; // 0xFFFF0114
   /* 'PHS': Core 0 asks for a few samples of the guest PC. Core 1 prints one per z3660_tasks()
    * turn and decrements it, so the cost only exists while somebody is looking. */
   volatile uint32_t sample_pc;           // 0xFFFF0118: samples still to print
   /* Copy bookkeeping. Core 0 writes code and relocated pointers into guest RAM (the SCSI
    * boot ROM image, the driver, the file systems); core 1 has to drop the lines and the
    * compiled blocks it still holds for that memory, and the length is only known on the
    * core-0 side, so it travels here. seq bumps once per copy so core 1 can tell a new one
    * from one it already handled. Appended at the END like everything above it: both cores
    * must agree on the layout byte for byte. */
   volatile uint32_t scsi_copy_addr;      // 0xFFFF011C: DDR view of the last copy
   volatile uint32_t scsi_copy_len;       // 0xFFFF0120: bytes, 0 = nothing to drop
   volatile uint32_t scsi_copy_seq;       // 0xFFFF0124: bumps once per copy
} SHARED;
extern SHARED *shared;
#define REG_BASE_ADDRESS XPAR_Z3660_0_BASEADDR
#define write_reg(Offset,Data) (*(volatile uint32_t *)(REG_BASE_ADDRESS+(Offset)))=(Data)
#define read_reg(Offset) (*(volatile uint32_t *)(REG_BASE_ADDRESS+(Offset)))

#define BIT0  (1<<0)
#define BIT8  (1<<8)
#define BIT9  (1<<9)
#define BIT12 (1<<12)
#define BIT13 (1<<13)
#define BIT15 (1<<15)

//#define NBR_ARM(X)        *(volatile uint32_t*)(XPAR_PS7_GPIO_0_BASEADDR)=~((BIT15)<<16) & (0xFFFF0000U | ((X)*(BIT15)));
//#define CPLD_RESET_ARM(X) *(volatile uint32_t*)(XPAR_PS7_GPIO_0_BASEADDR)=~((BIT13)<<16) & (0xFFFF0000U | ((X)*(BIT13)));
#define NBR_ARM(X)        do{                                                  \
                              /*printf("--------------->NBR_ARM: %d\n", X); */ \
                              XGpioPs_WritePin(&GpioPs, PS_MIO_8, X);          \
                            } while(0)
#define CPLD_RESET_ARM(X) do{                                                        \
                              /*printf("--------------->CPLD_RESET_ARM: %d\n", X);*/ \
                              XGpioPs_WritePin(&GpioPs, PS_MIO_13, X);}              \
                              while(0)
unsigned int READ_NBG_ARM(void);

#define JP1_PIN      PS_MIO_4  // MIO 4  (ZTURN JP1)
#define JP2_PIN      PS_MIO_5  // MIO 5  (ZTURN JP2)
#define n040RSTI     PS_MIO_10 // MIO 10
#define LED1         PS_MIO_11 // MIO 11 (Z3660's green led)

//#define CPLD_RAM_EN  14 // MIO 14 used by CAN RX !!!!
#define USER_SW1     PS_MIO_50 // MIO 50
#define PS_MIO51_501 PS_MIO_51 // MIO 51 (ethernet reset)

#define REG0 0x00
#define REG1 0x04
#define REG2 0x08
#define REG3 0x0C
#define REG4 0x10
#define REG5 0x14
#define REG6 0x18
#define REG7 0x1C
#define REG8 0x20   // defined, but OUTSIDE the s01 AXI window: s01 is addressed with
                    // only 5 bits, so its window is 32 bytes (8 registers) and all 8
                    // are taken. Kept for reference -- there is no room for a REG8.

/* The CIA-A snoop lives in the s00 space, NOT in s01, for the reason above: s00
 * already indexes with [5:2] and 9..15 are free. Published by the FPGA, read back
 * with read_reg_s00(). See the z3660-rtl-fpga skill. */
#define SAXI_CIA_SDR 0x24   // raw D040 at the ack of a guest READ of $BFEC01 (CIA-A SDR = the key)
#define SAXI_CIA_ICR 0x28   // raw D040 at the ack of a guest READ of $BFED01 (CIA-A ICR)
/* Which byte lane carries the data depends on the address. Same rule as the firmware's
 * own bus-master macro (mobotest.c): ps_read_byte(A) = (data>>((3-(A&3))*8))&0xFF.
 * For $BFEC01/$BFED01 (A&3 == 1) that is bits [23:16] -- NOT [15:8]. The RTL hands over
 * the raw word so a lane mistake costs a firmware rebuild, not a bitstream. */
#define CIA_BYTE_FROM_WORD(W,A) (((W)>>((3-((A)&3))*8))&0xFF)
#define CIA_A_SDR_ADDR 0x00BFEC01u
#define CIA_A_ICR_ADDR 0x00BFED01u
/* Diagnostics, same snoop. TEMPORARY: remove with the probe in key_trace_poll(). */
#define SAXI_CIA_WAIT 0x2C  // clocks from the arm to the end of the cycle
#define SAXI_CIA_ADDR 0x30  // A060 as the FPGA saw it at the arm
#define SAXI_CIA_ARMS 0x34  // how many CIA accesses armed the snoop

#define FPGA_RAM_EN                   (1L<< 0)  // SAXI REG0  0
#define FPGA_RAM_BURST_READ_EN        (1L<< 1)  // SAXI REG0  1
#define FPGA_RAM_BURST_WRITE_EN       (1L<< 2)  // SAXI REG0  2
#define FPGA_MAPROM_EN                (1L<< 3)  // SAXI REG0  3
#define FPGA_TSCONDITION0             (0L<< 4)  // SAXI REG0  6..4
#define FPGA_TSCONDITION1             (1L<< 4)  // SAXI REG0  6..4
#define FPGA_TSCONDITION2             (2L<< 4)  // SAXI REG0  6..4
#define FPGA_TSCONDITION3             (3L<< 4)  // SAXI REG0  6..4
#define FPGA_TSCONDITION4             (4L<< 4)  // SAXI REG0  6..4
#define FPGA_TSCONDITION5             (5L<< 4)  // SAXI REG0  6..4
#define FPGA_MAPROMEXT_EN             (1L<< 7)  // SAXI REG0  7
#define FPGA_ENCONDITION_PCLK0_CLKEN0 (0L<< 8)  // SAXI REG0  9..8
#define FPGA_ENCONDITION_PCLK1_CLKEN0 (1L<< 8)  // SAXI REG0  9..8
#define FPGA_ENCONDITION_PCLK0        (2L<< 8)  // SAXI REG0  9..8
#define FPGA_ENCONDITION_PCLK1        (3L<< 8)  // SAXI REG0  9..8
#define FPGA_ADVANCED_BURST           (3L<<10)  // SAXI REG0  10
#define FPGA_PREFETCH_ENABLE          (3L<<11)  // SAXI REG0  11
#define FPGA_256MB_AUTOCONFIG_EN      (1L<<12)  // SAXI REG0 12
#define FPGA_RTG_AUTOCONFIG_EN        (1L<<13)  // SAXI REG0 13
#define FPGA_SCSI_AUTOCONFIG_EN       (1L<<14)  // SAXI REG0 14
#define FPGA_RAM2_EN                  (1L<<15)  // SAXI REG0 15
#define FPGA_ENABLE_CPUCLK_OUTPUT     (1L<<16)  // SAXI REG0 16
#define FPGA_AUTOCONFIG_BOOT_EN       (1L<<27)  // SAXI REG0 27
#define FPGA_BP                       (1L<<28)  // SAXI REG0 28
#define FPGA_INT6                     (1L<<29)  // SAXI REG0 29
#define READ_WRITE_ACK                (1L<<30)  // SAXI REG0 30
#define FPGA_RESET                    (1L<<31)  // SAXI REG0 31

#define FPGA_CPUCLK_DETECTED          (1L<< 0)  // SAXI REG6 0
#define FPGA_CLK90_DETECTED           (1L<< 1)  // SAXI REG6 0

#define ENABLE_BURST_READ_FPGA do{DiscreteSet(REG0, FPGA_RAM_BURST_READ_EN);\
      }while(0)
#define DISABLE_BURST_READ_FPGA do{DiscreteClear(REG0, FPGA_RAM_BURST_READ_EN);\
      }while(0)

#define ENABLE_BURST_WRITE_FPGA do{DiscreteSet(REG0, FPGA_RAM_BURST_WRITE_EN);\
      }while(0)
#define DISABLE_BURST_WRITE_FPGA do{DiscreteClear(REG0, FPGA_RAM_BURST_WRITE_EN);\
      }while(0)

#ifdef XPARAMETERS_H // FIXME: this is not needed, but eclipse complaints if not defined here
//#define XPAR_Z3660_0_BASEADDR 0x83C00000
#define XPAR_XI2STX_0_DEVICE_ID XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_I2S_TRANSMITTER_0_DEVICE_ID
#define XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_I2S_TRANSMITTER_0_DEVICE_ID 0
#define XPAR_XAUDIOFORMATTER_0_DEVICE_ID XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_AUDIO_FORMATTER_0_DEVICE_ID
#define XPAR_PROCESSING_AV_SYSTEM_AUDIO_VIDEO_ENGINE_AUDIO_FORMATTER_0_DEVICE_ID 0
//#define XPAR_XAUDIOFORMATTER_0_BASEADDR 0x78C40000
#endif

#define REG_BASE_ADDRESS_S01 0x7FC70000
#define REG_BASE_ADDRESS_S00 XPAR_Z3660_0_BASEADDR

#define read_reg_s01(Offset) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S01+(Offset)))
#define write_reg_s01(Offset,Data) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S01+(Offset)))=(Data)
//#define write_reg64_s01(Offset,Data) (*(volatile uint64_t *)(REG_BASE_ADDRESS_S01+(Offset)))=(Data)

#define write_reg_s00(Offset,Data) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S00+(Offset)))=(Data)
#define read_reg_s00(Offset) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S00+(Offset)))
#define write_reg64_s00(Offset,Data) (*(volatile uint64_t *)(REG_BASE_ADDRESS_S00+(Offset)))=(Data)
#define write_mem32(Offset,Data) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S00+0x04000000+((Offset&0x00FFFFFF)<<2)))=(Data)
#define write_mem16(Offset,Data) (*(volatile uint32_t *)(REG_BASE_ADDRESS_S00+0x08000000+((Offset&0x00FFFFFF)<<2)))=(Data)
#define write_mem8(Offset,Data)  (*(volatile uint32_t *)(REG_BASE_ADDRESS_S00+0x0C000000+((Offset&0x00FFFFFF)<<2)))=(Data)

#define DiscreteSet(Offset,Mask) write_reg_s01(Offset,read_reg_s01(Offset)|(Mask))
#define DiscreteClear(Offset,Mask) write_reg_s01(Offset,read_reg_s01(Offset)&(~(Mask)))

void reset_video(int reset_frame_buffer);
void loop2(void);
void Display2(void);
void rtg_loop(void);
void rtg_init(void);
void hard_reboot(void);

void video_mode_init(int mode, int scalemode, int colormode);
int init_vdma_vid(int hsize, int vsize, int hdiv, int vdiv, uint32_t buspos);
int init_vdma_ovl(int hsize, int vsize, int hdiv, int vdiv, uint32_t buspos);
int stop_vdma_ovl(void);
int start_vdma_ovl(void);
uint32_t arm_read_amiga(uint32_t address, uint32_t size);
void arm_write_amiga(uint32_t address, uint32_t data, uint32_t size);
void arm_write_nowait(uint32_t address, uint32_t data);

#define WRITE_ (0<<1)
#define READ_  (1<<1)
#define LONG_  (0<<2)
#define BYTE_  (1<<2)
#define WORD_  (2<<2)
#define LINE_  (3<<2)

#define NO_RESET_FRAMEBUFFER 0
#define    RESET_FRAMEBUFFER 1

#define M68K_RUNNING 0
#define M68K_RESET   1
#include "defines.h"

//#define ACTIVITY_LED_OFF do{XGpioPs_WritePin(&GpioPs, LED1, 1);}while(0)
//#define ACTIVITY_LED_ON do{XGpioPs_WritePin(&GpioPs, LED1, 0);}while(0)
#define ACTIVITY_LED_OFF do{*(uint32_t *)0xE000A000=0xF7FF0800;\
      }while(0)
#define ACTIVITY_LED_ON do{*(uint32_t *)0xE000A000=0xF7FF0000;\
      DiscreteSet(REG0,FPGA_BP);\
      DiscreteClear(REG0,FPGA_BP);\
}while(0)

FRESULT f_clk_mount (FATFS* fs, const TCHAR* path, BYTE opt);
FRESULT f_umount(const TCHAR* path);

void xc3_usleep(unsigned int usec);

/* printf that emits a whole line under the console lock (see outbyte() in debug_console.c), so
   Core 1's UART lines can never land inside one of ours. Use it for anything that prints during
   boot, when both cores are writing to the same port. */
void z3660_printf(const char *format, ...);
void set_cpu_freq_for_usleep(int cpufreq);

#endif /* SRC_MAIN_H_ */
