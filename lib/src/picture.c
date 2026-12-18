/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What a picture is: JPEG or PNG, and its size, which FLAC's PICTURE
 * block and Opus's METADATA_BLOCK_PICTURE give.
 */

#include <string.h>

#include "internal.h"
#include <madrip/encode.h>

static unsigned be16(const unsigned char *p)
{
    return (unsigned)p[0] << 8 | p[1];
}

static unsigned long be32(const unsigned char *p)
{
    return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 |
           (unsigned long)p[2] << 8 | p[3];
}

/* PNG: the signature, then IHDR: width, height, bit depth, colour type. */
static bool probe_png(const unsigned char *d, size_t n, madrip_picture *p)
{
    static const unsigned char sig[8] = {0x89, 'P',  'N',  'G',
                                         '\r', '\n', 0x1A, '\n'};
    if (n < 33 || memcmp(d, sig, 8) != 0 || memcmp(d + 12, "IHDR", 4) != 0)
        return false;
    unsigned long w = be32(d + 16), h = be32(d + 20);
    if (!w || !h || w > 0x7FFFFFFF || h > 0x7FFFFFFF)
        return false;
    /* Samples per pixel by colour type: grey, -, RGB, palette, grey and
     * alpha, -, RGBA. */
    static const int samples[7] = {1, 0, 3, 1, 2, 0, 4};
    unsigned bits = d[24], type = d[25];
    p->mime = "image/png";
    p->width = (int)w;
    p->height = (int)h;
    p->depth = type < 7 ? (int)(bits * (unsigned)samples[type]) : 0;
    return true;
}

/* JPEG: markers from SOI to the first start of frame, which has the
 * precision, height, width and components. */
static bool probe_jpeg(const unsigned char *d, size_t n, madrip_picture *p)
{
    if (n < 4 || d[0] != 0xFF || d[1] != 0xD8)
        return false;
    size_t at = 2;
    while (at + 4 <= n) {
        if (d[at] != 0xFF)
            return false;
        unsigned marker = d[at + 1];
        if (marker == 0xFF) { /* fill */
            at++;
            continue;
        }
        if (marker == 0xD8 || marker == 0x01 ||
            (marker >= 0xD0 && marker <= 0xD7)) {
            at += 2; /* no length */
            continue;
        }
        unsigned len = be16(d + at + 2);
        if (len < 2 || at + 2 + len > n)
            return false;
        bool sof = marker >= 0xC0 && marker <= 0xCF && marker != 0xC4 &&
                   marker != 0xC8 && marker != 0xCC;
        if (sof) {
            if (len < 8)
                return false;
            const unsigned char *f = d + at + 4;
            p->mime = "image/jpeg";
            p->height = (int)be16(f + 1);
            p->width = (int)be16(f + 3);
            p->depth = f[0] * f[5]; /* precision times components */
            return p->width > 0 && p->height > 0;
        }
        if (marker == 0xD9 || marker == 0xDA)
            return false; /* the end, or the scan, before a frame */
        at += 2 + len;
    }
    return false;
}

bool madrip_picture_probe(const unsigned char *data, size_t size,
                          madrip_picture *picture)
{
    if (!data || !picture)
        return false;
    madrip_picture p = {0};
    if (!probe_png(data, size, &p) && !probe_jpeg(data, size, &p))
        return false;
    p.data = data;
    p.size = size;
    *picture = p;
    return true;
}
