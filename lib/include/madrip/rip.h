/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file rip.h
 * A rip, from start to end: what the rest of libmadrip does, in the
 * order a ripper does it.
 *
 * 1. madrip_rip_new(): the options, checked, and the formats set up.
 * 2. madrip_rip_open(): the drive or image, and its TOC.
 * 3. madrip_rip_lookup(), if wanted: the releases the metadata providers
 *    find.  The first that matches the disc ID is chosen;
 *    madrip_rip_choose() chooses another, or none (a window asks which).
 * 4. madrip_rip_run(): the pregaps; AccurateRip's entries for the disc;
 *    the read offset; the cover art; the output directories made; each
 *    track read to every format at once, with its
 *    checksums and ReplayGain, checked against AccurateRip and reported;
 *    the album's ReplayGain tagged; the cue sheet and the log written
 *    next to the first track of each format.
 *
 * A session may run again: a test (madrip_rip_options.test), then
 * madrip_rip_set_options() and the rip, reads the disc and asks the
 * providers once.  A call made out of this order (a lookup before the
 * disc is open, say) fails with MADRIP_ERR_STATE.
 *
 * Nothing is printed: what happens goes to the callbacks.  The calls
 * block, so a window makes them on a thread of its own; a session is not
 * shared between threads, but for madrip_rip_cancel().
 */

#ifndef MADRIP_RIP_H
#define MADRIP_RIP_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/analysis.h>
#include <madrip/metadata.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/verify.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A rip session: one disc, from its options to its files. */
typedef struct madrip_rip madrip_rip;

/** What to do with audio mastered with pre-emphasis (the TOC's or Q
 * sub-channel's flag). */
typedef enum madrip_rip_deemphasis {
    /** De-emphasise flagged tracks, so that they play right: few players
     * do it themselves.  The default.  Their files are then not the
     * disc's audio, which madrip_verify_files() cannot check later; the
     * rip itself checks the audio as read. */
    MADRIP_RIP_DEEMPHASIS_AUTO,
    /** Keep them as read, bit for bit, the cue sheet's FLAGS PRE saying
     * so (for archives, or burning back to CD). */
    MADRIP_RIP_DEEMPHASIS_NEVER,
    /** De-emphasise every track: for discs mastered so but not flagged. */
    MADRIP_RIP_DEEMPHASIS_FORCE,
} madrip_rip_deemphasis;

/** Most formats written at once. */
#define MADRIP_RIP_MAX_FORMATS 8

/** How a track no database vouches for is read again
 * (madrip_rip_options.secure_read). */
typedef enum madrip_secure_read {
    /** With paranoia (madrip_rip_options.paranoia): read until @c passes
     * of its reads give the same CRC32, the last of them paranoia's; with
     * one pass, paranoia's first read is kept. */
    MADRIP_SECURE_PARANOIA,
    /** Plainly, as the first read was (EAC's Test & Copy): read until @c
     * passes reads give the same CRC32; if they do not within twice as
     * many, or the drive's C2 pointers flag a sector, with paranoia once,
     * whose read is kept. */
    MADRIP_SECURE_REREAD,
} madrip_secure_read;

/** Most reads that must agree (madrip_rip_options.passes). */
#define MADRIP_PASSES_MAX 8

/** Most reads of one track: twice MADRIP_PASSES_MAX, and paranoia's after
 * them. */
#define MADRIP_RIP_MAX_READS (2 * MADRIP_PASSES_MAX + 1)

/** One read of a track: madrip_rip_track_read_at().  libmadrip makes it,
 * and later versions add fields only at its end. */
typedef struct madrip_rip_track_read {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    uint32_t crc32;      /**< of what it read */
    bool paranoia;       /**< with paranoia; or plainly */
    int32_t c2_sectors; /**< plain: sectors the C2 pointers flagged */
} madrip_rip_track_read;

/** What a track's rip came to, all things considered
 * (madrip_rip_track.result): what a caller shows, and what decides
 * whether the rip is good (madrip_rip_summary.ok). */
typedef enum madrip_track_result {
    /** A database vouches for it (madrip_rip_track.verified_by): the
     * audio is as other people's rips of the disc. */
    MADRIP_TRACK_VERIFIED,
    /** Read exactly, as far as the library can tell, but no database vouches
     * for it: none knows the track, or none was asked.  A data track read
     * without errors is this too. */
    MADRIP_TRACK_UNVERIFIED,
    /** Read exactly, as far as the library can tell, but a database knows the
     * track and none of its rips matches: a sign of a misread. */
    MADRIP_TRACK_CONTRADICTED,
    /** Not exact: sectors skipped, its reads never agreeing as often as
     * asked, or (a data track) sectors not as their EDC says. */
    MADRIP_TRACK_INEXACT,
} madrip_track_result;

