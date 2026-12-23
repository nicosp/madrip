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
 * file for the disc, as a rip session writes them.  The disc's TOC, which
 * AccurateRip's and the CTDB's IDs come from, is the session's rip log's when
 * there is one.  Without one the disc is taken to be what the cue sheet
 * has: an Enhanced CD's data session from its REM SESSION 02 line, as
 * madrip writes it for a data track kept raw, the gap between the
 * sessions put back; with neither, an audio-only disc.
 *
 * Lossy files cannot be verified: their audio is not the disc's.  Nor can
 * a track de-emphasised when written (the log says so), which a rip does
 * by default (MADRIP_RIP_DEEMPHASIS_AUTO) for a track with the
 * pre-emphasis flag: such a rip's files are verified only if ripped
 * with MADRIP_RIP_DEEMPHASIS_NEVER.  Without its log, a de-emphasised
 * track is not known as one, and is not what the databases say.
 */

#ifndef MADRIP_VERIFY_H
#define MADRIP_VERIFY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/analysis.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/report.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Methods                                                             */
/* ------------------------------------------------------------------ */

/** A way to vouch for a track's rip. */
typedef enum madrip_verify_method {
    /** Its checksums match AccurateRip's (madrip/accuraterip.h). */
    MADRIP_VERIFY_ACCURATERIP,
    /** Its CRC matches the CUETools database's (madrip/ctdb.h). */
    MADRIP_VERIFY_CTDB,
} madrip_verify_method;

/** Room for methods in the structs that list them
 * (madrip_rip_options.verify, madrip_verify_options.verify): fixed,
 * more than there are, so that a method added later moves nothing. */
#define MADRIP_VERIFY_MAX 8

/** The default methods, in order. */
#define MADRIP_VERIFY_DEFAULT "accuraterip,ctdb"

/** "accuraterip" or "ctdb". */
MADRIP_API const char *madrip_verify_method_name(madrip_verify_method m);

/**
 * Methods from a comma-separated list of their names, in order, each
 * once; "none" (or "") for none.  @p methods has room for @p max of
 * them (MADRIP_VERIFY_MAX); more listed is MADRIP_ERR_INVALID_ARGUMENT.
 */
MADRIP_API madrip_status madrip_verify_parse(const char *list,
                                             madrip_verify_method *methods,
                                             size_t max, size_t *count,
                                             madrip_error *err);

/* ------------------------------------------------------------------ */
/* Verifying files                                                     */
/* ------------------------------------------------------------------ */

/** What madrip_verify_files() verifies, and how: madrip_verify_options_init().
 * It may grow in later versions, which is why it has its size. */
typedef struct madrip_verify_options {
    /** Its size as the caller's header has it, which
     * madrip_verify_options_init() sets: a later libmadrip, with fields
     * added, takes their defaults for what it does not cover. */
    size_t size;
    const char *cue;     /**< the cue sheet; its files beside it */
    const char *log;     /**< the rip log, or NULL */
    /** Without @c log: the one beside the cue sheet, named alike
     * ("Album.cue", "Album.log"), as a rip session writes them, if there is
     * one. */
    bool find_log;
    /** AccurateRip and the CTDB, in order, until one vouches for a
     * track. */
    madrip_verify_method verify[MADRIP_VERIFY_MAX];
    size_t verify_count;    /**< of @c verify; 0: none asked */
    const char *accuraterip_server; /**< NULL: the real one */
    const char *ctdb_server;        /**< NULL: the real one */
    madrip_cancel_cb cancel; /**< true to stop; NULL: never */
    void *cancel_data; /**< for @c cancel */
    /** Frames read, of all.  NULL: none.  @c cancel stops it. */
    madrip_progress_cb progress;
    void *progress_data; /**< for @c progress */
} madrip_verify_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_verify_options_init() calls, with the
 * size the caller's header gives.  A size smaller than the first
 * version's is refused by madrip_verify_files().
 */
MADRIP_API void madrip_verify_options_init_sized(madrip_verify_options *options,
                                                 size_t size);
/** The defaults: AccurateRip, then the CTDB; the log found beside the
 * cue sheet. */
#define madrip_verify_options_init(options)                                    \
    madrip_verify_options_init_sized((options), sizeof *(options))

/** How a database answered. */
typedef enum madrip_db_state {
    MADRIP_DB_NOT_ASKED = 0, /**< not one of the methods */
    MADRIP_DB_UNREACHABLE, /**< no answer: see the problem */
    MADRIP_DB_UNKNOWN,     /**< it does not know the disc */
    MADRIP_DB_KNOWN        /**< it knows the disc */
} madrip_db_state;

/** An audio track, verified from its files: madrip_verify_track_at().
 * The report's; later versions add fields only at its end. */
