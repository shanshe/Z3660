/*
 * rtg_audio.h - Portable audio decoder of the RTG library
 *
 * Decodes a compressed audio file (MP3/Vorbis/WAV) to stereo s16
 * PCM. Uses miniaudio (dr_mp3/dr_wav/stb_vorbis) as backend, with
 * MA_NO_DEVICE_IO (no device I/O: decoding only).
 *
 * This is the portable equivalent of the old miniaudio_glue.c of the firmware
 * (src/mp3/, already removed). The firmware uses these same functions to
 * feed the audio pipeline (resample + equalizer + lowpass in
 * audio_dsp.c). The host calls this API to obtain the decoded PCM and
 * play it with SDL.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTG_AUDIO_H_
#define RTG_AUDIO_H_

#include <stdint.h>
#include <stddef.h>

/* Read/seek callbacks of the compressed MP3. The consumer provides them to
 * read the audio from ITS circular buffer (FIFO), because the compressed file
 * is never sent whole (large files overflow the reserved audio
 * memory). They are the "hardware"-dependent part: on the Z3660 they read from
 * AUDIO_TX_BUFFER_ADDRESS; on fs-uae from the simulated RTG memory.
 *
 * read_cb: reads up to `size` bytes of the MP3 into `buf`. Returns 0 on success and
 *          writes into *bytes_read the number of bytes actually read (0 = FIFO
 *          empty / end of data).
 * seek_cb: repositions the read. origin: 0=start, 1=current, 2=end.
 *          Returns 0 on success.
 * user_data: opaque pointer passed to both callbacks (e.g. the consumer's FIFO
 *            struct). */
typedef int (*rtg_audio_read_cb)(void *user_data, void *buf, size_t size,
                                 size_t *bytes_read);
typedef int (*rtg_audio_seek_cb)(void *user_data, int64_t offset, int origin);

/* Initializes the decoder over an in-memory buffer (MP3/Vorbis/WAV depending
 * on the content). Returns 1 on success, 0 on failure. Only one decoder can
 * be active at a time (global state, same as in the firmware). */
int rtg_audio_decoder_init(const uint8_t *data, size_t size);

/* Initializes the decoder over a circular FIFO (the MP3 is read in chunks via
 * the callbacks, not all at once). Returns 1 on success, 0 on failure. */
int rtg_audio_decoder_init_fifo(rtg_audio_read_cb read_cb,
                                rtg_audio_seek_cb seek_cb,
                                void *user_data);

/* Decodes up to max_frames stereo frames (each frame = 2 s16 L/R samples)
 * into out. Returns the number of FRAMES actually decoded (0 = end or no
 * more data). max_frames is in stereo frames, NOT in samples. */
int rtg_audio_decoder_read_frames(int16_t *out, int max_frames);

/* Output sample rate (Hz). */
int rtg_audio_decoder_get_sample_rate(void);

/* Output channels (usually 2). */
int rtg_audio_decoder_get_channels(void);

/* Closes the current decoder and frees resources. */
void rtg_audio_decoder_close(void);

#endif /* RTG_AUDIO_H_ */
