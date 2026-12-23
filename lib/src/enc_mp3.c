/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MP3, with LAME, tagged with ID3v2.4.  The file is the ID3 tag (with
 * padding, so that ReplayGain and the like are written in place later),
 * then LAME's frames.  The first frame is LAME's "Info"/"Xing" header,
 * written last, once the length is known: players take the exact length,
 * the encoder delay and the padding from it, for gapless playback.
 */

#include <stdlib.h>
#include <string.h>

#include <lame/lame.h>

#include "encoder.h"
#include "id3.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

typedef enum { MP3_MODE_UNSET, MP3_MODE_VBR, MP3_MODE_CBR } mp3_mode;

typedef struct mp3_settings {
    mp3_mode mode;
    long vbr_quality;
    /* CBR's; 0 unset.  Without a mode, a bitrate given says CBR (and 0,
     * VBR), as before there was a mode. */
    long bitrate;
    long padding;
} mp3_settings;

static void mp3_init(void *settings)
{
    mp3_settings *s = settings;
    s->mode = MP3_MODE_UNSET;
    s->vbr_quality = 2;
    s->bitrate = 0;
    s->padding = 4096;
}

static madrip_status mp3_set_option(void *settings, const char *name,
                                    const char *value, madrip_error *err)
{
    mp3_settings *s = settings;
    if (strcmp(name, "mode") == 0) {
        if (strcmp(value, "vbr") == 0 || strcmp(value, "VBR") == 0)
            s->mode = MP3_MODE_VBR;
        else if (strcmp(value, "cbr") == 0 || strcmp(value, "CBR") == 0)
            s->mode = MP3_MODE_CBR;
        else
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_OPTION_CHOICE,
                               N_("%s: %s is one of %s, not \"%s\""), "mp3",
                               "mode", "vbr, cbr", value);
        return MADRIP_OK;
    }
    if (strcmp(name, "vbr-quality") == 0) {
        if (madrip_parse_int(value, 0, 9, &s->vbr_quality))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "mp3",
                           "vbr-quality", 0, 9, value);
    }
    if (strcmp(name, "bitrate") == 0) {
        static const long rates[] = {0,   32,  40,  48,  56,  64,  80, 96,
                                     112, 128, 160, 192, 224, 256, 320};
        long r;
        if (madrip_parse_int(value, 0, 320, &r))
            for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++)
                if (rates[i] == r) {
                    s->bitrate = r;
                    return MADRIP_OK;
                }
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_CHOICE,
            N_("%s: %s is one of %s, not \"%s\""), "mp3", "bitrate",
            "32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320",
            value);
    }
    if (strcmp(name, "padding") == 0) {
        if (madrip_parse_int(value, 0, 1 << 20, &s->padding))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "mp3",
                           "padding", 0, 1048576, value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "mp3", name);
}

/* --------------------------------------------------------------------- */

#define CHUNK_FRAMES 4096
/* LAME's own bound: 1.25 times the samples, and 7200 bytes. */
#define MP3_BUF (CHUNK_FRAMES * 5 / 4 + 7200)

typedef struct mp3_stream {
    lame_global_flags *lame;
    FILE *file;
    int64_t audio_start; /* where the frames start, after the ID3 tag */
    short pcm[CHUNK_FRAMES * MADRIP_CHANNELS];
    unsigned char mp3[MP3_BUF];
} mp3_stream;

/* A tag of @tags and @picture with @padding bytes to spare. */
static unsigned char *build_tag(const madrip_tags *tags,
                                const madrip_picture *picture, size_t padding,
                                size_t *size)
{
    size_t bare;
    unsigned char *t = madrip_id3_build(tags, picture, 0, &bare);
    if (!t)
        return NULL;
    free(t);
    return madrip_id3_build(tags, picture, bare + padding, size);
}

static madrip_status write_all(FILE *f, const void *p, size_t n,
                               madrip_error *err)
{
    if (n && fwrite(p, 1, n, f) != n)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), "mp3");
    return MADRIP_OK;
}

static madrip_status mp3_open(void *stream, const void *settings, FILE *file,
                              const madrip_tags *tags,
                              const madrip_picture *picture, uint64_t frames,
                              madrip_error *err)
{
    mp3_stream *s = stream;
    const mp3_settings *cfg = settings;
    s->file = file;

    if (!(s->lame = lame_init()))
        return madrip_fail_memory(err);
    lame_set_num_channels(s->lame, MADRIP_CHANNELS);
    lame_set_in_samplerate(s->lame, MADRIP_SAMPLE_RATE);
    lame_set_out_samplerate(s->lame, MADRIP_SAMPLE_RATE);
    lame_set_mode(s->lame, JOINT_STEREO);
    if (frames && frames <= 0xFFFFFFFFu)
        lame_set_num_samples(s->lame, (unsigned long)frames);
    bool cbr = cfg->mode == MP3_MODE_CBR ||
               (cfg->mode == MP3_MODE_UNSET && cfg->bitrate > 0);
    if (cbr) {
        lame_set_VBR(s->lame, vbr_off);
        lame_set_brate(s->lame, cfg->bitrate > 0 ? (int)cfg->bitrate : 320);
    } else {
        lame_set_VBR(s->lame, vbr_default);
        lame_set_VBR_quality(s->lame, (float)cfg->vbr_quality);
    }
    /* The tags are ours; the Info frame is LAME's. */
    lame_set_write_id3tag_automatic(s->lame, 0);
    lame_set_bWriteVbrTag(s->lame, 1);
    if (lame_init_params(s->lame) < 0)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                           N_("%s: cannot encode"), "mp3");

    size_t size;
    unsigned char *tag = build_tag(tags, picture, (size_t)cfg->padding, &size);
    if (!tag)
        return madrip_fail_memory(err);
    madrip_status st = write_all(file, tag, size, err);
    free(tag);
    s->audio_start = (int64_t)size;
    return st;
}

