/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_INTERNAL_H
#define MADRIP_INTERNAL_H

#include <stdarg.h>

#include <cdio/cdio.h>
#include <cdio/paranoia/cdda.h>

#include <madrip/core.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/metadata.h>
#include <madrip/tags.h>
#include <madrip/verify.h>

#include "compat.h"

typedef struct madrip_http madrip_http;

/* Everything libmadrip keeps between calls lives here: nothing in the
 * library is global but what its libraries force (see ctx.c). */
struct madrip_codecs;

struct madrip_ctx {
    madrip_log_cb log_handler;
    void *log_opaque;

    /* For what follows, which threads share. */
    madrip_mutex lock;
    char *user_agent;
    /* madrip_ctx_set_application()'s; "" for madrip's own */
    char app_name[MADRIP_APP_NAME_MAX + 1];
    char app_version[MADRIP_APP_VERSION_MAX + 1];
    int network_timeout; /* seconds */
    bool offline;
    /* MusicBrainz: when this context may next ask it (madrip_monotonic_ms(),
     * 0 for now), after its last request (the provider's interval) or a
     * busy answer (Retry-After); under its own lock. */
    madrip_mutex musicbrainz_lock;
    int64_t musicbrainz_next_ms;
    /* AccurateRip's drive offsets, fetched on first use. */
    char *offsets_server;
    char *offsets_data;
    size_t offsets_size;

    /* The curl share handle and its locks; NULL without libcurl. */
    madrip_http *http;

    /* Its formats, once the program changes them (codecs.c); NULL:
     * libmadrip's own.  Changed only before the context is used. */
    struct madrip_codecs *codecs;
};

struct madrip_drive {
    madrip_ctx *ctx;
    CdIo_t *cdio;
    char *device;
    bool is_image;
    /* Opened on the first paranoia read, and kept: identifying the drive
     * reads the TOC again. */
    cdrom_drive_t *cdda;
    madrip_subchannel subchannel; /* found out on first use */
    int c2; /* -1 no C2 pointers (or a disc image), 1 yes: as it opened, -1
             * once a read of them fails */
    int max_read; /* audio sectors a command; 0 each read's own */
    long system_max; /* bytes the system passes a command; 0 unknown */
    /* Reads of fallback_from sectors failed where fallback's did not:
     * reads are no larger from then on; 0 none. */
    int fallback, fallback_from;
    int cdda_nsectors; /* paranoia's own, as it opened */
    /* Plain reads with C2 pointers mark the sectors flagged here:
     * c2_map[lsn - c2_map_first] for lsn in [c2_map_first,
     * c2_map_first + c2_map_count); NULL, none marked. */
    unsigned char *c2_map;
    int64_t c2_map_first;
    int32_t c2_map_count;
    /* MADRIP_TEST_FLAKY's, for the tests: an image's sectors [first,
     * first + count) read wrong their first reads times, done[i] so far
     * for each.  NULL when it is not set. */
    struct madrip_flaky {
        int32_t first, count, reads, *done;
        bool c2;
    } *flaky;
};

/* Mark in @map the sectors from @first, @count of them, that plain reads
 * with C2 pointers find flagged, until called with NULL. */
/* @drive's MADRIP_TEST_FLAKY (see read.c), for an image when the
 * environment has it: drive->flaky, which madrip_drive_close() frees. */
void madrip_drive_flaky_init(madrip_drive *drive);

void madrip_drive_c2_map(madrip_drive *drive, unsigned char *map, int64_t first,
                         int32_t count);

/* Read sector @lsn alone, plainly, timed in milliseconds: false if it
 * could not be read.  A read the drive answers from its cache takes no
 * seek. */
bool madrip_drive_timed_read(madrip_drive *drive, int32_t lsn, int *ms);

/* Sectors [@first, @first + @length) of track @number, as
 * madrip_read_track() reads them (its offset, and what is past the
 * track's run of audio as silence). */
madrip_status madrip_read_track_part(madrip_drive *drive, const madrip_toc *toc,
                                     int number, int32_t first, int32_t length,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err);
/* The application, as its outputs name it, in @out of @size: "madrip
 * 0.1.0", or an application's own "discrip 1.2" (madrip_ctx_set_application());
 * with @library, that followed by " (libmadrip 0.1.0)".  A NULL @ctx is
 * madrip's. */
