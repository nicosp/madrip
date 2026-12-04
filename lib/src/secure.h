/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Secure reads: a track whose first read no database vouches for is read
 * again, after the whole disc's first pass, until enough of its reads
 * give the same CRC32 (madrip_rip_options.secure_read, .passes).  These
 * are the rules alone, apart from the reading, to be tried on their own.
 */

#ifndef MADRIP_SECURE_H
#define MADRIP_SECURE_H

#include <madrip/rip.h>

#include <stdbool.h>
#include <stdint.h>

/* What to do after a read. */
typedef enum secure_step {
    SECURE_DONE,     /* the last read is kept */
    SECURE_AGAIN,    /* read again, as before */
    SECURE_FALLBACK, /* re-read: give up reading plainly; paranoia once */
    SECURE_GIVE_UP,  /* paranoia: none agreed often enough; the last kept */
} secure_step;

/* @passes as asked (0: the algorithm's default), checked: 1 to
 * MADRIP_PASSES_MAX for paranoia, 2 to it for re-read. */
int secure_passes(int algorithm, int passes);

/* The most reads a track gets before it gives up (its first included). */
int secure_max_reads(int passes);

/* Whether read @i counts towards agreeing: not a plain read the drive's
 * C2 pointers flagged, whose errors it admitted. */
bool secure_counts(const madrip_track_read *read);

/* How many reads that count give @crc32. */
int secure_agreeing(const madrip_track_read *reads, int count, uint32_t crc32);

/* After the last of @count reads: what next, for @algorithm and
 * @passes (checked). */
secure_step secure_next(const madrip_track_read *reads, int count,
                        int algorithm, int passes);

/* Sectors of other audio to be read between two reads of a track, for
 * a drive's cache to have let go of the first: a minute of audio, more
 * than drives keep. */
#define SECURE_SPACING 4500

/* Audio to read before reading track @n again, when only @since sectors
 * were read since its last read: the stretch of the disc's audio
 * farthest from it, up to what is missing.  False if none is needed, or
 * there is none (*@start and *@length 0): the read may then be the
 * cache's. */
bool secure_spacer(const madrip_toc *toc, int n, int32_t since, int32_t *start,
                   int32_t *length);

#endif
