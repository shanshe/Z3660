#include <stdio.h>

#include "platform.h"
#include "xi2stx.h"
#include "xaudioformatter.h"
#include "interrupt.h"
#include <stdlib.h>
#include "memorymap.h"
#include "xtime_l.h"
#include <math.h>
#include "ax.h"

#include "debug_console.h"
#include "z3660_rtg_lib/gfx.h"
#include "main.h"
#include "z3660_rtg_lib/audio_dsp.h"

extern DEBUG_CONSOLE debug_console;
void DEBUG_AUDIO(const char *format, ...);

XI2s_Tx i2s;
XAudioFormatter audio_formatter;

static __inline__ __attribute__((always_inline)) int32_t ssat16(int32_t a)
{
    int32_t x = 0;
    __asm__ ("ssat %0, #16, %1" : "=r"(x) : "r"(a));
    return(x);
}

void audio_init_i2s() {
   XI2stx_Config* i2s_config = XI2s_Tx_LookupConfig(XPAR_XI2STX_0_DEVICE_ID);
   int status = XI2s_Tx_CfgInitialize(&i2s, i2s_config, i2s_config->BaseAddress);

   DEBUG_AUDIO("[adau] I2S_TX cfg status: %d\n", status);
   DEBUG_AUDIO("[adau] I2S Dwidth: %d\n", i2s.Config.DWidth);
   DEBUG_AUDIO("[adau] I2S MaxNumChannels: %d\n", i2s.Config.MaxNumChannels);

   XI2s_Tx_JustifyEnable(&i2s, JUSTIFY_ENABLE);
   XI2s_Tx_Justify(&i2s, XI2S_TX_JUSTIFY_LEFT);

   XI2s_Tx_SetSclkOutDiv(&i2s, (384*48)>>JUSTIFY_ENABLE, 48);

   XAudioFormatter_Config* af_config = XAudioFormatter_LookupConfig(XPAR_XAUDIOFORMATTER_0_DEVICE_ID);
   audio_formatter.BaseAddress = af_config->BaseAddress;

   status = XAudioFormatter_CfgInitialize(&audio_formatter, af_config);

   DEBUG_AUDIO("[adau] AudioFormatter cfg status: %d\n", status);

   // reset the goddamn register
   XAudioFormatter_WriteReg(audio_formatter.BaseAddress,
         XAUD_FORMATTER_CTRL + XAUD_FORMATTER_MM2S_OFFSET, 0);

   XAudioFormatterHwParams af_params;
   if(audio_tx_buffer==NULL)
      audio_tx_buffer=(uint8_t*)((uintptr_t)AUDIO_TX_BUFFER_ADDRESS);
   af_params.buf_addr = (uint32_t)audio_tx_buffer;
   DEBUG_AUDIO("audio_tx_buffer %p\n",audio_tx_buffer);
   af_params.bits_per_sample = BIT_DEPTH_16;
   af_params.periods = AUDIO_NUM_PERIODS; // 1 second = 192000 bytes
   af_params.active_ch = 2;
   // must be multiple of 32*channels = 64
   af_params.bytes_per_period = AUDIO_BYTES_PER_PERIOD;

   XAudioFormatterSetFsMultiplier(&audio_formatter, (384*48)>>JUSTIFY_ENABLE, 48); // mclk = 256 * Fs
   XAudioFormatterSetHwParams(&audio_formatter, &af_params);

   DEBUG_AUDIO("[adau] XAudioFormatter_InterruptEnable...\n");

   XAudioFormatter_InterruptEnable(&audio_formatter, XAUD_CTRL_IOC_IRQ_MASK); // Interrupt On Complete

   DEBUG_AUDIO("[adau] XI2s_Tx_Enable...\n");
   XI2s_Tx_Enable(&i2s, 1);

   DEBUG_AUDIO("[adau] XAudioFormatterDMAStart...\n");
   XAudioFormatterDMAStart(&audio_formatter);
   DEBUG_AUDIO("[adau] XAudioFormatterDMAStart done.\n");
}

// returns 1 if adau1701 found, otherwise 0
// set audio_tx_buffer before!
int audio_adau_init(int program_dsp) {
   (void)program_dsp;
   return(1);
}

extern int interrupt_enabled_audio;
extern int interrupt_enabled_audio_fake;

XTime debug_time_start = 0;

void audio_debug_timer(int zdata) {
   if (zdata == 0) {
      XTime_GetTime(&debug_time_start);
   } else {
      XTime debug_time_stop;
      XTime_GetTime(&debug_time_stop);
      DEBUG_AUDIO("%x;%09.2f us\n", (uint8_t)zdata,
            1.0 * (debug_time_stop-debug_time_start) / (COUNTS_PER_SECOND/1000000));
      XTime_GetTime(&debug_time_start);
   }
}

volatile int audio_local_interrput=0;
// audio formatter interrupt, triggered whenever a period is completed
void isr_audio_tx(void *dummy) {
   (void)dummy;
   uint32_t val = XAudioFormatter_ReadReg(XPAR_XAUDIOFORMATTER_0_BASEADDR, XAUD_FORMATTER_STS + XAUD_FORMATTER_MM2S_OFFSET);
   val |= (1<<31); // clear irq
   XAudioFormatter_WriteReg(XPAR_XAUDIOFORMATTER_0_BASEADDR, XAUD_FORMATTER_STS + XAUD_FORMATTER_MM2S_OFFSET, val);
   if (interrupt_enabled_audio) {
      amiga_interrupt_set(AMIGA_INTERRUPT_AUDIO);
   }
   if (interrupt_enabled_audio_fake) {
      audio_local_interrput=1;
      void fill_audio_buffer(void);
      fill_audio_buffer();
   }
}

uint32_t audio_get_dma_transfer_count() {
   return(XAudioFormatterGetDMATransferCount(&audio_formatter));
}

void audio_set_interrupt_enabled(int en) {
   DEBUG_AUDIO("[audio] enable irq: %d\n", en);
   interrupt_enabled_audio = en;

   if (!en) {
      amiga_interrupt_clear(AMIGA_INTERRUPT_AUDIO);
   }

   audio_silence();
}

int Xil_AssertNonVoid(){return(0);}

void audio_reset(void)
{
   audio_set_interrupt_enabled(0);
   audio_silence();
   audio_init_i2s();
}