/**
 * A track ripped, for madrip_rip_callbacks.track_done and
 * madrip_rip_track_at().  libmadrip makes it, and later versions add
 * fields only at its end; what other structs it has to say is behind a
 * pointer, so that they can grow too.  Every pointer is valid (never
 * NULL), and the track with them, until the session runs again or is
 * freed; track_done's track too, after the callback returns.
 */
typedef struct madrip_rip_track {
    /** On the disc; 0: what is before track 1 (a hidden track, which a
     * rip keeps if it is not digital silence: madrip_toc_hidden_sectors()),
     * tagged TRACKNUMBER 0 and, if its tags give no title, TITLE "Hidden
     * track". */
    int number;
    /** Each format's file, in the order of the formats: "-" for
     * standard output, and in a test (madrip_rip_options.test), where no
     * file is written and nothing goes to standard output either. */
    const char *const *paths;
    size_t path_count;       /**< how many paths: one per format */
    /** Of the read kept: a pointer, as the struct may grow. */
    const madrip_read_stats *stats;
    /** Of the read kept, of the audio as read. */
    const madrip_checksums *sums;
    const madrip_gain *gain; /**< valid if ReplayGain was measured */
    bool deemphasized;       /**< written de-emphasised */
    bool ar_checked;         /**< AccurateRip knows the disc */
    const madrip_accuraterip_result *ar; /**< if ar_checked */
    bool ctdb_checked;       /**< the CUETools database was asked */
    /** If ctdb_checked, by sums->ctdb_crc32. */
    const madrip_ctdb_result *ctdb;
    /** A data track (madrip_rip_options.data_tracks): paths[0] is its one
     * file, @p data says how it went, and the rest is unused. */
    bool is_data;
    /** Its crc32 is of the file as written. */
    const madrip_data_result *data;
    /** How it was kept: as asked, but raw for a hybrid's HFS side, which
     * madrip cannot make an ISO or directory of. */
    madrip_data_mode kept_as;
    bool hfs;                /**< it has an HFS side (a hybrid disc) */
    /** In the disc's first session (a mixed-mode disc's), else a later
     * one (an Enhanced CD's), which the cue sheet, when it is raw, puts
     * after a REM SESSION line. */
    bool first_session;
    /** An ISO's file system, its addresses made to count from the track
     * (iso->shift sectors); iso_problem says why not, if it was not. */
    const madrip_iso_relocation *iso;
    const madrip_error
        *iso_problem; /**< why not relocated or extracted, or NULL */
    /** MADRIP_DATA_DIRECTORY: its files copied out (paths[0] is the
     * directory); if they could not be, paths[0] is the ISO, kept, and
     * iso_problem says why. */
    bool extracted;
    const madrip_iso_extraction *files; /**< if extracted */
    /** A method of madrip_rip_options.verify vouched for it: verified_by
     * says which, the first in the list that did. */
    bool verified;
    madrip_verify_method verified_by; /**< if verified */
    /** A database asked knows the track, and none of its rips matches
     * (nor another pressing's): a sign of a misread, which only a match
     * in another database outweighs. */
    bool contradicted;
    /** AccurateRip verified it by another pressing's rips, by their v1
     * checksums alone: its samples matched shifted by @c shift (within 5
     * sectors either way), with this much confidence of how many rips.
     * (The CTDB's confidence counts its rips matched shifted too:
     * madrip_ctdb_result.) */
    bool shifted;
    int32_t shift;           /**< in samples, if shifted */
    int32_t shift_confidence; /**< the rips that matched shifted */
    int32_t shift_total; /**< its rips in the database */
    /** Read plainly first (madrip_rip_options.plain_first). */
    bool plain;
    /** That read not vouched for, so read again with paranoia, whose read
     * was kept: plain_crc32 is the plain read's, for what it says (a
     * misread, or the same audio: one the databases do not know). */
    bool plain_failed;
    uint32_t plain_crc32;    /**< the plain read's CRC32, if plain_failed */
    /** The plain read's C2 pointers flagged this many sectors: errors
     * occurred, so it was not kept, whatever the databases said. */
    int32_t plain_c2_sectors;
    /** How fast the read kept went, in times a CD's speed (0 for disc
     * images): the drive's answer to madrip_rip_options.speed, which it
     * may round to a speed of its own or ignore. */
    double speed;
    /** Not read: its files, there already, were kept
     * (madrip_rip_options.resume), their audio as the databases' rips. */
    bool kept;
    /** How many reads it had (madrip_rip_track_read_at()), the disc's
     * first pass's first; more than one when no database vouched for the
     * first (madrip_rip_options.secure_read), read after the whole disc's
     * first pass.  The kept read is the last.  MADRIP_RIP_MAX_READS at
     * most, which a later version may raise. */
    size_t read_count;
    /** Of the reads that count (not plain ones C2 flagged), how many give
     * the kept read's CRC32; and whether any gave another. */
    int agreeing;
    bool reads_differed; /**< a read that counts gave another CRC32 */
    /** Plain reads did not agree as often as asked (or C2 flagged a
     * sector): read with paranoia, whose read was kept. */
    bool secure_fallback;
    /** Paranoia's reads did not agree as often as asked: the last kept,
     * which is not exact. */
    bool secure_unresolved;
    /** Too little other audio could be read between its reads for the
     * drive's cache to have let go of one: a read may be the cache's. */
    bool secure_cache_risk;
    /** Re-read compares its reads sector by sector: after the track's
     * second read, whole, only the sectors whose reads did not agree are
     * read again, until each has as many reads alike as asked.  These
     * say how it went (with paranoia, all 0). */
    bool by_sectors;
    /** Sectors read differently at least once, or flagged by C2. */
    int32_t sectors_differed;
    /** Sectors read again after the second read, in @c sector_rounds
     * rounds. */
    int32_t sectors_reread;
    int sector_rounds; /**< rounds of reading sectors again */
    /** Its first read, whole, was the audio kept shifted by this many
     * samples (its sample i the kept one's i + this), within 5 sectors
     * either way: the drive lost its place, or framed the disc otherwise
     * than when it seeks, as a CD-R's track joins may make it.  0 if it
     * was not, or it is not known. */
    int32_t first_read_shift;
    /** Sectors whose plain reads did not agree within the most reads
     * (twice the passes): read with paranoia, whose audio was kept. */
    int32_t sectors_paranoia;
    /** Times the drive answered from its cache, just before the track
     * was to be read again: more other audio was read first. */
    int32_t cache_hits;
    /** Samples the CTDB's parity data repaired, as the rip ended
     * (madrip_rip_options.repair); its checksums are the repaired
     * audio's. */
    int64_t repaired_samples;
    /** What it came to: the fields above, weighed as the summary and the
     * log weigh them.  Use it rather than working it out. */
    madrip_track_result result;
    /** Read exactly: no sector skipped, its reads agreeing as often as
     * asked; for a data track, every sector as its EDC says.  Not exact
     * is MADRIP_TRACK_INEXACT. */
    bool exact;
} madrip_rip_track;

