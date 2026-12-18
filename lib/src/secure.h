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
int secure_passes(madrip_secure_read algorithm, int passes);

/* The most reads a track gets before it gives up (its first included). */
int secure_max_reads(int passes);

/* Whether read @i counts towards agreeing: not a plain read the drive's
 * C2 pointers flagged, whose errors it admitted. */
bool secure_counts(const madrip_rip_track_read *read);

/* How many reads that count give @crc32. */
int secure_agreeing(const madrip_rip_track_read *reads, int count,
                    uint32_t crc32);

/* After the last of @count reads: what next, for @algorithm and
 * @passes (checked). */
secure_step secure_next(const madrip_rip_track_read *reads, int count,
                        madrip_secure_read algorithm, int passes);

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

/* Re-read, sector by sector.  A track's reads after its first two are of
 * the sectors whose reads have not agreed yet: each sector, 588 frames
 * of the track as read (offset-corrected), needs @passes reads that give
 * it alike and count (that C2 did not flag).  The second read, whole, is
 * kept in a file (the base); the audio of a sector that settles on
 * another value is kept here, to be written over the base's. */
typedef struct secure_sectors secure_sectors;

typedef enum secure_sector_state {
    SECTOR_OPEN,      /* to be read again */
    SECTOR_SETTLED,   /* @passes reads agree */
    SECTOR_EXHAUSTED, /* none did within secure_max_reads(): paranoia's */
} secure_sector_state;

/* A stretch of sectors to read: [first, first + count). */
typedef struct secure_range {
    int32_t first, count;
} secure_range;

/* For a track of @count sectors.  NULL if out of memory. */
secure_sectors *secure_sectors_new(int32_t count, int passes);
void secure_sectors_free(secure_sectors *s);

/* Sector @i read again: its CRC32 (madrip_crc32 of its bytes), whether
 * C2 flagged it, and its audio (MADRIP_SECTOR_BYTES) or NULL: NULL for
 * the first pass's, whose audio is not kept, and the base's (@base),
 * which is in its file.  False if out of memory. */
bool secure_sectors_add(secure_sectors *s, int32_t i, uint32_t crc,
                        bool flagged, const int16_t *audio, bool base);

/* Whether sector @i's audio need be passed to secure_sectors_add():
 * not if it is the base's, or a value already kept. */
bool secure_sectors_wants(const secure_sectors *s, int32_t i, uint32_t crc);

secure_sector_state secure_sectors_state(const secure_sectors *s, int32_t i);

/* The CRC32 of sector @i's first read that counted (C2 did not flag
 * it): false if it has none. */
bool secure_sectors_first(const secure_sectors *s, int32_t i, uint32_t *crc);

/* How far a read may be shifted and be found so: 5 sectors less a
 * sample either way, as for other pressings (SHIFT_RANGE). */
#define SECURE_SHIFT_RANGE 2939

/* @frames of the kept audio from frame @frame of the track (from 0), as
 * stereo frames' bytes, to @out; false if it cannot. */
typedef bool (*secure_kept_fn)(void *opaque, int64_t frame, int32_t frames,
                               uint32_t *out);

/* Whether the track's first read was, all of it, the audio kept (its
 * sectors as they settled, @kept's) shifted: most of its sectors read
 * differently, and a few of those, spread over it, each match the kept
 * audio at one shift only, the same, within SECURE_SHIFT_RANGE.  That
 * shift (the first read's sample i the kept one's i + it), or 0. */
int32_t secure_first_read_shift(const secure_sectors *s, secure_kept_fn kept,
                                void *opaque);

/* A settled sector's audio, where it is not the base's; else NULL. */
const int16_t *secure_sectors_audio(const secure_sectors *s, int32_t i);

/* How many sectors are open, settled or exhausted. */
int32_t secure_sectors_count(const secure_sectors *s,
                             secure_sector_state state);

/* How many sectors were read differently, or flagged by C2, at least
 * once. */
int32_t secure_sectors_differed(const secure_sectors *s);

/* The sectors in @state, as stretches merged across gaps of up to @gap
 * sectors (reading a few sectors more costs less than a seek): up to
 * @max into @out.  Returns how many there are, which may be more. */
size_t secure_sectors_ranges(const secure_sectors *s, secure_sector_state state,
                             int32_t gap, secure_range *out, size_t max);

/* How long, in milliseconds, a read of one sector takes at the least
 * when the drive must seek for it: a quicker one was its cache's
 * (libcdio-paranoia's MIN_SEEK_MS). */
#define SECURE_CACHE_MS 6

#endif
