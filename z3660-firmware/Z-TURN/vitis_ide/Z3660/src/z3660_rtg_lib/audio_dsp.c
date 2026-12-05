/*
 * audio_dsp.c
 *
 * Portable audio processing of the RTG library. Extracted from ax.c
 * (Z3660 firmware). Contains the filters, resample, equalizer, swab and silence.
 * The I2S/AudioFormatter hardware stays in ax.c (firmware).
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "audio_dsp.h"
#include "rtg_hal.h"
#include "rtg_memmap.h"

/* NEON for the biquads. The audio buffer is interleaved L,R, which maps
 * perfectly onto a 2-lane vector: lane 0 = left channel, lane 1 = right. The
 * biquad recurrence runs along TIME, so it cannot be split across lanes; the
 * only independent axis is the channel, hence 2 lanes and a ~2x speedup (the
 * two remaining lanes are used when we process two consecutive frames, see
 * bp_lr2 below). */
#if defined(__ARM_NEON) || defined(__ARM_NEON__)
#include <arm_neon.h>
#define AUDIO_DSP_NEON 1
#endif

/* In the firmware DEBUG_AUDIO is a function of rtg.c/ax.c (debug_console).
 * On host it does not exist: the messages degrade to no-op. */
#ifndef DEBUG_AUDIO
#define DEBUG_AUDIO(...) do {} while (0)
#endif

/* State shared with the hardware driver (ax.c). */
uint8_t* audio_tx_buffer = NULL;
int32_t preamp = 64;
float vl = 1.0, vr = 1.0;

/* Profiling hooks. The portable library must not depend on Xilinx headers, so
 * the consumer installs both a tick source and a report callback. Both NULL is
 * the default and means "no instrumentation": the cost is one predictable branch
 * per DSP section. */
uint64_t (*audio_dsp_profile_ticks)(void) = NULL;
void (*audio_dsp_profile_hook)(int section, uint64_t ticks) = NULL;

#define DSP_PROF_BEGIN()  uint64_t _dsp_t0 = audio_dsp_profile_ticks ? audio_dsp_profile_ticks() : 0
#define DSP_PROF_END(sec) do { if (audio_dsp_profile_hook) \
      audio_dsp_profile_hook((sec), audio_dsp_profile_ticks() - _dsp_t0); } while (0)
/* Wrap a section in its own block so several BEGIN/END pairs can coexist in the
 * same function without redefining _dsp_t0. */
#define DSP_PROF_SECTION(sec, stmt) do { DSP_PROF_BEGIN(); stmt; DSP_PROF_END(sec); } while (0)

float a1[11] = {0};
float a2[11] = {0};
float b0[11] = {0};
float b1[11] = {0};
float b2[11] = {0};

static __inline__ __attribute__((always_inline)) int32_t ssat16(int32_t a)
{
#ifdef __arm__
    int32_t x = 0;
    __asm__ ("ssat %0, #16, %1" : "=r"(x) : "r"(a));
    return(x);
#else
    /* Saturated to 16 bits (portable, without the ARM32 ssat instruction) */
    if (a > 32767) return 32767;
    if (a < -32768) return -32768;
    return a;
#endif
}

/* offset = offset from audio tx buffer
 * returns audio_buffer_collision (1 or 0) */