/** What a rip is doing (madrip_rip_status.phase). */
typedef enum madrip_rip_phase {
    /** Reading a track the first time: plainly, or with paranoia
     * (madrip_rip_status.paranoia). */
    MADRIP_RIP_READING = 0,
    /** Reading a track again, after the disc's first pass: a whole read,
     * or round @c round of re-read's sectors (madrip_rip_options.
     * secure_read); with paranoia if that says so. */
    MADRIP_RIP_REREADING,
    /** Writing its files from the read kept. */
    MADRIP_RIP_WRITING,
    /** Repairing the rip from the CTDB's parity data, as it ends. */
    MADRIP_RIP_REPAIRING
} madrip_rip_phase;

/** How a rip is going, for madrip_rip_callbacks.status: the session's,
 * valid during the call only.  It may grow in later versions: a field
 * newer than the libmadrip running is there only if MADRIP_HAS_FIELD()
 * says so. */
typedef struct madrip_rip_status {
    /** sizeof the struct as this libmadrip has it. */
    size_t size;
    int track; /**< on the disc; 0: what is before track 1 */
    madrip_rip_phase phase; /**< what the rip is doing */
    /** MADRIP_RIP_REREADING: 1 for the track's second read, whole, then
     * 2, 3... for the rounds of its sectors read again. */
    int round;
    bool paranoia; /**< reading with paranoia */
    /** How far the step under way is, for @c track: its read, in
     * sectors, or writing its files; of @c track_total.  A read's total
     * is known as it begins; writing's (0 until then) once the first
     * file is under way. */
    int64_t track_done;
    int64_t track_total; /**< what @c track_done counts up to */
    /** The rip's reads, in sectors: those done, of @c sectors_total. */
    int64_t sectors_done;
    /** All the rip has to read so far, in sectors: it grows as tracks are
     * found to need reading again; it never shrinks. */
    int64_t sectors_total;
    /** Milliseconds since the rip began reading. */
    int64_t elapsed_ms;
    /** How fast it reads now, in times a CD's speed (75 sectors a
     * second), over the last second or so; 0 when it is not reading, or
     * it is too soon to say. */
    double speed;
    /** The track's reads so far (the read under way's included): sectors
     * the C2 pointers flagged, in plain reads. */
    int32_t c2_sectors;
    /** Re-read: the track's sectors read differently, or C2-flagged, at
     * least once. */
    int32_t sectors_differed;
    /** Re-read: the track's sectors read again in its rounds. */
    int32_t sectors_reread;
    int32_t read_errors; /**< reads the drive failed (paranoia retried) */
    int32_t fixups; /**< paranoia's fixes: jitter, dropped bytes */
    int32_t skips; /**< sectors paranoia gave up on */
} madrip_rip_status;