static madrip_status mp3_write(void *stream, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    mp3_stream *s = stream;
    while (frames) {
        size_t n = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        /* LAME takes the samples as short and not const. */
        for (size_t i = 0; i < n * MADRIP_CHANNELS; i++)
            s->pcm[i] = samples[i];
        int out = lame_encode_buffer_interleaved(s->lame, s->pcm, (int)n,
                                                 s->mp3, MP3_BUF);
        if (out < 0)
            return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                               N_("%s: cannot encode"), "mp3");
        madrip_status st = write_all(s->file, s->mp3, (size_t)out, err);
        if (st != MADRIP_OK)
            return st;
        samples += n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status mp3_finish(void *stream, madrip_error *err)
{
    mp3_stream *s = stream;
    int out = lame_encode_flush(s->lame, s->mp3, MP3_BUF);
    if (out < 0)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_ENCODE,
                           N_("%s: cannot encode"), "mp3");
    madrip_status st = write_all(s->file, s->mp3, (size_t)out, err);
    if (st != MADRIP_OK)
        return st;

    /* The Info frame, over the empty one LAME began with.  Without seeking
     * (a pipe) it stays empty, and players work the length out. */
    int64_t end = madrip_ftell64(s->file);
    size_t n = lame_get_lametag_frame(s->lame, s->mp3, MP3_BUF);
    if (n && end >= 0 && n <= MP3_BUF) {
        if (madrip_fseek64(s->file, s->audio_start, SEEK_SET) != 0 ||
            fwrite(s->mp3, 1, n, s->file) != n ||
            madrip_fseek64(s->file, end, SEEK_SET) != 0)
            return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                               N_("%s: cannot write"), "mp3");
    }
    return MADRIP_OK;
}

static void mp3_close(void *stream)
{
    mp3_stream *s = stream;
    if (s->lame)
        lame_close(s->lame);
}

/* --------------------------------------------------------------------- */

static madrip_status copy_rest(FILE *from, FILE *to, madrip_error *err)
{
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), from)) > 0)
        if (fwrite(buf, 1, n, to) != n)
            return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                    N_("%s: cannot write"), "mp3");
    if (ferror(from))
        return madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), "mp3");
    return MADRIP_OK;
}

static madrip_status mp3_update_tags(const void *settings, const char *path,
                                     const madrip_tags *tags,
                                     const madrip_picture *picture,
                                     madrip_error *err)
{
    const mp3_settings *cfg = settings;
    FILE *f = madrip_fopen(path, "r+b");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    unsigned char header[10];
    size_t old = fread(header, 1, 10, f) == 10 ? madrip_id3_size(header) : 0;
    /* The room it says it has must be there: the new tag fills it. */
    int64_t end = madrip_fseek64(f, 0, SEEK_END) == 0 ? madrip_ftell64(f) : -1;
    if (end < 0 || old > (uint64_t)end) {
        fclose(f);
        return end < 0
                   ? madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                 N_("%s: cannot read"), path)
                   : madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                                 N_("%s: cut short or damaged"), path);
    }

    size_t size;
    unsigned char *tag = madrip_id3_build(tags, picture, old, &size);
    madrip_status st = tag ? MADRIP_OK : madrip_fail_memory(err);
    if (st == MADRIP_OK && old && size == old) {
        /* It fits the old tag's room: rewrite it in place. */
        if (madrip_fseek64(f, 0, SEEK_SET) != 0 ||
            fwrite(tag, 1, size, f) != size)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
        free(tag);
        if (fclose(f) != 0 && st == MADRIP_OK)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
        return st;
    }
    free(tag);
    if (st != MADRIP_OK) {
        fclose(f);
        return st;
    }

    /* It does not: a new file, the tag with fresh room, then the audio. */
    tag = build_tag(tags, picture, (size_t)cfg->padding, &size);
    char *tmp = NULL;
    FILE *out = tag ? madrip_fopen_beside(path, &tmp) : NULL;
    if (!tmp) {
        free(tag);
        fclose(f);
        return madrip_fail_memory(err);
    }
    if (!out)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                              N_("%s: cannot create"), tmp);
    if (st == MADRIP_OK)
        st = write_all(out, tag, size, err);
    if (st == MADRIP_OK && madrip_fseek64(f, (int64_t)old, SEEK_SET) != 0)
        st = madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                         N_("%s: cannot read"), path);
    if (st == MADRIP_OK)
        st = copy_rest(f, out, err);
    free(tag);
    fclose(f);
    if (out && fclose(out) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), tmp);
    if (st == MADRIP_OK && madrip_rename(tmp, path) != 0)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REPLACE,
                              N_("%s: cannot replace it"), path);
    if (st != MADRIP_OK && out)
        madrip_remove(tmp);
    free(tmp);
    return st;
}

const madrip_encoder madrip_encoder_mp3 = {
    .info = {MADRIP_INFO_MP3, .available = true},
    .settings_size = sizeof(mp3_settings),
    .init = mp3_init,
    .set_option = mp3_set_option,
    .stream_size = sizeof(mp3_stream),
    .open = mp3_open,
    .write = mp3_write,
    .finish = mp3_finish,
    .close = mp3_close,
    .update_tags = mp3_update_tags,
};