int audio_swab(uint16_t audio_buf_samples, uint32_t offset, int byteswap) {
   int audio_buffer_collision = 0;
   int16_t* sdata = (int16_t*)(audio_tx_buffer + offset);
   int audio_freq = audio_buf_samples * 50;

   // byteswap and preamp
   DSP_PROF_SECTION(AUDIO_DSP_SEC_SWAB,
   {
      if (byteswap) {
         for (int i=0; i < audio_buf_samples * 2; i++) {
            sdata[i]=__builtin_bswap16(sdata[i]);
         }
      }
      // only preamp
      if(preamp!=64) // preamp == 64 is gain 1.0
      {
         for (int i=0; i < audio_buf_samples * 2; i++) {
            sdata[i]=ssat16((sdata[i]*preamp)>>6);
         }
      }
   });

   // resample if other freq
   if (audio_freq != 48000) {
      DSP_PROF_SECTION(AUDIO_DSP_SEC_RESAMPLE,
         resample_s16((int16_t*)(audio_tx_buffer + offset),
               (int16_t*)((uint8_t*)audio_tx_buffer+RTG_AUDIO_TX_BUFFER_SIZE*2),
               audio_freq/50, 48000/50));
      DSP_PROF_SECTION(AUDIO_DSP_SEC_EQ,
         equalizer((int16_t*)((uint8_t*)audio_tx_buffer+RTG_AUDIO_TX_BUFFER_SIZE*2),RTG_AUDIO_BYTES_PER_PERIOD/4));
      DSP_PROF_SECTION(AUDIO_DSP_SEC_LPF,
         lowpass_filter((int16_t*)((uint8_t*)audio_tx_buffer+RTG_AUDIO_TX_BUFFER_SIZE*2),RTG_AUDIO_BYTES_PER_PERIOD/4));
      memcpy(audio_tx_buffer + offset, (uint8_t*)audio_tx_buffer+RTG_AUDIO_TX_BUFFER_SIZE*2, RTG_AUDIO_BYTES_PER_PERIOD);
   }
   else
   {
      DSP_PROF_SECTION(AUDIO_DSP_SEC_EQ,
         equalizer((int16_t*)((uint8_t*)audio_tx_buffer + offset),audio_buf_samples));
      DSP_PROF_SECTION(AUDIO_DSP_SEC_LPF,
         lowpass_filter((int16_t*)((uint8_t*)audio_tx_buffer + offset),audio_buf_samples));
   }

   uint32_t txcount = audio_get_dma_transfer_count();

   // is the distance of reader (audio dma) and writer (amiga) in the ring buffer too small?
   if (abs((int32_t)txcount-(int32_t)offset) < RTG_AUDIO_BYTES_PER_PERIOD) {
      audio_buffer_collision = 1;
   } else {
      audio_buffer_collision = 0;
   }

   return(audio_buffer_collision);
}

double resample_cur = 0;
double resample_psampl = 0;
double resample_psampr = 0;

void resample_s16(int16_t *input, int16_t *output, int input_samples,
      int output_samples) {
   double step_dist = ((double) input_samples / (double) output_samples);
   double cur = resample_cur;
   int in_pos1 = 0, in_pos2 = 0;
   double sample1l = 0, sample2l = 0, sample1r = 0, sample2r = 0;

   for (int i = 0; i < output_samples; i++) {
      cur=i*step_dist+resample_cur;
      in_pos2 = ((int) cur);
      in_pos1 = in_pos2 - 1;

      if (in_pos2 > input_samples) {
         printf("in_pos2>input_samples %d\n",input_samples);
         in_pos2 = input_samples;
         in_pos1 = input_samples - 1;
      }

      double frac2 = cur - (1 + in_pos1);
      double frac1 = (double) 1.0 - frac2;

      if (in_pos1 == -1) {
         sample1l = frac1 * resample_psampl;
         sample1r = frac1 * resample_psampr;
      } else {
         sample1l = frac1 * (double) (input[in_pos1 * 2 + 0]);
         sample1r = frac1 * (double) (input[in_pos1 * 2 + 1]);
      }
      sample2l = frac2 * (double) (input[in_pos2 * 2 + 0]);
      sample2r = frac2 * (double) (input[in_pos2 * 2 + 1]);

      output[i * 2 + 0] = ((int16_t) (sample1l + sample2l));
      output[i * 2 + 1] = ((int16_t) (sample1r + sample2r));
   }
   cur += step_dist;

   resample_cur = cur - (int) cur;
   resample_psampl = (double) (input[in_pos2 * 2 + 0]);
   resample_psampr = (double) (input[in_pos2 * 2 + 1]);
}