/** A message for the person ripping, which madrip_rip_callbacks.message
 * is called with.  libmadrip makes it, and later versions add fields
 * only at its end. */
typedef struct madrip_rip_message {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    /** MADRIP_LOG_INFO for what was found or decided (the read offset,
     * say), MADRIP_LOG_WARNING for what went wrong but did not stop the
     * rip (a provider that failed, sectors skipped). */
    madrip_log_level level;
    /** Which message it is, the same in every language and version: a
     * MADRIP_M_ code, or, for a message that is an error and nothing
     * more, the error's code. */
    madrip_code code;
    /** The track it is about (0 for the hidden one before track 1), or
     * -1 for none. */
    int track;
    /** The message, in the process's language where libmadrip has a
     * translation, as madrip_error.message is. */
    const char *text;
    /** The error it tells of (a provider's that failed, say), which its
     * text includes; NULL for none. */
    const madrip_error *error;
} madrip_rip_message;

/** What a session tells its caller as it goes, for madrip_rip_new():
 * madrip_rip_callbacks_init(), then the callbacks wanted.  It may grow in
 * later versions, which is why it has its size.
 *
 * They are called from madrip_rip_open(), _search(), _lookup() and
 * _run(), on the thread that made the call.  From them the session may
 * be read (madrip_rip_toc(), madrip_rip_track_at() and the like),
 * cancelled, or freed, which stops the call under way and frees it as
 * that returns, with MADRIP_ERR_CANCELLED; the calls that would change
 * it return MADRIP_ERR_STATE. */
typedef struct madrip_rip_callbacks {
    /** Its size as the caller's header has it, which
     * madrip_rip_callbacks_init() sets: a later libmadrip, with callbacks
     * added, takes none for those it does not cover. */
    size_t size;
    void *callback_data; /**< what each callback is called with */
    /** How far @p track is: its reads, then writing its files.  NULL for
     * none. */
    void (*progress)(void *callback_data, int track, int64_t done,
                     int64_t total);
    /** Polled throughout (each sector read, each network request): true
     * stops what the session is doing with MADRIP_ERR_CANCELLED.  NULL
     * for never; madrip_rip_cancel() stops it too. */
    madrip_cancel_cb cancel;
    /** What the person ripping is told (madrip_rip_message), valid
     * during the call only.  NULL for nothing. */
    void (*message)(void *callback_data, const madrip_rip_message *message);
    /** A track is done: read, written, tagged and checked. */
    void (*track_done)(void *callback_data, const madrip_rip_track *track);
    /** How the rip is going (madrip_rip_status), as madrip_rip_run()
     * reads and writes: when the phase or track changes, and otherwise
     * every 200 ms or so.  NULL for none. */
    void (*status)(void *callback_data, const madrip_rip_status *status);
} madrip_rip_callbacks;

/**
 * Fill the first @p size bytes of @p callbacks with none, and its size
 * with @p size: what madrip_rip_callbacks_init() calls, with the size the
 * caller's header gives.  A size smaller than the first version's is
 * refused by madrip_rip_new().
 */
MADRIP_API void madrip_rip_callbacks_init_sized(madrip_rip_callbacks *callbacks,
                                                size_t size);
/** No callbacks, callback_data NULL: then set those wanted. */
#define madrip_rip_callbacks_init(callbacks)                                   \
    madrip_rip_callbacks_init_sized((callbacks), sizeof *(callbacks))

/** A session's options, for madrip_rip_new(); madrip_rip_options_init()
 * sets the defaults.  It may grow in later versions, which is why it has
 * its size. */