typedef struct madrip_verify_track {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    int number;          /**< its number on the disc */
    const char *path;    /**< the file its INDEX 01 is in */
    madrip_checksums sums; /**< the files' audio's */
    bool in_log; /**< the log has its CRC32 */
    /** And the files' is the same.  Never for a track @c deemphasized,
     * whose files are not the audio the log's CRC32 is of: not compared,
     * nor counted in madrip_verify_report.log_mismatches. */
    bool log_matches;
    uint32_t log_crc32;  /**< the log's */
    /** Written de-emphasised (the log says): not the disc's audio, so not
     * checked. */
    bool deemphasized;
    bool ar_checked;     /**< checked by AccurateRip: @c ar says */
    /** What AccurateRip says of it, if ar_checked; else NULL.  The
     * report's, freed with it. */
    const madrip_accuraterip_result *ar;
    bool ctdb_checked;   /**< checked by the CTDB: @c ctdb says */
    /** What the CTDB says of it, if ctdb_checked; else NULL.  The
     * report's, freed with it. */
    const madrip_ctdb_result *ctdb;
    bool verified;       /**< a method of @c verify vouched for it */
    madrip_verify_method verified_by; /**< the first that did */
    /** Verified by AccurateRip by another pressing's rips, its samples
     * @c shift from these (see madrip_rip_track.shifted). */
    bool shifted;
    int32_t shift;       /**< in samples */
    /** The database's rips of the track that matched so shifted. */
    int32_t shift_confidence, shift_total; /**< all its rips of it */
} madrip_verify_track;

/** A data track's file, checked: a raw one's every sector against its
 * EDC, and any against the log's CRC32.  madrip_verify_data_track_at();
 * the report's; later versions add fields only at its end. */
typedef struct madrip_verify_data_track {
    size_t size; /**< the library's sizeof, as madrip_verify_track's */
    int number;          /**< its number on the disc */
    const char *path;    /**< where it was looked for */
    int mode;            /**< 1 or 2; 0 not known */
    bool raw;            /**< 2352-byte sectors, each with its EDC */
    /** Kept as a directory of its files: nothing to check. */
    bool extracted;
    bool found;          /**< its file could be opened */
    int32_t sectors; /**< raw: whole sectors; else 2048-byte ones */
    bool whole;          /**< raw: a whole number of sectors */
    /** Raw: sectors that have an EDC, checked against it. */
    int32_t edc_checked;
    int32_t edc_errors; /**< of those, not as their EDC says */
    uint32_t crc32;      /**< the file's, all of it */
    bool in_log; /**< the log has its CRC32 */
    bool log_matches; /**< and the file's is the same */
    uint32_t log_crc32;  /**< the log's */
} madrip_verify_data_track;

/** What madrip_verify_files() found.  libmadrip makes it, and later
 * versions add fields only at its end; its tracks are behind
 * madrip_verify_track_at() and madrip_verify_data_track_at(), so that
 * they can grow too. */
typedef struct madrip_verify_report {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    const madrip_toc *toc; /**< the disc's, as read: the report's */
    bool toc_from_log;   /**< else from the cue sheet */
    const char *log_path;/**< the log read, or NULL */
    madrip_db_state accuraterip; /**< how AccurateRip answered */
    madrip_db_state ctdb; /**< how the CTDB did */
    /** Why AccurateRip could not be asked (MADRIP_DB_UNREACHABLE). */
    madrip_error accuraterip_problem;
    madrip_error ctdb_problem; /**< why the CTDB could not be */
    /** The audio tracks found in the files, in order (not track 0):
     * madrip_verify_track_at(). */
    size_t count;
    int verified;        /**< tracks a method vouched for */
    int deemphasized;    /**< not checked */
    int log_mismatches;  /**< tracks whose CRC32 is not the log's */
    /** The data tracks: the log's kept ones, and the cue sheet's raw ones
     * (a mixed-mode disc's): madrip_verify_data_track_at(). */
    size_t data_count;
    /** Data tracks not found, not whole sectors, with sectors not as
     * their EDC says, or not the log's. */
    int data_problems;
    /** The log beside the cue sheet is not madrip's (another ripper's):
     * left out, the TOC the cue sheet's. */
    bool log_foreign;
    /** With a log: its checksum line against the rest
     * (madrip_rip_log_verify()).  MADRIP_RIP_LOG_CHECK_CHANGED means the
     * log was changed since the rip, so what it says (the CRC32s
     * compared, the TOC) may not be the rip's.  Without one,
     * MADRIP_RIP_LOG_CHECK_UNSIGNED. */
    madrip_rip_log_check log_check;
    /** How many of the cue sheet's files were not there by its names (nor
     * with another lossless format's extension), and were taken by their
     * track numbers from those beside it: renamed since, or named in an
     * encoding madrip does not know.  Since 0.3. */
    int files_renamed;
} madrip_verify_report;

/**
 * Read the cue sheet's files, and verify each audio track in them; check
 * each data track's file (madrip_verify_data_track).  A database that
 * cannot be asked is not an error: its state says so.
 * @return the report, which madrip_verify_report_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_API madrip_verify_report *
madrip_verify_files(madrip_ctx *ctx, const madrip_verify_options *o,
                    madrip_error *err);

/** The report's @p index th audio track, from 0, of madrip_verify_report.count;
 * NULL past them.  The report's, freed with it. */
MADRIP_API const madrip_verify_track *
madrip_verify_track_at(const madrip_verify_report *report, size_t index);

/** The report's @p index th data track, from 0, of
 * madrip_verify_report.data_count; NULL past them.  The report's, freed
 * with it. */
MADRIP_API const madrip_verify_data_track *
madrip_verify_data_track_at(const madrip_verify_report *report, size_t index);

/** Free a report of madrip_verify_files(); NULL does nothing. */
MADRIP_API void madrip_verify_report_free(madrip_verify_report *report);

#ifdef __cplusplus
}
#endif

#endif