float lpf_wl1=0.,lpf_wl2=0.;
float lpf_wr1=0.,lpf_wr2=0.;
void lowpass_filter(int16_t *output, unsigned int output_samples)
{
   // low pass filter
//#define DIRECT_FORM_I
#define DIRECT_FORM_II
#ifdef DIRECT_FORM_I
   static float el1=0.,el2=0.,sl=0.,sl1=0.,sl2=0.;
   static float er1=0.,er2=0.,sr=0.,sr1=0.,sr2=0.;
   float el,er;
   for (uint32_t i = 0; i < output_samples; i++)
   {
      el =output[2*i+0];
      er =output[2*i+1];

      sl=b0[11]*el+b1[11]*el1+b2[11]*el2+a1[11]*sl1+a2[11]*sl2;
      sr=b0[11]*er+b1[11]*er1+b2[11]*er2+a1[11]*sr1+a2[11]*sr2;

      // output gain
      int32_t ol=sl*vl;
      int32_t or=sr*vr;

      //saturation to int16
      ol=ssat16(ol);
      or=ssat16(or);

      output[2*i+0]=((int16_t)ol);
      output[2*i+1]=((int16_t)or);

      el2=el1;
      el1=el;
      er2=er1;
      er1=er;
      sl2=sl1;
      sl1=sl;
      sr2=sr1;
      sr1=sr;
   }
#endif
#ifdef DIRECT_FORM_II
#ifdef AUDIO_DSP_NEON
   /* NEON: lane 0 = L, lane 1 = R. Direct Form II is a recurrence along time,
    * so the vector splits by CHANNEL, not by sample: v = {L, R}. The state pair
    * {w1,w2} is kept per channel in the two lanes, exactly mirroring the scalar
    * code, and the coefficients are broadcast with vdup_n_f32.
    *
    * vld1_f32 loads one stereo frame as {L,R} in two lanes, which is precisely
    * the two independent channel chains. */
   {
      const float32x2_t nb0 = vdup_n_f32(b0[10]);
      const float32x2_t nb1 = vdup_n_f32(b1[10]);
      const float32x2_t nb2 = vdup_n_f32(b2[10]);
      const float32x2_t na1 = vdup_n_f32(a1[10]);
      const float32x2_t na2 = vdup_n_f32(a2[10]);
      const float32x2_t ngain = vset_lane_f32(vr, vdup_n_f32(vl), 1);  /* {vl, vr} */
      /* Continue from the filter state kept between calls: lane0 = L uses
       * lpf_wl1/lpf_wl2, lane1 = R uses lpf_wr1/lpf_wr2. */
      float32x2_t w1 = vset_lane_f32(lpf_wr1, vdup_n_f32(lpf_wl1), 1);
      float32x2_t w2 = vset_lane_f32(lpf_wr2, vdup_n_f32(lpf_wl2), 1);

      for (uint32_t i = 0; i < output_samples; i++)
      {
         /* One stereo frame: two int16 samples {L, R}. The buffer holds int16,
          * NOT float: the pair has to be converted. vld1_s16 loads 4 int16
          * (two frames); vmovl+vget_low keeps the frame we want, and the
          * conversion is done in int32 before narrowing to float32x2. */
         int16x4_t xi = vld1_s16(output + 2*i);
         int32x4_t x32 = vmovl_s16(xi);                  /* {L,R,next_L,next_R} */
         float32x2_t x = vcvt_f32_s32(vget_low_s32(x32)); /* {L,R} as float */
         float32x2_t s;
         /* Cortex-A9 is VFPv3: no vfma_f32 (that needs VFPv4/ARMv8), so the
          * multiply-accumulate is spelled out as mul+add. */
         s  = vadd_f32(w1, vmul_f32(nb0, x));   /* s  = b0*x + w1 */
         w1 = vadd_f32(w2, vmul_f32(nb1, x));   /* w1 = b1*x + w2 */
         w1 = vadd_f32(w1, vmul_f32(na1, s));   /* w1 += a1*s */
         w2 = vadd_f32(vmul_f32(nb2, x), vmul_f32(na2, s)); /* w2 = b2*x + a2*s */
         /* Output gain: the scalar code uses vl for L and vr for R. */
         s = vmul_f32(s, ngain);
         /* float -> int32 (truncate, matching the scalar `int32_t ol=sl*vl`)
          * then saturating pack to int16 (matching ssat16). */
         int32x4_t v = vcvtq_s32_f32(vcombine_f32(s, s));
         int16x4_t h = vqmovn_s32(v);         /* saturate to int16 */
         output[2*i+0] = (int16_t)vget_lane_s16(h, 0);   /* L */
         output[2*i+1] = (int16_t)vget_lane_s16(h, 1);   /* R */
      }
      /* Persist the filter state for the next call (mirrors the scalar globals:
       * w1/w2 carry over, exactly like lpf_wl1/wr1/wl2/wr2 do). */
      lpf_wl1 = vget_lane_f32(w1, 0);  lpf_wr1 = vget_lane_f32(w1, 1);
      lpf_wl2 = vget_lane_f32(w2, 0);  lpf_wr2 = vget_lane_f32(w2, 1);
   }
#else
   float el,er;
   float sl,sr;
   for (uint32_t i = 0; i < output_samples; i++)
   {
      el =output[2*i+0];
      er =output[2*i+1];

      sl     = b0[10]*el          +lpf_wl1;
      lpf_wl1= b1[10]*el+a1[10]*sl+lpf_wl2;
      lpf_wl2= b2[10]*el+a2[10]*sl;
      sr     = b0[10]*er          +lpf_wr1;
      lpf_wr1= b1[10]*er+a1[10]*sr+lpf_wr2;
      lpf_wr2= b2[10]*er+a2[10]*sr;

      // output gain
      int32_t ol=sl*vl;
      int32_t or=sr*vr;

      //saturation to int16
      ol=ssat16(ol);
      or=ssat16(or);

      output[2*i+0]=((int16_t)ol);
      output[2*i+1]=((int16_t)or);
   }
#endif
#endif
}