typedef struct madrip_rip_options {
    /** Its size as the caller's header has it, which
     * madrip_rip_options_init() sets: a later libmadrip, with fields
     * added, takes their defaults for what it does not cover. */
    size_t size;

    /* The drive. */
    const char *device; /**< NULL or "": the default drive */
    /** The drive's own offset (drive_options), else AccurateRip's list
     * of drives, else found from the disc, else 0; 0 for images. */
    bool offset_auto;
    int32_t offset; /**< samples, without offset_auto */
    /** Drives' own settings, a line each, "NAME.KEY=VALUE", NAME as
     * madrip_drive_info_name() gives it: offset, the read offset taken
     * with offset_auto, before AccurateRip's list is asked; max-read, the
     * most sectors a read asks for (madrip_drive_set_max_read()), for a
     * drive that fails or hangs on madrip's default.  Other drives' lines
     * are let be.  NULL: none. */
    const char *drive_options;
    /** MADRIP_PARANOIA_AUTO (the default): full for drives, off for
     * images. */
    madrip_paranoia paranoia;
    int max_retries; /**< 0: 20 */
    /** Read a track a database asked (verify) knows without paranoia
     * first, which is fast: its rips check it.  Only if they do not vouch
     * for it is it read again with paranoia, whose read is kept.  True by
     * default. */
    bool plain_first;
    /** The drive's read speed (madrip_drive_set_speed()): -1 to leave it
     * as it is (the default), MADRIP_SPEED_MAX, or times a CD's speed.
     * Disc images have none. */
    int speed;
    /** The speed for paranoia's reads (of a track no database knows, and
     * the plain read's fallback): -1 for the same as speed.  Slower reads
     * can recover sectors faster ones miss. */
    int paranoia_speed;

    /* What to write. */
    /** Comma-separated: "flac,mp3"; NULL: flac if this build has it, else
     * wav. */
    const char *formats;
    /** The formats' options, a line each, "FORMAT.KEY=VALUE"
     * ("flac.compression-level=8"), set in order
     * (madrip_output_set_option()); the log lists those used.  Other
     * formats' lines are let be.  NULL: the defaults. */
    const char *format_options;
    /** The directory the files go in, made if need be, with a directory
     * per format when there are several and @p naming's directories do
     * not tell them apart (%codec% or %format% before its last '/'), each
     * with its own cue sheet and log; "-" is standard output, one format,
     * and no cue sheet or log.  NULL: ".". */
    const char *directory;
    /** The files' names (template.h); NULL: MADRIP_TEMPLATE_DEFAULT.
     * %codec% and %format% are the format's name, "FLAC". */
    const char *naming;
    /** The cue sheet's and log's; NULL: MADRIP_TEMPLATE_ALBUM_DEFAULT. */
    const char *album_naming;
    /** Write over files already there.  Without it (the default), a rip
     * any of whose files is there already (a track's, the one file's, the
     * hidden track's, a data track's, or its log) is refused before
     * anything is read (MADRIP_ERR_EXISTS): two discs found in no
     * database are named alike.  A cover image already there is kept. */
    bool overwrite;
    /** Go on with a rip that was stopped: a track whose files are all
     * there already is kept, not read again, if one of them is lossless
     * (FLAC, WAV or raw PCM) and its audio is as AccurateRip's or the
     * CTDB's rips (madrip_rip_track.kept); its tags are written again.
     * Every other file is written over, as with overwrite: a track's
     * that is not kept, the log, the cue sheet, data tracks'.  Not with
     * single_file, whose one file is never kept. */
    bool resume;
    /** One file per format for the whole disc, named by @p album_naming,
     * beside its cue sheet and log, instead of one per track: from what
     * is before track 1's INDEX 01, if anything, to the end of the audio
     * session, tagged as the album, its tracks checked one by one as
     * ever.  It takes no selection of tracks. */
    bool single_file;
    /** Tags over the release's for every track (a user's, given with
     * the rip), or NULL.  A tag with a MusicBrainz vocabulary (madrip/vocab.h),
     * GENRE say, takes only its values, spelt as MusicBrainz spells them:
     * madrip_rip_new() and madrip_rip_set_options() refuse another
     * (MADRIP_ERR_INVALID_ARGUMENT). */
    const madrip_tags *tags;
    bool replaygain; /**< measure ReplayGain and tag it */
    bool true_peak; /**< tag the true peak, not the sample peak */
    /** Pre-emphasis.  The checksums, and so AccurateRip, are of the
     * audio as read; ReplayGain of the audio as written. */
    madrip_rip_deemphasis deemphasis;
    /** Data tracks: not kept (the default), raw, as ISOs, or their
     * files in a directory; one file or directory each, named by
     * @p album_naming and " - Track NN", beside the first format's log.
     * That name is fixed: @p naming and the tags are the audio's
     * alone.
     * Without a selection of tracks, every one is kept. */
    madrip_data_mode data_tracks;

    /* Metadata. */
    /** Providers to ask, comma-separated, in order; "none"; NULL:
     * "musicbrainz,cdtext,ctdb". */
    const char *providers;
    /** Leave out providers this build lacks instead of failing: for a
     * list nobody chose. */
    bool skip_unbuilt_providers;
    /** The providers' options, a line each, "PROVIDER.KEY=VALUE"
     * ("musicbrainz.server=..."), set in order before each is asked
     * (madrip_provider_set_option()).  NULL: the defaults. */
    const char *provider_options;

    /** Verification: the methods, in order, tried on each track until one
     * vouches for it; one is enough.  The databases are asked only if
     * listed; with none, nothing is verified. */
    madrip_verify_method verify[MADRIP_VERIFY_MAX];
    size_t verify_count; /**< how many of verify are used */
    const char *accuraterip_server; /**< NULL: the real one */
    const char *ctdb_server; /**< NULL: the real one */

    /** Cover art: the release's front cover, from the Cover Art Archive
     * (madrip_cover_art_fetch()), if it has one. */
    bool cover_art;
    int cover_size; /**< 250, 500, 1200, or 0 as it is */
    bool cover_embed; /**< in each file that can have one */
    /** Saved beside the cue sheet and log as NAME.jpg or NAME.png; NULL
     * or "": not saved. */
    const char *cover_file;
    const char *cover_art_server; /**< NULL: the real one */

    /** A track whose first read no database vouches for, read again after
     * the disc's first pass: MADRIP_SECURE_PARANOIA or
     * MADRIP_SECURE_REREAD (the default), until @c passes reads give the same
     * CRC32 (0: 1 for paranoia, 2 for re-read; at most MADRIP_PASSES_MAX).  The
     * first pass's read counts. */
    madrip_secure_read secure_read;
    int passes; /**< reads that must agree; 0 for the default */
    /** Read and check only, writing nothing: no audio file, cue sheet,
     * log or cover; the tracks are read as for a rip (secure reads
     * included) and checked against the databases, and the callbacks
     * and summary say how it went.  The reads' temporary files go to
     * @c directory (which must exist), and are removed.  The formats
     * and single_file are not used. */
    bool test;
    /** When the CTDB contradicts tracks of a whole rip and has parity
     * data for the disc, repair them from it as the rip ends, as
     * madrip_repair_files() does, the files written over and the log
     * rewritten (true by default).  Only rips whose formats are all
     * lossless, and that are not de-emphasised. */
    bool repair;
    /** Where the CTDB's parity data, for @c repair, is: "BASE", its files
     * BASE/ID, ID as in the address the CTDB gives.  NULL:
     * MADRIP_CTDB_PARITY_SERVER for the real one's, else where the CTDB says.
     * Since 0.3. */
    const char *ctdb_parity_server;
} madrip_rip_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_rip_options_init() calls, with the size
 * the caller's header gives.  A size smaller than the first version's is
 * refused by madrip_rip_new() and madrip_rip_set_options().
 */
