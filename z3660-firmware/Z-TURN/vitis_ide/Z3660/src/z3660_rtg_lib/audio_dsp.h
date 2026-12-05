/*
 * audio_dsp.h
 *
 * Portable audio processing of the RTG library (filters, resample,
 * equalizer, swab, silence). Separated from ax.c (I2S/AudioFormatter hardware
 * specific to the Z3660, which stays in the firmware).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef AUDIO_DSP_H_
#define AUDIO_DSP_H_

#include <stdint.h>

/* Audio parameters (indices into audio_params[]). */
enum {
   AP_TX_BUF_OFFS,           // 0
   AP_RX_BUS_OFFS,           // 1
   AP_DSP_PROG_OFFS,         // 2
   AP_DSP_PARAM_OFFS,        // 3
   AP_DSP_UPLOAD=8,          // 8
   AP_DSP_SET_LOWPASS,       // 9
   AP_DSP_SET_VOLUMES,       // 10
   AP_DSP_SET_PREFACTOR,     // 11
   AP_DSP_SET_EQ_BAND1,      // 12
   AP_DSP_SET_EQ_BAND2,      // 13
   AP_DSP_SET_EQ_BAND3,      // 14
   AP_DSP_SET_EQ_BAND4,      // 15
   AP_DSP_SET_EQ_BAND5,      // 16
   AP_DSP_SET_EQ_BAND6,      // 17
   AP_DSP_SET_EQ_BAND7,      // 18
   AP_DSP_SET_EQ_BAND8,      // 19
   AP_DSP_SET_EQ_BAND9,      // 20
   AP_DSP_SET_EQ_BAND10,     // 21
   AP_DSP_SET_STEREO_VOLUME, // 22
   ZZ_NUM_AUDIO_PARAMS       // 23
};

/* Audio parameters (defined in the firmware). */
extern uint32_t audio_params[];

/* State shared with the hardware driver (ax.c in the firmware). */
extern uint8_t* audio_tx_buffer;
extern int32_t preamp;
extern float vl, vr;

/* Filter coefficients (10 EQ bands + 1 lowpass in [10]). */
extern float a1[11], a2[11], b0[11], b1[11], b2[11];

/* Hardware DMA count (implemented in ax.c / host project). */
uint32_t audio_get_dma_transfer_count(void);

/* Portable processing. */
int  audio_swab(uint16_t audio_buf_samples, uint32_t offset, int byteswap);
void resample_s16(int16_t *input, int16_t *output, int in_samples, int out_samples);
void lowpass_filter(int16_t *output, unsigned int output_samples);
void bandpass_filter(int band, int16_t *output, unsigned int output_samples);
void equalizer(int16_t *output, unsigned int output_samples);
void reset_resampling(void);
void audio_silence(void);

/* Optional profiling hook (disabled by default; NULL is a no-op).
 * The firmware installs it to time the DSP sections from OUTSIDE the portable
 * library, which must not depend on Xilinx headers (xtime_l.h). section is one
 * of AUDIO_DSP_SEC_*, ticks is a raw timer delta chosen by the consumer. */
enum {
    AUDIO_DSP_SEC_SWAB     = 0,  /* byteswap + preamp */
    AUDIO_DSP_SEC_RESAMPLE = 1,  /* resample_s16 */
    AUDIO_DSP_SEC_EQ       = 2,  /* equalizer */
    AUDIO_DSP_SEC_LPF      = 3,  /* lowpass_filter */
    AUDIO_DSP_SEC_DECODE   = 4,  /* codec read_frames (reported by the caller) */
    AUDIO_DSP_SEC_NUM      = 5
};
extern uint64_t (*audio_dsp_profile_ticks)(void);
extern void (*audio_dsp_profile_hook)(int section, uint64_t ticks);

void audio_adau_set_eq_gain(int band, double gain);
void audio_adau_set_lpf_params(int f0);
void audio_adau_set_mixer_vol(int vol1, int vol2);
void audio_adau_set_vol_pan(int vol, int pan);
void audio_adau_set_prefactor(int vol);

#endif /* AUDIO_DSP_H_ */
