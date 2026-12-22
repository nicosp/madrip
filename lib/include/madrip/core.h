/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip is free software: you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * madrip is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with madrip.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file core.h
 * libmadrip's core: the context, errors and logging, drives and disc
 * images, the TOC and reading audio, the callbacks the rest share.  Every
 * module's header includes it; madrip.h includes them all.
 */

#ifndef MADRIP_CORE_H
#define MADRIP_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/codes.h>
#include <madrip/export.h>
#include <madrip/version.h>

#ifdef __cplusplus
extern "C" {
#endif

/** CD-DA: 44.1 kHz, 16-bit signed, two channels. */
#define MADRIP_SAMPLE_RATE 44100
/** Channels of CD-DA audio: two, left then right. */
#define MADRIP_CHANNELS 2
/** Bits in a CD-DA sample, signed. */
#define MADRIP_BITS_PER_SAMPLE 16
/** Bytes in an audio sector. */
#define MADRIP_SECTOR_BYTES 2352
/** Stereo frames (one sample per channel) in an audio sector. */
#define MADRIP_FRAMES_PER_SECTOR 588
/** Sectors a second at a CD's own speed (1x). */
#define MADRIP_SECTORS_PER_SECOND 75
/** The most tracks a disc has, numbered 1 to 99. */
#define MADRIP_MAX_TRACKS 99

/** What a call came to: MADRIP_OK, or why it failed. */
typedef enum madrip_status {
    MADRIP_OK = 0,               /**< It succeeded. */
    MADRIP_ERR_INVALID_ARGUMENT, /**< A NULL handle, or a value out of range. */
    MADRIP_ERR_NO_MEMORY, /**< Memory ran out. */
    MADRIP_ERR_OPEN, /**< The drive or disc image would not open. */
    MADRIP_ERR_NO_DISC, /**< No disc, or no readable table of contents. */
    MADRIP_ERR_NOT_AUDIO, /**< The track, or the sectors, hold data, not
                               audio. */
    MADRIP_ERR_READ, /**< Reading audio failed. */
    MADRIP_ERR_SINK, /**< A PCM sink stopped, saying no more. */
    MADRIP_ERR_CANCELLED, /**< A cancel callback, or madrip_rip_cancel(),
                               stopped it. */
    MADRIP_ERR_NETWORK, /**< A server could not be reached, or failed. */
    MADRIP_ERR_PARSE, /**< A server's answer, or a file, made no sense. */
    /** Not something this can do: built without what it needs, the
     * system has not got it, or what it is done to cannot (a disc
     * image's tray or speed, a lossy file's audio checked bit for bit).
     * The error's message says which. */
    MADRIP_ERR_UNSUPPORTED,
    /** The system refused access to a drive, file or directory. */
    MADRIP_ERR_PERMISSION,
    /** No such drive, file or directory. */
    MADRIP_ERR_NOT_FOUND,
    /** Writing one of the library's own files failed (the disk full, an I/O
     * error...); not a caller's sink, which is MADRIP_ERR_SINK. */
    MADRIP_ERR_WRITE,
    /** A file to be written is there already, and is not to be written
     * over (madrip_rip_options.overwrite). */
    MADRIP_ERR_EXISTS,
    /** A call made when it cannot be: a session's before its disc is
     * open, say. */
    MADRIP_ERR_STATE,
    /** The context is offline (madrip_ctx_set_offline()): no request was
     * made. */
    MADRIP_ERR_OFFLINE,
} madrip_status;

/** Where an error is reported.  Optional: pass NULL to ignore details. */
typedef struct madrip_error {
    madrip_status status; /**< MADRIP_OK, or the error. */
    /** Which error it is (codes.h), the same in every language and
     * version: what a program tells errors apart by, with @c status, and
     * what a log or a bug report names (madrip_code_name()).
     * libmadrip-app's errors have its own codes (madrip_app_code).
     * MADRIP_CODE_NONE if OK. */
    madrip_code code;
    /** What went wrong, for a person: in the language of the process's
     * locale (LC_MESSAGES, LANGUAGE) where libmadrip has a translation,
     * else in English; "" if OK.  Room for a path or two.  Not for a
     * program to compare: @c status and @c code are. */
    char message[1024];
} madrip_error;

/** A short description of @p status, in the process's language as
 * madrip_error.message is. */
MADRIP_API const char *madrip_status_string(madrip_status status);

/**
 * The directory libmadrip's translations are in, as gettext takes it
 * (LANG/LC_MESSAGES/libmadrip.mo), in UTF-8: beside libmadrip where it
 * was put on Windows (@c share/locale in its folder, or
 * @c ../share/locale, with Windows' backslashes) and on macOS (an app's
 * @c Contents/Resources/locale, or the same two),
 * else the install's locale directory.  libmadrip-app's and madrip's own
 * catalogues are there too, and a program's may be: it binds its domain
 * there (bindtextdomain(), or on Windows wbindtextdomain()).  The same
 * for the process's life; there whether this build translates or not.
 */
MADRIP_API const char *madrip_translations_dir(void);

/** The libmadrip version, as MADRIP_VERSION_STRING was when it was built. */
MADRIP_API const char *madrip_version(void);

/**
 * Whether the libmadrip running is @p major.@p minor.@p micro or later, of
 * the same major version: one a program built with those headers can use
 * (MADRIP_CHECK_VERSION() says it of the headers).
 */
MADRIP_API bool madrip_check_version(int major, int minor, int micro);

/**
 * Free memory a libmadrip call gave the caller to own (a string, a
 * picture's bytes: its documentation says so); NULL does nothing.  Not
 * free(): the library and its caller may each have their own C runtime,
 * as a Windows DLL may.
 */
MADRIP_API void madrip_free(void *ptr);

/**
 * Whether @p s, a struct libmadrip made (its first field its size), has
 * @p field whole: a caller built with a newer header than the libmadrip
 * it runs with checks a field added since before reading it.  libmadrip
 * checks the structs a caller makes, which have a size too, the same way.
 */
#define MADRIP_HAS_FIELD(s, field)                                             \
    ((size_t)((const char *)&(s)->field - (const char *)(s)) +                 \
         sizeof((s)->field) <=                                                 \
     (s)->size)

/** A library libmadrip uses, for an "about" or a bug report. */
typedef struct madrip_component {
    /** sizeof the struct as this libmadrip has it: a field newer than
     * the libmadrip running is there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    const char *name; /**< "libFLAC" */
    /** As the library says when it runs, where it can say (a shared one
     * may be newer than the one built with), else as built. */
    char version[64];
    const char *license; /**< SPDX: "BSD-3-Clause" */
} madrip_component;

/**
 * The @p index th library this libmadrip uses, from 0: NULL past the
 * last.  libmadrip itself is not one (madrip_version() is its version),
 * and those this build left out (LAME without MP3, say) are not there.
 * libmadrip's own, for as long as it is loaded.
 */
MADRIP_API const madrip_component *madrip_component_get(size_t index);

/* ------------------------------------------------------------------ */
/* The context                                                         */
/* ------------------------------------------------------------------ */

/** A library context: where its messages go, and what the calls made
 * with it share (the network's connections and settings). */
typedef struct madrip_ctx madrip_ctx;

/**
 * A new context.  Free it after everything made from it.
 * @return the context, which madrip_ctx_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_ctx *madrip_ctx_new(madrip_error *err);
/** Free @p ctx; NULL does nothing. */
MADRIP_API void madrip_ctx_free(madrip_ctx *ctx);

/** How much a message matters. */
typedef enum madrip_log_level {
    MADRIP_LOG_DEBUG, /**< Detail, such as each network request. */
    MADRIP_LOG_INFO, /**< Worth knowing, not a problem. */
    MADRIP_LOG_WARNING, /**< Something went wrong, and was got past. */
    MADRIP_LOG_ERROR, /**< Something failed. */
} madrip_log_level;

/** Receives libmadrip's messages, and libcdio's.  It is called from the
 * thread making the libmadrip call that logs, or from a thread of the
 * library's own that logs (a madrip_watch's: watch.h), so it must take
 * messages from any thread.  It must not call libmadrip itself: libcdio,
 * whose message it may be receiving, aborts the process if its log
 * handler logs again on the same thread. */
typedef void (*madrip_log_cb)(void *callback_data, madrip_log_level level,
                              const char *message);

/**
 * Set where the context's messages go; NULL, the default, drops them.  The
 * library never prints anything itself.  Set it before the context is
 * used from other threads.
 *
 * (libcdio has one log handler for the whole process, whose default exits
 * the process on errors: libmadrip replaces it with one that passes each
 * message to the context whose call it came from.)
 */
MADRIP_API void madrip_ctx_set_log_handler(madrip_ctx *ctx,
                                           madrip_log_cb handler,
                                           void *handler_data);

/**
 * The User-Agent of the context's HTTP requests, by default
 * "madrip/VERSION ( https://github.com/nicosp/madrip )".  MusicBrainz asks
 * for the application's name, version and a contact URL or e-mail address
 * in it: an application built on libmadrip should give its own.  NULL
 * restores the default.  MADRIP_ERR_INVALID_ARGUMENT for one with a
 * control character, a line break say.
 */
MADRIP_API madrip_status madrip_ctx_set_user_agent(madrip_ctx *ctx,
                                                   const char *user_agent,
                                                   madrip_error *err);

/** The longest application name madrip_ctx_set_application() takes, in
 * bytes. */
#define MADRIP_APP_NAME_MAX 64
/** The longest version it takes. */
#define MADRIP_APP_VERSION_MAX 32

/**
 * The application that uses the context, as what it writes names it:
 * a rip's cue sheet ("REM COMMENT \"discrip 1.2\"") and log ("discrip 1.2
 * (libmadrip 0.1.0), rip log, ..."), and madrip_cue_sheet_new()'s.  By
 * default, and with a NULL @p name, madrip ("madrip 0.1.0").  The log's
 * checksum line (madrip_rip_log_checksum()) is libmadrip's whatever the
 * application.  @p name: printable UTF-8 without '"', at most
 * MADRIP_APP_NAME_MAX bytes; @p version likewise (MADRIP_APP_VERSION_MAX),
 * or NULL for none.  MADRIP_ERR_INVALID_ARGUMENT otherwise.  Set it
 * before the context is used from other threads.
 */
MADRIP_API madrip_status madrip_ctx_set_application(madrip_ctx *ctx,
                                                    const char *name,
                                                    const char *version,
                                                    madrip_error *err);

/** Seconds a network request waits by default: see
 * madrip_ctx_set_network_timeout(). */
#define MADRIP_NETWORK_TIMEOUT_DEFAULT 30
/** The most seconds madrip_ctx_set_network_timeout() takes. */
#define MADRIP_NETWORK_TIMEOUT_MAX 600

/**
 * How long, in seconds, the context's network requests wait before they
 * give up with MADRIP_ERR_NETWORK: to connect to a server, and then for
 * its answer while less than a byte a second comes.  One that comes, but
 * takes more than twenty times that, is given up too.  1 to
 * MADRIP_NETWORK_TIMEOUT_MAX; 0 restores the default,
 * MADRIP_NETWORK_TIMEOUT_DEFAULT.  A request under way keeps the one it
 * began with.  A cancel callback stops a request sooner (madrip_cancel_cb).
 * @return MADRIP_OK, or MADRIP_ERR_INVALID_ARGUMENT for no context or
 *   seconds out of range.
 */
MADRIP_API madrip_status madrip_ctx_set_network_timeout(madrip_ctx *ctx,
                                                        int seconds,
                                                        madrip_error *err);

/**
 * Offline (true), the context makes no network requests: each that would
 * be made fails at once with MADRIP_ERR_OFFLINE, before anything is sent.
 * MusicBrainz, the CTDB's metadata, AccurateRip, the CTDB's checksums and
 * repairs, the cover art and AccurateRip's list of drive offsets are then
 * not had; a rip goes on without them, as it does when they cannot be
 * reached, and says so.  Online (false) is the default.
 */
MADRIP_API void madrip_ctx_set_offline(madrip_ctx *ctx, bool offline);

/* ------------------------------------------------------------------ */
/* Drives and disc images                                              */
/* ------------------------------------------------------------------ */

/** An open CD drive or disc image. */
typedef struct madrip_drive madrip_drive;

/**
 * List the CD drives found.
 * @param ctx the context.
 * @param err where an error is reported, or NULL.
 * @return a NULL-terminated array of device names, empty where there is
 *   none, which madrip_drive_list_free() frees; or NULL: why in @p err.
 */
MADRIP_API char **madrip_drive_list(madrip_ctx *ctx, madrip_error *err);
/** Free a list of madrip_drive_list(); NULL does nothing. */
MADRIP_API void madrip_drive_list_free(char **devices);

/**
 * Open a drive, or a disc image (.cue, .bin, .toc or .nrg), for @p ctx,
 * which must outlive it.
 * @param device a device name as madrip_drive_list() gives them, an
 *   image's path, or NULL (or "") for the default drive, as libcdio
 *   finds it.
 * @param ctx the context, which must outlive the drive.
 * @param err where an error is reported, or NULL.
 * @return the drive, which madrip_drive_close() closes, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_drive *madrip_drive_open(madrip_ctx *ctx, const char *device,
                                           madrip_error *err);
/** Close @p drive; NULL does nothing. */
MADRIP_API void madrip_drive_close(madrip_drive *drive);

/**
 * Open the tray of @p device (NULL: the default drive).  Not with a
 * madrip_drive of it open, which would read a disc no longer there.
 * MADRIP_ERR_UNSUPPORTED for a disc image, which has no tray.
 */
MADRIP_API madrip_status madrip_drive_eject(madrip_ctx *ctx, const char *device,
                                            madrip_error *err);

/** The device name or image path the drive was opened with. */
MADRIP_API const char *madrip_drive_device(const madrip_drive *drive);

/** True for a disc image rather than a drive. */
MADRIP_API bool madrip_drive_is_image(const madrip_drive *drive);

/** madrip_drive_set_speed(): the drive's fastest. */
#define MADRIP_SPEED_MAX 0

/**
 * Ask the drive to read at @p speed times a CD's own speed (1x is 75
 * sectors a second), or MADRIP_SPEED_MAX for its fastest.  Drives take
 * the nearest speed they have, or ignore it: time the reads to know.
 * Slower reads can recover sectors faster ones miss.  The drive keeps it
 * until told otherwise, by this or another program.
 * MADRIP_ERR_UNSUPPORTED for disc images, and drives that cannot.
 */
MADRIP_API madrip_status madrip_drive_set_speed(madrip_drive *drive, int speed,
                                                madrip_error *err);

/** What a read asks for, unless madrip_drive_set_max_read() says
 * otherwise: 26 sectors of audio (61,152 bytes), under the 64 KiB a
 * single READ CD takes on most drives and systems. */
#define MADRIP_DEFAULT_READ_SECTORS 26
/** The least madrip_drive_set_max_read() takes: 8 sectors (18,816
 * bytes), what Linux once read at most.  Paranoia matches reads over
 * their edges, and cannot with much smaller ones. */
#define MADRIP_MIN_READ_SECTORS 8
/** The most madrip_drive_set_max_read() takes: 52 sectors (122,304
 * bytes), under the 120 KiB Linux sends a USB drive in one command. */
#define MADRIP_MAX_READ_SECTORS 52

/**
 * Read at most @p sectors sectors of audio with each command the drive
 * is sent, from MADRIP_MIN_READ_SECTORS to MADRIP_MAX_READ_SECTORS; 0
 * sets madrip's default, MADRIP_DEFAULT_READ_SECTORS, back.  Less, for a
 * drive that fails or hangs on reads that size: smaller reads are
 * slower, but not less accurate.  More, for a drive and system that take
 * reads over 64 KiB: a read too large for either fails, or can hang the
 * drive.  Every read through @p drive keeps to it, in bytes: audio, with
 * paranoia or without, with C2 pointers (fewer sectors, as each is
 * larger) and data tracks.  Disc images take it but need none.
 * MADRIP_ERR_INVALID_ARGUMENT outside that range.
 */
MADRIP_API madrip_status madrip_drive_set_max_read(madrip_drive *drive,
                                                   int sectors,
                                                   madrip_error *err);

/** The most sectors of audio a read of @p drive asks for: what
 * madrip_drive_set_max_read() set, else MADRIP_DEFAULT_READ_SECTORS; no
 * more than the system passes the drive in one command, where it says
 * (Linux).  madrip_drive_set_max_read() refuses more than that. */
MADRIP_API int madrip_drive_get_max_read(const madrip_drive *drive);

/** What the drive reports about itself (SCSI's INQUIRY: 8, 16 and 4
 * characters, which the fields hold whole).  Empty strings for an
 * image. */
typedef struct madrip_drive_info {
    char vendor[9]; /**< Its maker, trailing spaces taken off. */
    char model[17]; /**< Its product name, likewise. */
    char revision[5]; /**< Its firmware revision, likewise. */
} madrip_drive_info;

/** Fill @p info with what the drive says about itself; a disc image
 * has no vendor or model. */
MADRIP_API madrip_status madrip_drive_get_info(madrip_drive *drive,
                                               madrip_drive_info *info,
                                               madrip_error *err);

/**
 * The drive's name for its own settings (madrip_rip_options.drive_options)
 * in @p name: its vendor and model, what is not a letter, digit or '-'
 * made one '_' between words: "Optiarc_DVD_RW_AD-7740H".  False if the
 * drive gives neither (a disc image), or @p size is too small.
 */
MADRIP_API bool madrip_drive_info_name(const madrip_drive_info *info,
                                       char *name, size_t size);

/* ------------------------------------------------------------------ */
/* Table of contents                                                   */
/* ------------------------------------------------------------------ */

/** A track's index points after INDEX 01, at most: INDEX 02 to 99. */
#define MADRIP_MAX_INDEXES 98

/** A track, as the table of contents gives it. */
typedef struct madrip_track {
    int number; /**< 1 to 99. */
    /** The session it is in, from 1: 2 for an Enhanced CD's data track.
     * 0 in a TOC made by hand is taken as 1. */
    int session;
    int32_t start; /**< LSN of index 1. */
    int32_t length; /**< Sectors, to the next track or the lead-out. */
    bool audio; /**< False for a data track. */
    bool preemphasis; /**< The audio was mastered with pre-emphasis. */
    /** It was the Q sub-channel that said so, not the TOC (some discs
     * flag it only there): madrip_read_pregaps() reads it. */
    bool preemphasis_in_q;
    bool copy_permitted; /**< The subchannel's digital copy bit. */
    int channels; /**< 2, or 4 for the (never used) quadraphonic flag. */
    char isrc[13]; /**< International Standard Recording Code, or "". */
    /**
     * LSN of the track's pregap (INDEX 00), the silence or hidden audio
     * before INDEX 01, which belongs to the previous track's length: equal
     * to start for a track without one, -1 while not known.  Disc images
     * give it with the TOC; for drives, madrip_read_pregaps() reads it.
     */
    int32_t pregap;
    /** How many index points it has after INDEX 01 (most tracks none):
     * index_starts[0] is INDEX 02's LSN, [1] INDEX 03's, and so on.  An
     * index the disc skips has the next one's start.  For drives,
     * madrip_read_pregaps() reads them from the Q sub-channel. */
    int index_count;
    int32_t index_starts[MADRIP_MAX_INDEXES]; /**< INDEX 02 on */
} madrip_track;

/**
 * A disc's table of contents: madrip_toc_init(), then madrip_read_toc().
 * About 43 KB, mostly the tracks' index points: a thread with a small
 * stack keeps it elsewhere.
 *
 * It may grow in later versions, which is why it has its size: what is
 * added goes after tracks[] (a track's new information as an array of
 * its own there), as madrip_track cannot grow.  A function given a TOC
 * reads what is newer than the first version only if MADRIP_HAS_FIELD()
 * says the TOC has it, so a TOC made by hand, its size 0, works as the
 * first version's.
 */
typedef struct madrip_toc {
    /** Its size as the caller's header has it, which madrip_toc_init()
     * sets. */
    size_t size;
    int first_track; /**< Number of the first track, usually 1. */
    int track_count; /**< Tracks in tracks[], audio and data. */
    /** Sessions: 1, or 2 for an Enhanced CD (CD-Extra), its data track in
     * the second.  0 in a TOC made by hand is taken as 1. */
    int session_count;
    int32_t leadout; /**< LSN of the lead-out: the end of the disc. */
    char mcn[14]; /**< Media Catalog Number (the UPC/EAN), or "". */
    madrip_track tracks[MADRIP_MAX_TRACKS]; /**< tracks[0] is first_track. */
} madrip_toc;

/**
 * Empty the first @p size bytes of @p toc, and set its size to @p size:
 * what madrip_toc_init() calls, with the size the caller's header gives.
 * A size smaller than the first version's is refused by
 * madrip_read_toc().
 */
MADRIP_API void madrip_toc_init_sized(madrip_toc *toc, size_t size);
/** Make @p toc ready for madrip_read_toc(). */
#define madrip_toc_init(toc) madrip_toc_init_sized((toc), sizeof *(toc))

/**
 * Read the table of contents into @p toc, which madrip_toc_init() made
 * ready, with the MCN and the tracks' ISRCs where the disc has them.
 * Each track's session is the drive's, or for a disc image, which does
 * not say, 2 for data tracks after the last audio track (an Enhanced
 * CD's), else 1.
 *
 * An audio track followed by the data session of an Enhanced CD (CD-Extra)
 * ends 11400 sectors before the data track starts: that gap is the first
 * session's lead-out and the second session's lead-in, which hold no audio.
 * Disc images leave the gap out, so there the track runs up to the data
 * track, which starts where it is in the image.  The disc's IDs
 * (madrip_disc_ids_compute()) put the gap back, so that an image's are
 * the disc's.
 */
MADRIP_API madrip_status madrip_read_toc(madrip_drive *drive, madrip_toc *toc,
                                         madrip_error *err);

/** How a drive gives the Q sub-channel, which holds the pregaps. */
typedef enum madrip_subchannel {
    MADRIP_SUBCHANNEL_UNKNOWN = 0, /**< Not asked yet. */
    MADRIP_SUBCHANNEL_NONE, /**< It does not (or a disc image
                                 without the disc's sub-channel). */
    MADRIP_SUBCHANNEL_RAW, /**< Raw P-W, Q taken out of it. */
    MADRIP_SUBCHANNEL_Q, /**< Q, formatted by the drive. */
} madrip_subchannel;

struct madrip_read_options; /* below */

/**
 * Find where each track's pregap starts, from the Q sub-channel read with
 * the audio: raw P-W if the drive gives it, else formatted Q.  Each Q
 * frame is checked (its CRC, or where the drive zeroes that, its time).
 * Tracks after a data track, and every track if the drive gives no
 * sub-channel, keep pregap -1.  Disc images need not be asked: their
 * pregaps come with the TOC; but an image that has the disc's raw P-W
 * (a cdrdao image read with --read-subchan rw_raw) is read as the disc
 * was, pre-emphasis flagged only in Q included.
 *
 * @param options its retries (for a damaged Q frame), progress (over
 *   the tracks) and cancel are used; the rest is not.
 * @param drive the drive @p toc was read from.
 * @param toc its tracks' pregap is set.
 * @param err where an error is reported, or NULL.
 */
MADRIP_API madrip_status madrip_read_pregaps(
    madrip_drive *drive, madrip_toc *toc,
    const struct madrip_read_options *options, madrip_error *err);

/** How the drive gave the Q sub-channel, once madrip_read_pregaps() has
 * asked it. */
MADRIP_API madrip_subchannel madrip_drive_subchannel(const madrip_drive *drive);

/** The track numbered @p number in @p toc, or NULL. */
MADRIP_API const madrip_track *madrip_toc_track(const madrip_toc *toc,
                                                int number);

/**
 * The sectors of audio before track 1's INDEX 01, past the two seconds
 * every disc has there: a hidden track (HTOA), or as often silence, which
 * only reading it tells (a rip reads it, as track 0, and keeps it if it
 * is not digital silence).  0 if there are none, or track 1 is data.
 */
MADRIP_API int32_t madrip_toc_hidden_sectors(const madrip_toc *toc);

/* ------------------------------------------------------------------ */
/* Reading audio                                                       */
/* ------------------------------------------------------------------ */

/**
 * Receives the audio exactly as read: @p frames stereo frames of 16-bit
 * signed samples, interleaved left then right, in host byte order (on disc
 * they are little-endian).  Every call but the last brings a whole sector,
 * MADRIP_FRAMES_PER_SECTOR frames.  The buffer is only valid during the
 * call.  Return MADRIP_OK to go on; anything else stops the read, which
 * returns it, with what the sink set in @p err (a message of its own,
 * MADRIP_ERR_SINK's if it set none).
 *
 * Encoders are sinks too, so writing raw PCM, WAV or FLAC differs only in
 * the sink passed.
 */
typedef madrip_status (*madrip_pcm_sink)(void *callback_data,
                                         const int16_t *samples, size_t frames,
                                         madrip_error *err);

/**
 * How far an operation is: @p done of @p total, in the unit it documents
 * (sectors for a read, frames for madrip_verify_files() and
 * madrip_repair_files(), tracks for pregap detection).  It only
 * reports: an operation is cancelled through its madrip_cancel_cb, as
 * every operation is.
 */
typedef void (*madrip_progress_cb)(void *callback_data, int64_t done,
                                   int64_t total);

/**
 * Polled while an operation runs (after each sector read, during a
 * network request, a database lookup, a repair); return true to cancel
 * it, which makes it fail with MADRIP_ERR_CANCELLED.  Every callback of
 * libmadrip's that can stop an operation is one of these, and true always
 * means stop.  It runs on the thread making the call: it may read a flag
 * another thread sets.
 *
 * A network request polls it about every 100 ms from start to end: as the
 * server's name is looked up and while it connects, not only once data
 * flows.  Without it, a request gives up by itself after the context's
 * timeout (madrip_ctx_set_network_timeout()).
 */
typedef bool (*madrip_cancel_cb)(void *callback_data);

/** How a request to a database or service is made, for the functions
 * that fetch from one (madrip_accuraterip_fetch(), madrip_ctdb_fetch(),
 * madrip_offset_lookup(), madrip_cover_art_fetch()):
 * madrip_fetch_options_init(), then what is wanted; NULL where one is
 * taken for the defaults.  It may grow in later versions, which is why it
 * has its size. */
typedef struct madrip_fetch_options {
    /** Its size as the caller's header has it, which
     * madrip_fetch_options_init() sets. */
    size_t size;
    /** The server's address, for a mirror or a test's; NULL for the
     * service's own. */
    const char *server;
    madrip_cancel_cb cancel; /**< polled to cancel; NULL for never */
    void *cancel_data; /**< what @p cancel is called with */
} madrip_fetch_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_fetch_options_init() calls.  A size
 * smaller than the first version's is refused where the options are taken
 * (MADRIP_ERR_INVALID_ARGUMENT).
 */
MADRIP_API void madrip_fetch_options_init_sized(madrip_fetch_options *options,
                                                size_t size);
/** Fill @p options with the defaults. */
#define madrip_fetch_options_init(options)                                     \
    madrip_fetch_options_init_sized((options), sizeof *(options))

/** How madrip_read_options.paranoia reads: how hard it checks, and
 * retries, with libcdio-paranoia. */
typedef enum madrip_paranoia {
    /** FULL for drives, OFF for disc images: the default. */
    MADRIP_PARANOIA_AUTO = -1,
    /** Read once, correct nothing.  The default for disc images, which read
     * back the same every time. */
    MADRIP_PARANOIA_OFF = 0,
    /** Overlapped reads, which fix jitter but not read errors. */
    MADRIP_PARANOIA_OVERLAP,
    /** Overlapped, verified reads, retried on error; a sector that never
     * reads back the same is skipped after the retries.  The default for
     * drives. */
    MADRIP_PARANOIA_FULL,
} madrip_paranoia;

/**
 * What happened during a read: madrip_read_audio()'s and
 * madrip_read_track()'s, and madrip_rip_track.stats.  A rip with skipped
 * sectors is not exact, even though the read succeeds; corrections alone
 * are normal on worn discs and jittery drives.  libmadrip makes it, and
 * later versions add fields only at its end.
 */
typedef struct madrip_read_stats {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    int32_t sectors; /**< Sectors passed to the sink. */
    int32_t read_errors; /**< Reads the drive failed (and paranoia retried). */
    int32_t skips; /**< Sectors given up on after the retries. */
    int32_t fixups; /**< Jitter, dropped and duplicated bytes fixed. */
    int32_t drift; /**< Times the drive's position drifted. */
    /** Times paranoia found the drive answering a read again from its
     * cache (its PARANOIA_CB_CACHEERR: a seek back that took no time), so
     * that it checked what it read against a copy, not the disc.  It
     * notices some of them: on an Optiarc AD-7740H, in one measurement,
     * one of five of its block joins, whose 22 or so sectors were each
     * read from the disc once. */
    int32_t cache_errors;
    /** Read with C2 error pointers (madrip_read_options.c2, the drive
     * giving them), and the sectors they flagged: the drive found errors
     * in them that its correction could not fix (it may have hidden
     * them).  A flag says an error occurred; no flag does not say the
     * sector is right. */
    bool c2;
    int32_t c2_sectors; /**< Sectors the C2 pointers flagged. */
} madrip_read_stats;

/** How to read audio, and where it goes: madrip_read_options_init().  It
 * may grow in later versions, which is why it has its size. */
typedef struct madrip_read_options {
    /** Its size as the caller's header has it, which
     * madrip_read_options_init() sets: a later libmadrip, with fields
     * added, takes their defaults for what it does not cover. */
    size_t size;
    /** MADRIP_PARANOIA_AUTO (the default) picks FULL for drives and OFF
     * for images. */
    madrip_paranoia paranoia;
    /** Retries of a sector before paranoia skips it; 0 for the default. */
    int max_retries;
    madrip_pcm_sink sink; /**< Where the audio goes. */
    void *sink_data; /**< What the sink is called with. */
    madrip_progress_cb progress; /**< Optional. */
    void *progress_data; /**< What progress is called with. */
    /**
     * The drive's read offset, in samples (stereo frames), as AccurateRip
     * and EAC give it: +48 means the drive returns audio 48 samples early,
     * so the read starts 48 samples later.  What it would take from beyond
     * what the drive can read (before the disc, past a track's run of
     * audio tracks) is silence.  0 for disc images.
     */
    int32_t offset;
    /** Without paranoia: read with the drive's C2 error pointers, where
     * it gives them (madrip_drive_has_c2()), counting the sectors they
     * flag in the read's madrip_read_stats. */
    bool c2;
    /** Polled after each sector; true cancels the read.  NULL: never. */
    madrip_cancel_cb cancel;
    void *cancel_data; /**< What cancel is called with. */
} madrip_read_options;

/** The largest read offset taken, in samples: ten sectors. */
#define MADRIP_MAX_OFFSET (10 * MADRIP_FRAMES_PER_SECTOR)

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_read_options_init() calls, with the size
 * the caller's header gives.  A size smaller than the first version's is
 * refused where the options are taken (MADRIP_ERR_INVALID_ARGUMENT).
 */
MADRIP_API void madrip_read_options_init_sized(madrip_read_options *options,
                                               size_t size);
/** Fill @p options with the defaults.  Then set at least the sink. */
#define madrip_read_options_init(options)                                      \
    madrip_read_options_init_sized((options), sizeof *(options))

/**
 * Read the sectors [@p start, @p start + @p length) and pass their audio
 * to the sink.  They must all be audio, of one run of audio tracks, with
 * what is before track 1 if it is audio (a hidden track); a data track's
 * sectors, or an Enhanced CD's gap before its data session, are
 * MADRIP_ERR_NOT_AUDIO, the message saying which sector.  With an offset,
 * what is past the run's ends is silence, as for madrip_read_track().
 * What happened during the read, whether it succeeds or not, goes in
 * *@p stats, unless @p stats is NULL: the library's, for madrip_free();
 * NULL only if it could not be made (MADRIP_ERR_NO_MEMORY).
 */
MADRIP_API madrip_status madrip_read_audio(madrip_drive *drive, int32_t start,
                                           int32_t length,
                                           const madrip_read_options *options,
                                           madrip_read_stats **stats,
                                           madrip_error *err);

/**
 * Whether the drive says it gives C2 error pointers with audio (its
 * capabilities page), and has not failed a read of them since.  Never for
 * disc images.  Whether the pointers it gives are accurate cannot be told
 * from a disc without errors.
 */
MADRIP_API bool madrip_drive_has_c2(const madrip_drive *drive);

/** Read the audio track numbered @p number of @p toc; @p stats as
 * madrip_read_audio()'s. */
MADRIP_API madrip_status madrip_read_track(madrip_drive *drive,
                                           const madrip_toc *toc, int number,
                                           const madrip_read_options *options,
                                           madrip_read_stats **stats,
                                           madrip_error *err);

/** How a data track is kept. */
typedef enum madrip_data_mode {
    MADRIP_DATA_NONE = 0,
    /** Every sector as on the disc, 2352 bytes: sync, header, the data,
     * and its error detection and correction (a .bin, as cdrdao and
     * Redump keep them). */
    MADRIP_DATA_RAW,
    /** The 2048 bytes of user data of each Mode 1 or Mode 2 Form 1
     * sector: the file system, an .iso.  Mode 2 Form 2 sectors at the
     * end (run-out) are left out; elsewhere they are an error (a Video
     * CD's, say, which only RAW keeps).  madrip_read_data_track() gives
     * them as read; the rip session then fixes the file system's
     * addresses with madrip_iso_relocate(), so that it mounts. */
    MADRIP_DATA_ISO,
    /** The ISO's files, in a directory of their own
     * (madrip_iso_extract()): for madrip_read_data_track(), as ISO. */
    MADRIP_DATA_DIRECTORY,
} madrip_data_mode;

/** What madrip_read_data_track() read; madrip_free() frees it. */
typedef struct madrip_data_result {
    /** sizeof the struct as this libmadrip has it: a field newer than
     * the libmadrip running is there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    int mode; /**< 1, or 2 (CD-ROM XA); 0 if not known */
    int32_t start; /**< LSN of the track's data: its INDEX 01. */
    int32_t length; /**< Sectors of the track's data. */
    int32_t sectors; /**< Sectors written. */
    /** Sectors at the end left out of an ISO: run-out, not user data. */
    int32_t left_out;
    /** Reads retried: those that failed, and sectors not as their EDC
     * says. */
    int32_t read_errors;
    uint32_t crc32; /**< Of every byte written. */
    /** The raw sectors could not be read (an image keeping only the user
     * data, or a drive refusing): the ISO is of the drive's own reads. */
    bool cooked;
    /** Raw sectors whose EDC, the error-detecting code each data sector
     * carries (Mode 1 and Mode 2 Form 1; Form 2 when it has one), was
     * checked. */
    int32_t edc_checked;
    /** Those of them whose bytes it never matched, read again as many
     * times as a read error is.  Such a sector was misread: the track is
     * not exact. */
    int32_t edc_errors;
} madrip_data_result;

/** Takes @p size bytes of a data track; MADRIP_OK, or an error to stop. */
typedef madrip_status (*madrip_data_sink)(void *callback_data,
                                          const unsigned char *data,
                                          size_t size, madrip_error *err);

/** What madrip_iso_relocate() did; madrip_free() frees it. */
typedef struct madrip_iso_relocation {
    /** sizeof the struct as this libmadrip has it: a field newer than
     * the libmadrip running is there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    /** Sectors taken from each address: the track's start; 0 when the
     * file system already counts from the track (or the track is the
     * disc's first), and nothing was changed. */
    int32_t shift;
    int32_t addresses; /**< Addresses changed. */
    /** Left as they were: pointing before the track, at an earlier
     * session's files, which the ISO does not hold. */
    int32_t outside;
    /** What else the image has, whose addresses were left ("HFS", "UDF"),
     * or "". */
    char unchanged[32];
} madrip_iso_relocation;

/**
 * Make the ISO 9660 file system in the file @p path, read from a track
 * starting at LSN @p start, count its sectors from the file's start, so
 * that it mounts: a later session's file system (an Enhanced CD's)
 * counts them from the disc's.  It changes the volume descriptors'
 * (Joliet's too), the path tables', every directory record's, Rock
 * Ridge's continuation areas' and El Torito's addresses.  All of it is
 * checked first: a file system that makes no sense is
 * MADRIP_ERR_PARSE, and the file is left as it was.  *@p result (NULL:
 * not wanted) is what it did, which madrip_free() frees; NULL if it
 * failed.
 */
MADRIP_API madrip_status madrip_iso_relocate(const char *path, int32_t start,
                                             madrip_iso_relocation **result,
                                             madrip_error *err);

/** What madrip_iso_extract() made; madrip_free() frees it. */
typedef struct madrip_iso_extraction {
    /** sizeof the struct as this libmadrip has it: a field newer than
     * the libmadrip running is there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    /** Files made, in the directory and below it. */
    int32_t files, directories; /**< Directories made in it */
    int64_t bytes; /**< In the files made. */
    /** Not made: symbolic links, and names that came out the same as
     * another's once made safe. */
    int32_t skipped;
    /** Whose names: "Rock Ridge", "Joliet" or "ISO 9660". */
    const char *names;
} madrip_iso_extraction;

/**
 * Copy the files of the ISO 9660 file system in the file @p iso_path into
 * the directory @p directory (made if need be), with their directories:
 * named as Rock Ridge has them, else as Joliet does, else by their ISO
 * 9660 names without the ";1".  A name is made safe to be one component
 * of a path (it cannot climb out of @p directory).  Symbolic links are
 * not made.  MADRIP_ERR_UNSUPPORTED if this build has no libiso9660,
 * MADRIP_ERR_PARSE for a file system it cannot read.  *@p result (NULL:
 * not wanted) is what it made, which madrip_free() frees; NULL if it
 * failed.
 */
MADRIP_API madrip_status madrip_iso_extract(const char *iso_path,
                                            const char *directory,
                                            madrip_iso_extraction **result,
                                            madrip_error *err);

/** How madrip_read_data_track() reads: madrip_data_options_init(), then
 * at least the sink.  It may grow in later versions, which is why it has
 * its size. */
typedef struct madrip_data_options {
    /** Its size as the caller's header has it, which
     * madrip_data_options_init() sets. */
    size_t size;
    /** MADRIP_DATA_RAW (the default) or MADRIP_DATA_ISO; DIRECTORY reads
     * as ISO. */
    madrip_data_mode mode;
    /** Times a sector is read again before it is an error; 0 for 20. */
    int max_retries;
    madrip_data_sink sink; /**< Where the data goes.  Required. */
    void *sink_data; /**< What sink is called with. */
    /** Sectors read of the track's, as it goes; NULL for none. */
    madrip_progress_cb progress;
    void *progress_data; /**< What progress is called with. */
    madrip_cancel_cb cancel; /**< Polled to cancel; NULL for never. */
    void *cancel_data; /**< What cancel is called with. */
} madrip_data_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_data_options_init() calls.  A size
 * smaller than the first version's is refused by madrip_read_data_track().
 */
MADRIP_API void madrip_data_options_init_sized(madrip_data_options *options,
                                               size_t size);
/** Fill @p options with the defaults.  Then set at least the sink. */
#define madrip_data_options_init(options)                                      \
    madrip_data_options_init_sized((options), sizeof *(options))

/**
 * Read data track @p number of @p toc, as @p options says, to its sink:
 * from its INDEX 01 to the next track's pregap (or the lead-out).  A
 * sector that never reads is an error.  *@p result (NULL: not wanted)
 * is what was read, which madrip_free() frees; NULL if it failed.
 */
MADRIP_API madrip_status
madrip_read_data_track(madrip_drive *drive, const madrip_toc *toc, int number,
                       const madrip_data_options *options,
                       madrip_data_result **result, madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
