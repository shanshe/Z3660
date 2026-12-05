/*
 * rtg_video.c - Portable MPEG video decoder of the RTG library
 *
 * Wraps PL_MPEG with a streaming API. It is the portable equivalent of the
 * firmware's ARM handler (src/mpg/pl_mpeg_arm/pl_mpeg_handler.c), but without
 * 68k shared memory, card registers or Xilinx timers.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mpg/pl_mpeg.h"
#include "mpg/pl_mpeg_convert.h"
#include "mpg/pl_mpeg_hal.h"
#include "rtg_video.h"

struct rtg_video_ctx {
    plm_t *plm;               /* PL_MPEG decoder */
    plm_buffer_t *buffer;     /* input buffer (appending) */
    int started;              /* headers parsed? */
};

/* Cache flush: no-op on host (the HAL implements it). */
void plm_hal_flush_cache(uintptr_t addr, uint32_t len)
{
    (void)addr; (void)len;
}

rtg_video_ctx *rtg_video_create(void)
{
    rtg_video_ctx *ctx = calloc(1, sizeof(*ctx));
    if (!ctx) return NULL;
    /* 4MB ring buffer (like the ARM firmware uses plm_buffer_create_with_capacity):
     * discards already-read data, so the buffer does not grow without limit and the
     * app can do real backpressure (the dispatcher internal buffer empties as
     * PL_MPEG consumes). With for_appending, PL_MPEG accumulated the whole file in
     * memory and the app read it all at once without throttling. */
    ctx->buffer = plm_buffer_create_with_capacity(4 * 1024 * 1024);
    if (!ctx->buffer) {
        free(ctx);
        return NULL;
    }
    return ctx;
}

void rtg_video_feed(rtg_video_ctx *ctx, const uint8_t *data, size_t size)
{
    if (!ctx || !data || size == 0) return;
    plm_buffer_write(ctx->buffer, (uint8_t *)data, size);
}

size_t rtg_video_get_buffered(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->buffer) return 0;
    return plm_buffer_get_remaining(ctx->buffer);
}

/* Marks the end of the stream: no more data will be written. Must be called
 * right after the last rtg_video_feed(). Without this, PL_MPEG never detects
 * the end of playback (plm_has_ended stays FALSE) and the app cannot close
 * itself when the video finishes. */
void rtg_video_signal_end(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->buffer) return;
    plm_buffer_signal_end(ctx->buffer);
}

int rtg_video_start(rtg_video_ctx *ctx)
{
    size_t remaining;
    if (!ctx || ctx->started) return 0;

    remaining = plm_buffer_get_remaining(ctx->buffer);
    if (remaining < 65536) return 0;   /* we need enough data for headers */

    ctx->plm = plm_create_with_buffer(ctx->buffer, 0); /* no destroy buffer */
    if (!ctx->plm) return 0;
    ctx->started = 1;

    /* Configure: video and audio enabled, no loop. */
    plm_set_loop(ctx->plm, 0);
    plm_set_audio_enabled(ctx->plm, 1);
    return 1;
}

int rtg_video_decode_video(rtg_video_ctx *ctx, rtg_video_frame *out)
{
    plm_frame_t *f;
    if (!ctx || !ctx->started || !ctx->plm || !out) return 0;
    f = plm_decode_video(ctx->plm);
    if (!f) return 0;
    out->time = f->time;
    out->width = f->width;
    out->height = f->height;
    out->y = f->y.data;
    out->cr = f->cr.data;
    out->cb = f->cb.data;
    out->y_stride = f->y.width;
    out->chroma_stride = f->cr.width;
    return 1;
}

int rtg_video_decode_audio(rtg_video_ctx *ctx, rtg_video_audio *out)
{
    static int16_t pcm[PLM_AUDIO_SAMPLES_PER_FRAME * 2];
    plm_samples_t *s;
    if (!ctx || !ctx->started || !ctx->plm || !out) return 0;
    s = plm_decode_audio(ctx->plm);
    if (!s || s->count == 0) return 0;

    /* Convert interleaved float (-1..1) to s16 PCM. */
    for (unsigned int i = 0; i < s->count * 2; i++) {
        float v = s->interleaved[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        pcm[i] = (int16_t)(v * 32767.0f);
    }
    out->time = s->time;
    out->count = s->count;
    out->pcm = pcm;
    return 1;
}

uint32_t rtg_video_get_width(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0;
    return (uint32_t)plm_get_width(ctx->plm);
}

uint32_t rtg_video_get_height(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0;
    return (uint32_t)plm_get_height(ctx->plm);
}

double rtg_video_get_framerate(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0.0;
    return plm_get_framerate(ctx->plm);
}

int rtg_video_get_samplerate(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0;
    return plm_get_samplerate(ctx->plm);
}

int rtg_video_has_audio(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0;
    return plm_get_num_audio_streams(ctx->plm) > 0;
}

/* Has playback ended? (real end of stream, not end of reading).
 * PL_MPEG may have frames in its internal pipeline still to emit even though
 * the input buffer is already empty, so this is the correct signal for the
 * app to close itself when the video finishes. */
int rtg_video_has_ended(rtg_video_ctx *ctx)
{
    if (!ctx || !ctx->started || !ctx->plm) return 0;
    return plm_has_ended(ctx->plm);
}

void rtg_video_yuv_to_argb(const rtg_video_frame *frame, uint32_t *framebuffer,
                           int pitch, int overlay_x, int overlay_y)
{
    plm_frame_t f;
    if (!frame || !framebuffer) return;

    /* Build a temporary plm_frame_t pointing to the frame planes. */
    f.time = frame->time;
    f.width = frame->width;
    f.height = frame->height;
    f.y.width = frame->y_stride;
    f.y.height = frame->height;
    f.y.data = (uint8_t *)frame->y;
    f.cr.width = frame->chroma_stride;
    f.cr.height = frame->height / 2;
    f.cr.data = (uint8_t *)frame->cr;
    f.cb.width = frame->chroma_stride;
    f.cb.height = frame->height / 2;
    f.cb.data = (uint8_t *)frame->cb;

    plm_yuv_to_argb(&f, framebuffer, (int)frame->width, (int)frame->height,
                    pitch, overlay_x, overlay_y, 0, 0);
}

void rtg_video_destroy(rtg_video_ctx *ctx)
{
    if (!ctx) return;
    if (ctx->plm) {
        plm_destroy(ctx->plm);   /* destroy_when_done=0, buffer is freed separately */
        ctx->plm = NULL;
    }
    if (ctx->buffer) {
        plm_buffer_destroy(ctx->buffer);
        ctx->buffer = NULL;
    }
    free(ctx);
}
