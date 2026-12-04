/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ALAC (Apple Lossless), madrip's own, on every system: the codec
 * (alac.c), for CD audio, 16-bit stereo; and its .m4a files (enc_alac.c),
 * written and read back for madrip verify, repair and a rip's resume.
 */

#ifndef MADRIP_ALAC_H
#define MADRIP_ALAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "internal.h"

/* Samples in a frame of ours, but the last: Apple's, and FFmpeg's. */
#define ALAC_FRAME 4096
/* The most bytes a frame of ours takes: as it is, with its header. */
#define ALAC_MAX_FRAME_BYTES (ALAC_FRAME * 4 + 16)
/* The longest frame read. */
#define ALAC_MAX_FRAME_LENGTH 65536
/* The magic cookie, ALACSpecificConfig. */
#define ALAC_COOKIE_SIZE 24

/* What a stream says of itself, in its cookie. */
typedef struct alac_config {
    uint32_t frame_length;
    unsigned bit_depth, pb, mb, kb, channels;
} alac_config;

/* The cookie of a stream of ours. */
void alac_cookie(unsigned char out[ALAC_COOKIE_SIZE], uint32_t max_frame_bytes,
                 uint32_t avg_bit_rate);

/* The cookie's @n bytes at @p into @c: false if it is not one, or not of
 * 16-bit stereo. */
bool alac_cookie_parse(const unsigned char *p, size_t n, alac_config *c);

/* An encoder: its predictors carry over from frame to frame. */
typedef struct alac_encoder {
    int16_t coefs[2][2][8]; /* each channel's, of order 4 and 8 */
    int mix_res;
    int32_t u[ALAC_FRAME], v[ALAC_FRAME], pc[ALAC_FRAME];
} alac_encoder;

void alac_encoder_init(alac_encoder *e);

/* @frames (1 to ALAC_FRAME) of interleaved stereo encoded as a frame into
 * @out, at least ALAC_MAX_FRAME_BYTES; its length. */
size_t alac_encode_frame(alac_encoder *e, const int16_t *samples, size_t frames,
                         unsigned char *out);

/* A decoder's room: frame_length samples in each of pc, u and v. */
typedef struct alac_decoder {
    int32_t *pc, *u, *v;
    int16_t coefs[2][32];
} alac_decoder;

/* The frame of @size bytes at @in decoded into @out (interleaved, room for
 * @c's frame_length frames); *@frames how many.  False if it is damaged,
 * or of what CD audio is not. */
bool alac_decode_frame(alac_decoder *d, const alac_config *c,
                       const unsigned char *in, size_t size, int16_t *out,
                       size_t *frames);

/* Whether @path is ALAC of CD audio, in an M4A file: if so, *@frames its
 * length. */
madrip_status madrip_alac_probe(const char *path, uint64_t *frames,
                                madrip_error *err);

/* All of @path's samples to @sink, as 16-bit stereo; a non-zero return
 * from it stops. */
madrip_status madrip_alac_read(const char *path,
                               int (*sink)(void *, const int16_t *, size_t),
                               void *opaque, madrip_error *err);

#endif
