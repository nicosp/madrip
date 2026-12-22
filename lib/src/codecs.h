/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* A context's formats (codec.h): its encoders and decoders, libmadrip's
 * own unless the program changed them. */

#ifndef MADRIP_CODECS_H
#define MADRIP_CODECS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>

#include "encoder.h"
#include <madrip/codec.h>
#include <madrip/core.h>

/* An encoder: libmadrip's own (builtin), or a program's (cls).  info is
 * the entry's copy, at this header's size. */
struct encoder_entry {
    madrip_encoder_info info;
    const madrip_encoder *builtin;
    const madrip_encoder_class *cls;
};

/* libmadrip's own decoders, which ripfiles.c reads with its own code. */
enum builtin_decoder {
    DECODER_OTHER, /* a program's: cls */
    DECODER_WAV,
    DECODER_AIFF,
    DECODER_FLAC,
    DECODER_ALAC,
    DECODER_WAVPACK
};

struct decoder_entry {
    madrip_decoder_info info;
    enum builtin_decoder builtin;
    bool (*recognise)(const unsigned char *head, size_t len); /* builtin's */
    const madrip_decoder_class *cls;
};

/* The context's (libmadrip's own for a NULL @ctx), and how many. */
const struct encoder_entry *codecs_encoders(const madrip_ctx *ctx,
                                            size_t *count);
const struct decoder_entry *codecs_decoders(const madrip_ctx *ctx,
                                            size_t *count);
/* The context's encoder named @name, or NULL. */
const struct encoder_entry *codecs_encoder(const madrip_ctx *ctx,
                                           const char *name);
/* The decoder that recognises @head, @len bytes of a file's start. */
const struct decoder_entry *
codecs_recognise(const madrip_ctx *ctx, const unsigned char *head, size_t len);
/* madrip_ctx_free()'s. */
void codecs_free(struct madrip_codecs *codecs);

/* A file opened for a program's encoder, over @f. */
struct madrip_file {
    FILE *f;
    const char *path;
    bool is_stdout;
    const madrip_writer *writer; /* madrip_file_writer() */
};

#endif
