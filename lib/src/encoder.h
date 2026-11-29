/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interface every encoder implements.  Adding a format means writing
 * one of these and listing it in encode.c; nothing else changes.
 */

#ifndef MADRIP_ENCODER_H
#define MADRIP_ENCODER_H

#include <stdio.h>

#include "internal.h"

typedef struct madrip_encoder {
    madrip_encoder_info info;

    /* An output's settings: settings_size bytes, set to the defaults by
     * init, changed by set_option. */
    size_t settings_size;
    void (*init)(void *settings);
    madrip_status (*set_option)(void *settings, const char *name,
                                const char *value, madrip_error *err);

    /* A stream: one track being written, stream_size bytes, zeroed.  The
     * writer opens and closes the file; the encoder only writes to it
     * (and may seek, which fails on standard output).  Samples are in
     * host byte order. */
    size_t stream_size;
    madrip_status (*open)(void *stream, const void *settings, FILE *file,
                          const madrip_tags *tags, uint64_t frames,
                          madrip_error *err);
    madrip_status (*write)(void *stream, const int16_t *samples,
                           size_t frames, madrip_error *err);
    /* Flush what is left and complete the file's headers. */
    madrip_status (*finish)(void *stream, madrip_error *err);
    /* Release the stream, finished or not.  May be NULL. */
    void (*close)(void *stream);

    /* Replace a finished file's tags; NULL for formats without tags. */
    madrip_status (*update_tags)(const void *settings, const char *path,
                                 const madrip_tags *tags, madrip_error *err);
} madrip_encoder;

extern const madrip_encoder madrip_encoder_pcm;
extern const madrip_encoder madrip_encoder_wav;
#ifdef MADRIP_HAVE_FLAC
extern const madrip_encoder madrip_encoder_flac;
#endif

/* Options. */
bool madrip_parse_bool(const char *value, bool *out);
bool madrip_parse_int(const char *value, long min, long max, long *out);

/* Files, with UTF-8 names on Windows too. */
FILE *madrip_fopen(const char *path, const char *mode);
int madrip_remove(const char *path);
/* Rename @from to @to, replacing @to. */
int madrip_rename(const char *from, const char *to);
int madrip_fseek64(FILE *f, int64_t offset, int whence);
int64_t madrip_ftell64(FILE *f);

/* Samples to little-endian bytes, for formats that store them so. */
void madrip_samples_to_le(const int16_t *samples, size_t count,
                          unsigned char *out);

#endif
