/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file verify.h
 * Verifying a rip already made, from its files: no disc needed.
 *
 * A cue sheet says where each track is in its files (FLAC, WAV, or raw
 * PCM, as a BINARY image has it), in EAC's "gaps appended" layout or one
 * file for the disc, as madrip and EAC write them.  The disc's TOC, which
 * AccurateRip's and the CTDB's IDs come from, is the rip log's (madrip's
 * or EAC's) when there is one: only it knows an Enhanced CD's data
 * session.  Without one the disc is taken to be what the cue sheet has.
 *
 * Lossy files cannot be verified: their audio is not the disc's.  Nor can
 * a track de-emphasised when written (the log says so).
 */

#ifndef MADRIP_VERIFY_H
#define MADRIP_VERIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/madrip.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Rip logs                                                            */
/* ------------------------------------------------------------------ */

/** What madrip_rip_log_parse() finds in a rip log. */
typedef struct madrip_rip_log {
    /** "madrip" or "EAC". */
    const char *kind;
    /** The disc's TOC, if the log has it.  An EAC log does not mark data
     * tracks: one after a gap of a session's lead-out and lead-in (more
     * than a sector after the track before it ends) is taken for one. */
    bool has_toc;
    madrip_toc toc;
    /** By track number: the CRC32 the ripper gave the track as it read it
     * (madrip's "CRC32", EAC's "Copy CRC"), and whether it was written
     * de-emphasised (madrip's logs say so). */
    struct {
        bool has_crc;
        uint32_t crc32;
        bool deemphasized;
    } tracks[MADRIP_MAX_TRACKS + 1];
} madrip_rip_log;

/**
 * Read a rip log, madrip's or EAC's (UTF-16 as EAC writes it, or UTF-8).
 * MADRIP_ERR_PARSE for one it does not know.
 */
MADRIP_API madrip_status madrip_rip_log_parse(const void *data, size_t size,
                                              madrip_rip_log *log,
                                              madrip_error *err);

/* ------------------------------------------------------------------ */
/* Verifying files                                                     */
/* ------------------------------------------------------------------ */

typedef struct madrip_files_options {
    const char *cue;     /**< the cue sheet; its files beside it */
    const char *log;     /**< the rip log, or NULL */
    /** Without @c log: the one beside the cue sheet, named alike
     * ("Album.cue", "Album.log"), as madrip and EAC write them, if there
     * is one. */
    bool find_log;
    /** AccurateRip and the CTDB, in order, until one vouches for a track
     * (double-read, which needs the disc, is left out). */
    madrip_verify_method verify[MADRIP_VERIFY_METHODS];
    int verify_count;
    const char *accuraterip_server; /**< NULL: the real one */
    const char *ctdb_server;        /**< NULL: the real one */
    madrip_cancel_cb cancel;
    void *cancel_opaque;
    /** Frames read, of all; false to stop.  NULL: none. */
    bool (*progress)(void *opaque, uint64_t done, uint64_t total);
    void *progress_opaque;
} madrip_files_options;

/** The defaults: AccurateRip, then the CTDB; the log found beside the
 * cue sheet. */
MADRIP_API void madrip_files_options_init(madrip_files_options *options);

/** How a database answered. */
typedef enum madrip_db_state {
    MADRIP_DB_NOT_ASKED = 0,
    MADRIP_DB_UNREACHABLE, /**< no answer: see the problem */
    MADRIP_DB_UNKNOWN,     /**< it does not know the disc */
    MADRIP_DB_KNOWN
} madrip_db_state;

typedef struct madrip_file_track {
    int number;
    char *path;          /**< the file its INDEX 01 is in */
    madrip_checksums sums;
    /** The log has its CRC32: whether the files' is the same. */
    bool in_log, log_matches;
    uint32_t log_crc32;
    /** Written de-emphasised (the log says): not the disc's audio, so not
     * checked. */
    bool deemphasized;
    bool ar_checked;
    madrip_ar_result ar;
    bool ctdb_checked;
    madrip_ctdb_result ctdb;
    bool verified;
    madrip_verify_method verified_by;
} madrip_file_track;

typedef struct madrip_files_report {
    madrip_toc toc;
    bool toc_from_log;   /**< else from the cue sheet */
    const char *log_kind; /**< "madrip", "EAC", or NULL without a log */
    char *log_path;      /**< the log read, or NULL */
    madrip_db_state accuraterip, ctdb;
    char accuraterip_problem[256], ctdb_problem[256];
    /** The audio tracks found in the files, in order (not track 0). */
    size_t count;
    madrip_file_track tracks[MADRIP_MAX_TRACKS];
    int verified;
    int deemphasized;    /**< not checked */
    int log_mismatches;  /**< tracks whose CRC32 is not the log's */
} madrip_files_report;

/**
 * Read the cue sheet's files, and verify each audio track in them.  A
 * database that cannot be asked is not an error: its state says so.
 */
MADRIP_API madrip_status madrip_verify_files(madrip_ctx *ctx,
                                             const madrip_files_options *o,
                                             madrip_files_report **report,
                                             madrip_error *err);

MADRIP_API void madrip_files_report_free(madrip_files_report *report);

#ifdef __cplusplus
}
#endif

#endif