float bpf_wl1[10]={0.},bpf_wl2[10]={0.};
float bpf_wr1[10]={0.},bpf_wr2[10]={0.};
void bandpass_filter(int band, int16_t *output, unsigned int output_samples)
{
   // low pass filter
//#define DIRECT_FORM_I
#define DIRECT_FORM_II
#ifdef DIRECT_FORM_I
   static float el1=0.,el2=0.,sl=0.,sl1=0.,sl2=0.;
   static float er1=0.,er2=0.,sr=0.,sr1=0.,sr2=0.;
   float el,er;
   for (uint32_t i = 0; i < output_samples; i++)
   {
      el =output[2*i+0];
      er =output[2*i+1];

      sl=b0[band]*el+b1[band]*el1+b2[band]*el2+a1[band]*sl1+a2[band]*sl2;
      sr=b0[band]*er+b1[band]*er1+b2[band]*er2+a1[band]*sr1+a2[band]*sr2;

      // output gain
      int32_t ol=sl*vl;
      int32_t or=sr*vr;

      //saturation to int16
      ol=ssat16(ol);
      or=ssat16(or);

      output[2*i+0]=((int16_t)ol);
      output[2*i+1]=((int16_t)or);

      el2=el1;
      el1=el;
      er2=er1;
      er1=er;
      sl2=sl1;
      sl1=sl;
      sr2=sr1;
      sr1=sr;
   }
#endif
#ifdef DIRECT_FORM_II
#ifdef AUDIO_DSP_NEON
   /* Same structure as lowpass_filter: lane 0 = L, lane 1 = R. This is the hot
    * one -- the equalizer runs up to 10 of these in cascade over the whole
    * period, and it alone measured ~1 ms per call. The "is this band flat?"
    * decision lives in equalizer(), not here. */
   {
      const float32x2_t nb0 = vdup_n_f32(b0[band]);
      const float32x2_t nb1 = vdup_n_f32(b1[band]);
      const float32x2_t nb2 = vdup_n_f32(b2[band]);
      const float32x2_t na1 = vdup_n_f32(a1[band]);
      const float32x2_t na2 = vdup_n_f32(a2[band]);
      /* Continue from the per-band state kept between calls. */
      float32x2_t w1 = vset_lane_f32(bpf_wr1[band], vdup_n_f32(bpf_wl1[band]), 1);
      float32x2_t w2 = vset_lane_f32(bpf_wr2[band], vdup_n_f32(bpf_wl2[band]), 1);

      for (uint32_t i = 0; i < output_samples; i++)
      {
         /* One stereo frame, as in lowpass_filter: the buffer is int16, not
          * float. */
         int16x4_t xi = vld1_s16(output + 2*i);
         int32x4_t x32 = vmovl_s16(xi);                  /* {L,R,next_L,next_R} */
         float32x2_t x = vcvt_f32_s32(vget_low_s32(x32)); /* {L,R} as float */
         float32x2_t s;
         /* Cortex-A9 is VFPv3: no vfma_f32 (that needs VFPv4/ARMv8), so the
          * multiply-accumulate is spelled out as mul+add. */
         s  = vadd_f32(w1, vmul_f32(nb0, x));   /* s  = b0*v + w1 */
         w1 = vadd_f32(w2, vmul_f32(nb1, x));   /* w1 = b1*x + w2 */
         w1 = vadd_f32(w1, vmul_f32(na1, s));   /* w1 += a1*s */
         w2 = vadd_f32(vmul_f32(nb2, x), vmul_f32(na2, s)); /* w2 = b2*x + a2*s */
         /* Output gain is 1.0 in the bandpass, so no multiply here (matches
          * the scalar `int32_t ol=sl;`). Truncate then saturate to int16. */
         int32x4_t v = vcvtq_s32_f32(vcombine_f32(s, s));
         int16x4_t h = vqmovn_s32(v);
         output[2*i+0] = (int16_t)vget_lane_s16(h, 0);   /* L */
         output[2*i+1] = (int16_t)vget_lane_s16(h, 1);   /* R */
      }
      /* Persist the per-band state for the next call. */
      bpf_wl1[band] = vget_lane_f32(w1, 0);  bpf_wr1[band] = vget_lane_f32(w1, 1);
      bpf_wl2[band] = vget_lane_f32(w2, 0);  bpf_wr2[band] = vget_lane_f32(w2, 1);
   }
#else
   float el,er;
   float sl,sr;
   for (uint32_t i = 0; i < output_samples; i++)
   {
      el =output[2*i+0];
      er =output[2*i+1];

      sl           = b0[band]*el            +bpf_wl1[band];
      bpf_wl1[band]= b1[band]*el+a1[band]*sl+bpf_wl2[band];
      bpf_wl2[band]= b2[band]*el+a2[band]*sl;
      sr           = b0[band]*er            +bpf_wr1[band];
      bpf_wr1[band]= b1[band]*er+a1[band]*sr+bpf_wr2[band];
      bpf_wr2[band]= b2[band]*er+a2[band]*sr;

      // output gain is 1.0
      int32_t ol=sl;
      int32_t or=sr;

      //saturation to int16
      ol=ssat16(ol);
      or=ssat16(or);

      output[2*i+0]=((int16_t)ol);
      output[2*i+1]=((int16_t)or);
   }
#endif
#endif
}