void madrip_ctx_application(madrip_ctx *ctx, bool library, char *out,
                            size_t size);

/* Each track's session, and the TOC's count, guessed where nothing says
 * (toc.c). */
void madrip_toc_guess_sessions(madrip_toc *toc);

/* Where track @i of @toc is on the disc (@i == track_count: the
 * lead-out): its start, with the gap before each later session that the
 * TOC lacks put back.  A drive's TOC has it, as has a cue sheet's with
 * REM SESSION; a disc image's has its data session right after the
 * audio.  The disc's IDs are of the disc. */
int32_t madrip_toc_disc_start(const madrip_toc *toc, int i);

/* madrip_read_audio() and madrip_read_track(), counting into @stats
 * (NULL: not counted) as they read, which the rip session shows as it
 * goes. */
madrip_status madrip_read_audio_into(madrip_drive *drive, int32_t start,
                                     int32_t length,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err);
madrip_status madrip_read_track_into(madrip_drive *drive, const madrip_toc *toc,
                                     int number,
                                     const madrip_read_options *options,
                                     madrip_read_stats *stats,
                                     madrip_error *err);
/* Zero @stats, its size the library's. */
void madrip_read_stats_init(madrip_read_stats *stats);

/* The sectors of @sector_bytes each a read of @drive asks for: @chunk,
 * the read path's own, unless the drive's max_read sets as many bytes
 * as that many sectors of audio. */
int madrip_drive_chunk(const madrip_drive *drive, int chunk, int sector_bytes);

/* printf's formats are C99's: GCC checks MinGW's printf against
 * Microsoft's instead (no %zu) unless told gnu_printf, which is what
 * __USE_MINGW_ANSI_STDIO (meson.build) gives at run time. */
#if defined(__MINGW32__) && !defined(__clang__)
#define MADRIP_PRINTF(fmt, args) __attribute__((format(gnu_printf, fmt, args)))
#elif defined(__GNUC__)
#define MADRIP_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define MADRIP_PRINTF(fmt, args)
#endif

/* Say that this thread now works for @ctx (NULL: none): libcdio's
 * messages, which its process-wide log handler receives, go to @ctx's
 * handler.  Every entry point that can reach libcdio calls it first, and
 * madrip_restore_ctx() with what it returns as it returns. */
madrip_ctx *madrip_use_ctx(madrip_ctx *ctx);
/* Put back the context madrip_use_ctx() returned. */
void madrip_restore_ctx(madrip_ctx *saved);

void madrip_log(const madrip_ctx *ctx, madrip_log_level level, const char *fmt,
                ...) MADRIP_PRINTF(3, 4);

/* The HTTP state of a context (http.c). */
madrip_status madrip_http_new(madrip_http **http, madrip_error *err);
void madrip_http_free(madrip_http *http);

/* Messages in the process's language (i18n.c).  N_() marks a message for
 * xgettext, NN_() a message and its plural; madrip_tr() and
 * madrip_tr_n() give them in the process's language, where libmadrip has
 * a translation, else as they are. */
#define N_(text) text
#define NN_(singular, plural) singular, plural
#define MADRIP_GETTEXT_DOMAIN "libmadrip"
const char *madrip_tr(const char *msgid);
/* vsnprintf() of @fmt (N_() marked) translated; of @singular or @plural
 * (NN_() marked) for @n. */
void madrip_vformat(char *out, size_t size, const char *fmt, va_list ap);
void madrip_vformat_n(char *out, size_t size, const char *singular,
                      const char *plural, unsigned long n, va_list ap);
const char *madrip_tr_n(const char *singular, const char *plural,
                        unsigned long n);

/* Record in @err (which may be NULL) @status, @code and its message,
 * @fmt (marked N_(), in English) translated, with the arguments; returns
 * @status, so that callers can write "return madrip_fail(err, ...);".
 * Each code has one message, wherever it is used (make_codes.py checks
 * it). */
madrip_status madrip_fail(madrip_error *err, madrip_status status,
                          madrip_code code, const char *fmt, ...)
    MADRIP_PRINTF(4, 5);
/* madrip_fail() for a function of a file's own that takes a code and a
 * format N_() marks. */
madrip_status madrip_vfail(madrip_error *err, madrip_status status,
                           madrip_code code, const char *fmt, va_list ap);
