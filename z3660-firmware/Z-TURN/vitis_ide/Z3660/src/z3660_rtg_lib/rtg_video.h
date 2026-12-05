/*
 * rtg_video.h - Portable MPEG video decoder of the RTG library
 *
 * Wraps PL_MPEG (MPEG1/MPEG2) with a streaming API: the
 * decoder is fed in chunks (like the firmware FIFO) and video frames
 * (YUV→ARGB) and/or audio (s16 PCM) are decoded.
 *
 * Equivalent to the firmware's ARM handler (src/mpg/pl_mpeg_arm/pl_mpeg_handler.c)
 * but portable: no 68k shared memory, no card registers, no
 * Xilinx timers. The host (player) calls this API and presents the ARGB frame
 * and the PCM with SDL.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef RTG_VIDEO_H_
#define RTG_VIDEO_H_

#include <stdint.h>
#include <stddef.h>

/* Decoder state (opaque to the user). */
typedef struct rtg_video_ctx rtg_video_ctx;

/* Decoded video frame (YUV 4:2:0). */
typedef struct {
    double time;
    uint32_t width;
    uint32_t height;
    const uint8_t *y;
    const uint8_t *cr;
    const uint8_t *cb;
    uint32_t y_stride;
    uint32_t chroma_stride;
} rtg_video_frame;

/* Decoded audio samples (s16 PCM, interleaved L/R). */
typedef struct {
    double time;
    uint32_t count;           /* samples per channel (stereo frames) */
    const int16_t *pcm;       /* interleaved: [L0,R0,L1,R1,...] */
} rtg_video_audio;

/* Creates an empty video decoder (no data). The internal buffer is fed with
 * rtg_video_feed(). Returns NULL on failure. */
rtg_video_ctx *rtg_video_create(void);

/* Feeds the decoder with MPEG data (streaming). Can be called several times
 * as data arrives (like the firmware FIFO). */
void rtg_video_feed(rtg_video_ctx *ctx, const uint8_t *data, size_t size);

/* Bytes that PL_MPEG has not yet consumed from the input buffer (4MB ring).
 * It is the real backpressure signal: it decreases gradually as the decoder
 * consumes, so the consumer can refill only when it drops to half, instead of
 * reading at a constant rate. */
size_t rtg_video_get_buffered(rtg_video_ctx *ctx);

/* Marks the end of the stream: no more data will be written. Must be called
 * right after the last rtg_video_feed(). Without this, PL_MPEG never detects
 * the end of playback (plm_has_ended stays FALSE) and the app cannot close
 * itself when the video finishes. */
void rtg_video_signal_end(rtg_video_ctx *ctx);

/* Parses the headers and prepares the decoder. Must be called after feeding
 * enough data. Returns 1 if there is a video stream, 0 if not yet. */
int rtg_video_start(rtg_video_ctx *ctx);

/* Decodes the next video frame. Returns 1 and fills *out, or 0 if no frame
 * is available (end of stream or missing data). */
int rtg_video_decode_video(rtg_video_ctx *ctx, rtg_video_frame *out);

/* Decodes the next audio block (s16 stereo PCM). Returns 1 and fills *out,
 * or 0 if no audio is available. */
int rtg_video_decode_audio(rtg_video_ctx *ctx, rtg_video_audio *out);

/* Width/height/framerate/samplerate of the stream (0 if not yet known). */
uint32_t rtg_video_get_width(rtg_video_ctx *ctx);
uint32_t rtg_video_get_height(rtg_video_ctx *ctx);
double   rtg_video_get_framerate(rtg_video_ctx *ctx);
int      rtg_video_get_samplerate(rtg_video_ctx *ctx);

/* Does the stream have audio? */
int rtg_video_has_audio(rtg_video_ctx *ctx);

/* Has playback ended? (real end of stream, not end of reading).
 * PL_MPEG may have frames in its internal pipeline still to emit even though
 * the input buffer is already empty. */
int rtg_video_has_ended(rtg_video_ctx *ctx);

/* Converts a YUV frame to ARGB (4 bytes/px) into a framebuffer.
 * pitch in bytes; overlay_x/overlay_y offset the video. */
void rtg_video_yuv_to_argb(const rtg_video_frame *frame, uint32_t *framebuffer,
                           int pitch, int overlay_x, int overlay_y);

/* Closes and frees the decoder. */
void rtg_video_destroy(rtg_video_ctx *ctx);

#endif /* RTG_VIDEO_H_ */