MADRIP_API void madrip_rip_options_init_sized(madrip_rip_options *options,
                                              size_t size);
/** The defaults: the default drive, its offset looked up, flac,
 * ReplayGain with true peaks, the providers "musicbrainz,cdtext,ctdb"
 * (those this build lacks left out), verification by
 * MADRIP_VERIFY_DEFAULT, a known track read plainly first, secure reads
 * by MADRIP_SECURE_REREAD, repair from the CTDB, and cover art of 500
 * pixels embedded and saved as "cover". */
#define madrip_rip_options_init(options)                                       \
    madrip_rip_options_init_sized((options), sizeof *(options))

/**
 * A session.  @p options is copied, with what it points to (its strings
 * and tags), and @p callbacks too (NULL for none): neither need last
 * once this returns.  Errors:
 * MADRIP_ERR_INVALID_ARGUMENT for a format, template or other option
 * that is wrong, MADRIP_ERR_UNSUPPORTED for a format this build lacks.
 * @return the session, which madrip_rip_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_rip *madrip_rip_new(madrip_ctx *ctx,
                                      const madrip_rip_options *options,
                                      const madrip_rip_callbacks *callbacks,
                                      madrip_error *err);
/** Free @p rip, closing its drive; NULL does nothing.  From one of its
 * callbacks, the call under way stops and frees it as it returns. */
MADRIP_API void madrip_rip_free(madrip_rip *rip);

/**
 * Stop what @p rip is doing, from any thread: a read, a lookup, the rip.
 * The call it is in returns MADRIP_ERR_CANCELLED soon after (a read
 * stops after its sector, a network request within a tenth of a second,
 * connecting included).  The one exception to a session's calls being
 * made from one thread; it must not race madrip_rip_free().  It only
 * sets a flag, without a lock or memory allocated: a signal handler may
 * call it (SIGINT's, say).  It lasts: the session's later calls are
 * cancelled too, so make a new session to go on.
 */
MADRIP_API void madrip_rip_cancel(madrip_rip *rip);

/**
 * Change a session's options, before it rips or between runs: the
 * settings changed, the disc did not.  What it has read and found (the TOC, the
 * releases, the one chosen, the tags set) stays; the formats are set up anew.
 * The device is not changed (the drive is open): @p options' is ignored.
 * @p options is copied, as madrip_rip_new()'s are.  On an error the
 * session is as it was.  The
 * providers are asked only by madrip_rip_lookup(): to ask new ones, call
 * it again.  Fails as madrip_rip_new() does for the options.
 */
MADRIP_API madrip_status madrip_rip_set_options(
    madrip_rip *rip, const madrip_rip_options *options, madrip_error *err);

/** Open the drive or image and read its TOC. */
MADRIP_API madrip_status madrip_rip_open(madrip_rip *rip, madrip_error *err);
/** The drive or image open, or NULL before madrip_rip_open(); the
 * session's, until madrip_rip_free(). */
