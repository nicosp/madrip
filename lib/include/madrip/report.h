/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file report.h
 * What a rip writes beside its audio, for a program that rips with the
 * lower-level calls (madrip_read_track(), madrip_output_open()) rather
 * than a session: a cue sheet (madrip_cue_sheet_new()), and a log's last
 * line, a checksum of the rest (madrip_rip_log_checksum(),
 * madrip_rip_log_verify()).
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
/* Rip log checksums                                                   */
/* ------------------------------------------------------------------ */

/** Room enough for the checksum line, its NUL included. */
#define MADRIP_RIP_LOG_CHECKSUM_SIZE 112

/**
 * The line that ends a signed log, without its line break:
 * "==== madrip log checksum (SHA-256) 64 hex digits ====", over every
 * byte of @p text.  It shows any change to the log, accidental or naive;
 * as madrip is open source there is no secret in it, so it cannot prove
 * that a log was not forged on purpose.  In @p line, of @p line_size
 * bytes (MADRIP_RIP_LOG_CHECKSUM_SIZE is enough);
 * MADRIP_ERR_INVALID_ARGUMENT if it does not fit.
 */
MADRIP_API madrip_status madrip_rip_log_checksum(const char *text, size_t size,
                                                 char *line, size_t line_size,
                                                 madrip_error *err);

/** What madrip_rip_log_verify() found. */
typedef enum madrip_rip_log_check {
    MADRIP_RIP_LOG_CHECK_OK,       /**< The checksum matches. */
    MADRIP_RIP_LOG_CHECK_CHANGED,  /**< It does not: the log was changed. */
    MADRIP_RIP_LOG_CHECK_UNSIGNED, /**< There is no checksum line. */
} madrip_rip_log_check;

/** Check a log's last line against the rest. */
MADRIP_API madrip_status madrip_rip_log_verify(const char *text, size_t size,
                                               madrip_rip_log_check *result,
                                               madrip_error *err);

/* ------------------------------------------------------------------ */
/* Cue sheets                                                          */
/* ------------------------------------------------------------------ */

/** A cue sheet being made: madrip_cue_sheet_new(), a file for each track
 * (madrip_cue_sheet_add_track()) or the disc's one file
 * (madrip_cue_sheet_set_image()), then madrip_cue_sheet_write(). */
typedef struct madrip_cue_sheet madrip_cue_sheet;

/** What a track's file holds, for madrip_cue_sheet_add_track(). */
typedef enum madrip_cue_kind {
    MADRIP_CUE_AUDIO = 0, /**< The track's audio, as the disc has it. */
    /** Its audio de-emphasised: no FLAGS PRE, which would have a player
     * do it again. */
    MADRIP_CUE_AUDIO_DEEMPHASIZED,
    /** A data track's raw 2352-byte sectors (madrip_read_data_track(),
     * MADRIP_DATA_RAW) of Mode 1: a BINARY file, MODE1/2352. */
    MADRIP_CUE_DATA_MODE1,
    MADRIP_CUE_DATA_MODE2, /**< Likewise, Mode 2: MODE2/2352. */
} madrip_cue_kind;

/**
 * Start a cue sheet for the disc of @p toc, which is copied.  Its REM
 * COMMENT names the application (madrip_ctx_set_application()); @p ctx
 * need not last once this returns.
 *
 * What it writes is what a rip session writes.  With a file for each
 * track, EAC's "gaps appended" layout: a track's pregap is at the end of
 * the previous track's file, its INDEX 00 there; the audio before track
 * 1's INDEX 01 (a hidden track) is track 0's file, track 1 starting in
 * it, or without one a PREGAP.  From the album's tags: REM GENRE and
 * DATE, then REM DISCID and COMMENT, CATALOG (the MCN, else a BARCODE),
 * PERFORMER and TITLE; for each track its TITLE, PERFORMER, ISRC, FLAGS
 * and index points.  FILE types follow the extensions: WAVE (.wav, .flac
 * and others), MP3, AIFF, BINARY (.pcm, .bin, .raw).  Lines end in CR
 * LF; the text is UTF-8 without a byte order mark.
 * @return the sheet, which madrip_cue_sheet_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_cue_sheet *madrip_cue_sheet_new(madrip_ctx *ctx,
                                                  const madrip_toc *toc,
                                                  madrip_error *err);
/** Free @p cue; NULL does nothing. */
MADRIP_API void madrip_cue_sheet_free(madrip_cue_sheet *cue);

/** The album's tags (ALBUM, ALBUMARTIST or ARTIST, GENRE, DATE and
 * BARCODE are used), copied; NULL for none. */
MADRIP_API madrip_status madrip_cue_sheet_set_album(madrip_cue_sheet *cue,
                                                    const madrip_tags *album,
                                                    madrip_error *err);

/**
 * Track @p number's file, @p path relative to the cue sheet's directory
 * with '/', holding @p kind, and its tags (TITLE, ARTIST and ISRC are
 * used), copied, or NULL.  Every audio track of the disc's first session
 * needs one; 0's is the audio before track 1's INDEX 01 (a hidden
 * track).  A data track may have one in the first session (a mixed-mode
 * disc's), never in a later one, which no cue sheet has.  With
 * madrip_cue_sheet_set_image(), @p path is NULL: the tags of a track in
 * the one file.  Adding a track again replaces it.
 * MADRIP_ERR_INVALID_ARGUMENT for a track the disc does not have, a kind
 * it is not, or a data track in a later session.
 */
MADRIP_API madrip_status madrip_cue_sheet_add_track(madrip_cue_sheet *cue,
                                                    int number,
                                                    const char *path,
                                                    madrip_cue_kind kind,
                                                    const madrip_tags *tags,
                                                    madrip_error *err);

/**
 * The disc ripped to one file, @p path (relative to the cue sheet's
 * directory, with '/'), holding the first session's audio from sector
 * @p start on: 0, with what is before track 1's INDEX 01, or the first
 * audio track's start.  Each track's INDEX 00 and 01 are where they are
 * in it; madrip_cue_sheet_add_track() gives the tracks' tags only.
 */
MADRIP_API madrip_status madrip_cue_sheet_set_image(madrip_cue_sheet *cue,
                                                    const char *path,
                                                    int32_t start,
                                                    madrip_error *err);

/** Write the cue sheet to @p path, over what is there.  Errors:
 * MADRIP_ERR_INVALID_ARGUMENT for an audio track without its file, or a
 * track starting before the one file; MADRIP_ERR_WRITE. */
MADRIP_API madrip_status madrip_cue_sheet_write(const madrip_cue_sheet *cue,
                                                const char *path,
                                                madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
