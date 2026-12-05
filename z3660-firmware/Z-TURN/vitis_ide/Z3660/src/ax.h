/*
 * ax.h
 *
 *  Created on: 27 sept. 2022
 *      Author: shanshe
 */

#ifndef SRC_AX_H_
#define SRC_AX_H_

#include <stdint.h>
#include "z3660_rtg_lib/audio_dsp.h"

/* The portable audio processing (filters, resample, equalizer, swab,
 * silence) lives in z3660_rtg_lib/audio_dsp.c/.h. This header declares the
 * Z3660-specific I2S/AudioFormatter hardware. */

int audio_adau_init(int program_dsp);
void audio_init_i2s();
void isr_audio_tx(void *dummy);

void audio_set_interrupt_enabled(int en);
void audio_clear_interrupt();
uint32_t audio_get_interrupt();
void audio_set_tx_buffer(uint8_t* addr);
void audio_set_rx_buffer(uint8_t* addr);

void audio_debug_timer(int zdata);

void audio_program_adau(uint8_t* program, uint32_t program_len);
void audio_program_adau_params(uint8_t* params, uint32_t param_len);

void audio_reset(void);

#define JUSTIFY_ENABLE 1
#define JUSTIFY_DISABLE 0

#endif /* SRC_AX_H_ */
