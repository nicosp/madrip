/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file accuraterip.h
 * AccurateRip: checking rips against other people's, and drive offsets.
 *
 * The AccurateRip database holds, for each disc it knows, the checksums
 * other rippers got for each track (madrip_checksums), with how many
 * agreed: a rip whose checksum matches is accurate.  It also lists the
 * read offset of every drive model it has seen, and per track a checksum
 * of one sector that finds the offset of a drive it does not.
 *
 * Checksums only match for audio read with the drive's offset corrected
 * (madrip_read_options.offset).
 */

#ifndef MADRIP_ACCURATERIP_H
#define MADRIP_ACCURATERIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/analysis.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The database's entries for one disc. */
typedef struct madrip_accuraterip madrip_accuraterip;

/** The AccurateRip server, when NULL is passed for one. */
#define MADRIP_ACCURATERIP_SERVER "http://www.accuraterip.com"

/**
 * Fetch the disc's entries.  An Enhanced CD is asked for under both of
 * its sets of IDs (see madrip_disc_ids), and the entries merged.  A disc
 * the database does not know is not an error: it has no entries.
 * @param ctx whose HTTP connections are used.
 * @param toc the disc's.
 * @param server NULL for MADRIP_ACCURATERIP_SERVER.
 * @param cancel polled to cancel, or NULL.
 * @param opaque for @p cancel.
 * @param db the entries, which madrip_accuraterip_free() frees.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_accuraterip_fetch(madrip_ctx *ctx,
                                                  const madrip_toc *toc,
                                                  const char *server,
                                                  madrip_cancel_cb cancel,
                                                  void *opaque,
                                                  madrip_accuraterip **db,
                                                  madrip_error *err);

/** Entries from a dBAR file's contents, as the server sends them. */
MADRIP_API madrip_status madrip_accuraterip_parse(const void *data,
                                                  size_t size,
                                                  madrip_accuraterip **db,
                                                  madrip_error *err);

/** Free @p db; NULL does nothing. */
MADRIP_API void madrip_accuraterip_free(madrip_accuraterip *db);

/** How many pressings (sets of track checksums) the entries hold. */
MADRIP_API size_t madrip_accuraterip_pressings(const madrip_accuraterip *db);

/** What madrip_accuraterip_verify() found of a track's rip. */
typedef struct madrip_ar_result {
    /** The checksums are 0: the track is digital silence, which every
     * drive reads the same and the database does not hold. */
    bool silent;
    /** Some entry has a checksum for this track. */
    bool in_database;
    /** The rip matches one: it is accurate. */
    bool accurate;
    /** 2 if the v2 checksum matched, else 1 if v1 did. */
    int version;
    /* How many rips agree with this one: by v2 and by v1 checksums, which
     * are separate submissions, and in all. */
    uint32_t confidence_v2; /**< rips agreeing by the v2 checksum */
    uint32_t confidence_v1; /**< rips agreeing by the v1 checksum */
    uint32_t confidence;    /**< in all */
    /** How many rips of this track the database holds, all pressings. */
    uint32_t total;
} madrip_ar_result;

/**
 * Check a rip of the disc's @p number th audio track (counting from 1, as
 * AccurateRip does, data tracks left out).
 */
MADRIP_API void madrip_accuraterip_verify(const madrip_accuraterip *db,
                                          int number,
                                          const madrip_checksums *sums,
                                          madrip_ar_result *result);

/* ------------------------------------------------------------------ */
/* Drive offsets                                                       */
/* ------------------------------------------------------------------ */

/**
 * Look the drive up in AccurateRip's list of drive offsets, which the
 * context fetches once.  @p *found is false for a drive it does not list.
 * @param ctx which keeps the list, and whose HTTP connections are used.
 * @param info the drive's, from madrip_drive_get_info().
 * @param server NULL for MADRIP_ACCURATERIP_SERVER.
 * @param cancel polled to cancel, or NULL.
 * @param opaque for @p cancel.
 * @param found whether the list has the drive.
 * @param offset if not NULL, the drive's read offset, in samples.
 * @param submissions if not NULL, how many submitted that offset.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_drive_offset_lookup(
    madrip_ctx *ctx, const madrip_drive_info *info, const char *server,
    madrip_cancel_cb cancel,
    void *opaque, bool *found, int32_t *offset, uint32_t *submissions,
    madrip_error *err);

/** The same, in a DriveOffsets.bin file's contents. */
MADRIP_API bool madrip_drive_offset_find(const void *data, size_t size,
                                         const madrip_drive_info *info,
                                         int32_t *offset,
                                         uint32_t *submissions);

/** A read offset madrip_offset_detect() found. */
typedef struct madrip_offset_candidate {
    int32_t offset;          /**< in samples */
    /** Tracks of the disc whose offset-finding checksum matched there. */
    int tracks;
    /** Rips in the database behind those matches. */
    uint32_t confidence;
} madrip_offset_candidate;

/**
 * Find the drive's read offset from a disc the database knows: read
 * around sector 450 of up to four tracks and look, within
 * MADRIP_MAX_OFFSET samples, for where their offset-finding checksums
 * match.  Several pressings of a disc give several offsets; the drive's is
 * the one most tracks agree on, which comes first.  @p *count is how many
 * candidates were found, up to @p max.
 *
 * @param drive the drive to read.
 * @param toc the disc's.
 * @param db the disc's entries.
 * @param options paranoia, retries, progress (over the sectors read); its
 *   sink and offset are not used.
 * @param candidates room for @p max, the likeliest first.
 * @param max how many @p candidates has room for.
 * @param count how many were found, up to @p max.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_offset_detect(
    madrip_drive *drive, const madrip_toc *toc, const madrip_accuraterip *db,
    const madrip_read_options *options, madrip_offset_candidate *candidates,
    size_t max, size_t *count, madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