/* A programmer's error, with MADRIP_ERR_INVALID_ARGUMENT: a handle or
 * pointer NULL, a value out of range, a struct of a size this libmadrip
 * does not know; @function, __func__, says where. */
madrip_status madrip_fail_arguments(madrip_error *err, const char *function);
/* Out of memory (MADRIP_ERR_NO_MEMORY), or cancelled
 * (MADRIP_ERR_CANCELLED). */
madrip_status madrip_fail_memory(madrip_error *err);
madrip_status madrip_fail_cancelled(madrip_error *err);
/* madrip_fail() with a message that has a plural (NN_()), for @n. */
madrip_status madrip_fail_n(madrip_error *err, madrip_status status,
                            madrip_code code, unsigned long n,
                            const char *singular, const char *plural, ...)
    MADRIP_PRINTF(5, 7);
/* @from's error (its status and code) in @err, after what it happened to,
 * @fmt with the arguments: "track 3: <@from's message>".  @from may be
 * @err. */
madrip_status madrip_wrap(madrip_error *err, const madrip_error *from,
                          const char *fmt, ...) MADRIP_PRINTF(3, 4);
/* Report that @path could not be opened, made or written: @fmt ("%s:
 * cannot create", marked N_()) with @path, then errno's reason, its
 * status madrip_errno_status() with @otherwise.  Call it right after the
 * call that failed. */
madrip_status madrip_fail_file(madrip_error *err, madrip_status otherwise,
                               madrip_code code, const char *fmt,
                               const char *path);
/* @err's message in English, for the rip log: as it was set on this
 * thread, a few errors ago at most; else its message as it is. */
const char *madrip_error_english(const madrip_error *err);
/* @err for the rip log, which is in English: its English and its code's
 * name, "/x.flac: cannot read [file-read]". */
void madrip_error_log(const madrip_error *err, char *out, size_t size);

/* Clear @err for a call that succeeds. */
void madrip_clear_error(madrip_error *err);

/* Copy @from, where a call (a constructor, which returned NULL) said why
 * it failed, into @err (which may be NULL); returns its status. */
madrip_status madrip_error_forward(madrip_error *err, const madrip_error *from);

/* @frames frames to @sink: its status, and in @err its message, or
 * the status's own if it set none. */
madrip_status madrip_pcm_feed(madrip_pcm_sink sink, void *sink_data,
                              const int16_t *samples, size_t frames,
                              madrip_error *err);

/* What the error number @error (errno) says of a drive, file or
 * directory that could not be opened or made: MADRIP_ERR_NOT_FOUND,
 * MADRIP_ERR_PERMISSION, or else @otherwise. */
madrip_status madrip_errno_status(int error, madrip_status otherwise);

/* Structs the caller allocates, which may grow (CONTRIBUTING.md): their
 * first field is their size as the caller was built with.  A caller
 * built against an older libmadrip has a smaller one, without the fields
 * added since, which this library touches only if they are there. */

/* Whether the caller's struct @o has @field whole: MADRIP_HAS_FIELD(),
 * in madrip/core.h. */

/* Set @field of @o to @value, a default, if @o has it. */
#define MADRIP_SET_DEFAULT(o, field, value)                                    \
    do {                                                                       \
        if (MADRIP_HAS_FIELD(o, field))                                        \
            (o)->field = (value);                                              \
    } while (0)

/* Where @field of @type ends: the first version of a struct ended with
 * its last field then, and a smaller size is none of its versions. */
#define MADRIP_FIELD_END(type, field)                                          \
    (offsetof(type, field) + sizeof(((type *)0)->field))

/* The caller's struct @in in @out, this library's, of @size, which holds
 * the defaults: the first @first bytes, the first version's fields, which
 * every version has; a field added since is the caller of this one's to
 * copy, if MADRIP_HAS_FIELD(in, field).  False, @out as it was, for no
 * @in or one smaller than @first. */
bool madrip_sized_in(void *out, size_t size, const void *in, size_t first);

/* The caller's fetch options (NULL: the defaults) in @out; false, with
 * MADRIP_ERR_INVALID_ARGUMENT in @err, for options of a size not known. */
bool madrip_fetch_options_in(const madrip_fetch_options *options,
                             madrip_fetch_options *out, madrip_error *err);

/* Copy @full, of @full_size, into the caller's struct @out, of @size:
 * what fits of it, and @size as its size. */
/* A copy of @result, of @size, which madrip_free() frees; NULL, why in
 * @err, if there is no memory for it. */
