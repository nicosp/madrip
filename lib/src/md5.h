/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MD5 (RFC 1321), for the audio MD5 a WavPack file carries.
 */

#ifndef MADRIP_MD5_H
#define MADRIP_MD5_H

#include <stddef.h>
#include <stdint.h>

typedef struct madrip_md5 {
    uint32_t h[4];
    uint64_t length; /* bytes so far */
    unsigned char block[64];
} madrip_md5;

void madrip_md5_init(madrip_md5 *m);
void madrip_md5_update(madrip_md5 *m, const void *data, size_t size);
void madrip_md5_final(madrip_md5 *m, unsigned char digest[16]);

/* @count samples (a frame is two), hashed as their little-endian bytes
 * (a WAV file's), whatever the machine's order. */
void madrip_md5_samples(madrip_md5 *m, const int16_t *samples, size_t count);

#endif
