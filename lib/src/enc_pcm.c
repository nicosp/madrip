/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Raw PCM and WAV: the samples as on the disc, 16-bit little-endian
 * stereo, WAV with a 44-byte RIFF header in front.
 */

#include <string.h>

#include "encoder.h"

#define CHUNK_FRAMES MADRIP_FRAMES_PER_SECTOR
#define CHUNK_SAMPLES (CHUNK_FRAMES * MADRIP_CHANNELS)

typedef struct pcm_stream {
    FILE *file;
    bool wav;
    uint64_t frames_expected;
    uint64_t frames_written;
    unsigned char buf[CHUNK_SAMPLES * 2];
} pcm_stream;

static void put_le16(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void put_le32(unsigned char *p, uint32_t v)
{
    put_le16(p, v);
    put_le16(p + 2, v >> 16);
}

/* The largest data a 32-bit RIFF size can describe. */
#define WAV_MAX_BYTES (UINT32_MAX - 36)

static bool write_wav_header(FILE *f, uint64_t frames)
{
    uint64_t bytes = frames * MADRIP_CHANNELS * 2;
    uint32_t data = bytes > WAV_MAX_BYTES ? WAV_MAX_BYTES : (uint32_t)bytes;
    const uint32_t block = MADRIP_CHANNELS * MADRIP_BITS_PER_SAMPLE / 8;
    unsigned char h[44];
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + data);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    put_le16(h + 20, 1); /* PCM */
    put_le16(h + 22, MADRIP_CHANNELS);
    put_le32(h + 24, MADRIP_SAMPLE_RATE);
    put_le32(h + 28, MADRIP_SAMPLE_RATE * block);
    put_le16(h + 32, block);
    put_le16(h + 34, MADRIP_BITS_PER_SAMPLE);
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data);
    return fwrite(h, sizeof(h), 1, f) == 1;
}

static madrip_status open_common(pcm_stream *s, FILE *file, uint64_t frames,
                                 bool wav, madrip_error *err)
{
    s->file = file;
    s->wav = wav;
    s->frames_expected = frames;
    if (wav && !write_wav_header(file, frames))
        return madrip_set_error(err, MADRIP_ERR_SINK,
                                "cannot write the WAV header");
    return MADRIP_OK;
}

static madrip_status pcm_open(void *stream, const void *settings, FILE *file,
                              const madrip_tags *tags, uint64_t frames,
                              madrip_error *err)
{
    (void)settings;
    (void)tags;
    return open_common(stream, file, frames, false, err);
}

static madrip_status wav_open(void *stream, const void *settings, FILE *file,
                              const madrip_tags *tags, uint64_t frames,
                              madrip_error *err)
{
    (void)settings;
    (void)tags;
    return open_common(stream, file, frames, true, err);
}

static madrip_status pcm_write(void *stream, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    pcm_stream *s = stream;
    while (frames) {
        size_t n = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        madrip_samples_to_le(samples, n * MADRIP_CHANNELS, s->buf);
        if (fwrite(s->buf, 4, n, s->file) != n)
            return madrip_set_error(err, MADRIP_ERR_SINK, "cannot write");
        s->frames_written += n;
        samples += n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status pcm_finish(void *stream, madrip_error *err)
{
    (void)stream;
    (void)err;
    return MADRIP_OK;
}

/* The header was written with the expected length; correct it if the
 * track came out otherwise and the file can be rewound. */
static madrip_status wav_finish(void *stream, madrip_error *err)
{
    pcm_stream *s = stream;
    if (s->frames_written == s->frames_expected)
        return MADRIP_OK;
    int64_t end = madrip_ftell64(s->file);
    if (end < 0 || madrip_fseek64(s->file, 0, SEEK_SET) != 0)
        return madrip_set_error(err, MADRIP_ERR_SINK,
                                "the WAV header gives the wrong length, and "
                                "the output cannot be rewound to fix it");
    if (!write_wav_header(s->file, s->frames_written) ||
        madrip_fseek64(s->file, end, SEEK_SET) != 0)
        return madrip_set_error(err, MADRIP_ERR_SINK,
                                "cannot rewrite the WAV header");
    return MADRIP_OK;
}

const madrip_encoder madrip_encoder_pcm = {
    .info = {
        .name = "pcm",
        .description = "Raw PCM: 16-bit signed little-endian stereo at "
                       "44.1 kHz, exactly as read",
        .extension = "pcm",
        .lossless = true,
        .tags = false,
        .options = "",
    },
    .stream_size = sizeof(pcm_stream),
    .open = pcm_open,
    .write = pcm_write,
    .finish = pcm_finish,
};

const madrip_encoder madrip_encoder_wav = {
    .info = {
        .name = "wav",
        .description = "WAV: PCM with a RIFF header",
        .extension = "wav",
        .lossless = true,
        .tags = false,
        .options = "",
    },
    .stream_size = sizeof(pcm_stream),
    .open = wav_open,
    .write = pcm_write,
    .finish = wav_finish,
};