MADRIP_API madrip_drive *madrip_rip_drive(const madrip_rip *rip);
/** The disc's TOC, or NULL before madrip_rip_open(); valid until
 * madrip_rip_free(). */
MADRIP_API const madrip_toc *madrip_rip_toc(const madrip_rip *rip);

/**
 * Ask each provider in turn, and choose the first release that matches
 * the disc ID; a close TOC alone is not taken without asking.  A
 * provider that fails is a warning, and the lookup goes on without it.
 * Errors: MADRIP_ERR_INVALID_ARGUMENT for a provider list that is
 * wrong, MADRIP_ERR_UNSUPPORTED for a provider this build lacks,
 * MADRIP_ERR_CANCELLED.
 */
MADRIP_API madrip_status madrip_rip_lookup(madrip_rip *rip, madrip_error *err);
/**
 * Search the providers that can (MusicBrainz) for releases of the disc by
 * @p artist and @p title (either may be NULL or "", not both): for when
 * the lookup found nothing, or not the right release.  What is found
 * comes after the lookup's releases, none of them exact, and replaces
 * what an earlier search found (a release chosen from those is let go).
 * @p found, if not NULL, gets how many.  After madrip_rip_open().
 * Errors: MADRIP_ERR_UNSUPPORTED when no provider in the list can search,
 * MADRIP_ERR_NETWORK, MADRIP_ERR_CANCELLED.
 */
MADRIP_API madrip_status madrip_rip_search(madrip_rip *rip, const char *artist,
                                           const char *title, size_t *found,
                                           madrip_error *err);
/** How many releases were found, from every provider. */
MADRIP_API size_t madrip_rip_release_count(const madrip_rip *rip);
/** The @p index th release found: the lookup's, provider by provider,
 * then the search's; NULL past the last.  A lookup's release is valid
 * until the next madrip_rip_lookup(), a search's until the next
 * madrip_rip_search(), and both until madrip_rip_free(); their indexes
 * change with either. */
MADRIP_API const madrip_release *madrip_rip_release_at(const madrip_rip *rip,
                                                       size_t index);
/** Choose the @p index th release to tag with, or SIZE_MAX for none. */
MADRIP_API madrip_status madrip_rip_choose(madrip_rip *rip, size_t index,
                                           madrip_error *err);
/** The release chosen, or NULL; valid as madrip_rip_release_at()'s. */
MADRIP_API const madrip_release *madrip_rip_chosen(const madrip_rip *rip);
/** After madrip_rip_lookup(), if MusicBrainz was asked and none of its
 * releases matched the disc ID: the page that adds the disc to it
 * (madrip_disc_ids_musicbrainz_url()), which the rip's messages and log
 * give too; else NULL.  It lasts until the next lookup, or
 * madrip_rip_free(). */
MADRIP_API const char *madrip_rip_musicbrainz_url(const madrip_rip *rip);

/**
 * Tags of the caller's (edited by hand, say) over everything else: the
 * release's, the disc's and the options'.  For the album, they are every
 * track's, the cue sheet's and log's name's, and the disc's one file's;
 * for a track, that track's (0: what is before track 1).  A tag whose
 * value is "" is taken out.  @p tags is copied; NULL takes back what was
 * set.  For the runs after.  As for madrip_rip_options.tags, a tag with
 * a MusicBrainz vocabulary (madrip/vocab.h) takes only its values, spelt
 * as it spells them: MADRIP_ERR_INVALID_ARGUMENT for another.
 */
MADRIP_API madrip_status madrip_rip_set_album_tags(madrip_rip *rip,
                                                   const madrip_tags *tags,
                                                   madrip_error *err);
/** The same for the track numbered @p number, from 0 to
 * MADRIP_MAX_TRACKS. */
MADRIP_API madrip_status madrip_rip_set_track_tags(madrip_rip *rip, int number,
                                                   const madrip_tags *tags,
                                                   madrip_error *err);

/**
 * Rip the @p count tracks numbered in @p tracks, in any order (one
 * named twice is ripped once), or with @p tracks NULL and @p count 0,
 * every audio track (and the data tracks, if
 * madrip_rip_options.data_tracks keeps them).  The cue sheet needs the
 * whole audio session; the log is written whichever were ripped.  A
 * track read with sectors skipped does not stop the rip:
 * madrip_rip_summary_get() says how many were exact.  Errors:
 * MADRIP_ERR_INVALID_ARGUMENT for no tracks (@p count 0 with @p tracks
 * not NULL, or the other way round), or a track that is not on the disc
 * or is a data track not kept, MADRIP_ERR_EXISTS for files there already
 * (without madrip_rip_options.overwrite), MADRIP_ERR_CANCELLED, and what
 * reading, writing and the reports fail with.  Those refused before anything is
 * read (a selection not on the disc, files there already) leave the session,
 * and the last run's results, as they were.  MADRIP_ERR_STATE before
 * madrip_rip_open().
 *
 * It may be called again, after any of these or a rip that succeeded:
 * with other tracks, or after madrip_rip_set_options().  The run before
 * is forgotten then: its tracks (madrip_rip_track_at()) and summary are
 * the new run's.
 */
