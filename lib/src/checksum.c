/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AccurateRip v1 and v2 and CRC32.
 *
 * AccurateRip takes each stereo frame as a 32-bit little-endian word (left
 * in the low half) and multiplies it by its position in the track, from 1.
 * v1 sums the low 32 bits of those products; v2 also adds their high 32
 * bits.  The first track leaves out the frames before 5 * 588 and the last
 * track the final 5 * 588, which drives with an offset cannot read.
 */

#include <string.h>

#include "internal.h"

#define SKIP_FRAMES (5 * MADRIP_FRAMES_PER_SECTOR)

static uint32_t crc_table[256];

/* Called once, by madrip_init(). */
void madrip_checksum_tables_init(void)
{
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++)
            c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
}

void madrip_checksum_init(madrip_checksum *c, uint64_t frames, bool first,
                          bool last)
{
    madrip_init();
    memset(c, 0, sizeof(*c));
    c->check_from = first ? SKIP_FRAMES : 1;
    c->check_to = last ? (frames > SKIP_FRAMES ? frames - SKIP_FRAMES : 0)
                       : frames;
    c->crc = 0xFFFFFFFFu;
}

int madrip_checksum_sink(void *opaque, const int16_t *samples, size_t frames)
{
    madrip_checksum *c = opaque;
    uint32_t v1 = c->v1, high = c->v2_high, crc = c->crc;
    uint64_t pos = c->frame;

    for (size_t i = 0; i < frames; i++) {
        uint32_t left = (uint16_t)samples[2 * i];
        uint32_t right = (uint16_t)samples[2 * i + 1];
        uint32_t word = left | right << 16;
        pos++;
        if (pos >= c->check_from && pos <= c->check_to) {
            uint64_t product = (uint64_t)word * (uint32_t)pos;
            v1 += (uint32_t)product;
            high += (uint32_t)(product >> 32);
        }
        /* The bytes as stored: little-endian. */
        unsigned char b[4] = {(unsigned char)left, (unsigned char)(left >> 8),
                              (unsigned char)right,
                              (unsigned char)(right >> 8)};
        for (int k = 0; k < 4; k++)
            crc = crc_table[(crc ^ b[k]) & 0xFF] ^ (crc >> 8);
    }

    c->v1 = v1;
    c->v2_high = high;
    c->crc = crc;
    c->frame = pos;
    return 0;
}

void madrip_checksum_result(const madrip_checksum *c, madrip_checksums *out)
{
    out->accuraterip_v1 = c->v1;
    out->accuraterip_v2 = c->v1 + c->v2_high;
    out->crc32 = c->crc ^ 0xFFFFFFFFu;
}
