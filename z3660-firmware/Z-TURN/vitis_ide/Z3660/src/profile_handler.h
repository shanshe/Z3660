/*
 * profile_handler.h
 *
 * PROFILE_HANDLER: times how long a register *handler* takes, as opposed to
 * the ACK handshake.
 *
 * PROFILE_ACK_REQUEST (rtg.c) and PROFILE_EMU_ACK (cpu_emulator.c) time the
 * READ_WRITE_ACK handshake / the Core 1 spin. Both start AFTER the handler has
 * run, so the heavy work is invisible to them: the audio DSP and the SCSI I/O
 * happen on this side of the ACK, with the 68k stalled for all of it, while the
 * ACK histograms happily report ~1 us. See NOTES_blocking_regs.md.
 *
 * This instruments the other half. Its serve paths:
 *
 *   060 real  -> rtg.c          (rtg_thread, GPIO loop)        [owner: PH_IMPL]
 *   emulator  -> cpu_emulator.c (emulator_thread, Core 1)
 *   audio DSP -> audio_dsp.c    (portable library, via a hook)
 *
 * DESIGN: there is exactly ONE definition of the histogram state and ph_report,
 * in the TU that defines PH_IMPL before including this header (rtg.c). Every
 * other TU gets only the declaration and calls into it. This matters: with a
 * `static` definition the counters would be duplicated per translation unit and
 * the DSP hook installed in rtg_services_fw.c would fill a private copy that is
 * never printed.
 *
 * PORTABILITY: this header must NOT pull in Xilinx headers, because audio_dsp.c
 * lives in the portable library and is ALSO compiled by the host/emulator builds
 * (z3660_rtg_host, fs-uae) which have no xtime_l.h. The tick type is therefore
 * parameterised by PH_TYPE, which every including TU defines *before* including
 * this header (XTime in the firmware). Where PH_TYPE is absent the instrument
 * degrades to a no-op, which is the case for host/emulator builds.
 *
 * Histogram + max + avg, split by class of register and by DSP section.
 * Only printf; no behaviour change.
 *
 *     make -C Z3660 && flash
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef PROFILE_HANDLER_H_
#define PROFILE_HANDLER_H_

#if defined(PH_TYPE)

/* Register/handler classes. */
#define PH_RTG    0
#define PH_SCSI   1
#define PH_FLOPPY 2

/* Sub-sections of the audio DSP path, instrumented separately because the whole
 * "HANDLER rtg" bucket is dominated by it (avg ~100-135us, max ~1.18ms with a
 * flat ceiling = a deterministic cost, i.e. the DSP, not a queue). These break
 * that budget down so we know whether the fix is the resampler, the equalizer
 * or the codec itself. */
#define PH_DSP_SWAB     3   /* byteswap + preamp */
#define PH_DSP_RESAMPLE 4   /* resample_s16 (double arithmetic, no NEON) */
#define PH_DSP_EQ       5   /* equalizer: up to 10 bandpass biquads */
#define PH_DSP_LPF      6   /* lowpass_filter biquad */
#define PH_DSP_DECODE   7   /* rtg_audio_decoder_read_frames */
#define PH_SLOTS_ALL    8

#define PH_REPORT_EVERY 2000

void ph_report(int slot, PH_TYPE raw_ticks);

#ifdef PH_IMPL   /* exactly one TU (rtg.c) provides the definition */

#include <stdio.h>
#include <stdint.h>

/* Defined in main.c; returns the CPU clock in Hz (XTime counts at half of it). */
uint32_t get_current_cpu_frequency(void);

static const char *ph_name[PH_SLOTS_ALL] = {
   "rtg", "scsi", "floppy",
   "dsp-swab", "dsp-resample", "dsp-eq", "dsp-lpf", "dsp-decode"
};
static struct {
   uint32_t h[4];      /* <10us <50us <100us >=100us */
   PH_TYPE  max;       /* worst case, in us */
   uint64_t total;     /* sum of all samples, in us */
   uint32_t n;         /* samples in the current window */
} ph[PH_SLOTS_ALL];
static uint32_t ph_div = 0;

void ph_report(int slot, PH_TYPE raw_ticks)
{
   PH_TYPE us;
   if (ph_div == 0) {
      ph_div = get_current_cpu_frequency() / 2000000;
      if (ph_div == 0) ph_div = 333;
   }
   us = raw_ticks / ph_div;
   if (us > ph[slot].max) ph[slot].max = us;
   ph[slot].total += (uint64_t)us;
   ph[slot].n++;
   if      (us <  10) ph[slot].h[0]++;
   else if (us <  50) ph[slot].h[1]++;
   else if (us < 100) ph[slot].h[2]++;
   else               ph[slot].h[3]++;

   /* Report every PH_REPORT_EVERY samples of THIS class, so a rare class (scsi
    * without disk activity) is not starved by a busy one (rtg with audio). */
   if (ph[slot].n >= PH_REPORT_EVERY) {
      printf("HANDLER %s: <10us=%lu <50us=%lu <100us=%lu >=100us=%lu | "
             "max=%lluus avg=%lluus (n=%lu, div=%lu)\n",
             ph_name[slot],
             (unsigned long)ph[slot].h[0], (unsigned long)ph[slot].h[1],
             (unsigned long)ph[slot].h[2], (unsigned long)ph[slot].h[3],
             (unsigned long long)ph[slot].max,
             ph[slot].n ? (unsigned long long)(ph[slot].total / ph[slot].n) : 0,
             (unsigned long)ph[slot].n, (unsigned long)ph_div);
      ph[slot].h[0]=ph[slot].h[1]=ph[slot].h[2]=ph[slot].h[3]=0;
      ph[slot].max=0; ph[slot].total=0; ph[slot].n=0;
   }
}

#endif /* PH_IMPL */

#else  /* no PH_TYPE: host/emulator build -> instrument is a no-op */

#define PH_RTG    0
#define PH_SCSI   1
#define PH_FLOPPY 2
#define PH_DSP_SWAB     0
#define PH_DSP_RESAMPLE 0
#define PH_DSP_EQ       0
#define PH_DSP_LPF      0
#define PH_DSP_DECODE   0
#define ph_report(slot, ticks) do {} while (0)

#endif /* PH_TYPE */
#endif /* PROFILE_HANDLER_H_ */