MADRIP_API madrip_status madrip_rip_run(madrip_rip *rip, const int *tracks,
                                        size_t count, madrip_error *err);

/** Where a rip's read offset came from: madrip_rip_summary.offset_from. */
typedef enum madrip_rip_offset_from {
    /** Not known: 0, and AccurateRip cannot match. */
    MADRIP_RIP_OFFSET_FROM_NONE,
    MADRIP_RIP_OFFSET_FROM_IMAGE, /**< a disc image, which needs none */
    MADRIP_RIP_OFFSET_FROM_GIVEN, /**< the options' (offset_auto false) */
    /** The drive's own (madrip_rip_options.drive_options). */
    MADRIP_RIP_OFFSET_FROM_DRIVE,
    MADRIP_RIP_OFFSET_FROM_LIST, /**< AccurateRip's list of drives */
    /** Found from this disc, which a caller may keep for the drive (it
     * was not in AccurateRip's list): most of its tracks agree. */
    MADRIP_RIP_OFFSET_FROM_DISC,
    /** Found from this disc, but other pressings of it give other
     * offsets as often: the likeliest is used, and not worth keeping. */
    MADRIP_RIP_OFFSET_FROM_DISC_UNSURE,
} madrip_rip_offset_from;

/** What a rip came to: madrip_rip_summary_get().  libmadrip makes it,
 * and later versions add fields only at its end. */
typedef struct madrip_rip_summary {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    int tracks; /**< ripped */
    int exact; /**< of them, read without sectors skipped */
    int checked; /**< by AccurateRip */
    int accurate; /**< of those, accurate */
    int silent; /**< digital silence, which it does not check */
    int ctdb_checked; /**< by the CUETools database */
    int ctdb_accurate; /**< of those, accurate */
    int32_t offset; /**< the read offset used */
    bool album_gain; /**< the album's ReplayGain was measured */
    madrip_gain album; /**< if album_gain */
    bool cue_sheet; /**< cue sheets were written */
    bool cover_art; /**< cover art was embedded or saved */
    int verified; /**< vouched for by some method */
    int unverified; /**< with methods asked, by none of them (no
                         database knows them: paranoia's reads) */
    int contradicted; /**< of those, which a database knows otherwise */
    /** By each method, by its value; past the ones there are, 0. */
    int verified_by[MADRIP_VERIFY_MAX];
    int data_tracks; /**< kept (madrip_rip_track_at() has them
                          after the audio tracks) */
    int data_misread; /**< of those, with sectors not as their EDC
                           says: not exact */
    /** The first format's log, or NULL if none was written; the
     * session's, valid until it runs again or is freed. */
    const char *log_path;
    madrip_rip_offset_from offset_from; /**< where offset came from */
    /** Tracks repaired from the CTDB's parity data as the rip ended. */
    int repaired;
    /** The rip is good: the last madrip_rip_run() returned MADRIP_OK
     * with at least one track ripped, every track exact, none
     * contradicted by a database, every data track read without errors.
     * False after a run that was cancelled or failed (MADRIP_ERR_EXISTS
     * included), whatever the tracks it did rip say. */
    bool ok;
    /** Of the tracks AccurateRip checked, besides @c accurate, those its
     * rips matched with their samples shifted: another pressing's, or a
     * CD-R's written with another offset (madrip_rip_track.shifted). */
    int accurate_shifted;
    /** Their shift, in samples, if they all have the same; else 0. */
    int32_t accurate_shift;
} madrip_rip_summary;

/**
 * What the rip came to, after madrip_rip_run(); before one, nothing
 * ripped.  The session's, valid until this is called again, the session
 * runs again, or it is freed; NULL for no session.
 */
MADRIP_API const madrip_rip_summary *
madrip_rip_summary_get(const madrip_rip *rip);
/** How many tracks the last run ripped, the data tracks included. */
MADRIP_API size_t madrip_rip_track_count(const madrip_rip *rip);

/** The @p index th track ripped, in order (the data tracks after the
 * audio ones); NULL past the last.  Valid, with what it points to,
 * until the session runs again or is freed. */
MADRIP_API const madrip_rip_track *madrip_rip_track_at(const madrip_rip *rip,
                                                       size_t index);

/** The @p index th read of @p track, from 0, of its read_count; NULL past
 * them.  The track's, valid as long as it is. */
MADRIP_API const madrip_rip_track_read *
madrip_rip_track_read_at(const madrip_rip_track *track, size_t index);

#ifdef __cplusplus
}
#endif

#endif
