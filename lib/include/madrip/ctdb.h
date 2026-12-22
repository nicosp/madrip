/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file ctdb.h
 * The CUETools database (CTDB): checking rips against other people's.
 *
 * Like AccurateRip, the CTDB holds, for each disc it knows, its rips'
 * checksums with how many agreed, but as plain CRC32s of each track's
 * audio, and it knows discs AccurateRip does not.  A track's CRC covers
 * all of it, but the first audio track's first 10 sectors and the last
 * one's last 10 to 19, as EAC's copy CRC does (madrip_checksums.ctdb_crc32
 * once madrip_checksum_set_ctdb() is given madrip_ctdb_track_window()).
 *
 * An entry keeps the offset of the rip that made it: rips read with
 * another offset, or of a pressing whose audio sits elsewhere, add to it
 * all the same.  A rip matches it with its samples shifted, then: the rip
 * session and madrip_verify_files() count, as CUETools does, every entry
 * the track matches with its samples shifted up to 5 sectors less a
 * sample either way, unshifted included.
 */

#ifndef MADRIP_CTDB_H
#define MADRIP_CTDB_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/analysis.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The CTDB server, when NULL is passed for one.  (Its older name,
 * db.cuetools.net, is not in its certificate.) */
#define MADRIP_CTDB_SERVER "https://db.cue.tools"

/** Where the CTDB's parity data, which repairs a rip, is asked for when no
 * other place is given: the storage behind p.cuetools.net, the address the
 * server gives, which has no https of its own.  A repair is checked by a
 * CRC-32 alone, which someone on the way who means to can keep, so the
 * data is never asked over http when the server was asked over https,
 * unless the caller names an http place for it. */
#define MADRIP_CTDB_PARITY_SERVER "https://s3.amazonaws.com/p.cuetools.net"

/**
 * The frames (of 588 a sector) the CTDB leaves out of the disc's
 * @p number th audio track (counting from 1, data tracks left out): 10
 * sectors at the start of the first, and at the end of the last 10 plus
 * the audio's length in sectors modulo 10.  0 for the others.
 */
MADRIP_API void madrip_ctdb_track_window(const madrip_toc *toc, int number,
                                         uint64_t *skip_start,
                                         uint64_t *skip_end);

/** The database's entries for one disc. */
typedef struct madrip_ctdb madrip_ctdb;

/**
 * Fetch the disc's entries.  A disc the database does not know is not an
 * error: it has no entries.
 * @param ctx whose HTTP connections are used.
 * @param toc the disc's.
 * @param options the server (NULL for MADRIP_CTDB_SERVER) and cancel
 *   callback, or NULL for the defaults.
 * @param err where an error is reported, or NULL.
 * @return the entries, which madrip_ctdb_free() frees (none for a disc it
 *   does not know), or NULL: why in @p err.
 */
MADRIP_API madrip_ctdb *madrip_ctdb_fetch(madrip_ctx *ctx,
                                          const madrip_toc *toc,
                                          const madrip_fetch_options *options,
                                          madrip_error *err);

/**
 * Entries from a lookup's XML answer, as the server sends it.
 * @return the entries, which madrip_ctdb_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_ctdb *madrip_ctdb_parse(const char *xml, size_t size,
                                          madrip_error *err);

/** Free @p db; NULL does nothing. */
MADRIP_API void madrip_ctdb_free(madrip_ctdb *db);

/** How many entries (pressings, or rips that differ) the database has. */
MADRIP_API size_t madrip_ctdb_count(const madrip_ctdb *db);

/** What madrip_ctdb_verify() found of a track's rip. */
typedef struct madrip_ctdb_result {
    /** sizeof the struct as this libmadrip has it: a field newer than
     * the libmadrip running is there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    /** Some entry has a CRC for this track. */
    bool in_database;
    /** The rip matches one: it is accurate. */
    bool accurate;
    /** How many rips agree with this one: those of the entries it
     * matches, shifted or not. */
    int32_t confidence;
    /** How many rips of this track the database holds, all entries. */
    int32_t total;
    /** Of @c confidence, the rips of the entries it matches unshifted:
     * all of them, for madrip_ctdb_verify(), which has its CRC alone. */
    int32_t confidence_unshifted;
    /** The shift, in samples, at which the most of its rips matched
     * shifted: the rip's sample i + @c shift is their sample i (another
     * pressing's, or a CD-R's written with another offset); 0 if none
     * matched shifted, and always for madrip_ctdb_verify(). */
    int32_t shift;
    /** Of @c confidence, the rips that matched at @c shift. */
    int32_t shift_confidence;
} madrip_ctdb_result;

/**
 * Check a rip of the disc's @p number th audio track (counting from 1,
 * data tracks left out) by its checksums' ctdb_crc32, as
 * madrip_accuraterip_verify() does by its AccurateRip ones: unshifted
 * alone, as one CRC cannot be shifted.
 * @return what the database says of it, which madrip_free() frees (not in
 *   it, for no @p db); or NULL: no checksums, or out of memory.
 */
MADRIP_API madrip_ctdb_result *madrip_ctdb_verify(const madrip_ctdb *db,
                                                  int number,
                                                  const madrip_checksums *sums,
                                                  madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