void *madrip_result_dup(const void *result, size_t size, madrip_error *err);

/* ------------------------------------------------------------------ */
/* Cue sheets, which the rip session writes (report.c)                 */
/* ------------------------------------------------------------------ */

/** One audio track's file, for the cue sheet. */
typedef struct madrip_cue_file {
    int number; /**< The track's number on the disc. */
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
 * A data track that @p files does not have is a remark, REM DATA TRACK nn
 * START sector LENGTH sectors, which madrip_verify() reads back.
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
madrip_status madrip_cue_write(const char *path, const madrip_toc *toc,
                               const madrip_tags *album,
                               const madrip_cue_file *files, size_t count,
                               const char *comment, madrip_error *err);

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
madrip_status madrip_cue_write_image(const char *path, const madrip_toc *toc,
                                     const madrip_tags *album, const char *file,
                                     int32_t start,
                                     const madrip_cue_file *tracks,
                                     size_t count, const char *comment,
                                     madrip_error *err);

/* What madrip_log_parse() finds in madrip's rip log, for madrip verify
 * and madrip repair; free() frees it.  Not in the API: a format of
 * madrip's own, which may change. */
typedef struct madrip_rip_log {
    /* The disc's TOC, if the log has it. */
    bool has_toc;
    madrip_toc toc; /* if has_toc */
    /* By track number: the CRC32 the ripper gave the track as it read it
     * ("CRC32"), and whether it was written de-emphasised. */
    struct {
        bool has_crc;
        uint32_t crc32;
        bool deemphasized;
    } tracks[MADRIP_MAX_TRACKS + 1];
    /* By track number: a data track the rip kept ("Track NN (data,
     * ...)"), its file as the log names it, and its CRC32 as written. */
    struct {
        bool kept;
        int mode; /* 1 or 2; 0 not known */
        bool raw; /* 2352-byte sectors, each with its EDC */
        bool extracted; /* its files copied out: no file to check */
        char file[512];
        bool has_crc;
        uint32_t crc32;
    } data[MADRIP_MAX_TRACKS + 1];
} madrip_rip_log;

/* Read one of madrip's rip logs: what it says, or NULL, why in err,
 * MADRIP_ERR_PARSE for anything else (another ripper's log). */
madrip_rip_log *madrip_log_parse(const void *data, size_t size,
                                 madrip_error *err);
madrip_status madrip_log_parse_into(const void *data, size_t size,
                                    madrip_rip_log *log, madrip_error *err);
madrip_status madrip_disc_ids_compute_into(const madrip_toc *toc,
                                           madrip_disc_ids *ids,
                                           madrip_error *err);

/* The public functions that hand out a result the library allocates,
 * filling one of the library's own: its size set, as theirs is. */
void madrip_ar_verify_into(const madrip_accuraterip *db, int number,
                           const madrip_checksums *sums,
                           madrip_accuraterip_result *result);
void madrip_ctdb_verify_into(const madrip_ctdb *db, int number, uint32_t crc,
                             madrip_ctdb_result *result);
madrip_status madrip_iso_relocate_into(const char *path, int32_t start,
                                       madrip_iso_relocation *result,
                                       madrip_error *err);
madrip_status madrip_iso_extract_into(const char *iso_path,
                                      const char *directory,
                                      madrip_iso_extraction *result,
                                      madrip_error *err);
madrip_status madrip_read_data_track_into(madrip_drive *drive,
                                          const madrip_toc *toc, int number,
                                          const madrip_data_options *options,
                                          madrip_data_result *result,
                                          madrip_error *err);

void madrip_sized_out(void *out, size_t size, const void *full,
                      size_t full_size);

/* @options as this library has them, in @out; false for no options, or
 * ones of a size no version has. */
bool madrip_read_options_in(const madrip_read_options *options,
                            madrip_read_options *out);

/* Whether the data track from LSN @start begins with an Apple partition
 * map: a hybrid disc's HFS side, which madrip can only keep raw. */
bool madrip_data_track_has_hfs(madrip_drive *drive, int32_t start);
/* Its HFS volume is where its partition map says, counting from the
 * track (as Toast made them): an ISO of the track's user data, its ISO
 * 9660 addresses moved, mounts as either side. */
bool madrip_data_track_hfs_in_track(madrip_drive *drive, int32_t start,
                                    int32_t length);

/* @n bytes of @name as one safe component of a path (no separators, no
 * "." or "..", nothing Windows refuses), allocated; NULL without memory. */
char *madrip_path_component(const char *name, size_t n);

/* CRC-32 (IEEE, zlib's): start with 0, pass the result back in. */
uint32_t madrip_crc32(uint32_t crc, const void *data, size_t size);

/* Raw CD-ROM sectors' EDC (data.c): madrip_edc_init() fills the table;
 * madrip_edc_check() says whether the 2352-byte @sector has one (*has)
 * and matches it.  Audio, Mode 0 and Form 2 sectors without one pass. */
void madrip_edc_init(uint32_t table[256]);
bool madrip_edc_check(const uint32_t table[256], const unsigned char *sector,
                      bool *has);

char *madrip_strdup(const char *s);

/* Between an Enhanced CD's sessions, on the disc: the first's lead-out
 * (6750 sectors), the second's lead-in (4500) and its first pregap
 * (150). */
#define MADRIP_SESSION_GAP 11400

/* Free what the library made and hands out as const (a report's
 * strings): free() takes no const. */
void madrip_free_const(const void *p);

/* Other pressings (shift.c): a track's samples kept while it is read, for
 * its checksums with its samples shifted up to SHIFT_RANGE either way. */
#define SHIFT_RANGE 2939 /* 5 sectors less a sample, as CUETools */
#define SHIFT_EDGE (20 * MADRIP_FRAMES_PER_SECTOR + SHIFT_RANGE + 2)

/* AccurateRip's sector 450, whose v1 checksum (1 to 588 times its
 * samples) each pressing's rips give to find their offset: the frames
 * kept around it, for every shift, from 1 of the track's. */
#define SHIFT_450_FROM (450 * MADRIP_FRAMES_PER_SECTOR + 1 - SHIFT_RANGE)
#define SHIFT_450_FRAMES (MADRIP_FRAMES_PER_SECTOR + 2 * SHIFT_RANGE)

typedef struct shift_capture {
    uint64_t frames, edge, pos;
    uint64_t ar_from, ar_to, ctdb_from, ctdb_to; /* the windows, from 1 */
    uint32_t ar_sum, crc; /* AccurateRip's plain sum; the CTDB's CRC */
    uint32_t *head, *tail; /* the first and last @edge frames */
    uint32_t *q; /* CRC(x[from..j]) for the last positions j */
    uint32_t *s450; /* SHIFT_450_FRAMES from SHIFT_450_FROM, or NULL
                       for a track too short to have them */
    /* The neighbours': the SHIFT_RANGE + 1 frames before and after. */
    bool has_before, has_after;
    uint32_t before[SHIFT_RANGE + 1], after[SHIFT_RANGE + 1];
} shift_capture;

typedef struct shift_result {
    bool found;
    int32_t shift; /* samples: the rip's x[i + shift] matched */
    int32_t confidence, total;
} shift_result;

madrip_status shift_capture_init(shift_capture *c, uint64_t frames, bool first,
                                 bool last, uint64_t ctdb_skip_start,
                                 uint64_t ctdb_skip_end);
madrip_status shift_capture_sink(void *c, const int16_t *samples, size_t frames,
                                 madrip_error *err);
void shift_capture_free(shift_capture *c);
/* AccurateRip's best match, by confidence, of the shifts but 0. */
void shift_search_ar(const shift_capture *c, uint32_t v1,
                     const madrip_accuraterip *db, int nth, shift_result *best);
/* What the CTDB says of the track whose CRC is @crc: as
 * madrip_ctdb_verify_into(), each entry counted that matches it shifted
 * too, as CUETools counts them (@c NULL: unshifted alone). */
void shift_ctdb_verify(const shift_capture *c, const madrip_ctdb *db, int nth,
                       uint32_t crc, madrip_ctdb_result *r);

/* A pressing's rips' checksum of the @nth audio track's sector 450,
 * or 0 if it has none (accuraterip.c). */
uint32_t ar_crc450(const madrip_accuraterip *db, size_t pressing, int nth);

/* AccurateRip's v1 and v2 of the track with its samples shifted, at a
 * few shifts: v2 cannot be slid as shift_search_ar() slides v1, so the
 * track's samples go through shift_ar_pass_sink() again, all of them,
 * in order; the capture, its neighbours' samples kept, gives what the
 * window takes past its ends. */
#define SHIFT_AR_SHIFTS 8

typedef struct shift_ar_pass {
    const shift_capture *c;
    int count;
    int32_t k[SHIFT_AR_SHIFTS];
    uint32_t v1[SHIFT_AR_SHIFTS], v2[SHIFT_AR_SHIFTS];
    uint64_t pos;
} shift_ar_pass;

/* The shifts worth a pass, into @p: where each of AccurateRip's
 * pressings' sector 450 matches the track's, and where the CTDB's rips
 * matched most (@ctdb NULL: none); false if there are none. */
bool shift_ar_pass_init(shift_ar_pass *p, const shift_capture *c,
                        const madrip_accuraterip *ar, int nth,
                        const madrip_ctdb *ctdb, uint32_t ctdb_crc);
madrip_status shift_ar_pass_sink(void *p, const int16_t *samples, size_t frames,
                                 madrip_error *err);
/* Whether the checksums could be had (every sample given); AccurateRip's
 * rips that match them best, by v2 or v1, in @best (at a shift whose
 * window needs neighbours' samples not kept, none). */
bool shift_ar_pass_result(shift_ar_pass *p, const madrip_accuraterip *db,
                          int nth, shift_result *best);

/* @progress, if not NULL, told of @done frames of @total: the frames
 * counted unsigned, as the files' and checksums' are, the callback's
 * signed (a CD's frames are far from either's limit). */
static inline void madrip_frames_progress(madrip_progress_cb progress,
                                          void *progress_data, uint64_t done,
                                          uint64_t total)
{
    if (progress)
        progress(progress_data, (int64_t)done, (int64_t)total);
}

/* The length of the UTF-8 sequence at @d (of @left bytes), or 0 if none
 * is there: overlong forms, surrogates and past U+10FFFF are none. */
size_t madrip_utf8_sequence(const unsigned char *d, size_t left);
/* @s, malloc'd, in UTF-8: what is not is U+FFFD; and without @controls,
 * each control character a space.  NULL out of memory. */
char *madrip_text(const char *s, bool controls);
/* The control characters in @s, but line breaks and tabs, made '?': a
 * message may hold a file's or a disc's own words, and is shown on a
 * terminal, which would obey them. */
void madrip_plain(char *s);
/* Every value of @tags without control characters, and in UTF-8: a
 * server's or a disc's.  False if out of memory. */
bool madrip_tags_clean(madrip_tags *tags);

/* madrip_tags_set(), _add() and _merge(), as the library uses them: true
 * when they did, the details let go (the caller says what failed). */
static inline bool tags_set(madrip_tags *tags, const char *key,
                            const char *value)
{
    return madrip_tags_set(tags, key, value, NULL) == MADRIP_OK;
}

static inline bool tags_add(madrip_tags *tags, const char *key,
                            const char *value)
{
    return madrip_tags_add(tags, key, value, NULL) == MADRIP_OK;
}

static inline bool tags_merge(madrip_tags *tags, const madrip_tags *src)
{
    return madrip_tags_merge(tags, src, NULL) == MADRIP_OK;
}

/* The two seconds before sector 0, which every disc has as track 1's
 * pregap and no drive reads: counted in the first track's pregap where a
 * log shows it, as EAC, XLD, CUERipper and cyanrip do. */
#define MADRIP_LEAD_IN_SECTORS 150

/* The furthest sector a TOC, a cue sheet or a rip log can name: 1000
 * minutes, ten times a CD's 99.  Files say what they like, and sums of
 * what they say stay far from an int32_t's end, their digits (7) within
 * the disc IDs' text. */
#define MADRIP_MAX_SECTORS (1000 * 60 * MADRIP_SECTORS_PER_SECOND)

/* The disc's TOC as the CTDB knows it: each track's start in sectors
 * from the disc's (no 150 added), a data track's after a "-", then the
 * lead-out, all separated by ":". */
madrip_status madrip_ctdb_toc(const madrip_toc *toc, char *buf, size_t size,
                              madrip_error *err);

/* madrip_offset_lookup() in a DriveOffsets.bin file's contents: whether
 * it lists the drive, and if so its offset and how many submitted it. */
bool madrip_offset_find(const void *data, size_t size,
                        const madrip_drive_info *info, int32_t *offset,
                        uint32_t *submissions);

#endif
