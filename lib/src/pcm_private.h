/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Sinks the library keeps where it needs them, without allocating: a
 * track's checksums (checksum.c), the de-emphasis filter (deemphasis.c)
 * and the tee (encode.c).  Callers have the first two as handles
 * (madrip/analysis.h); the tee is the library's own.
 */

#ifndef MADRIP_PCM_PRIVATE_H
#define MADRIP_PCM_PRIVATE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/analysis.h>
#include <madrip/core.h>

struct madrip_checksum {
    uint64_t frame;                /* frames seen, counting from 1 */
    uint64_t check_from, check_to; /* the first and last frames
                                      AccurateRip counts, from 1 */
    uint32_t v1;       /* AccurateRip v1: the products' low halves summed */
    uint32_t v2_high;  /* their high halves summed: v2 is v1 plus this */
    uint32_t crc;      /* CRC32 so far, before its final XOR */
    uint32_t any;      /* every sample ORed: 0 while all are */
    uint64_t frames_total;       /* the track's length in frames */
    uint64_t ctdb_from, ctdb_to; /* the first and last frames CTDB's CRC
                                    covers, from 1 */
    uint32_t ctdb_crc;           /* its CRC32 so far, before its final XOR */
    bool ctdb_trimmed; /* frames are left out of ctdb_crc; else it is crc */
};

/* madrip_checksum_new()'s, in @c. */
void madrip_checksum_init(madrip_checksum *c, uint64_t frames, bool first,
                          bool last);

/* Frames the de-emphasis filter passes on at once. */
#define DEEMPHASIS_CHUNK 4096

struct madrip_deemphasis {
    double x[2][2];       /* each channel's last two inputs */
    double y[2][2];       /* and its last two outputs */
    madrip_pcm_sink next; /* where the filtered samples go */
    void *next_data;      /* what next is called with */
    /* the filtered samples, passed to next */
    int16_t out[DEEMPHASIS_CHUNK * MADRIP_CHANNELS];
};

/* madrip_deemphasis_new()'s, in @d. */
void madrip_deemphasis_init(madrip_deemphasis *d, madrip_pcm_sink next,
                            void *next_data);

/* The most sinks a tee holds. */
#define TEE_MAX 8

/* Several sinks fed the same audio, in order; the first to fail stops
 * the read.  Zeroed, it is empty. */
typedef struct madrip_tee {
    size_t count;
    struct {
        madrip_pcm_sink sink;
        void *sink_data;
    } sinks[TEE_MAX];
} madrip_tee;

void madrip_tee_init(madrip_tee *tee);
/* Add a sink, called with @sink_data; false when the tee is full. */
bool madrip_tee_add(madrip_tee *tee, madrip_pcm_sink sink, void *sink_data);
/* A madrip_pcm_sink: pass it the tee. */
madrip_status madrip_tee_sink(void *tee, const int16_t *samples, size_t frames,
                              madrip_error *err);

#endif