extern uint32_t audio_params[];
void equalizer(int16_t *output, unsigned int output_samples)
{
   /* Fast path: a flat equalizer (every band at 50) must cost nothing. Check it
    * once up front instead of walking the cascade; this is the common case when
    * the user never touched the EQ, and it measured ~1 ms per call when the
    * bands were wrongly considered active. */
   int active = 0;
   for (int i = 0; i < 10; i++)
      if (audio_params[AP_DSP_SET_EQ_BAND1+i] != 50) active = 1;
   if (!active) return;

   for(int i=0;i<10;i++)
   {
      if(audio_params[AP_DSP_SET_EQ_BAND1+i]!=50)
         bandpass_filter(i,output,output_samples);
   }
}

void reset_resampling() {
   resample_cur = 0;
   resample_psampl = 0;
   resample_psampr = 0;
}

void audio_set_tx_buffer(uint8_t* addr) {
   DEBUG_AUDIO("[audio] set tx buffer: %p\n", addr);
   audio_tx_buffer = addr;
   reset_resampling();
}

void audio_silence() {
   memset(audio_tx_buffer, 0, RTG_AUDIO_TX_BUFFER_SIZE);
   reset_resampling();
   lpf_wl1=0.;lpf_wl2=0.;
   lpf_wr1=0.;lpf_wr2=0.;
   for(int i=0;i<10;i++)
   {
      bpf_wl1[i]=0.;bpf_wl2[i]=0.;
      bpf_wr1[i]=0.;bpf_wr2[i]=0.;
   }
}

