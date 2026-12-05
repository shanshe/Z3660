/*
 * rtg_audio.c - Portable audio decoder of the RTG library
 *
 * Wraps miniaudio (dr_mp3/dr_wav/stb_vorbis) to decode an audio file
 * to stereo s16 PCM, without device I/O (MA_NO_DEVICE_IO).
 * It is the portable equivalent of the firmware's former miniaudio_glue.c
 * (src/mp3/, already removed).
 *
 * The API (rtg_audio_decoder_*) returns stereo frames: each frame is 2
 * int16_t samples (L, R). This matches what the firmware audio pipeline and
 * SDL2 (SDL_AUDIO_S16LSB) expect.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* miniaudio configuration: decoding only, no device I/O.
 * Must be defined BEFORE including miniaudio.h. */
#define MA_DR_FLAC_NO_STDIO
#define MA_DR_MP3_NO_STDIO
#define MA_DR_WAV_NO_STDIO
#define STB_VORBIS_NO_STDIO
#define MA_USE_STDINT
#define MA_NO_PTHREAD_IN_HEADER
#define MA_ENABLE_ONLY_SPECIFIC_BACKENDS
#define MA_ENABLE_NULL
#define MA_NO_ENCODING
#define MA_NO_DEVICE_IO
#define MA_NO_RESOURCE_MANAGER
#define MA_NO_NODE_GRAPH
#define MA_NO_ENGINE
#define MA_NO_THREADING
#define MA_NO_GENERATION
#define MA_NO_RUNTIME_LINKING
#define MA_HAS_VORBIS

#include "stb_vorbis.c"
#include "miniaudio.h"

#include "rtg_audio.h"

/* Only one decoder active at a time (same as the firmware). */
static ma_decoder g_decoder;
static int g_initialized = 0;

int rtg_audio_decoder_init(const uint8_t *data, size_t size)
{
    ma_decoder_config config;
    int result;

    if (!data || size == 0) return 0;
    rtg_audio_decoder_close();

    config = ma_decoder_config_init(ma_format_s16, 2, 48000);
    config.encodingFormat = ma_encoding_format_unknown;

    result = ma_decoder_init_memory(data, size, &config, &g_decoder);
    if (result != MA_SUCCESS) {
        g_initialized = 0;
        return 0;
    }
    g_initialized = 1;
    return 1;
}

/* FIFO context: miniaudio only accepts one pUserData, so we pack the library
 * callbacks + the consumer user_data into a struct.
 *
 * It must be a FILE-SCOPE object, NOT read back from pDecoder->pUserData:
 * miniaudio wraps our callbacks in ma_decoder_on_read/on_seek, which pass the
 * ma_decoder* itself as pUserData. Reading that as a rtg_audio_fifo_ctx* yields
 * garbage. Only one decoder is active at a time, so a single static is enough. */
typedef struct {
    rtg_audio_read_cb read_cb;
    rtg_audio_seek_cb seek_cb;
    void *user_data;
} rtg_audio_fifo_ctx;

static rtg_audio_fifo_ctx g_fifo_ctx;

/* Adapters from the library callbacks to miniaudio's. */
static ma_result rtg_audio_ma_read_cb(ma_decoder *pDecoder, void *buf,
                                      size_t size, size_t *pBytesRead)
{
    rtg_audio_fifo_ctx *ctx = &g_fifo_ctx;
    size_t bytes_read = 0;
    int result;

    (void)pDecoder;   /* NOT our context: miniaudio passes its own ma_decoder* */
    if (!ctx->read_cb) { *pBytesRead = 0; return MA_ERROR; }
    result = ctx->read_cb(ctx->user_data, buf, size, &bytes_read);
    *pBytesRead = bytes_read;
    if (result != 0) return MA_ERROR;
    /* Report EOF explicitly. ma_decoder__on_read_memory returns MA_AT_END at
     * the end of the stream and miniaudio's backend probing and the Vorbis
     * push-init loop rely on that to stop; returning MA_SUCCESS with 0 bytes
     * makes them loop without progress. A short (but non-zero) read means
     * "no more data right now", which is NOT end of stream. */
    if (bytes_read == 0) return MA_AT_END;
    return MA_SUCCESS;
}

static ma_result rtg_audio_ma_seek_cb(ma_decoder *pDecoder, ma_int64 offset,
                                      ma_seek_origin origin)
{
    rtg_audio_fifo_ctx *ctx = &g_fifo_ctx;
    int ma_origin;

    (void)pDecoder;   /* see rtg_audio_ma_read_cb */

    if (!ctx || !ctx->seek_cb) return MA_ERROR;
    ma_origin = (origin == ma_seek_origin_start) ? 0
               : (origin == ma_seek_origin_current) ? 1 : 2;
    return (ctx->seek_cb(ctx->user_data, offset, ma_origin) == 0)
           ? MA_SUCCESS : MA_ERROR;
}

int rtg_audio_decoder_init_fifo(rtg_audio_read_cb read_cb,
                                rtg_audio_seek_cb seek_cb,
                                void *user_data)
{
    ma_decoder_config config;
    int result;

    if (!read_cb || !seek_cb) return 0;
    rtg_audio_decoder_close();

    g_fifo_ctx.read_cb = read_cb;
    g_fifo_ctx.seek_cb = seek_cb;
    g_fifo_ctx.user_data = user_data;

    config = ma_decoder_config_init(ma_format_s16, 2, 48000);
    config.encodingFormat = ma_encoding_format_unknown;

    result = ma_decoder_init(rtg_audio_ma_read_cb, rtg_audio_ma_seek_cb,
                             &g_fifo_ctx, &config, &g_decoder);
    if (result != MA_SUCCESS) {
        g_initialized = 0;
        return 0;
    }
    g_initialized = 1;
    return 1;
}

int rtg_audio_decoder_read_frames(int16_t *out, int max_frames)
{
    ma_uint64 frames_read;

    if (!g_initialized || !out || max_frames <= 0) return 0;

    if (ma_decoder_read_pcm_frames(&g_decoder, out, (ma_uint64)max_frames,
                                   &frames_read) != MA_SUCCESS) {
        return 0;
    }
    return (int)frames_read;
}

int rtg_audio_decoder_get_sample_rate(void)
{
    if (!g_initialized) return 0;
    return (int)g_decoder.outputSampleRate;
}

int rtg_audio_decoder_get_channels(void)
{
    if (!g_initialized) return 0;
    return (int)g_decoder.outputChannels;
}

void rtg_audio_decoder_close(void)
{
    if (g_initialized) {
        ma_decoder_uninit(&g_decoder);
        g_initialized = 0;
    }
}

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"
