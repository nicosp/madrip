/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A growing byte buffer, for the tags and headers the encoders write
 * (RIFF and AIFF chunks, ID3 frames, MP4 atoms).
 */

#ifndef MADRIP_BYTES_H
#define MADRIP_BYTES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Starts as {0}; @data is malloc'd, for the caller to free.  Once a
 * growth fails, @failed is set and what is put after is dropped. */
typedef struct madrip_bytes {
    unsigned char *data;
    size_t len, cap;
    bool failed;
} madrip_bytes;

void madrip_bytes_put(madrip_bytes *b, const void *p, size_t n);
/* @v, big-endian. */
void madrip_bytes_put_be16(madrip_bytes *b, unsigned v);
void madrip_bytes_put_be32(madrip_bytes *b, uint32_t v);

#endif
