/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Repairing a rip from the CTDB's data (ctdbfix.c): the whole disc's
 * audio, read once, against an entry's syndromes.
 */

#ifndef MADRIP_CTDBFIX_H
#define MADRIP_CTDBFIX_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* The CTDB's stride, in 16-bit words (10 sectors), and the most
 * syndromes a column has. */
#define CTDBFIX_STRIDE 11760
#define CTDBFIX_NPAR 16
/* The furthest an entry's audio can be from the rip's, in samples. */
#define CTDBFIX_MAX_OFFSET (CTDBFIX_STRIDE / 2 - 1)

typedef struct ctdbfix ctdbfix;

/* For a disc of @words 16-bit words of audio (two a sample), from the
 * first audio track's start to the audio's end.  NULL if it is too short
 * to have a window (under 40 sectors), or out of memory. */
ctdbfix *ctdbfix_new(uint64_t words);
void ctdbfix_free(ctdbfix *f);

/* The disc's audio, in order, as read. */
void ctdbfix_feed(ctdbfix *f, const int16_t *samples, size_t frames);

/* Once all is fed (returns false if not): the CTDB's CRC of the disc,
 * with the audio moved by @offset samples (its window,
 * [stride + 2 offset, words - laststride + 2 offset)). */
bool ctdbfix_crc(const ctdbfix *f, int32_t offset, uint32_t *crc);

/* The syndromes 0..@npar - 1 of @column of the audio moved by @offset. */
void ctdbfix_syndromes(const ctdbfix *f, int32_t offset, int column,
                       int npar, uint16_t *out);

/* Where an entry's audio is against the rip's, from its column 0
 * syndromes (@npar of them) and its CRC, as CUETools finds it: the
 * lowest offset whose syndromes match, or else the lowest with the
 * fewest errors, fewer than @npar / 2.  *offset is in samples: the
 * entry's word w is the rip's w - 2 offset.  *exact: the entry's CRC is
 * the rip's there (nothing to repair).  False if there is none. */
bool ctdbfix_find_offset(const ctdbfix *f, const uint16_t *syndromes0,
                         int npar, uint32_t crc, int32_t *offset,
                         bool *exact);

/* A word to change: the rip's word @word (from the first audio track's
 * start) XOR @mask. */
typedef struct ctdbfix_fix {
    uint64_t word;
    uint16_t mask;
} ctdbfix_fix;

/* Decode the rip against an entry's syndromes for every column,
 * @syndromes[x * CTDBFIX_STRIDE + y] for x < @npar (its file's layout,
 * in host order), with the entry at @offset: the words to change, in
 * order, so that the rip's CRC there is @crc.  False if a column has
 * more errors than it can correct, or the result's CRC is not @crc;
 * *fixes is then NULL.  The caller frees *fixes. */
bool ctdbfix_decode(const ctdbfix *f, const uint16_t *syndromes, int npar,
                    uint32_t crc, int32_t offset, ctdbfix_fix **fixes,
                    size_t *count);

/* The window's words and stride count (for tests and reports). */
uint64_t ctdbfix_words(const ctdbfix *f);
uint32_t ctdbfix_stridecount(const ctdbfix *f);

#endif