double flt_omega(double fs, double f0) {
   return(2.0 * M_PI * (f0 / fs));
}

double flt_alpha(double fs, double f0) {
   double omega = flt_omega(fs, f0);
   double Q = 1.0 / sqrt(2.0);
   return(sin(omega) / (2.0 * Q));
}
double eq_omega(double fs, double f0) {
   return(2.0 * M_PI * (f0 / fs));
}

double eq_alpha(double fs, double f0) {
   double omega = eq_omega(fs, f0);
   double Q = 1.2247449;
   return(sin(omega) / (2.0 * Q));
}

void audio_adau_set_eq_gain(int band, double gain)
{
   if(band > 9) return;
   static const double BandFreqs[10] = {
      31.25, 62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0, 16000.0
   };
   double dBBoost = ((float)gain-50.0f)*12.0/50.0;
   double gainLinear = 1.0;
   double A= pow(10.0, dBBoost / 20.0);
   double fs = 48000.0f;
   double f0 = BandFreqs[band];

   double omega = eq_omega(fs, f0);
   double alpha = eq_alpha(fs, f0);

   double _a0 = 1.0 + alpha/A;
   double _a1 = -2.0 * cos(omega);
   double _a2 = 1.0 - alpha/A;
   double _b0 = (1 + alpha*A) * gainLinear;
   double _b1 = -(2.0 * cos(omega)) * gainLinear;
   double _b2 = (1.0 - alpha*A) * gainLinear;

   _a1 /= _a0;
   _a2 /= _a0;
   _b0 /= _a0;
   _b1 /= _a0;
   _b2 /= _a0;

   _a1 = -_a1;
   _a2 = -_a2;

   b0[band]=_b0;
   b1[band]=_b1;
   b2[band]=_b2;
   a1[band]=_a1;
   a2[band]=_a2;
}

void audio_adau_set_lpf_params(int f0) {
   double fs = 48000.0;
   if(f0<10) f0 = 10;
   double omega = flt_omega(fs, f0);
   double alpha = flt_alpha(fs, f0);

   double _a0 = 1.0 + alpha;
   double _a1 = -2.0 * cos(omega);
   double _a2 = 1.0 - alpha;
   double _b0 = (1.0 - cos(omega)) / 2.0;
   double _b1 = 1.0 - cos(omega);
   double _b2 = _b0;

   _a1 /= _a0;
   _a2 /= _a0;
   _b0 /= _a0;
   _b1 /= _a0;
   _b2 /= _a0;

   _a1 = -_a1;
   _a2 = -_a2;

   b0[10]=_b0;
   b1[10]=_b1;
   b2[10]=_b2;
   a1[10]=_a1;
   a2[10]=_a2;
}

// vol range: 0-255. 127 = 0db
void audio_adau_set_mixer_vol(int vol1, int vol2) {
   // FIXME not applied
   double v1 = ((double)vol1)/127.0;
   double v2 = ((double)vol2)/127.0;

   printf("NOT APPLIED [vol] v1: %f v2: %f\n", v1, v2);
}

void audio_adau_set_vol_pan(int vol, int pan) {
   vl=vr=vol*0.02;
   if(pan>50) vl=(vl*(100-pan))*0.02;
   if(pan<50) vr=(vr*(pan-0  ))*0.02;
}
void audio_adau_set_prefactor(int vol) {
   preamp=(int32_t)(pow(10,0.012*vol-0.6)*64); // 0 <-> 100 == -12dB <-> 12dB
}
