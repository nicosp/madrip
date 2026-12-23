/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file repair.h
 * Repairing a finished rip from the CUETools database (CTDB).
 *
 * For some of its entries the CTDB keeps parity data of the whole disc's
 * audio: enough to correct a few damaged samples in every 5880, wherever
 * they are, in a rip within 5879 samples of the entry's.  A rip is
 * repaired only if, corrected, its CRC is the entry's: it is then that
 * entry's rip exactly.  The repaired rip is written into a directory of
 * its own, as the rip was (each file in its own format, tags and all),
 * and the rip itself is left as it was.
 *
 * What repair cannot reach: the first 10 sectors of the disc's audio and
 * its last 10 to 19, and audio before track 1 (a hidden track).
 */

#ifndef MADRIP_REPAIR_H
#define MADRIP_REPAIR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What madrip_repair_files() repairs, and where to:
 * madrip_repair_options_init().  It may grow in later versions, which is
 * why it has its size. */
typedef struct madrip_repair_options {
    /** Its size as the caller's header has it, which
     * madrip_repair_options_init() sets: a later libmadrip, with fields
     * added, takes their defaults for what it does not cover. */
    size_t size;
    const char *cue;     /**< the rip's cue sheet; its files beside it */
    const char *log;     /**< its log, or NULL */
    /** Without @c log: the one beside the cue sheet, named alike, if
     * there is one (true by default). */
    bool find_log;
    /** Where the repaired rip goes: a directory of its own; no file in
     * it is written over. */
    const char *out_dir;
    const char *ctdb_server; /**< NULL: the real one */
    madrip_cancel_cb cancel; /**< true to stop; NULL: never */
    void *cancel_data;     /**< for @c cancel */
    /** Frames read, of all (the rip is read twice, and what was written
     * once).  NULL: none.  @c cancel stops it. */
    madrip_progress_cb progress;
    void *progress_data;   /**< for @c progress */
    /** Where the CTDB's parity data is: "BASE", its files BASE/ID, ID as
     * in the address the CTDB gives.  NULL: MADRIP_CTDB_PARITY_SERVER for
     * the real one's, else where the CTDB says.  Since 0.3. */
    const char *ctdb_parity_server;
} madrip_repair_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_repair_options_init() calls, with the
 * size the caller's header gives.  A size smaller than the first
 * version's is refused by madrip_repair_files().
 */
MADRIP_API void madrip_repair_options_init_sized(madrip_repair_options *options,
                                                 size_t size);
/** The defaults: the log found beside the cue sheet.  Then set @c cue and
 * @c out_dir. */
#define madrip_repair_options_init(options)                                    \
    madrip_repair_options_init_sized((options), sizeof *(options))

/** What came of a repair. */
typedef enum madrip_repair_outcome {
    /** An entry's rips are this rip already: nothing to repair. */
    MADRIP_REPAIR_NOT_NEEDED = 0,
    /** Repaired, and written into @c out_dir. */
    MADRIP_REPAIR_DONE,
    /** The CTDB does not know the disc. */
    MADRIP_REPAIR_UNKNOWN,
    /** It knows the disc, but none of its entries near this rip has
     * parity data (the CTDB keeps it for some). */
    MADRIP_REPAIR_NO_PARITY,
    /** No entry's parity data could repair it: too much is damaged, or
     * it is no entry's rip.  @c why says which. */
    MADRIP_REPAIR_FAILED,
    /** The rip cannot be repaired as it is, whatever the CTDB has, which
     * is not asked: a track not in the cue sheet or not where the disc
     * has it, a track written de-emphasised, files that end before the
     * disc's audio does.  @c why says which. */
    MADRIP_REPAIR_NOT_REPAIRABLE
} madrip_repair_outcome;

/** An audio track of the rip, as repaired: madrip_repair_track_at().
 * The report's; later versions add fields only at its end. */
typedef struct madrip_repair_track {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    int number;          /**< its number on the disc */
    /** Samples changed in it. */
    int64_t samples_fixed;
} madrip_repair_track;

/** What madrip_repair_files() found, and did.  libmadrip makes it, and
 * later versions add fields only at its end; its tracks are behind
 * madrip_repair_track_at(), so that they can grow too. */
typedef struct madrip_repair_report {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    madrip_repair_outcome outcome; /**< what came of it */
    /** Why not, for the outcomes but the first two: its code says which
     * reason, its message says it to a person. */
    madrip_error why;
    const madrip_toc *toc;     /**< the disc's, as read: the report's */
    bool toc_from_log;         /**< else from the cue sheet */
    const char *log_path;      /**< the log read, or NULL */
    size_t entries;            /**< the CTDB's for the disc's own TOC */
    /** The entry the rip is, or was repaired to be. */
    uint32_t entry_id;
    int32_t confidence; /**< its rips */
    int32_t total; /**< all the disc's TOC's entries' rips */
    /** The entry is of another TOC with the same audio: another
     * pressing's, or the disc submitted otherwise (without its data
     * track, say), which the CTDB's fuzzy lookup finds. */
    bool other_toc;
    int npar;                  /**< its parity's syndromes a column */
    /** Where its audio is against the rip's, in samples (another
     * pressing's, or the drive read at another offset): the rip's sample
     * i + @c offset is its sample i, as madrip_ctdb_result.shift has it.
     * Until 0.3.0 it had the other sign. */
    int32_t offset;
    int64_t words_fixed; /**< 16-bit words: a sample is two */
    size_t track_count; /**< audio tracks: madrip_repair_track_at() */
    /** What was written into out_dir: the cue sheet and its files. */
    const char *const *written;
    size_t written_count;      /**< of @c written */
    /** The log beside the cue sheet is not madrip's (another ripper's):
     * left out, the TOC the cue sheet's. */
    bool log_foreign;
    /** How many of the cue sheet's files were not there by its names (nor
     * with another lossless format's extension), and were taken by their
     * track numbers from those beside it: renamed since, or named in an
     * encoding madrip does not know.  Since 0.3. */
    int files_renamed;
} madrip_repair_report;

/**
 * Repair the rip of @c options->cue.  A report whatever the outcome,
 * which it gives; an error if the rip cannot be read, the CTDB cannot be
 * asked, or the repaired rip cannot be written (nothing is left in
 * out_dir then); MADRIP_ERR_EXISTS, before anything is written, if a file
 * of the repaired rip is in out_dir already.
 * @return the report, which madrip_repair_report_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_API madrip_repair_report *
madrip_repair_files(madrip_ctx *ctx, const madrip_repair_options *options,
                    madrip_error *err);

/** The report's @p index th audio track, from 0, of
 * madrip_repair_report.track_count; NULL past them.  The report's, freed
 * with it. */
MADRIP_API const madrip_repair_track *
madrip_repair_track_at(const madrip_repair_report *report, size_t index);

/** Free a report of madrip_repair_files(); NULL does nothing. */
MADRIP_API void madrip_repair_report_free(madrip_repair_report *report);

#ifdef __cplusplus
}
#endif

#endif
