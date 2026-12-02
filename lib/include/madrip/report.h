/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file report.h
 * What a rip leaves next to its files: a cue sheet, and a log whose last
 * line is a checksum of the rest.
 */

#ifndef MADRIP_REPORT_H
#define MADRIP_REPORT_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>
#include <madrip/tags.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Cue sheets                                                          */
/* ------------------------------------------------------------------ */

/** One audio track's file, for the cue sheet. */
typedef struct madrip_cue_file {
    int number;              /**< The track's number on the disc. */
    /** Its path, relative to the cue sheet's directory, with '/'. */
    const char *path;
    const madrip_tags *tags; /**< TITLE, ARTIST, ISRC; may be NULL. */
    /** Its audio was de-emphasised: no FLAGS PRE, which would have a
     * player do it twice. */
    bool deemphasized;
    /** 0 for audio; 1 or 2 for a data track's raw 2352-byte sectors
     * (madrip_read_data_track(), MADRIP_DATA_RAW): MODE1/2352 or
     * MODE2/2352, a BINARY file. */
    int data_mode;
} madrip_cue_file;

/** The album's tags and what the cue sheet takes from them. */
#define MADRIP_CUE_ALBUM_TAGS "ALBUM, ALBUMARTIST, GENRE, DATE, BARCODE"

/**
 * Write a cue sheet for a disc ripped to one file per track, as EAC's
 * "gaps appended" ones are: each track's pregap is at the end of the
 * previous track's file, so its INDEX 00 is given in that FILE.  A
 * hidden track before track 1's INDEX 01, not ripped, is a PREGAP.
 *
 * Data tracks may have files too, kept raw: a mixed-mode disc's track 1,
 * or one after the audio in the same session.  A data track's file ends
 * at the next track's pregap, so an audio track after it has that pregap
 * as a PREGAP (the burner writes it).  Data tracks without one are left
 * out, as ever.
 *
 * The disc's fields: REM GENRE, REM DATE (the year), REM DISCID (freedb)
 * and REM COMMENT, then CATALOG (the disc's MCN, else a BARCODE tag made
 * 13 digits), PERFORMER and TITLE; each track's TITLE, PERFORMER, ISRC
 * and FLAGS (DCP, PRE, 4CH).  FILE types follow the extensions: WAVE
 * (.wav, .flac), MP3, BINARY (.pcm, raw little-endian as the disc).
 *
 * Lines end in CR LF; the text is UTF-8, without a byte order mark: the
 * format names no encoding, and readers such as libcdio's take a BOM for
 * part of the first keyword.  A '"' in a name becomes '\''.
 *
 * @param path the cue sheet's, written over.
 * @param toc the disc's.
 * @param album the album's tags (MADRIP_CUE_ALBUM_TAGS), or NULL.
 * @param files every audio track of the disc's audio session, in order:
 *   a cue sheet of some tracks only would misplace the pregaps.  Before
 *   them may come number 0's: the audio before track 1's INDEX 01 (a
 *   hidden track), ripped; track 1 then begins in it, at INDEX 00, as EAC
 *   writes it.  Without it, that audio is a PREGAP: silence.
 * @param count how many @p files there are.
 * @param comment for REM COMMENT, or NULL: "madrip 0.1.0" say.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_cue_write(const char *path,
                                          const madrip_toc *toc,
                                          const madrip_tags *album,
                                          const madrip_cue_file *files,
                                          size_t count, const char *comment,
                                          madrip_error *err);

/**
 * Write a cue sheet for a disc ripped to one file, @p file (its path,
 * relative to the cue sheet's directory, with '/'), which holds the audio
 * session from sector @p start on: 0, with what is before track 1's
 * INDEX 01, or the first audio track's start.  Each track's INDEX 00 and
 * 01 are where they are in it; track 1's INDEX 00 is at its start when
 * the file begins before track 1's INDEX 01.
 *
 * @param path the cue sheet's, written over.
 * @param toc the disc's.
 * @param album the album's tags (MADRIP_CUE_ALBUM_TAGS), or NULL.
 * @param file the audio's file, for its FILE line.
 * @param start the sector it starts at.
 * @param tracks each audio track's tags (TITLE, ARTIST, ISRC), in order,
 *   as for madrip_cue_write(), their paths not used; or NULL, @p count 0.
 * @param count how many @p tracks there are.
 * @param comment as for madrip_cue_write().
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_cue_write_image(const char *path,
                                                const madrip_toc *toc,
                                                const madrip_tags *album,
                                                const char *file,
                                                int32_t start,
                                                const madrip_cue_file *tracks,
                                                size_t count,
                                                const char *comment,
                                                madrip_error *err);

/* ------------------------------------------------------------------ */
/* Log checksums                                                       */
/* ------------------------------------------------------------------ */

/** Room for the checksum line, its NUL included. */
#define MADRIP_LOG_CHECKSUM_SIZE 112

/**
 * The line that ends a signed log, without its line break:
 * "==== madrip log checksum (SHA-256) 64 hex digits ====", over every
 * byte of @p text.  It shows any change to the log, accidental or naive;
 * as madrip is open source there is no secret in it, so it cannot prove
 * that a log was not forged on purpose.
 */
MADRIP_API madrip_status madrip_log_checksum(
    const char *text, size_t size, char line[MADRIP_LOG_CHECKSUM_SIZE],
    madrip_error *err);

/** What madrip_log_verify() found. */
typedef enum madrip_log_check {
    MADRIP_LOG_CHECK_OK,       /**< The checksum matches. */
    MADRIP_LOG_CHECK_CHANGED,  /**< It does not: the log was changed. */
    MADRIP_LOG_CHECK_UNSIGNED, /**< There is no checksum line. */
} madrip_log_check;

/** Check a log's last line against the rest. */
MADRIP_API madrip_status madrip_log_verify(const char *text, size_t size,
                                           madrip_log_check *result,
                                           madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
