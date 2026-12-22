/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A rip, from start to end: outputs, the disc, metadata, AccurateRip and
 * the read offset, the tracks, ReplayGain, the cue sheet and the log.
 */

#include <ctype.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "internal.h"
#include "named.h"
#include "provider.h" /* madrip_strbuf */
#include "pcm_private.h"
#include "ripfiles.h"
#include "secure.h"

#include <madrip/rip.h>
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/analysis.h>
#include <madrip/metadata.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>
#include <madrip/template.h>
#include <madrip/report.h>
#include <madrip/repair.h>
#include <madrip/verify.h>
#include <madrip/vocab.h>

#define MAX_PROVIDERS 8
/* The verify methods there are (madrip_verify_method). */
#define VERIFY_METHODS 2
_Static_assert(VERIFY_METHODS <= MADRIP_VERIFY_MAX, "room for them all");

static madrip_status checked_copy(const madrip_tags *tags, madrip_tags **out,
                                  madrip_error *err);

/* One read of a track: its samples kept in a temporary file, with their
 * checksums (and, for other pressings, the samples at its ends). */
struct track_read {
    FILE *f;
    char *path;
    madrip_checksums sums;
    madrip_read_stats stats;
    double seconds; /* the read's own time */
};

/* What is kept of each track ripped. */
struct ripped {
    madrip_tags *tags;
    char *paths[MADRIP_RIP_MAX_FORMATS];
    madrip_read_stats stats; /* pub.stats */
    madrip_rip_track pub;
    /* What pub's pointers point at (wire_track()). */
    madrip_checksums sums;
    madrip_gain gain;
    madrip_accuraterip_result ar;
    madrip_ctdb_result ctdb;
    madrip_data_result data;
    madrip_iso_relocation iso;
    madrip_error iso_problem;
    char iso_problem_log[sizeof(((madrip_error *)0)->message) + 40];
    madrip_iso_extraction files;
    madrip_rip_track_read reads[MADRIP_RIP_MAX_READS];
    int kept_from; /* pub.kept: the lossless file whose audio was checked */
    /* Secure reads: read again after the disc's first pass (@step says
     * how), its first read's CRC32 alone kept; when the sectors read so
     * far (madrip_rip.clock) were @last_clock. */
    bool pending;
    secure_step step;
    int64_t last_clock;
    /* The read to be written: for the disc's one file, until the tracks
     * before it are (@ready). */
    struct track_read held;
    bool ready;
    /* Re-read: the track's sectors' reads (its first pass's CRCs, the
     * base's), and the base, its second read, whole. */
    secure_sectors *sectors;
    struct track_read base;
};

static void track_read_free(struct track_read *tr);

/* Point @d's public track at what @d holds for it: after @d is cleared. */
static void wire_track(struct ripped *d)
{
    madrip_read_stats_init(&d->stats);
    d->pub.stats = &d->stats;
    d->pub.paths = (const char *const *)d->paths;
    d->pub.sums = &d->sums;
    d->pub.gain = &d->gain;
    d->ar.size = sizeof(d->ar);
    d->ctdb.size = sizeof(d->ctdb);
    d->data.size = sizeof(d->data);
    d->iso.size = sizeof(d->iso);
    d->files.size = sizeof(d->files);
    d->pub.ar = &d->ar;
    d->pub.ctdb = &d->ctdb;
    d->pub.data = &d->data;
    d->pub.iso = &d->iso;
    d->pub.iso_problem = NULL;
    d->pub.files = &d->files;
}

/* Every track handed out is a struct ripped's pub. */
static const struct ripped *ripped_pub(const madrip_rip_track *t)
{
    return (const struct ripped *)(const void *)((const char *)t -
                                                 offsetof(struct ripped, pub));
}

/* Why the ISO's addresses or files were left: @e, and its English for the
 * log. */
static void iso_problem(struct ripped *d, const madrip_error *e)
{
    madrip_error_forward(&d->iso_problem, e);
    madrip_error_log(e, d->iso_problem_log, sizeof(d->iso_problem_log));
    d->pub.iso_problem = &d->iso_problem;
}

/* The string options a session copies. */
#define OPTION_STRINGS 14

struct madrip_rip {
    madrip_ctx *ctx;
    /* Set by madrip_rip_cancel(), from any thread. */
    volatile long cancel;
    /* The call under way that calls back (its name), and whether one of
     * its callbacks freed the session, which it does as it returns. */
    const char *busy;
    bool free_pending;
    madrip_rip_options o;
    madrip_rip_callbacks cb;

    madrip_output *outputs[MADRIP_RIP_MAX_FORMATS];
    char *dirs[MADRIP_RIP_MAX_FORMATS];
    size_t output_count;
    bool to_stdout;
    madrip_template *naming;

    madrip_drive *drive;
    madrip_toc toc;
    int first_audio, last_audio, audio_count;

    madrip_releases *lists[MAX_PROVIDERS];
    madrip_releases *searched; /* madrip_rip_search()'s, after the lists */
    size_t list_count;
    const madrip_release *release;
    /* MusicBrainz's page adding the disc, if it did not know its ID. */
    char musicbrainz_url[MADRIP_MUSICBRAINZ_URL_SIZE];

    /* A run's, from here to image_tags: reset_run() frees and clears
     * them, but for the drive's speed, for the session to run again. */
    bool ran;
    bool completed; /* the last madrip_rip_run() returned MADRIP_OK */
    bool offline;   /* a database not asked: the context is offline */
    madrip_accuraterip *ar; /* NULL without AccurateRip */
    madrip_ctdb *ctdb;      /* NULL without the CTDB */
    madrip_replaygain *rg;  /* NULL without ReplayGain */
    int32_t offset;
    char offset_source[96];
    madrip_rip_offset_from offset_from;
    struct ripped ripped[MADRIP_MAX_TRACKS + 1]; /* a track 0 too */
    int ripped_count;
    int accurate, checked, silent;
    int ctdb_accurate, ctdb_checked;
    int verified, verified_by[VERIFY_METHODS];
    int unverified, contradicted;
    int data_misread;
    /* The read speed set last: -1 none yet. */
    int speed_set;
    bool speed_warned;
    /* Sectors read so far, for secure reads' spacing. */
    int64_t clock;
    /* Other pressings: the track's samples kept while it is read. */
    shift_capture *cap;
    int cap_track; /* the track it holds, or -1 */
    /* The track's read being checked, its samples as read, to take them
     * again for AccurateRip's v2 rips shifted; or NULL. */
    struct track_read *checking;
    bool album_gain, cue_sheet;
    madrip_gain album;
    char *log_path;
    unsigned char *cover; /* the front cover, or NULL */
    madrip_picture cover_picture;
    char cover_note[160]; /* for the log */
    char htoa_note[96];  /* for the log */
    /* The repair as the rip ended: what came of it, for the log ("" if
     * none was tried), and the tracks repaired. */
    char repair_note[sizeof("failed: ") + sizeof(((madrip_error *)0)->message) +
                     40]; /* for the log, in English */
    int repaired;
    /* Data tracks kept. */
    struct ripped data[MADRIP_MAX_TRACKS];
    int data_count;
    /* One file for the disc: its writer while it is written, its paths
     * and tags, and the sector it starts at. */
    madrip_writer *image;
    int image_next; /* the ripped track it takes next */
    char *image_paths[MADRIP_RIP_MAX_FORMATS];
    madrip_tags *image_tags;
    /* madrip_rip_summary_get()'s, made again each time, past what a run
     * resets (up to image_tags): through a pointer, as the session it is
     * asked of is const. */
    madrip_rip_summary summary_storage, *summary;
    int32_t image_start;
    /* The caller's tags over everything, for the album and each track. */
    madrip_tags *album_edits;
    madrip_tags *option_tags; /* o.tags, checked: what o.tags points to */
    /* o's strings, copied: what they point to (copy_strings()). */
    char *option_strings[OPTION_STRINGS];
    madrip_tags *track_edits[MADRIP_MAX_TRACKS + 1];
    /* How the rip is going, for cb.status (status_*()): the sectors its
     * reads finished, the stats of the read under way, and each track's
     * reads' counts so far; when it began reading, last told, and the
     * speed's window. */
    madrip_rip_status status;
    int64_t status_read_count; /* the read under way's sectors */
    /* Reads to come, in the total already (status_expect()). */
    int64_t status_budget;
    const madrip_read_stats *status_live;
    madrip_read_stats status_seen[MADRIP_MAX_TRACKS + 1];
    int64_t status_began, status_told;
    int64_t speed_since, speed_sectors;
};

/* --------------------------------------------------------------------- */
/* Telling                                                                */

static void tell(const madrip_rip *r, madrip_log_level level, int track,
                 const madrip_error *error, madrip_code code, const char *text)
{
    madrip_rip_message m;
    memset(&m, 0, sizeof(m));
    m.size = sizeof(m);
    m.level = level;
    m.code = code;
    m.track = track;
    m.text = text;
    m.error = error;
    r->cb.message(r->cb.callback_data, &m);
}

/* A message, @code's: @fmt N_() marked, about @track (or -1) and @error
 * (or NULL), which its text gives. */
static void say(const madrip_rip *r, madrip_log_level level, int track,
                const madrip_error *error, madrip_code code, const char *fmt,
                ...) MADRIP_PRINTF(6, 7);
static void say(const madrip_rip *r, madrip_log_level level, int track,
                const madrip_error *error, madrip_code code, const char *fmt,
                ...)
{
    if (!r->cb.message)
        return;
    char text[1024];
    va_list ap;
    va_start(ap, fmt);
    madrip_vformat(text, sizeof(text), fmt, ap);
    va_end(ap);
    tell(r, level, track, error, code, text);
}

/* say() with a plural (NN_()), for @n. */
static void say_n(const madrip_rip *r, madrip_log_level level, int track,
                  madrip_code code, unsigned long n, const char *singular,
                  const char *plural, ...) MADRIP_PRINTF(6, 8);
static void say_n(const madrip_rip *r, madrip_log_level level, int track,
                  madrip_code code, unsigned long n, const char *singular,
                  const char *plural, ...)
{
    if (!r->cb.message)
        return;
    char text[1024];
    va_list ap;
    va_start(ap, plural);
    madrip_vformat_n(text, sizeof(text), singular, plural, n, ap);
    va_end(ap);
    tell(r, level, track, NULL, code, text);
}

/* @e, and nothing more, of @track (or -1): its code the message's. */
static void say_error(const madrip_rip *r, madrip_log_level level, int track,
                      const madrip_error *e)
{
    if (!r->cb.message)
        return;
    if (track < 0) {
        tell(r, level, track, e, e->code, e->message);
        return;
    }
    madrip_error w;
    madrip_wrap(&w, e, N_("track %d"), track);
    tell(r, level, track, e, e->code, w.message);
}

/* MADRIP_ERR_CANCELLED if madrip_rip_cancel() was called: a session's
 * calls start with it. */
static madrip_status check_cancel(madrip_rip *r, madrip_error *err)
{
    if (madrip_flag_get(&r->cancel))
        return madrip_fail_cancelled(err);
    return MADRIP_OK;
}

static bool cancelled(void *opaque)
{
    madrip_rip *r = opaque;
    return madrip_flag_get(&r->cancel) ||
           (r->cb.cancel && r->cb.cancel(r->cb.callback_data));
}

/* A request to @server, which the session can cancel. */
static madrip_fetch_options fetch_options(madrip_rip *r, const char *server)
{
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = server;
    fo.cancel = cancelled;
    fo.cancel_data = r;
    return fo;
}

void madrip_rip_cancel(madrip_rip *r)
{
    if (r)
        madrip_flag_set(&r->cancel);
}

/* --------------------------------------------------------------------- */
/* Setting up                                                             */

static const char *const verify_names[VERIFY_METHODS] = {"accuraterip", "ctdb"};

const char *madrip_verify_method_name(madrip_verify_method m)
{
    return (unsigned)m < VERIFY_METHODS ? verify_names[m] : NULL;
}

madrip_status madrip_verify_parse(const char *list,
                                  madrip_verify_method *methods, size_t max,
                                  size_t *count, madrip_error *err)
{
    if (!methods || !count)
        return madrip_fail_arguments(err, __func__);
    *count = 0;
    if (!list || !*list || strcmp(list, "none") == 0) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }
    for (const char *p = list;;) {
        size_t n = strcspn(p, ",");
        int found = -1;
        for (int m = 0; m < VERIFY_METHODS; m++)
            if (strlen(verify_names[m]) == n &&
                strncmp(p, verify_names[m], n) == 0)
                found = m;
        if (found < 0) {
            *count = 0;
            return madrip_fail(
                err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_UNKNOWN_VERIFY,
                N_("\"%.*s\" is not a way to verify: accuraterip or ctdb"),
                (int)n, p);
        }
        for (size_t i = 0; i < *count; i++)
            if (methods[i] == (madrip_verify_method)found) {
                *count = 0;
                return madrip_fail(
                    err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_LISTED_TWICE,
                    N_("%s is listed twice"), verify_names[found]);
            }
        if (*count >= max) {
            *count = 0;
            return madrip_fail_arguments(err, __func__);
        }
        methods[(*count)++] = (madrip_verify_method)found;
        if (!p[n])
            break;
        p += n + 1;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_rip_options_init_sized(madrip_rip_options *o, size_t size)
{
    if (!o || size < sizeof(o->size))
        return;
    memset(o, 0, size);
    o->size = size;
    MADRIP_SET_DEFAULT(o, offset_auto, true);
    MADRIP_SET_DEFAULT(o, paranoia, MADRIP_PARANOIA_AUTO);
    MADRIP_SET_DEFAULT(o, replaygain, true);
    MADRIP_SET_DEFAULT(o, true_peak, true);
    MADRIP_SET_DEFAULT(o, skip_unbuilt_providers, true);
    if (MADRIP_HAS_FIELD(o, verify)) {
        o->verify[0] = MADRIP_VERIFY_ACCURATERIP;
        o->verify[1] = MADRIP_VERIFY_CTDB;
    }
    MADRIP_SET_DEFAULT(o, verify_count, 2);
    MADRIP_SET_DEFAULT(o, plain_first, true);
    MADRIP_SET_DEFAULT(o, secure_read, MADRIP_SECURE_REREAD);
    MADRIP_SET_DEFAULT(o, speed, -1);
    MADRIP_SET_DEFAULT(o, paranoia_speed, -1);
    MADRIP_SET_DEFAULT(o, cover_art, true);
    MADRIP_SET_DEFAULT(o, cover_size, 500);
    MADRIP_SET_DEFAULT(o, cover_embed, true);
    MADRIP_SET_DEFAULT(o, cover_file, "cover");
    MADRIP_SET_DEFAULT(o, repair, true);
}

void madrip_rip_callbacks_init_sized(madrip_rip_callbacks *cb, size_t size)
{
    if (!cb || size < sizeof(cb->size))
        return;
    memset(cb, 0, size);
    cb->size = size;
}

/* The first version's fields, 0.1's (the callbacks' all of them). */
#define RIP_OPTIONS_FIRST MADRIP_FIELD_END(madrip_rip_options, repair)
#define RIP_CALLBACKS_FIRST MADRIP_FIELD_END(madrip_rip_callbacks, status)

/* Copy @o's strings into @store, and point @o at the copies; false, and
 * nothing kept, when memory runs out. */
static bool copy_strings(madrip_rip_options *o, char **store)
{
    const char **fields[OPTION_STRINGS] = {
        &o->device,           &o->drive_options,
        &o->formats,          &o->format_options,
        &o->directory,        &o->naming,
        &o->album_naming,     &o->providers,
        &o->provider_options, &o->accuraterip_server,
        &o->ctdb_server,      &o->cover_file,
        &o->cover_art_server, &o->ctdb_parity_server,
    };
    for (size_t i = 0; i < OPTION_STRINGS; i++) {
        store[i] = NULL;
        if (*fields[i] && !(store[i] = madrip_strdup(*fields[i]))) {
            while (i--) {
                free(store[i]);
                store[i] = NULL;
            }
            return false;
        }
        *fields[i] = store[i];
    }
    return true;
}

static void free_strings(char **store)
{
    for (size_t i = 0; i < OPTION_STRINGS; i++) {
        free(store[i]);
        store[i] = NULL;
    }
}

/* The caller's options as this library has them; false for options of a
 * size no version has. */
static bool rip_options_in(const madrip_rip_options *in,
                           madrip_rip_options *out)
{
    madrip_rip_options_init(out);
    /* Fields added after 0.1 are copied here, if the caller has them
     * (MADRIP_HAS_FIELD()). */
    if (!madrip_sized_in(out, sizeof(*out), in, RIP_OPTIONS_FIRST))
        return false;
    if (MADRIP_HAS_FIELD(in, ctdb_parity_server))
        out->ctdb_parity_server = in->ctdb_parity_server;
    return true;
}

/* The caller's callbacks as this library has them; false for callbacks
 * of a size no version has. */
static bool rip_callbacks_in(const madrip_rip_callbacks *in,
                             madrip_rip_callbacks *out)
{
    return madrip_sized_in(out, sizeof(*out), in, RIP_CALLBACKS_FIRST);
}

/* A test writes nothing: one file for the disc, and files kept from a
 * rip before, mean nothing to it. */
static void test_options(madrip_rip_options *o)
{
    if (o->test) {
        o->single_file = false;
        o->resume = false;
    }
}

/* Secure reads' options, checked. */
static madrip_status check_secure(const madrip_rip_options *o,
                                  madrip_error *err)
{
    if (o->secure_read != MADRIP_SECURE_PARANOIA &&
        o->secure_read != MADRIP_SECURE_REREAD)
        return madrip_fail_arguments(err, __func__);
    int least = o->secure_read == MADRIP_SECURE_REREAD ? 2 : 1;
    if (o->passes != 0 && (o->passes < least || o->passes > MADRIP_PASSES_MAX))
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_PASSES,
                           N_("passes: %d to %d reads that agree, not %d"),
                           least, MADRIP_PASSES_MAX, o->passes);
    madrip_status st;
    if ((st = named_check(o->drive_options, "drive_options", err)) !=
            MADRIP_OK ||
        (st = named_check(o->format_options, "format_options", err)) !=
            MADRIP_OK ||
        (st = named_check(o->provider_options, "provider_options", err)) !=
            MADRIP_OK)
        return st;
    return MADRIP_OK;
}

/* Does the naming template name the directories by %codec% or %format%,
 * so that each format has its own?  Only before its last '/' or '\' (outside
 * quotes): in a file's name alone, the formats' files would differ but
 * share a directory, and with it the cue sheet and log. */
static bool names_format(const char *naming)
{
    const char *dirs_end = NULL;
    bool quoted = false;
    for (const char *p = naming; p && *p; p++) {
        if (*p == '\'')
            quoted = !quoted;
        else if ((*p == '/' || *p == '\\') && !quoted)
            dirs_end = p;
    }
    for (const char *p = naming; p && p < dirs_end; p++) {
        char word[8] = "";
        size_t n = 0;
        if (*p != '%')
            continue;
        while (p[1 + n] && p[1 + n] != '%' && n < sizeof(word) - 1) {
            word[n] = (char)madrip_ascii_tolower((unsigned char)p[1 + n]);
            n++;
        }
        word[n] = '\0';
        if (p[1 + n] == '%' &&
            (strcmp(word, "codec") == 0 || strcmp(word, "format") == 0))
            return true;
    }
    return false;
}

static char *join_dir(const char *a, const char *b)
{
    size_t n = strlen(a) + strlen(b) + 2;
    char *s = malloc(n);
    if (s)
        snprintf(s, n, "%s/%s", a, b);
    return s;
}

/* The formats, their options, the names and the directories. */
static madrip_status set_output_option(void *output, const char *key,
                                       const char *value, madrip_error *err)
{
    return madrip_output_set_option(output, key, value, err);
}

static madrip_status setup_outputs(madrip_rip *r, madrip_error *err)
{
    const madrip_rip_options *o = &r->o;
    const madrip_encoder_info *flac = madrip_encoder_find(r->ctx, "flac");
    const char *list = o->formats                ? o->formats
                       : flac && flac->available ? "flac"
                                                 : "wav";
    madrip_status st;
    madrip_error e;

    for (const char *p = list; p;) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char name[32];
        if (n == 0 || n >= sizeof(name) ||
            r->output_count == MADRIP_RIP_MAX_FORMATS)
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_BAD_LIST,
                               N_("\"%s\" is not a list of names"), list);
        memcpy(name, p, n);
        name[n] = '\0';
        for (size_t i = 0; i < r->output_count; i++)
            if (strcmp(madrip_output_encoder(r->outputs[i])->name, name) == 0)
                return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                                   MADRIP_E_LISTED_TWICE,
                                   N_("%s is listed twice"), name);
        if (!(r->outputs[r->output_count] =
                  madrip_output_new(r->ctx, name, &e)))
            return madrip_error_forward(err, &e);
        r->output_count++;
        if ((st = named_apply(o->format_options, name, set_output_option,
                              r->outputs[r->output_count - 1], "format_options",
                              err)) != MADRIP_OK)
            return st;
        p = end ? end + 1 : NULL; /* "wav," ends in an empty one */
    }

    if (!(r->naming = madrip_template_parse(
              o->naming ? o->naming : MADRIP_TEMPLATE_DEFAULT, &e)))
        return madrip_error_forward(err, &e);
    madrip_template *album = madrip_template_parse(
        o->album_naming ? o->album_naming : MADRIP_TEMPLATE_ALBUM_DEFAULT, &e);
    if (!album)
        return madrip_error_forward(err, &e);
    madrip_template_free(album);

    /* A test writes nothing, as standard output writes no file. */
    r->to_stdout = o->test || (o->directory && strcmp(o->directory, "-") == 0);
    if (r->to_stdout && !o->test && r->output_count > 1)
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_STDOUT_ONE,
                           N_("standard output takes one format"));

    /* One directory, or one per format, unless the names already tell
     * the formats apart.  Made when the rip starts. */
    const char *base = o->directory && !r->to_stdout ? o->directory : ".";
    bool named_by_format = names_format(o->naming);
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        const char *name = madrip_output_encoder(r->outputs[i])->name;
        r->dirs[i] = r->output_count == 1 || named_by_format
                         ? madrip_strdup(base)
                         : join_dir(base, name);
        if (!r->dirs[i])
            return madrip_fail_memory(err);
    }
    return MADRIP_OK;
}

madrip_rip *madrip_rip_new(madrip_ctx *ctx, const madrip_rip_options *caller,
                           const madrip_rip_callbacks *callbacks,
                           madrip_error *err)
{
    madrip_rip_options own;
    const madrip_rip_options *options =
        rip_options_in(caller, &own) ? &own : NULL;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    if (!ctx || !options || (callbacks && !rip_callbacks_in(callbacks, &cb))) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_rip *r = calloc(1, sizeof(*r));
    if (!r) {
        madrip_fail_memory(err);
        return NULL;
    }
    r->summary = &r->summary_storage;
    r->ctx = ctx;
    r->o = *options;
    test_options(&r->o);
    if (!copy_strings(&r->o, r->option_strings)) {
        free(r);
        madrip_fail_memory(err);
        return NULL;
    }
    r->cap_track = -1;
    r->speed_set = -1;
    r->cb = cb;
    if (options->tags) {
        if (checked_copy(options->tags, &r->option_tags, err) != MADRIP_OK) {
            madrip_rip_free(r);
            return NULL;
        }
        r->o.tags = r->option_tags;
    }
#ifndef MADRIP_HAVE_ISO9660
    if (options->data_tracks == MADRIP_DATA_DIRECTORY) {
        madrip_rip_free(r);
        madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
                    N_("%s needs %s, and this madrip was built without it"),
                    "MADRIP_DATA_DIRECTORY", "libiso9660");
        return NULL;
    }
#endif
    if (!r->o.offset_auto &&
        (r->o.offset < -MADRIP_MAX_OFFSET || r->o.offset > MADRIP_MAX_OFFSET)) {
        madrip_rip_free(r);
        madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OFFSET_RANGE,
                    N_("the read offset is -%d to %d samples, not %d"),
                    MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, options->offset);
        return NULL;
    }
    if (check_secure(&r->o, err) != MADRIP_OK ||
        setup_outputs(r, err) != MADRIP_OK) {
        madrip_rip_free(r);
        return NULL;
    }
    madrip_clear_error(err);
    return r;
}

static madrip_status check_idle(const madrip_rip *r, madrip_error *err);

madrip_status madrip_rip_set_options(madrip_rip *r,
                                     const madrip_rip_options *caller,
                                     madrip_error *err)
{
    madrip_rip_options own;
    const madrip_rip_options *options =
        rip_options_in(caller, &own) ? &own : NULL;
    if (!r || !options)
        return madrip_fail_arguments(err, __func__);
    if (check_idle(r, err) != MADRIP_OK)
        return MADRIP_ERR_STATE;
#ifndef MADRIP_HAVE_ISO9660
    if (options->data_tracks == MADRIP_DATA_DIRECTORY)
        return madrip_fail(
            err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
            N_("%s needs %s, and this madrip was built without it"),
            "MADRIP_DATA_DIRECTORY", "libiso9660");
#endif
    if (!options->offset_auto && (options->offset < -MADRIP_MAX_OFFSET ||
                                  options->offset > MADRIP_MAX_OFFSET))
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OFFSET_RANGE,
            N_("the read offset is -%d to %d samples, not %d"),
            MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, options->offset);
    madrip_status checked = check_secure(options, err);
    if (checked != MADRIP_OK)
        return checked;

    /* The new formats set up apart, so that an error leaves the session
     * as it was. */
    madrip_rip *t = calloc(1, sizeof(*t));
    if (!t)
        return madrip_fail_memory(err);
    t->ctx = r->ctx;
    t->o = *options;
    t->o.device = r->o.device; /* the drive open */
    test_options(&t->o);
    madrip_tags *tags = NULL;
    madrip_status st = MADRIP_OK;
    if (!copy_strings(&t->o, t->option_strings))
        st = madrip_fail_memory(err);
    if (st == MADRIP_OK && options->tags)
        st = checked_copy(options->tags, &tags, err);
    if (st == MADRIP_OK)
        st = setup_outputs(t, err);
    if (st != MADRIP_OK) {
        for (size_t i = 0; i < t->output_count; i++) {
            madrip_output_free(t->outputs[i]);
            free(t->dirs[i]);
        }
        madrip_template_free(t->naming);
        madrip_tags_free(tags);
        free_strings(t->option_strings);
        free(t);
        return st;
    }

    for (size_t i = 0; i < r->output_count; i++) {
        madrip_output_free(r->outputs[i]);
        free(r->dirs[i]);
        r->outputs[i] = NULL;
        r->dirs[i] = NULL;
    }
    madrip_template_free(r->naming);
    madrip_tags_free(r->option_tags);
    for (size_t i = 0; i < t->output_count; i++) {
        r->outputs[i] = t->outputs[i];
        r->dirs[i] = t->dirs[i];
    }
    r->output_count = t->output_count;
    r->to_stdout = t->to_stdout;
    r->naming = t->naming;
    free_strings(r->option_strings);
    r->o = t->o;
    memcpy(r->option_strings, t->option_strings, sizeof(r->option_strings));
    free(t);
    r->option_tags = tags;
    r->o.tags = tags;
    madrip_clear_error(err);
    return MADRIP_OK;
}

/* Free what a run made, and clear its state, for the session to run
 * again: as madrip_rip_new() left it, but for the drive's speed. */
static void reset_run(madrip_rip *r)
{
    for (int i = 0; i < r->ripped_count; i++) {
        track_read_free(&r->ripped[i].held);
        track_read_free(&r->ripped[i].base);
        secure_sectors_free(r->ripped[i].sectors);
        madrip_tags_free(r->ripped[i].tags);
        for (size_t k = 0; k < MADRIP_RIP_MAX_FORMATS; k++)
            free(r->ripped[i].paths[k]);
    }
    madrip_accuraterip_free(r->ar);
    madrip_ctdb_free(r->ctdb);
    if (r->cap)
        shift_capture_free(r->cap);
    free(r->cap);
    madrip_replaygain_free(r->rg);
    free(r->log_path);
    free(r->cover);
    if (r->image)
        madrip_writer_abort(r->image);
    for (size_t k = 0; k < MADRIP_RIP_MAX_FORMATS; k++)
        free(r->image_paths[k]);
    for (int i = 0; i < r->data_count; i++)
        free(r->data[i].paths[0]);
    madrip_tags_free(r->image_tags);

    int speed_set = r->speed_set;
    bool speed_warned = r->speed_warned;
    memset(&r->ran, 0,
           offsetof(madrip_rip, image_tags) + sizeof(r->image_tags) -
               offsetof(madrip_rip, ran));
    r->speed_set = speed_set;
    r->speed_warned = speed_warned;
    r->cap_track = -1;
}

static void rip_free_now(madrip_rip *r)
{
    reset_run(r);
    for (size_t i = 0; i < r->output_count; i++) {
        madrip_output_free(r->outputs[i]);
        free(r->dirs[i]);
    }
    for (size_t i = 0; i < r->list_count; i++)
        madrip_releases_free(r->lists[i]);
    madrip_releases_free(r->searched);
    madrip_template_free(r->naming);
    madrip_drive_close(r->drive);
    free_strings(r->option_strings);
    madrip_tags_free(r->album_edits);
    madrip_tags_free(r->option_tags);
    for (int i = 0; i <= MADRIP_MAX_TRACKS; i++)
        madrip_tags_free(r->track_edits[i]);
    free(r);
}

void madrip_rip_free(madrip_rip *r)
{
    if (!r)
        return;
    if (r->busy) {
        /* From a callback: the call under way stops, and frees it. */
        r->free_pending = true;
        madrip_flag_set(&r->cancel);
        return;
    }
    rip_free_now(r);
}

/* MADRIP_ERR_STATE if a call that calls back is under way: from its
 * callbacks a session may be cancelled, freed or read, not changed. */
static madrip_status check_idle(const madrip_rip *r, madrip_error *err)
{
    if (r && r->busy)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_BUSY,
                           N_("%s is under way: its callbacks may cancel, free "
                              "or read the session, not change it"),
                           r->busy);
    return MADRIP_OK;
}

/* Into a call that calls back, named @call. */
static madrip_status enter(madrip_rip *r, const char *call, madrip_error *err)
{
    madrip_status st = check_idle(r, err);
    if (st == MADRIP_OK && r)
        r->busy = call;
    return st;
}

/* Out of it, with @st: the session freed if a callback asked. */
static madrip_status leave(madrip_rip *r, madrip_status st, madrip_error *err)
{
    if (!r)
        return st;
    r->busy = NULL;
    if (r->free_pending) {
        rip_free_now(r);
        if (st == MADRIP_OK || st == MADRIP_ERR_CANCELLED)
            return madrip_fail_cancelled(err);
    }
    return st;
}

/* --------------------------------------------------------------------- */
/* The disc                                                               */

/* The drive's own settings, from the options' drive_options: none for a
 * drive without a name (a disc image). */
static madrip_status own_settings(const madrip_rip *r, named_drive *own,
                                  madrip_error *err)
{
    madrip_drive_info info;
    char name[64];
    memset(own, 0, sizeof(*own));
    if (madrip_drive_get_info(r->drive, &info, NULL) != MADRIP_OK ||
        !madrip_drive_info_name(&info, name, sizeof(name)))
        return MADRIP_OK;
    return named_drive_settings(r->o.drive_options, name, own, err);
}

static madrip_status rip_open_in(madrip_rip *r, madrip_error *err)
{
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (check_cancel(r, err) != MADRIP_OK)
        return MADRIP_ERR_CANCELLED;
    if (r->drive)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_ALREADY_OPEN,
                           N_("the disc is open already"));
    madrip_error e;
    if (!(r->drive = madrip_drive_open(r->ctx, r->o.device, &e)))
        return madrip_error_forward(err, &e);
    named_drive own;
    madrip_status st = own_settings(r, &own, err);
    if (st != MADRIP_OK) {
        madrip_drive_close(r->drive);
        r->drive = NULL;
        return st;
    }
    if (own.max_read) {
        if (madrip_drive_set_max_read(r->drive, own.max_read, &e) == MADRIP_OK)
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_MAX_READ,
                N_("reading at most %d sectors at a time (this drive's own "
                   "setting)"),
                madrip_drive_get_max_read(r->drive));
        else
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_MAX_READ_BAD,
                N_("this drive's own max-read: %s"), e.message);
    }
    madrip_toc_init(&r->toc);
    st = madrip_read_toc(r->drive, &r->toc, err);
    if (st != MADRIP_OK) {
        madrip_drive_close(r->drive);
        r->drive = NULL;
        return st;
    }
    for (int i = 0; i < r->toc.track_count; i++) {
        const madrip_track *t = &r->toc.tracks[i];
        if (!t->audio)
            continue;
        if (!r->first_audio)
            r->first_audio = t->number;
        r->last_audio = t->number;
        r->audio_count++;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_open(madrip_rip *r, madrip_error *err)
{
    madrip_status st = enter(r, "madrip_rip_open()", err);
    if (st != MADRIP_OK)
        return st;
    return leave(r, rip_open_in(r, err), err);
}

madrip_drive *madrip_rip_drive(const madrip_rip *r)
{
    return r ? r->drive : NULL;
}

const madrip_toc *madrip_rip_toc(const madrip_rip *r)
{
    return r && r->drive ? &r->toc : NULL;
}

/* --------------------------------------------------------------------- */
/* Metadata                                                               */

size_t madrip_rip_release_count(const madrip_rip *r)
{
    size_t n = 0;
    for (size_t i = 0; r && i < r->list_count; i++)
        n += madrip_releases_count(r->lists[i]);
    if (r && r->searched)
        n += madrip_releases_count(r->searched);
    return n;
}

const madrip_release *madrip_rip_release_at(const madrip_rip *r, size_t index)
{
    for (size_t i = 0; r && i < r->list_count; i++) {
        size_t n = madrip_releases_count(r->lists[i]);
        if (index < n)
            return madrip_releases_at(r->lists[i], index);
        index -= n;
    }
    if (r && r->searched && index < madrip_releases_count(r->searched))
        return madrip_releases_at(r->searched, index);
    return NULL;
}

/* The metadata providers asked when the options name none. */
#define DEFAULT_PROVIDERS "musicbrainz,cdtext,ctdb"

/* A provider named in the options' list, set up as for a lookup; NULL,
 * why in @err (which must not be NULL), if not. */
static madrip_status set_provider_option(void *provider, const char *key,
                                         const char *value, madrip_error *err)
{
    return madrip_provider_set_option(provider, key, value, err);
}

static madrip_provider *provider_for(madrip_rip *r, const char *name,
                                     madrip_error *err)
{
    madrip_provider *provider = madrip_provider_new(r->ctx, name, err);
    if (!provider)
        return NULL;
    /* The CTDB's metadata from the server the rip verifies with, unless
     * its own option says otherwise. */
    if (strcmp(name, "ctdb") == 0 && r->o.ctdb_server && *r->o.ctdb_server &&
        madrip_provider_set_option(provider, "server", r->o.ctdb_server, err) !=
            MADRIP_OK) {
        madrip_provider_free(provider);
        return NULL;
    }
    if (named_apply(r->o.provider_options, name, set_provider_option, provider,
                    "provider_options", err) != MADRIP_OK) {
        madrip_provider_free(provider);
        return NULL;
    }
    madrip_provider_set_cancel(provider, cancelled, r);
    return provider;
}

static madrip_status rip_search_in(madrip_rip *r, const char *artist,
                                   const char *title, size_t *found,
                                   madrip_error *err)
{
    if (found)
        *found = 0;
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (!r->drive)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__, "madrip_rip_open");
    if (check_cancel(r, err) != MADRIP_OK)
        return MADRIP_ERR_CANCELLED;
    /* The first provider of the list that can search, and is built. */
    const char *list = r->o.providers ? r->o.providers : DEFAULT_PROVIDERS;
    char name[32] = "";
    for (const char *p = list; p && !name[0];) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        if (n && n < sizeof(name)) {
            char one[32];
            memcpy(one, p, n);
            one[n] = '\0';
            const madrip_provider_info *info = madrip_provider_find(one);
            if (info && info->search && info->available)
                memcpy(name, one, n + 1);
        }
        p = end ? end + 1 : NULL;
    }
    if (!name[0])
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_CANNOT_SEARCH,
                           N_("%s cannot search; musicbrainz can"), list);

    madrip_error e;
    madrip_provider *provider = provider_for(r, name, &e);
    madrip_releases *releases = NULL;
    if (provider)
        releases = madrip_provider_search(provider, &r->toc, artist, title, &e);
    madrip_provider_free(provider);
    if (!releases)
        return madrip_error_forward(err, &e);

    /* What an earlier search found goes, and a choice among it. */
    for (size_t i = 0; r->searched && i < madrip_releases_count(r->searched);
         i++)
        if (r->release == madrip_releases_at(r->searched, i))
            r->release = NULL;
    madrip_releases_free(r->searched);
    r->searched = releases;
    if (found)
        *found = madrip_releases_count(releases);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_search(madrip_rip *r, const char *artist,
                                const char *title, size_t *found,
                                madrip_error *err)
{
    madrip_status st = enter(r, "madrip_rip_search()", err);
    if (st != MADRIP_OK)
        return st;
    return leave(r, rip_search_in(r, artist, title, found, err), err);
}

static madrip_status rip_lookup_in(madrip_rip *r, madrip_error *err)
{
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (!r->drive)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__, "madrip_rip_open");
    if (check_cancel(r, err) != MADRIP_OK)
        return MADRIP_ERR_CANCELLED;
    for (size_t i = 0; i < r->list_count; i++)
        madrip_releases_free(r->lists[i]);
    r->list_count = 0;
    r->release = NULL;
    r->musicbrainz_url[0] = '\0';
    bool musicbrainz_unknown = false;

    const char *list = r->o.providers ? r->o.providers : DEFAULT_PROVIDERS;
    if (strcmp(list, "none") == 0) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }
    for (const char *p = list; p;) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char name[32];
        if (n == 0 || n >= sizeof(name) || r->list_count == MAX_PROVIDERS)
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_BAD_LIST,
                               N_("\"%s\" is not a list of names"), list);
        memcpy(name, p, n);
        name[n] = '\0';
        p = end ? end + 1 : NULL;

        /* Left out of a list nobody chose, the ones this build lacks. */
        const madrip_provider_info *info = madrip_provider_find(name);
        if (r->o.skip_unbuilt_providers && info && !info->available)
            continue;

        madrip_error e;
        madrip_provider *provider = provider_for(r, name, &e);
        if (!provider)
            return madrip_error_forward(err, &e);

        madrip_releases *releases =
            madrip_provider_lookup(provider, r->drive, &r->toc, &e);
        madrip_provider_free(provider);
        if (!releases && e.status == MADRIP_ERR_CANCELLED)
            return madrip_error_forward(err, &e);
        if (!releases) {
            if (e.status == MADRIP_ERR_OFFLINE)
                say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_OFFLINE,
                    N_("%s: not asked, offline"), name);
            else
                say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_PROVIDER_FAILED,
                    N_("%s: %s; going on without it"), name, e.message);
            continue;
        }
        r->lists[r->list_count++] = releases;
        if (strcmp(name, "musicbrainz") == 0) {
            musicbrainz_unknown = true;
            for (size_t i = 0; i < madrip_releases_count(releases); i++)
                if (madrip_release_exact(madrip_releases_at(releases, i)))
                    musicbrainz_unknown = false;
        }
    }
    madrip_disc_ids ids;
    madrip_error ie;
    if (musicbrainz_unknown &&
        madrip_disc_ids_compute_into(&r->toc, &ids, &ie) == MADRIP_OK &&
        madrip_disc_ids_musicbrainz_url(&ids, NULL, r->musicbrainz_url,
                                        sizeof(r->musicbrainz_url)))
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_MUSICBRAINZ_UNKNOWN,
            N_("MusicBrainz does not know this disc's ID; it can be added to "
               "its release there: %s"),
            r->musicbrainz_url);

    /* The first that matched the disc ID; a close TOC alone is not
     * trusted without asking. */
    size_t total = madrip_rip_release_count(r);
    for (size_t i = 0; i < total && !r->release; i++)
        if (madrip_release_exact(madrip_rip_release_at(r, i)))
            r->release = madrip_rip_release_at(r, i);
    if (total && !r->release)
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_CLOSE_RELEASES,
            N_("no release matches the disc ID, only close ones: none is used "
               "unless one is chosen"));
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_lookup(madrip_rip *r, madrip_error *err)
{
    madrip_status st = enter(r, "madrip_rip_lookup()", err);
    if (st != MADRIP_OK)
        return st;
    return leave(r, rip_lookup_in(r, err), err);
}

madrip_status madrip_rip_choose(madrip_rip *r, size_t index, madrip_error *err)
{
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (check_idle(r, err) != MADRIP_OK)
        return MADRIP_ERR_STATE;
    if (index == SIZE_MAX) {
        r->release = NULL;
    } else {
        const madrip_release *rel = madrip_rip_release_at(r, index);
        if (!rel)
            return madrip_fail_arguments(err, __func__);
        r->release = rel;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

const char *madrip_rip_musicbrainz_url(const madrip_rip *rip)
{
    return rip && rip->musicbrainz_url[0] ? rip->musicbrainz_url : NULL;
}

const madrip_release *madrip_rip_chosen(const madrip_rip *r)
{
    return r ? r->release : NULL;
}

/* A copy of @tags, each value checked against MusicBrainz's vocabulary
 * and spelt as it spells it. */
/* A copy of @p tags, each value as madrip_vocab_check() spells it: its
 * status, whether or not @p err is given. */
static madrip_status checked_copy(const madrip_tags *tags, madrip_tags **out,
                                  madrip_error *err)
{
    *out = NULL;
    madrip_tags *copy = madrip_tags_new(NULL);
    if (!copy)
        return madrip_fail_memory(err);
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        char *spelt = malloc(strlen(value) + 1);
        madrip_status st = !spelt ? madrip_fail_memory(err)
                                  : madrip_vocab_check(key, value, spelt,
                                                       strlen(value) + 1, err);
        if (st == MADRIP_OK && !tags_add(copy, key, spelt))
            st = madrip_fail_memory(err);
        free(spelt);
        if (st != MADRIP_OK) {
            madrip_tags_free(copy);
            return st;
        }
    }
    *out = copy;
    return MADRIP_OK;
}

static madrip_status set_edits(madrip_tags **slot, const madrip_tags *tags,
                               madrip_error *err)
{
    madrip_tags *copy = NULL;
    madrip_status st = tags ? checked_copy(tags, &copy, err) : MADRIP_OK;
    if (st != MADRIP_OK)
        return st;
    madrip_tags_free(*slot);
    *slot = copy;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_set_album_tags(madrip_rip *r, const madrip_tags *tags,
                                        madrip_error *err)
{
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (check_idle(r, err) != MADRIP_OK)
        return MADRIP_ERR_STATE;
    return set_edits(&r->album_edits, tags, err);
}

madrip_status madrip_rip_set_track_tags(madrip_rip *r, int number,
                                        const madrip_tags *tags,
                                        madrip_error *err)
{
    if (!r || number < 0 || number > MADRIP_MAX_TRACKS)
        return madrip_fail_arguments(err, __func__);
    if (check_idle(r, err) != MADRIP_OK)
        return MADRIP_ERR_STATE;
    return set_edits(&r->track_edits[number], tags, err);
}

/* @edits over @tags: their values in place of its, and their keys of ""
 * taken out.  False without memory. */
static bool apply_edits(madrip_tags *tags, const madrip_tags *edits)
{
    if (!edits)
        return true;
    madrip_tags *values = madrip_tags_new(NULL);
    if (!values)
        return false;
    const char *key, *value;
    bool ok = true;
    for (size_t i = 0; ok && madrip_tags_at(edits, i, &key, &value); i++)
        ok = *value ? tags_add(values, key, value)
                    : tags_set(tags, key, NULL) || true;
    ok = ok && tags_merge(tags, values);
    madrip_tags_free(values);
    return ok;
}

/* --------------------------------------------------------------------- */
/* Tags                                                                   */

/* The tags every track gets from the disc and the options. */
static madrip_tags *track_tags(const madrip_rip *r, const madrip_track *t)
{
    madrip_tags *tags = madrip_tags_new(NULL);
    if (!tags)
        return NULL;
    char number[16], total[16];
    snprintf(number, sizeof(number), "%d", t->number);
    snprintf(total, sizeof(total), "%d", r->audio_count);
    bool ok = tags_set(tags, "TRACKNUMBER", number) &&
              tags_set(tags, "TRACKTOTAL", total);
    /* The MCN is the release's UPC/EAN barcode. */
    if (ok && r->toc.mcn[0])
        ok = tags_set(tags, "BARCODE", r->toc.mcn);
    /* The release's metadata over what the disc says... */
    if (ok && r->release) {
        ok = tags_merge(tags, madrip_release_album_tags(r->release));
        const madrip_tags *track =
            madrip_release_track_tags(r->release, t->number);
        if (ok && track)
            ok = tags_merge(tags, track);
    }
    /* ...except the ISRC, which the disc gives for this very pressing... */
    if (ok && t->isrc[0])
        ok = tags_set(tags, "ISRC", t->isrc);
    /* ...then the options'; and the caller's over everything. */
    if (ok && r->o.tags)
        ok = tags_merge(tags, r->o.tags);
    if (ok)
        ok = apply_edits(tags, r->album_edits) &&
             apply_edits(tags, r->track_edits[t->number]);
    if (!ok) {
        madrip_tags_free(tags);
        return NULL;
    }
    return tags;
}

static void update_tags(madrip_rip *r, struct ripped *t)
{
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        madrip_error err;
        if (madrip_output_update_tags(r->outputs[i], t->paths[i], t->tags,
                                      &err) != MADRIP_OK)
            say_error(r, MADRIP_LOG_WARNING, -1, &err);
    }
}

/* --------------------------------------------------------------------- */
/* AccurateRip and the read offset                                        */

/* Track @n's number as AccurateRip counts: audio tracks only, from 1. */
static int ar_number(const madrip_toc *toc, int n)
{
    int count = 0;
    for (int i = 0; i < toc->track_count && toc->tracks[i].number <= n; i++)
        count += toc->tracks[i].audio;
    return count;
}

/* The disc's AccurateRip entries, or NULL if it cannot be asked (then the
 * rip goes on unchecked). */
static madrip_status fetch_accuraterip(madrip_rip *r, madrip_error *err)
{
    madrip_error e;
    madrip_fetch_options fo = fetch_options(r, r->o.accuraterip_server);
    r->ar = madrip_accuraterip_fetch(r->ctx, &r->toc, &fo, &e);
    if (!r->ar && e.status == MADRIP_ERR_CANCELLED)
        return madrip_error_forward(err, &e);
    if (!r->ar) {
        r->offline |= e.status == MADRIP_ERR_OFFLINE;
        if (e.status == MADRIP_ERR_OFFLINE)
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_OFFLINE,
                N_("%s: not asked, offline"), "AccurateRip");
        else
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_DB_UNREACHABLE,
                N_("%s; the rip cannot be checked by it"), e.message);
    } else if (!madrip_accuraterip_count(r->ar)) {
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_DB_UNKNOWN_DISC,
            N_("%s does not know this disc yet"), "AccurateRip");
    }
    return MADRIP_OK;
}

/* The disc's CTDB entries, or NULL if it cannot be asked. */
static madrip_status fetch_ctdb(madrip_rip *r, madrip_error *err)
{
    madrip_error e;
    madrip_fetch_options fo = fetch_options(r, r->o.ctdb_server);
    r->ctdb = madrip_ctdb_fetch(r->ctx, &r->toc, &fo, &e);
    if (!r->ctdb && e.status == MADRIP_ERR_CANCELLED)
        return madrip_error_forward(err, &e);
    if (!r->ctdb) {
        r->offline |= e.status == MADRIP_ERR_OFFLINE;
        if (e.status == MADRIP_ERR_OFFLINE)
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_OFFLINE,
                N_("%s: not asked, offline"), "CTDB");
        else
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_DB_UNREACHABLE,
                N_("%s; the rip cannot be checked by it"), e.message);
    } else if (!madrip_ctdb_count(r->ctdb)) {
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_DB_UNKNOWN_DISC,
            N_("%s does not know this disc yet"), "CTDB");
    }
    return MADRIP_OK;
}

/* A track's checksums, with the window the CTDB's CRC covers. */
static void checksum_start(const madrip_rip *r, int n, uint64_t frames,
                           madrip_checksum *c)
{
    madrip_checksum_init(c, frames, n == r->first_audio, n == r->last_audio);
    if (n) {
        uint64_t skip_start, skip_end;
        madrip_ctdb_track_window(&r->toc, ar_number(&r->toc, n), &skip_start,
                                 &skip_end);
        madrip_checksum_set_ctdb(c, skip_start, skip_end);
    }
}

/* The read offset: the one given; 0 for images; otherwise the drive's in
 * AccurateRip's list, or found from this disc, or 0. */
static madrip_status resolve_offset(madrip_rip *r, madrip_error *err)
{
    r->offset = 0;
    r->offset_from = MADRIP_RIP_OFFSET_FROM_NONE;
    snprintf(r->offset_source, sizeof(r->offset_source),
             "unknown, so 0: AccurateRip cannot match");
    if (!r->o.offset_auto) {
        r->offset = r->o.offset;
        r->offset_from = MADRIP_RIP_OFFSET_FROM_GIVEN;
        snprintf(r->offset_source, sizeof(r->offset_source), "given");
        return MADRIP_OK;
    }
    if (madrip_drive_is_image(r->drive)) {
        r->offset_from = MADRIP_RIP_OFFSET_FROM_IMAGE;
        snprintf(r->offset_source, sizeof(r->offset_source),
                 "a disc image needs none");
        return MADRIP_OK;
    }

    madrip_error e;
    madrip_drive_info info;
    bool found = false;
    uint32_t submissions = 0;
    bool known = madrip_drive_get_info(r->drive, &info, &e) == MADRIP_OK;
    /* The drive's own, as the caller keeps it. */
    named_drive own;
    madrip_status own_st = own_settings(r, &own, err);
    if (own_st != MADRIP_OK)
        return own_st;
    if (own.has_offset) {
        r->offset = own.offset;
        r->offset_from = MADRIP_RIP_OFFSET_FROM_DRIVE;
        snprintf(r->offset_source, sizeof(r->offset_source),
                 "this drive's own setting");
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_OFFSET_DRIVE,
            N_("read offset %+d samples (this drive's own setting)"),
            r->offset);
        return MADRIP_OK;
    }
    if (known) {
        madrip_fetch_options fo = fetch_options(r, r->o.accuraterip_server);
        madrip_status st = madrip_offset_lookup(r->ctx, &info, &fo, &found,
                                                &r->offset, &submissions, &e);
        if (st == MADRIP_ERR_CANCELLED)
            return madrip_error_forward(err, &e);
        if (st == MADRIP_ERR_OFFLINE)
            say(r, MADRIP_LOG_WARNING, -1, NULL, MADRIP_M_OFFSET_OFFLINE,
                N_("read offset: AccurateRip's list of drives not asked, "
                   "offline"));
        else if (st != MADRIP_OK)
            say_error(r, MADRIP_LOG_WARNING, -1, &e);
    }
    if (found) {
        r->offset_from = MADRIP_RIP_OFFSET_FROM_LIST;
        snprintf(r->offset_source, sizeof(r->offset_source),
                 "AccurateRip's list of drives, %u submissions", submissions);
        say_n(
            r, MADRIP_LOG_INFO, -1, MADRIP_M_OFFSET_ACCURATERIP, submissions,
            NN_("read offset %+d samples (AccurateRip's list, %u submission)",
                "read offset %+d samples (AccurateRip's list, %u submissions)"),
            r->offset, submissions);
        return MADRIP_OK;
    }
    r->offset = 0;

    if (r->ar && madrip_accuraterip_count(r->ar)) {
        madrip_offset_candidate c[4];
        size_t n = 0;
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.cancel = cancelled;
        ro.cancel_data = r;
        ro.paranoia = r->o.paranoia;
        ro.max_retries = r->o.max_retries;
        madrip_status st =
            madrip_offset_detect(r->drive, &r->toc, r->ar, &ro, c, 4, &n, &e);
        if (st == MADRIP_ERR_CANCELLED)
            return madrip_error_forward(err, &e);
        if (st != MADRIP_OK) {
            say_error(r, MADRIP_LOG_WARNING, -1, &e);
        } else if (n && c[0].tracks >= 2) {
            r->offset = c[0].offset;
            r->offset_from = n > 1 && c[1].tracks == c[0].tracks
                                 ? MADRIP_RIP_OFFSET_FROM_DISC_UNSURE
                                 : MADRIP_RIP_OFFSET_FROM_DISC;
            snprintf(r->offset_source, sizeof(r->offset_source),
                     "found from this disc: %d tracks agree", c[0].tracks);
            say_n(r, MADRIP_LOG_INFO, -1, MADRIP_M_OFFSET_FOUND,
                  (unsigned long)c[0].tracks,
                  NN_("read offset %+d samples (found from this disc: %d track "
                      "agrees)",
                      "read offset %+d samples (found from this disc: %d "
                      "tracks agree)"),
                  r->offset, c[0].tracks);
            if (n > 1 && c[1].tracks == c[0].tracks) {
                char others[256] = "";
                size_t len = 0;
                for (size_t i = 1; i < n && len < sizeof(others); i++) {
                    int w = snprintf(others + len, sizeof(others) - len,
                                     "%s%+d (%d tracks, confidence %d)",
                                     i > 1 ? ", " : "", (int)c[i].offset,
                                     c[i].tracks, c[i].confidence);
                    if (w < 0)
                        break;
                    len += (size_t)w;
                }
                say(r, MADRIP_LOG_WARNING, -1, NULL, MADRIP_M_OFFSET_OTHERS,
                    N_("other pressings give other offsets too: %s; another "
                       "disc tells them apart"),
                    others);
            }
            return MADRIP_OK;
        }
    }
    say(r, MADRIP_LOG_WARNING, -1, NULL, MADRIP_M_OFFSET_UNKNOWN,
        N_("the drive's read offset is unknown, so the rip uses 0 and "
           "AccurateRip will not match: give it, or rip a disc AccurateRip "
           "knows to find it"));
    return MADRIP_OK;
}

/* --------------------------------------------------------------------- */
/* Cover art                                                              */

/* The release's front cover, embedded in every format that can have one;
 * the rip goes on without it if it cannot be had. */
static madrip_status fetch_cover(madrip_rip *r, madrip_error *err)
{
    snprintf(r->cover_note, sizeof(r->cover_note), "%s",
             !r->o.cover_art ? "off"
             : !r->release   ? "none: no release"
                             : "none for this release");
    if (!r->o.cover_art || !r->release)
        return MADRIP_OK;
    madrip_error e;
    size_t size = 0;
    madrip_fetch_options fo = fetch_options(r, r->o.cover_art_server);
    madrip_status st = madrip_cover_art_fetch(
        r->ctx, r->release, r->o.cover_size, &fo, &r->cover, &size, &e);
    if (st == MADRIP_ERR_CANCELLED)
        return madrip_error_forward(err, &e);
    if (st != MADRIP_OK) {
        if (e.status == MADRIP_ERR_OFFLINE)
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_OFFLINE,
                N_("%s: not asked, offline"), "Cover Art Archive");
        else
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_PROVIDER_FAILED,
                N_("%s: %s; going on without it"), "Cover Art Archive",
                e.message);
        snprintf(r->cover_note, sizeof(r->cover_note), "could not be had");
        return MADRIP_OK;
    }
    if (!r->cover)
        return MADRIP_OK;
    if (!madrip_picture_probe(r->cover, size, &r->cover_picture)) {
        say(r, MADRIP_LOG_WARNING, -1, NULL, MADRIP_M_COVER_NOT_IMAGE,
            N_("cover art: not a JPEG or PNG image; going on without it"));
        free(r->cover);
        r->cover = NULL;
        snprintf(r->cover_note, sizeof(r->cover_note),
                 "not a JPEG or PNG image");
        return MADRIP_OK;
    }
    const madrip_picture *p = &r->cover_picture;
    bool png = strcmp(p->mime, "image/png") == 0;
    bool saved = r->o.cover_file && *r->o.cover_file && !r->to_stdout;
    snprintf(r->cover_note, sizeof(r->cover_note),
             "%dx%d %s, from the Cover Art Archive", p->width, p->height,
             png ? "PNG" : "JPEG");
    say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_COVER,
        N_("cover art: %dx%d %s, from the Cover Art Archive"), p->width,
        p->height, png ? "PNG" : "JPEG");
    /* And where it goes, for the log. */
    size_t len = strlen(r->cover_note);
    snprintf(r->cover_note + len, sizeof(r->cover_note) - len, "; %s%s%s%s",
             r->o.cover_embed ? "embedded" : "not embedded",
             saved ? ", saved as " : ", not saved",
             saved ? r->o.cover_file : "",
             saved ? (png ? ".png" : ".jpg") : "");
    for (size_t i = 0; i < r->output_count && r->o.cover_embed; i++) {
        madrip_status s = madrip_output_set_picture(r->outputs[i], p, err);
        if (s != MADRIP_OK)
            return s;
    }
    return MADRIP_OK;
}

/* The front cover beside the rip, in @dir: only where there is none yet
 * (a whole rip's, or one put there), unless overwrite. */
static madrip_status save_cover(madrip_rip *r, const char *dir, bool partial,
                                madrip_error *err)
{
    if (!r->cover || !r->o.cover_file || !*r->o.cover_file)
        return MADRIP_OK;
    const char *ext =
        strcmp(r->cover_picture.mime, "image/png") == 0 ? "png" : "jpg";
    size_t n = strlen(dir) + strlen(r->o.cover_file) + 8;
    char *path = malloc(n);
    if (!path)
        return madrip_fail_memory(err);
    snprintf(path, n, "%s/%s.%s", dir, r->o.cover_file, ext);
    /* One there already (a rip's of some of the tracks, or the user's
     * own) is kept, unless overwrite. */
    FILE *there = partial || !r->o.overwrite ? madrip_fopen(path, "rb") : NULL;
    if (there) {
        fclose(there);
        if (!partial)
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_FILE_KEPT,
                N_("%s is there already: kept"), path);
        free(path);
        return MADRIP_OK;
    }
    FILE *f = madrip_fopen(path, "wb");
    if (!f) {
        madrip_status st =
            madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                             N_("%s: cannot create"), path);
        free(path);
        return st;
    }
    bool ok =
        fwrite(r->cover, 1, r->cover_picture.size, f) == r->cover_picture.size;
    if (fclose(f) != 0)
        ok = false;
    madrip_status st =
        ok ? MADRIP_OK
           : madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    free(path);
    return st;
}

/* --------------------------------------------------------------------- */
/* A track                                                                */

struct progress {
    madrip_rip *r;
    int track;
    /* A track's reads (a plain one, then paranoia's) each have their share
     * of its progress, and, with @encode, writing its files the last one:
     * pass @passes. */
    int pass, passes;
    bool encode;
};

static void status_tell(madrip_rip *r, int64_t done, bool force);

static void on_progress(void *opaque, int64_t done, int64_t total)
{
    const struct progress *p = opaque;
    const madrip_rip *r = p->r;
    int shares = (p->passes > 1 ? p->passes : 1) + (p->encode ? 1 : 0);
    if (r->cb.progress)
        r->cb.progress(r->cb.callback_data, p->track, p->pass * total + done,
                       shares * total);
    madrip_rip *w = p->r;
    if (w->cb.status && p->track == w->status.track) {
        /* Of the step under way: its read, or writing its files. */
        w->status.track_done = done;
        w->status.track_total = total;
        /* Reading: @done of the read under way's sectors. */
        bool reading = w->status_read_count && w->status_read_count == total;
        status_tell(w, reading ? done : 0, false);
    }
}

/* --------------------------------------------------------------------- */
/* How the rip is going (madrip_rip_callbacks.status)                     */

/* Its reads in sectors, their phase and counts: from @chosen, the tracks
 * madrip_rip_run() rips, whose first reads are counted from the start;
 * every other read adds to the total as it begins. */
static void status_start(madrip_rip *r, const bool *chosen)
{
    memset(&r->status, 0, sizeof(r->status));
    r->status.size = sizeof(r->status);
    memset(r->status_seen, 0, sizeof(r->status_seen));
    for (int i = 0; i < r->toc.track_count; i++) {
        const madrip_track *t = &r->toc.tracks[i];
        if (chosen[t->number] && t->audio)
            r->status.sectors_total += t->length;
    }
    r->status_live = NULL;
    r->status_read_count = 0;
    r->status_budget = 0;
    r->status_began = r->status_told = r->speed_since = madrip_monotonic_ms();
    r->speed_sectors = 0;
}

static const struct ripped *ripped_of(const madrip_rip *r, int n)
{
    for (int i = r->ripped_count - 1; i >= 0; i--)
        if (r->ripped[i].pub.number == n)
            return &r->ripped[i];
    return NULL;
}

/* Tell it: now, or with @force, or 200 ms since last told. */
static void status_tell(madrip_rip *r, int64_t done, bool force)
{
    if (!r->cb.status)
        return;
    int64_t now = madrip_monotonic_ms();
    madrip_rip_status *s = &r->status;
    int64_t sectors = s->sectors_done + done;
    if (s->phase == MADRIP_RIP_WRITING || s->phase == MADRIP_RIP_REPAIRING)
        s->speed = 0;
    else if (now - r->speed_since >= 1000) {
        s->speed = (double)(sectors - r->speed_sectors) * 1000.0 /
                   (double)(now - r->speed_since) / MADRIP_SECTORS_PER_SECOND;
        r->speed_since = now;
        r->speed_sectors = sectors;
    }
    if (!force && now - r->status_told < 200)
        return;
    r->status_told = now;
    madrip_rip_status out = *s;
    out.sectors_done = sectors;
    out.elapsed_ms = now - r->status_began;
    int n = s->track >= 0 && s->track <= MADRIP_MAX_TRACKS ? s->track : 0;
    madrip_read_stats seen = r->status_seen[n];
    if (r->status_live) {
        seen.c2_sectors += r->status_live->c2_sectors;
        seen.read_errors += r->status_live->read_errors;
        seen.fixups += r->status_live->fixups;
        seen.skips += r->status_live->skips;
    }
    out.c2_sectors = seen.c2_sectors;
    out.read_errors = seen.read_errors;
    out.fixups = seen.fixups;
    out.skips = seen.skips;
    const struct ripped *d = ripped_of(r, s->track);
    if (d) {
        out.sectors_differed =
            d->sectors ? secure_sectors_differed(d->sectors) : 0;
        out.sectors_reread = d->pub.sectors_reread;
    }
    r->cb.status(r->cb.callback_data, &out);
}

/* A read of @count sectors begins, of track @n, its stats @live;
 * @planned if its sectors are in the total already. */
static void status_read(madrip_rip *r, int n, madrip_rip_phase phase, int round,
                        bool paranoia, int64_t count, bool planned,
                        const madrip_read_stats *live)
{
    madrip_rip_status *s = &r->status;
    if (!planned) {
        /* Out of what was expected, as far as it goes. */
        int64_t expected = count < r->status_budget ? count : r->status_budget;
        r->status_budget -= expected;
        s->sectors_total += count - expected;
    }
    /* After a pause (a seek, writing files), the speed afresh. */
    if (s->phase != phase || s->track != n) {
        r->speed_since = madrip_monotonic_ms();
        r->speed_sectors = s->sectors_done;
    }
    s->track = n;
    s->phase = phase;
    s->round = round;
    s->paranoia = paranoia;
    /* Of the read beginning: its sectors known now, before the first. */
    s->track_done = 0;
    s->track_total = count;
    r->status_read_count = count;
    r->status_live = live;
    status_tell(r, 0, true);
}

/* @sectors of reads to come, counted in the total now: so that it does
 * not grow by each as it begins. */
static void status_expect(madrip_rip *r, int64_t sectors)
{
    r->status.sectors_total += sectors;
    r->status_budget += sectors;
}

/* Track @d, to be read again after the disc's first pass: as few reads
 * of it as there may be, expected. */
static void status_expect_more(madrip_rip *r, const struct ripped *d,
                               const madrip_track *t)
{
    int more =
        secure_passes(r->o.secure_read, r->o.passes) - (int)d->pub.read_count;
    if (more > 0)
        status_expect(r, (int64_t)more * t->length);
}

/* Every read done: what was expected and not read, out of the total;
 * the last of it told. */
static void status_reads_done(madrip_rip *r)
{
    r->status.sectors_total -= r->status_budget;
    r->status_budget = 0;
    status_tell(r, 0, true);
}

/* The read under way is over: its sectors done, its stats the track's. */
static void status_read_end(madrip_rip *r)
{
    madrip_rip_status *s = &r->status;
    int n = s->track >= 0 && s->track <= MADRIP_MAX_TRACKS ? s->track : 0;
    if (r->status_live) {
        madrip_read_stats *seen = &r->status_seen[n];
        seen->c2_sectors += r->status_live->c2_sectors;
        seen->read_errors += r->status_live->read_errors;
        seen->fixups += r->status_live->fixups;
        seen->skips += r->status_live->skips;
    }
    s->sectors_done += r->status_read_count;
    r->status_read_count = 0;
    r->status_live = NULL;
}

/* Track @n's files written, or the rip repaired: no read under way. */
static void status_phase(madrip_rip *r, int n, madrip_rip_phase phase)
{
    madrip_rip_status *s = &r->status;
    s->track = n;
    s->phase = phase;
    s->round = 0;
    s->paranoia = false;
    s->track_done = 0;
    s->track_total = 0;
    r->status_read_count = 0;
    r->status_live = NULL;
    status_tell(r, 0, true);
}

/* cancelled(), for a callback given a struct progress. */
static bool progress_cancelled(void *opaque)
{
    const struct progress *p = opaque;
    return cancelled(p->r);
}

static bool verifies_by(const madrip_rip *r, madrip_verify_method m)
{
    for (size_t i = 0; i < r->o.verify_count; i++)
        if (r->o.verify[i] == m)
            return true;
    return false;
}

/* Whether a database the rip verifies by could be asked: its entries had,
 * the disc among them or not; not when it was offline or unreachable. */
static bool databases_had(const madrip_rip *r)
{
    return (verifies_by(r, MADRIP_VERIFY_ACCURATERIP) && r->ar) ||
           (verifies_by(r, MADRIP_VERIFY_CTDB) && r->ctdb);
}

/* Read without sectors skipped. */
static bool track_exact(const madrip_rip_track *d)
{
    if (d->is_data)
        return d->data->edc_errors == 0;
    return d->stats->skips == 0 && !d->secure_unresolved;
}

/* Set what @d came to from the rest of it: before the caller is told of
 * it, and again whenever it changes (a repair). */
static void settle_track(madrip_rip_track *d)
{
    d->exact = track_exact(d);
    if (!d->exact)
        d->result = MADRIP_TRACK_INEXACT;
    else if (d->verified)
        d->result = MADRIP_TRACK_VERIFIED;
    else if (d->contradicted)
        d->result = MADRIP_TRACK_CONTRADICTED;
    else
        d->result = MADRIP_TRACK_UNVERIFIED;
}

/* Keeps the last @size frames of what it is given, or the first. */
struct frames_keep {
    uint32_t *out;
    size_t size, seen;
    bool last;
};

static madrip_status keep_frames(void *opaque, const int16_t *s, size_t frames,
                                 madrip_error *err)
{
    (void)err;
    struct frames_keep *k = opaque;
    for (size_t i = 0; i < frames; i++, k->seen++) {
        uint32_t w = (uint32_t)(uint16_t)s[2 * i] |
                     (uint32_t)(uint16_t)s[2 * i + 1] << 16;
        if (k->last) {
            memmove(k->out, k->out + 1, (k->size - 1) * sizeof(*k->out));
            k->out[k->size - 1] = w;
        } else if (k->seen < k->size) {
            k->out[k->seen] = w;
        }
    }
    return MADRIP_OK;
}

/* The samples just before and after track @n, from the disc, for the
 * shifted checksums: what is not audio, or does not read, left out. */
static void read_neighbours(madrip_rip *r, const madrip_track *t)
{
    shift_capture *c = r->cap;
    enum { AROUND = 6 }; /* sectors: more than SHIFT_RANGE + 1 frames */
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.cancel = cancelled;
    ro.cancel_data = r;
    ro.paranoia = r->o.paranoia;
    ro.max_retries = r->o.max_retries;
    ro.offset = r->offset;
    madrip_error e;
    const madrip_track *prev = NULL, *next = NULL;
    for (int i = 0; i < r->toc.track_count; i++)
        if (&r->toc.tracks[i] == t) {
            prev = i ? &r->toc.tracks[i - 1] : NULL;
            next = i + 1 < r->toc.track_count ? &r->toc.tracks[i + 1] : NULL;
        }
    if (!c->has_before && prev && prev->audio && t->start >= AROUND) {
        struct frames_keep k = {c->before, SHIFT_RANGE + 1, 0, true};
        ro.sink = keep_frames;
        ro.sink_data = &k;
        c->has_before = madrip_read_audio(r->drive, t->start - AROUND, AROUND,
                                          &ro, NULL, &e) == MADRIP_OK;
    }
    int32_t end = t->start + t->length;
    if (!c->has_after && next && next->audio &&
        end + AROUND <= r->toc.leadout) {
        struct frames_keep k = {c->after, SHIFT_RANGE + 1, 0, false};
        ro.sink = keep_frames;
        ro.sink_data = &k;
        c->has_after = madrip_read_audio(r->drive, end, AROUND, &ro, NULL,
                                         &e) == MADRIP_OK;
    }
}

/* Track @n's samples kept as it was read, and its neighbours', for its
 * checksums shifted; or NULL. */
static const shift_capture *captured(madrip_rip *r, int n,
                                     const madrip_track *t)
{
    if (r->cap_track != n || r->cap->pos < r->cap->frames)
        return NULL;
    read_neighbours(r, t);
    return r->cap;
}

/* AccurateRip's rips, by v2 too, where its pressings' sector 450 and
 * the CTDB's rips say they are: the track's read, r->checking, taken
 * again from its start. */
static void ar_v2_shifted(madrip_rip *r, const shift_capture *cap, int nth,
                          const struct ripped *d, shift_result *found)
{
    struct track_read *tr = r->checking;
    shift_ar_pass pass;
    if (!tr || !tr->f ||
        !shift_ar_pass_init(&pass, cap, r->ar, nth, r->ctdb,
                            d->sums.ctdb_crc32))
        return;
    enum { CHUNK = 4096 };
    int16_t *buf = malloc(CHUNK * 4);
    long at = ftell(tr->f);
    bool ok =
        buf && at >= 0 && fflush(tr->f) == 0 && fseek(tr->f, 0, SEEK_SET) == 0;
    for (uint64_t left = cap->frames; ok && left;) {
        size_t want = left < CHUNK ? (size_t)left : CHUNK;
        ok = fread(buf, 4, want, tr->f) == want;
        if (ok)
            shift_ar_pass_sink(&pass, buf, want, NULL);
        left -= want;
    }
    free(buf);
    if (at >= 0)
        fseek(tr->f, at, SEEK_SET);
    if (ok)
        shift_ar_pass_result(&pass, r->ar, nth, found);
}

/* AccurateRip knows the track otherwise: its rips of another pressing,
 * shifted. */
static bool other_pressing(madrip_rip *r, int n, const madrip_track *t,
                           struct ripped *d)
{
    madrip_rip_track *pub = &d->pub;
    const shift_capture *cap = captured(r, n, t);
    if (!cap)
        return false;
    shift_result found;
    int nth = ar_number(&r->toc, n);
    shift_search_ar(cap, d->sums.accuraterip_v1, r->ar, nth, &found);
    if (!found.found)
        ar_v2_shifted(r, cap, nth, d, &found);
    if (!found.found)
        return false;
    pub->shifted = true;
    pub->shift = found.shift;
    pub->shift_confidence = found.confidence;
    pub->shift_total = found.total;
    return true;
}

/* "8x", "fastest", or @unset for -1. */
static void speed_name(int speed, const char *unset, char *out, size_t size)
{
    if (speed == -1)
        snprintf(out, size, "%s", unset);
    else if (speed == MADRIP_SPEED_MAX)
        snprintf(out, size, "fastest");
    else
        snprintf(out, size, "%dx", speed);
}

static madrip_paranoia paranoia_level(const madrip_rip *r)
{
    if (r->o.paranoia != MADRIP_PARANOIA_AUTO)
        return r->o.paranoia;
    return madrip_drive_is_image(r->drive) ? MADRIP_PARANOIA_OFF
                                           : MADRIP_PARANOIA_FULL;
}

/* Each of the methods in turn, until one vouches for the track. */
static madrip_status verify_track(madrip_rip *r, int n, const madrip_track *t,
                                  struct ripped *d, madrip_error *err)
{
    madrip_rip_track *pub = &d->pub;
    (void)err;
    for (size_t i = 0; i < r->o.verify_count && !pub->verified; i++) {
        madrip_verify_method m = r->o.verify[i];
        bool ok = false;
        /* Neither database has what is before track 1. */
        if (m == MADRIP_VERIFY_ACCURATERIP && n && r->ar &&
            madrip_accuraterip_count(r->ar)) {
            madrip_ar_verify_into(r->ar, ar_number(&r->toc, n), &d->sums,
                                  &d->ar);
            pub->ar_checked = true;
            if (d->ar.silent && !d->ar.accurate) {
                r->silent++;
            } else {
                r->checked++;
                r->accurate += d->ar.accurate;
            }
            ok = d->ar.accurate;
            if (!ok && d->ar.in_database && !d->ar.silent)
                ok = other_pressing(r, n, t, d);
            pub->contradicted |= !ok && d->ar.in_database && !d->ar.silent;
        } else if (m == MADRIP_VERIFY_CTDB && n && r->ctdb &&
                   madrip_ctdb_count(r->ctdb)) {
            shift_ctdb_verify(captured(r, n, t), r->ctdb, ar_number(&r->toc, n),
                              d->sums.ctdb_crc32, &d->ctdb);
            pub->ctdb_checked = true;
            r->ctdb_checked++;
            r->ctdb_accurate += d->ctdb.accurate;
            ok = d->ctdb.accurate;
            pub->contradicted |= !ok && d->ctdb.in_database;
        }
        if (ok) {
            pub->contradicted = false;
            pub->verified = true;
            pub->verified_by = m;
            r->verified++;
            r->verified_by[m]++;
        }
    }
    if (r->o.verify_count && !pub->verified) {
        r->unverified++;
        r->contradicted += pub->contradicted;
        if (pub->contradicted)
            say(r, MADRIP_LOG_WARNING, n, NULL, MADRIP_M_TRACK_MISMATCH,
                N_("track %d is not verified: a database knows it, and none of "
                   "its rips matches"),
                n);
        else
            (databases_had(r)
                 ? say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_TRACK_UNKNOWN,
                       N_("track %d is not verified: no database knows it"), n)
             : r->offline
                 ? say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_TRACK_OFFLINE,
                       N_("track %d is not verified: no database asked, "
                          "offline"),
                       n)
                 : say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_TRACK_UNASKED,
                       N_("track %d is not verified: no database could be "
                          "asked"),
                       n));
    }
    return MADRIP_OK;
}

/* Add to @tags, a copy for naming only, the disc's MusicBrainz disc ID:
 * templates may use it (%musicbrainz_discid%), and the defaults do for a
 * disc no database knows, so that two such discs are not named alike.
 * It is not written to the files.  False if memory ran out. */
static bool add_naming_tags(const madrip_rip *r, madrip_tags *tags)
{
    madrip_disc_ids ids;
    madrip_error e;
    if (madrip_tags_get(tags, "MUSICBRAINZ_DISCID") ||
        madrip_disc_ids_compute_into(&r->toc, &ids, &e) != MADRIP_OK)
        return true;
    return tags_set(tags, "MUSICBRAINZ_DISCID", ids.musicbrainz);
}

/* Format @i's file for a track tagged @tags, from the naming template. */
static madrip_status track_path(const madrip_rip *r, size_t i,
                                const madrip_tags *tags, char **path,
                                madrip_error *err)
{
    *path = NULL;
    if (r->to_stdout) {
        if (!(*path = madrip_strdup("-")))
            return madrip_fail_memory(err);
        return MADRIP_OK;
    }
    /* For the name only: %codec% (foobar2000's) and %format%
     * (cyanrip's), "FLAC" or "MP3". */
    const madrip_encoder_info *enc = madrip_output_encoder(r->outputs[i]);
    char codec[16];
    size_t k = 0;
    for (; enc->name[k] && k < sizeof(codec) - 1; k++)
        codec[k] = (char)madrip_ascii_toupper((unsigned char)enc->name[k]);
    codec[k] = '\0';
    madrip_tags *naming_tags = madrip_tags_copy(tags, NULL);
    if (!naming_tags || !tags_set(naming_tags, "CODEC", codec) ||
        !tags_set(naming_tags, "FORMAT", codec) ||
        !add_naming_tags(r, naming_tags)) {
        madrip_tags_free(naming_tags);
        return madrip_fail_memory(err);
    }
    char *name = NULL;
    madrip_status st = madrip_template_path(r->naming, naming_tags, &name, err);
    madrip_tags_free(naming_tags);
    if (st != MADRIP_OK)
        return st;
    size_t n = strlen(r->dirs[i]) + strlen(name) + strlen(enc->extension) + 3;
    if ((*path = malloc(n)))
        snprintf(*path, n, "%s/%s.%s", r->dirs[i], name, enc->extension);
    free(name);
    return *path ? MADRIP_OK : madrip_fail_memory(err);
}

/* Each format's file for track @n, made from the naming template. */
static madrip_status track_paths(madrip_rip *r, struct ripped *done,
                                 madrip_error *err)
{
    for (size_t i = 0; i < r->output_count; i++) {
        madrip_status st = track_path(r, i, done->tags, &done->paths[i], err);
        if (st != MADRIP_OK)
            return st;
        if (!r->to_stdout &&
            (st = madrip_path_make_parents(done->paths[i], err)) != MADRIP_OK)
            return st;
    }
    return MADRIP_OK;
}

/* Rip track @n of the TOC, or with @n 0 the audio before track 1's
 * INDEX 01 (@t then describes it: sectors 0 on).  *@silent says whether
 * it was digital silence; for track 0 that is not kept. */
/* A read's temporary file: the track's first file's name, its number
 * (".07"), and this, then 1 (the disc's first pass) or 2 (a secure read).
 * The number keeps the reads held for the disc's one file apart. */
#define READ_SUFFIX ".madrip-read"
/* One that has not changed for this long is a rip's that was stopped
 * (a read writes as it goes, and the encoding after takes seconds). */
#define STALE_SECONDS 600

struct sweep {
    madrip_rip *r;
    const char *dir;
    int removed;
};

static void sweep_one(void *opaque, const char *name)
{
    struct sweep *w = opaque;
    size_t n = strlen(name), sl = sizeof(READ_SUFFIX) - 1;
    if (n <= sl + 1 || strncmp(name + n - sl - 1, READ_SUFFIX, sl) != 0 ||
        (name[n - 1] != '1' && name[n - 1] != '2'))
        return;
    size_t len = strlen(w->dir) + n + 2;
    char *path = malloc(len);
    if (!path)
        return;
    snprintf(path, len, "%s/%s", w->dir, name);
    int64_t age;
    if (madrip_file_age(path, &age) && age >= STALE_SECONDS &&
        madrip_remove(path) == 0)
        w->removed++;
    free(path);
}

/* Reads left behind by a rip that was stopped (killed, or crashed):
 * @beside's own, and any old one in its directory. */
static void remove_stale_reads(madrip_rip *r, const char *beside, int n)
{
    size_t len = strlen(beside) + sizeof(READ_SUFFIX) + 8;
    char *path = malloc(len);
    if (!path)
        return;
    int removed = 0;
    for (int i = 1; i <= 2; i++) {
        snprintf(path, len, "%s.%02d" READ_SUFFIX "%d", beside, n, i);
        FILE *f = madrip_fopen(path, "rb");
        if (f) {
            fclose(f);
            removed += madrip_remove(path) == 0;
        }
    }
    /* Its directory: up to the last separator. */
    size_t cut = 0;
    for (size_t i = 0; beside[i]; i++)
        if (beside[i] == '/' || beside[i] == '\\')
            cut = i;
    memcpy(path, beside, cut);
    path[cut] = '\0';
    struct sweep w = {r, cut ? path : ".", 0};
    madrip_dir_each(w.dir, sweep_one, &w);
    removed += w.removed;
    if (removed)
        say_n(r, MADRIP_LOG_INFO, -1, MADRIP_M_READS_REMOVED,
              (unsigned long)removed,
              NN_("%d read left behind by a rip that was stopped removed",
                  "%d reads left behind by a rip that was stopped removed"),
              removed);
    free(path);
}

static void track_read_free(struct track_read *tr)
{
    if (tr->f)
        fclose(tr->f);
    if (tr->path)
        madrip_remove(tr->path);
    free(tr->path);
    memset(tr, 0, sizeof(*tr));
}

/* Into a track's temporary file: pass it the track_read. */
static madrip_status file_sink(void *opaque, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    struct track_read *tr = opaque;
    if (fwrite(samples, 4, frames, tr->f) != frames)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), tr->path);
    return MADRIP_OK;
}

/* What a track's temporary reads are named after: its first file; for
 * standard output, "madrip-track"; for a test, "madrip-test" in its
 * directory.  NULL if out of memory. */
static char *reads_beside(const madrip_rip *r, const struct ripped *done)
{
    if (r->o.test)
        return join_dir(r->o.directory && *r->o.directory ? r->o.directory
                                                          : ".",
                        "madrip-test");
    return madrip_strdup(r->to_stdout || !done->paths[0] ? "madrip-track"
                                                         : done->paths[0]);
}

/* Each sector of a read of track sectors from @first, as it comes: its
 * CRC32, and whether C2 flagged it, to the track's secure_sectors
 * (re-read).  The read's audio is kept where it is not the base's
 * (@base) or the first pass's (@keep false). */
struct sector_tap {
    secure_sectors *s;
    int32_t next; /* the track's sector the next is */
    bool base, keep;
    /* The C2 flags of the physical sectors from the one under @first;
     * a sector of the track lies over two when the offset is not whole
     * sectors (@shift). */
    unsigned char *map;
    int32_t map_count;
    bool shift;
    int32_t from; /* the track's sector the map's first is under */
    int16_t buf[MADRIP_SECTOR_BYTES / 2];
    size_t fill; /* frames in buf */
    bool failed; /* out of memory */
};

static madrip_status sector_tap_sink(void *opaque, const int16_t *samples,
                                     size_t frames, madrip_error *err)
{
    struct sector_tap *tap = opaque;
    while (frames) {
        size_t take = MADRIP_FRAMES_PER_SECTOR - tap->fill;
        if (take > frames)
            take = frames;
        memcpy(tap->buf + tap->fill * 2, samples, take * 4);
        tap->fill += take;
        samples += take * 2;
        frames -= take;
        if (tap->fill < MADRIP_FRAMES_PER_SECTOR)
            break;
        tap->fill = 0;
        int32_t j = tap->next - tap->from;
        bool flagged = tap->map && j >= 0 && j < tap->map_count &&
                       (tap->map[j] || (tap->shift && j + 1 < tap->map_count &&
                                        tap->map[j + 1]));
        uint32_t crc = madrip_crc32(0, tap->buf, MADRIP_SECTOR_BYTES);
        const int16_t *audio =
            tap->keep && !tap->base &&
                    secure_sectors_wants(tap->s, tap->next, crc)
                ? tap->buf
                : NULL;
        if (!secure_sectors_add(tap->s, tap->next, crc, flagged, audio,
                                tap->base)) {
            tap->failed = true;
            return madrip_fail_memory(err);
        }
        tap->next++;
    }
    return MADRIP_OK;
}

/* Set @tap up for a read of track @t's sectors [@first, @first +
 * @length), its C2 map marked by the drive as it reads.  False if out
 * of memory. */
static bool sector_tap_start(madrip_rip *r, struct sector_tap *tap,
                             secure_sectors *s, const madrip_track *t,
                             int32_t first, int32_t length, bool base,
                             bool keep)
{
    memset(tap, 0, sizeof(*tap));
    tap->s = s;
    tap->next = tap->from = first;
    tap->base = base;
    tap->keep = keep;
    int64_t frame =
        (int64_t)(t->start + first) * MADRIP_FRAMES_PER_SECTOR + r->offset;
    int64_t sector = frame >= 0 ? frame / MADRIP_FRAMES_PER_SECTOR
                                : -((-frame + MADRIP_FRAMES_PER_SECTOR - 1) /
                                    MADRIP_FRAMES_PER_SECTOR);
    tap->shift = frame != sector * MADRIP_FRAMES_PER_SECTOR;
    tap->map_count = length + 1;
    if (!(tap->map = calloc((size_t)tap->map_count, 1)))
        return false;
    madrip_drive_c2_map(r->drive, tap->map, sector, tap->map_count);
    return true;
}

static void sector_tap_end(madrip_rip *r, struct sector_tap *tap)
{
    madrip_drive_c2_map(r->drive, NULL, 0, 0);
    free(tap->map);
    tap->map = NULL;
}

/* The sinks every read of track @n's audio goes to: its checksums, and
 * for other pressings the samples at its ends. */
static madrip_status track_sinks(madrip_rip *r, int n, uint64_t frames,
                                 madrip_checksum *checksum, madrip_tee *tee,
                                 madrip_error *err)
{
    checksum_start(r, n, frames, checksum);
    madrip_tee_init(tee);
    madrip_tee_add(tee, madrip_checksum_sink, checksum);
    /* For other pressings: the samples at its ends, kept. */
    r->cap_track = -1;
    if (n && (verifies_by(r, MADRIP_VERIFY_ACCURATERIP) ||
              verifies_by(r, MADRIP_VERIFY_CTDB))) {
        if (!r->cap && !(r->cap = calloc(1, sizeof(*r->cap))))
            return madrip_fail_memory(err);
        shift_capture_free(r->cap);
        uint64_t skip_start, skip_end;
        madrip_ctdb_track_window(&r->toc, ar_number(&r->toc, n), &skip_start,
                                 &skip_end);
        if (shift_capture_init(r->cap, frames, n == r->first_audio,
                               n == r->last_audio, skip_start,
                               skip_end) != MADRIP_OK)
            return madrip_fail_memory(err);
        r->cap_track = n;
        madrip_tee_add(tee, shift_capture_sink, r->cap);
    }
    return MADRIP_OK;
}

/* Read track @n (paranoia @level) to a temporary file beside its first
 * file; each sector to @tap too, unless NULL. */
static madrip_status read_once(madrip_rip *r, int n, const madrip_track *t,
                               const struct ripped *done, uint64_t frames,
                               int level, int which, struct progress *progress,
                               struct track_read *tr, struct sector_tap *tap,
                               madrip_error *err)
{
    char *beside = reads_beside(r, done);
    size_t len = beside ? strlen(beside) + sizeof(READ_SUFFIX) + 8 : 0;
    if (!beside || !(tr->path = malloc(len))) {
        free(beside);
        return madrip_fail_memory(err);
    }
    snprintf(tr->path, len, "%s.%02d" READ_SUFFIX "%d", beside, n, which);
    free(beside);
    if (!(tr->f = madrip_fopen(tr->path, "w+b")))
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                N_("%s: cannot create"), tr->path);

    madrip_checksum checksum;
    madrip_tee tee;
    madrip_status st = track_sinks(r, n, frames, &checksum, &tee, err);
    if (st != MADRIP_OK)
        return st;
    madrip_tee_add(&tee, file_sink, tr);
    if (tap)
        madrip_tee_add(&tee, sector_tap_sink, tap);

    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.cancel = cancelled;
    ro.cancel_data = r;
    ro.paranoia = level;
    ro.max_retries = r->o.max_retries;
    ro.sink = madrip_tee_sink;
    ro.sink_data = &tee;
    ro.progress = on_progress;
    ro.progress_data = progress;
    madrip_read_stats_init(&tr->stats);
    ro.offset = r->offset;
    /* A plain read: with C2 pointers, where the drive gives them. */
    ro.c2 = level == MADRIP_PARANOIA_OFF;
    /* The speed asked for these reads, if it is not the drive's now; with
     * the speed left as it is but paranoia's set, the fastest once
     * paranoia's has been. */
    int speed = level != MADRIP_PARANOIA_OFF && r->o.paranoia_speed != -1
                    ? r->o.paranoia_speed
                    : r->o.speed;
    if (speed == -1 && r->speed_set != -1)
        speed = MADRIP_SPEED_MAX;
    if (speed != -1 && speed != r->speed_set &&
        !madrip_drive_is_image(r->drive)) {
        madrip_error se;
        if (madrip_drive_set_speed(r->drive, speed, &se) != MADRIP_OK &&
            !r->speed_warned) {
            say(r, MADRIP_LOG_WARNING, -1, &se, MADRIP_M_SPEED_FAILED,
                N_("%s; reading at the drive's own speed"), se.message);
            r->speed_warned = true;
        }
        r->speed_set = speed;
    }
    madrip_error e;
    /* A track's first read was counted in from the start, but for what
     * is before track 1. */
    int before = (int)done->pub.read_count;
    status_read(r, n, before ? MADRIP_RIP_REREADING : MADRIP_RIP_READING,
                before, level != MADRIP_PARANOIA_OFF, t->length,
                !before && n > 0, &tr->stats);
    int64_t began = madrip_monotonic_ms();
    st =
        n ? madrip_read_track_into(r->drive, &r->toc, n, &ro, &tr->stats, &e)
          : madrip_read_audio_into(r->drive, 0, t->length, &ro, &tr->stats, &e);
    tr->seconds = (double)(madrip_monotonic_ms() - began) / 1000.0;
    status_read_end(r);
    if (st != MADRIP_OK)
        return madrip_wrap(err, &e, N_("track %d"), n);
    madrip_checksum_result(&checksum, &tr->sums);
    return MADRIP_OK;
}

/* A database asked knows the disc: a plain read of a track can be
 * checked by it. */
static bool databases_know(const madrip_rip *r)
{
    return (verifies_by(r, MADRIP_VERIFY_ACCURATERIP) && r->ar &&
            madrip_accuraterip_count(r->ar)) ||
           (verifies_by(r, MADRIP_VERIFY_CTDB) && r->ctdb &&
            madrip_ctdb_count(r->ctdb));
}

/* Whether a database asked vouches for @sums: AccurateRip's or the
 * CTDB's rips, shifted ones included.  Nothing counted. */
static bool databases_vouch(madrip_rip *r, int n, const madrip_track *t,
                            const madrip_checksums *sums)
{
    /* A track of its own, for other_pressing() to fill in. */
    struct ripped *tmp = calloc(1, sizeof(*tmp));
    if (!tmp)
        return false;
    wire_track(tmp);
    tmp->sums = *sums;
    bool vouched = false;
    int nth = ar_number(&r->toc, n);
    for (size_t i = 0; i < r->o.verify_count; i++) {
        madrip_verify_method m = r->o.verify[i];
        if (m == MADRIP_VERIFY_ACCURATERIP && r->ar &&
            madrip_accuraterip_count(r->ar)) {
            madrip_ar_verify_into(r->ar, nth, sums, &tmp->ar);
            vouched =
                tmp->ar.accurate || (tmp->ar.in_database && !tmp->ar.silent &&
                                     other_pressing(r, n, t, tmp));
        } else if (m == MADRIP_VERIFY_CTDB && r->ctdb &&
                   madrip_ctdb_count(r->ctdb)) {
            shift_ctdb_verify(captured(r, n, t), r->ctdb, nth, sums->ctdb_crc32,
                              &tmp->ctdb);
            vouched = tmp->ctdb.accurate;
        }
        if (vouched)
            break;
    }
    free(tmp);
    return vouched;
}

/* databases_vouch() for a read, its samples there to take again. */
static bool vouch_read(madrip_rip *r, int n, const madrip_track *t,
                       struct track_read *tr)
{
    r->checking = tr;
    bool vouched = databases_vouch(r, n, t, &tr->sums);
    r->checking = NULL;
    return vouched;
}

/* With resume: track @n's files, all there already, kept if the first
 * lossless one holds the track's audio, as the databases' rips have it.
 * Its checksums then to @done.  Nothing kept for a track to be
 * de-emphasised, whose files' audio is not the disc's. */
static bool keep_files(madrip_rip *r, int n, const madrip_track *t,
                       struct ripped *done, uint64_t frames)
{
    if (!r->o.resume || r->image || r->to_stdout || n == 0 ||
        !databases_know(r) || t->preemphasis ||
        r->o.deemphasis == MADRIP_RIP_DEEMPHASIS_FORCE)
        return false;
    int lossless = -1;
    for (size_t i = 0; i < r->output_count; i++) {
        int64_t age;
        if (!done->paths[i] || !madrip_file_age(done->paths[i], &age))
            return false;
        if (lossless < 0 && madrip_output_encoder(r->outputs[i])->lossless)
            lossless = (int)i;
    }
    if (lossless < 0)
        return false;
    struct cue_file cf;
    memset(&cf, 0, sizeof(cf));
    cf.path = done->paths[lossless];
    snprintf(cf.type, sizeof(cf.type), "%s",
             strcmp(madrip_output_encoder(r->outputs[lossless])->name, "pcm") ==
                     0
                 ? "BINARY"
                 : "WAVE");
    cf.has_audio = true;
    madrip_error e;
    madrip_checksum c;
    checksum_start(r, n, frames, &c);
    if (ripfiles_probe(r->ctx, &cf, &e) != MADRIP_OK || cf.frames != frames ||
        ripfiles_read_file(&cf, madrip_checksum_sink, &c, &e) != MADRIP_OK)
        return false;
    madrip_checksums sums;
    madrip_checksum_result(&c, &sums);
    r->cap_track = -1; /* no other pressing's: only the databases' own */
    if (!databases_vouch(r, n, t, &sums))
        return false;
    done->sums = sums;
    done->kept_from = lossless;
    return true;
}

/* A kept track: its ReplayGain from its file, its tags written again,
 * checked as a read track is. */
static madrip_status finish_kept(madrip_rip *r, int n, const madrip_track *t,
                                 struct ripped *done, struct progress *p,
                                 madrip_error *err)
{
    madrip_rip_track *pub = &done->pub;
    pub->kept = true;
    madrip_status st = MADRIP_OK;
    if (r->rg) {
        struct cue_file cf;
        memset(&cf, 0, sizeof(cf));
        cf.path = done->paths[done->kept_from];
        snprintf(
            cf.type, sizeof(cf.type), "%s",
            strcmp(madrip_output_encoder(r->outputs[done->kept_from])->name,
                   "pcm") == 0
                ? "BINARY"
                : "WAVE");
        cf.has_audio = true;
        if ((st = madrip_replaygain_start_track(r->rg, err)) != MADRIP_OK ||
            (st = ripfiles_probe(r->ctx, &cf, err)) != MADRIP_OK ||
            (st = ripfiles_read_file(&cf, madrip_replaygain_sink, r->rg,
                                     err)) != MADRIP_OK ||
            (st = madrip_replaygain_end_track(r->rg, &done->gain, err)) !=
                MADRIP_OK)
            return st;
        if ((st = madrip_gain_to_tags(&done->gain, false, r->o.true_peak,
                                      done->tags, err)) != MADRIP_OK)
            return st;
    }
    update_tags(r, done);
    /* Its first read, counted in from the start, not needed. */
    if (n > 0)
        r->status.sectors_done += t->length;
    status_phase(r, n, MADRIP_RIP_WRITING);
    p->pass = p->passes;
    on_progress(p, t->length, t->length);
    if (cancelled(r))
        return madrip_fail_cancelled(err);
    if ((st = verify_track(r, n, t, done, err)) != MADRIP_OK)
        return st;
    say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_TRACK_KEPT,
        N_("track %d: kept from the rip before: its files are there, their "
           "audio as the databases' rips"),
        n);
    settle_track(pub);
    if (r->cb.track_done)
        r->cb.track_done(r->cb.callback_data, pub);
    return MADRIP_OK;
}

static void record_read(madrip_rip *r, struct ripped *done,
                        const madrip_track *t, const struct track_read *tr,
                        bool paranoia);
static void secure_tally(struct ripped *d);
static madrip_status track_ready(madrip_rip *r, struct ripped *done,
                                 const madrip_track *t, bool *silent,
                                 madrip_error *err);
static madrip_status write_track(madrip_rip *r, struct ripped *done,
                                 const madrip_track *t, struct track_read *use,
                                 bool *silent, madrip_error *err);

static madrip_status rip_audio(madrip_rip *r, int n, const madrip_track *t,
                               bool *silent, madrip_error *err)
{
    struct ripped *done = &r->ripped[r->ripped_count];
    madrip_rip_track *pub = &done->pub;
    memset(done, 0, sizeof(*done));
    wire_track(done);
    pub->number = n;
    if (!(done->tags = track_tags(r, t)))
        return madrip_fail_memory(err);
    if (n == 0 && !madrip_tags_get(done->tags, "TITLE") &&
        !tags_set(done->tags, "TITLE", "Hidden track"))
        return madrip_fail_memory(err);
    r->ripped_count++; /* from here on, madrip_rip_free() frees it */

    madrip_status st = MADRIP_OK;
    if (r->image) {
        /* Into the disc's one file. */
        for (size_t i = 0; i < r->output_count && st == MADRIP_OK; i++)
            if (!(done->paths[i] = madrip_strdup(r->image_paths[i])))
                st = madrip_fail_memory(err);
    } else {
        st = track_paths(r, done, err);
    }
    if (st != MADRIP_OK)
        return st;
    pub->path_count = r->output_count;

    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    *silent = false;
    /* The first pass's read: plain (re-read; or plain first, a track the
     * databases know, which their rips check), or paranoia's. */
    bool reread = n && r->o.secure_read == MADRIP_SECURE_REREAD;
    bool plain = n && (reread || (r->o.plain_first &&
                                  paranoia_level(r) != MADRIP_PARANOIA_OFF &&
                                  databases_know(r)));
    struct progress progress = {r, n, 0, 1, true};
    if (keep_files(r, n, t, done, frames)) {
        *silent = done->sums.silent;
        return finish_kept(r, n, t, done, &progress, err);
    }
    struct track_read first = {0};
    char *beside = reads_beside(r, done);
    if (!beside)
        return madrip_fail_memory(err);
    remove_stale_reads(r, beside, n);
    free(beside);
    /* Re-read: each sector's CRC32 and C2 flag kept, should it be read
     * again. */
    struct sector_tap tap;
    if (reread) {
        int passes = secure_passes(r->o.secure_read, r->o.passes);
        if (!(done->sectors = secure_sectors_new(t->length, passes)) ||
            !sector_tap_start(r, &tap, done->sectors, t, 0, t->length, false,
                              false))
            return madrip_fail_memory(err);
    }
    st = read_once(r, n, t, done, frames,
                   plain ? MADRIP_PARANOIA_OFF : r->o.paranoia, 1, &progress,
                   &first, reread ? &tap : NULL, err);
    if (reread)
        sector_tap_end(r, &tap);
    if (st != MADRIP_OK) {
        track_read_free(&first);
        return st;
    }
    record_read(r, done, t, &first, !plain);
    bool vouched = false;
    if (plain) {
        pub->plain = true;
        /* C2 pointers say errors occurred, whatever else does; none say
         * nothing, and the databases must vouch. */
        pub->plain_c2_sectors = first.stats.c2_sectors;
        bool flagged = first.stats.c2_sectors > 0;
        vouched = !flagged && databases_know(r) && vouch_read(r, n, t, &first);
        if (!vouched) {
            pub->plain_failed = true;
            pub->plain_crc32 = first.sums.crc32;
        }
        if (flagged)
            say_n(r, MADRIP_LOG_INFO, n, MADRIP_M_C2_REREAD,
                  (unsigned long)first.stats.c2_sectors,
                  NN_("track %d: the drive's C2 pointers flag %d sector of its "
                      "plain read: read again after the disc's first pass",
                      "track %d: the drive's C2 pointers flag %d sectors of "
                      "its plain read: read again after the disc's first pass"),
                  n, first.stats.c2_sectors);
        else if (!vouched && databases_know(r))
            say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_PLAIN_MISMATCH,
                N_("track %d: its plain read is not as the databases' rips: "
                   "read again after the disc's first pass"),
                n);
    }
    if (!vouched && reread) {
        /* Its sectors' CRC32s alone kept: read again after the disc. */
        pub->by_sectors = true;
        done->pending = true;
        status_expect_more(r, done, t);
        track_read_free(&first);
        return MADRIP_OK;
    }
    secure_sectors_free(done->sectors);
    done->sectors = NULL;
    if (!vouched && n) {
        secure_step step =
            secure_next(done->reads, (int)pub->read_count, r->o.secure_read,
                        secure_passes(r->o.secure_read, r->o.passes));
        if (step != SECURE_DONE) {
            /* Its CRC32 alone kept: read again after the disc. */
            done->pending = true;
            done->step = step;
            status_expect_more(r, done, t);
            track_read_free(&first);
            return MADRIP_OK;
        }
    }
    secure_tally(done);
    done->held = first;
    return track_ready(r, done, t, silent, err);
}

/* A read of @t to its tally: its CRC32, how, and the sectors read. */
static void record_read(madrip_rip *r, struct ripped *done,
                        const madrip_track *t, const struct track_read *tr,
                        bool paranoia)
{
    madrip_rip_track *pub = &done->pub;
    if (pub->read_count < MADRIP_RIP_MAX_READS) {
        madrip_rip_track_read *x = &done->reads[pub->read_count++];
        x->size = sizeof(*x);
        x->crc32 = tr->sums.crc32;
        x->paranoia = paranoia;
        x->c2_sectors = paranoia ? 0 : tr->stats.c2_sectors;
    }
    r->clock += t->length;
    done->last_clock = r->clock;
}

/* The kept read, the last: how many agree with it, and whether any
 * did not. */
static void secure_tally(struct ripped *d)
{
    madrip_rip_track *pub = &d->pub;
    if (!pub->read_count)
        return;
    uint32_t kept = d->reads[pub->read_count - 1].crc32;
    pub->agreeing = secure_agreeing(d->reads, (int)pub->read_count, kept);
    pub->reads_differed = false;
    for (size_t i = 0; i < pub->read_count; i++)
        if (secure_counts(&d->reads[i]) && d->reads[i].crc32 != kept)
            pub->reads_differed = true;
}

/* Track @done's read, @held, to be written: now, or for the disc's one
 * file once the tracks before it are, in their order. */
static madrip_status track_ready(madrip_rip *r, struct ripped *done,
                                 const madrip_track *t, bool *silent,
                                 madrip_error *err)
{
    if (!r->image)
        return write_track(r, done, t, &done->held, silent, err);
    done->ready = true;
    while (r->image_next < r->ripped_count && r->ripped[r->image_next].ready) {
        struct ripped *d = &r->ripped[r->image_next++];
        d->ready = false;
        bool s;
        madrip_status st = write_track(
            r, d, madrip_toc_track(&r->toc, d->pub.number), &d->held, &s, err);
        if (st != MADRIP_OK)
            return st;
    }
    return MADRIP_OK;
}

static madrip_status discard(void *opaque, const int16_t *samples,
                             size_t frames, madrip_error *err)
{
    (void)opaque;
    (void)samples;
    (void)frames;
    (void)err;
    return MADRIP_OK;
}

/* Other audio, @length sectors from @start, read and let go, for the
 * drive's cache to let go of what it read before. */
static void read_spacer(madrip_rip *r, int n, int32_t start, int32_t length)
{
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.cancel = cancelled;
    ro.cancel_data = r;
    ro.paranoia = MADRIP_PARANOIA_OFF;
    ro.max_retries = r->o.max_retries;
    ro.offset = r->offset;
    ro.sink = discard;
    madrip_error e;
    if (madrip_read_audio(r->drive, start, length, &ro, NULL, &e) == MADRIP_OK)
        r->clock += length;
    else
        say(r, MADRIP_LOG_WARNING, n, &e, MADRIP_M_SPACER_FAILED,
            N_("track %d: other audio, read to space its reads: %s"), n,
            e.message);
}

/* Before track @t's sectors from @first are read again: other audio
 * read since its last read, a minute of it at least; and the drive
 * checked not to answer from its cache.  How long drives keep what they
 * read differs, and changes: one, measured, kept a sector through 4096
 * sectors read elsewhere once, and let it go within 512 another time.
 * So a read of the sector just before them (the first, at the track's
 * start) is timed: answered without a seek, it was the cache's, and
 * more other audio is read, and the next sector before tried. */
static void space_reads(madrip_rip *r, struct ripped *d, const madrip_track *t,
                        int32_t first)
{
    /* A disc image has no cache. */
    if (madrip_drive_is_image(r->drive))
        return;
    madrip_rip_track *pub = &d->pub;
    int n = pub->number;
    int64_t since = r->clock - d->last_clock;
    int32_t start, length;
    if (secure_spacer(&r->toc, n,
                      since > SECURE_SPACING ? SECURE_SPACING : (int32_t)since,
                      &start, &length))
        read_spacer(r, n, start, length);
    if (r->clock - d->last_clock < SECURE_SPACING)
        pub->secure_cache_risk = true;
    int64_t frame =
        (int64_t)(t->start + first) * MADRIP_FRAMES_PER_SECTOR + r->offset;
    int64_t lsn = (frame >= 0 ? frame : frame - MADRIP_FRAMES_PER_SECTOR + 1) /
                      MADRIP_FRAMES_PER_SECTOR -
                  1;
    if (lsn < t->start)
        lsn = t->start;
    for (int tries = 0; tries < 3; tries++) {
        int ms;
        if (cancelled(r) ||
            !madrip_drive_timed_read(r->drive, (int32_t)lsn, &ms) ||
            ms >= SECURE_CACHE_MS)
            return;
        pub->cache_hits++;
        if (!secure_spacer(&r->toc, n, 0, &start, &length))
            break;
        read_spacer(r, n, start, length);
        if (lsn > t->start)
            lsn--;
    }
    pub->secure_cache_risk = true;
}

/* Track @n's sectors [@first, @first + @count) read (paranoia @level)
 * to @sink. */
static madrip_status read_part(madrip_rip *r, int n, int32_t first,
                               int32_t count, int level, madrip_pcm_sink sink,
                               void *opaque, madrip_read_stats *stats,
                               madrip_error *err)
{
    struct progress progress = {r, n, 0, 1, true};
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.cancel = cancelled;
    ro.cancel_data = r;
    ro.paranoia = level;
    ro.max_retries = r->o.max_retries;
    ro.offset = r->offset;
    ro.sink = sink;
    ro.sink_data = opaque;
    ro.progress = on_progress;
    ro.progress_data = &progress;
    ro.c2 = level == MADRIP_PARANOIA_OFF;
    /* Re-read's rounds of sectors: after its second read, whole, round 1. */
    const struct ripped *d = ripped_of(r, n);
    status_read(r, n, MADRIP_RIP_REREADING, d ? d->pub.sector_rounds + 2 : 2,
                level != MADRIP_PARANOIA_OFF, count, false, stats);
    madrip_error e;
    madrip_status st = madrip_read_track_part(r->drive, &r->toc, n, first,
                                              count, &ro, stats, &e);
    status_read_end(r);
    if (st != MADRIP_OK)
        return madrip_wrap(err, &e, N_("track %d"), n);
    return MADRIP_OK;
}

/* Paranoia's read of sectors, written over the base's, from @at. */
struct patch {
    FILE *f;
    const char *path;
    int64_t at; /* bytes */
};

static madrip_status patch_sink(void *opaque, const int16_t *samples,
                                size_t frames, madrip_error *err)
{
    struct patch *p = opaque;
    if (madrip_fseek64(p->f, p->at, SEEK_SET) != 0 ||
        fwrite(samples, 4, frames, p->f) != frames)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), p->path);
    p->at += (int64_t)frames * 4;
    return MADRIP_OK;
}

/* The base's file, read again for its checksums (and what other
 * pressings need), as it now is. */
static madrip_status rescan(madrip_rip *r, int n, const madrip_track *t,
                            struct track_read *tr, madrip_error *err)
{
    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    madrip_checksum checksum;
    madrip_tee tee;
    madrip_status st = track_sinks(r, n, frames, &checksum, &tee, err);
    if (st != MADRIP_OK)
        return st;
    enum { CHUNK = 4096 };
    int16_t *buf = malloc(CHUNK * 4);
    if (!buf)
        return madrip_fail_memory(err);
    if (fflush(tr->f) != 0 || fseek(tr->f, 0, SEEK_SET) != 0)
        st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_READ,
                         N_("%s: cannot read"), tr->path);
    for (uint64_t left = frames; st == MADRIP_OK && left;) {
        size_t want = left < CHUNK ? (size_t)left : CHUNK;
        if (fread(buf, 4, want, tr->f) != want)
            st = madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_DAMAGED,
                             N_("%s: cut short or damaged"), tr->path);
        else
            st = madrip_tee_sink(&tee, buf, want, err);
        left -= want;
    }
    free(buf);
    if (st == MADRIP_OK)
        madrip_checksum_result(&checksum, &tr->sums);
    return st;
}

/* All of @s's ranges in @state, merged across @gap: freed by the caller;
 * NULL with *@count 0 if none, or out of memory (*@count -1). */
static secure_range *ranges_of(const secure_sectors *s,
                               secure_sector_state state, int32_t gap,
                               size_t *count)
{
    size_t n = secure_sectors_ranges(s, state, gap, NULL, 0);
    secure_range *out = n ? malloc(n * sizeof(*out)) : NULL;
    *count = out ? secure_sectors_ranges(s, state, gap, out, n) : 0;
    if (n && !out)
        *count = (size_t)-1;
    return out;
}

/* Sectors this close are read in one go: fewer seeks. */
#define REREAD_GAP 64

_Static_assert(SECURE_SHIFT_RANGE == SHIFT_RANGE, "shifts searched alike");

/* secure_first_read_shift()'s window of the kept audio: from the base,
 * the track's file. */
static bool kept_frames(void *opaque, int64_t frame, int32_t frames,
                        uint32_t *out)
{
    FILE *f = opaque;
    return madrip_fseek64(f, frame * 4, SEEK_SET) == 0 &&
           fread(out, 4, (size_t)frames, f) == (size_t)frames;
}

/* One round of re-read for track @d: its second read, whole, to its
 * file (the base); or its sectors whose reads have not agreed yet.
 * Once none is left, those that never agreed are read with paranoia,
 * and the sectors that settled otherwise than the base read them are
 * written over it (*@finished). */
static madrip_status reread_round(madrip_rip *r, struct ripped *d,
                                  const madrip_track *t, bool *finished,
                                  madrip_error *err)
{
    *finished = false;
    madrip_rip_track *pub = &d->pub;
    int n = pub->number;
    secure_sectors *s = d->sectors;
    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    madrip_status st = MADRIP_OK;
    struct sector_tap tap;
    if (!d->base.f) {
        space_reads(r, d, t, 0);
        if (cancelled(r))
            return madrip_fail_cancelled(err);
        if (!sector_tap_start(r, &tap, s, t, 0, t->length, true, false))
            return madrip_fail_memory(err);
        struct progress progress = {r, n, 0, 1, true};
        st = read_once(r, n, t, d, frames, MADRIP_PARANOIA_OFF, 2, &progress,
                       &d->base, &tap, err);
        sector_tap_end(r, &tap);
        if (st != MADRIP_OK)
            return st;
        record_read(r, d, t, &d->base, false);
    } else if (secure_sectors_count(s, SECTOR_OPEN)) {
        size_t count;
        secure_range *ranges = ranges_of(s, SECTOR_OPEN, REREAD_GAP, &count);
        if (count == (size_t)-1)
            return madrip_fail_memory(err);
        for (size_t k = 0; k < count && st == MADRIP_OK; k++) {
            space_reads(r, d, t, ranges[k].first);
            if (cancelled(r)) {
                st = madrip_fail_cancelled(err);
                break;
            }
            if (!sector_tap_start(r, &tap, s, t, ranges[k].first,
                                  ranges[k].count, false, true)) {
                st = madrip_fail_memory(err);
                break;
            }
            madrip_read_stats stats;
            madrip_read_stats_init(&stats);
            st = read_part(r, n, ranges[k].first, ranges[k].count,
                           MADRIP_PARANOIA_OFF, sector_tap_sink, &tap, &stats,
                           err);
            sector_tap_end(r, &tap);
            r->clock += ranges[k].count;
            pub->sectors_reread += ranges[k].count;
        }
        free(ranges);
        if (st != MADRIP_OK)
            return st;
        d->last_clock = r->clock;
        pub->sector_rounds++;
    }
    if (secure_sectors_count(s, SECTOR_OPEN))
        return MADRIP_OK;

    /* Done reading plainly: paranoia for the sectors that never agreed,
     * over the base's; then what settled otherwise. */
    size_t count;
    secure_range *ranges = ranges_of(s, SECTOR_EXHAUSTED, 0, &count);
    if (count == (size_t)-1)
        return madrip_fail_memory(err);
    if (count)
        (paranoia_level(r) == MADRIP_PARANOIA_OFF
             ? say_n(r, MADRIP_LOG_INFO, n, MADRIP_M_EXHAUSTED_PLAIN,
                     (unsigned long)(int)secure_sectors_count(s,
                                                              SECTOR_EXHAUSTED),
                     NN_("track %d: %d sector was not read alike often enough: "
                         "read once more, plainly (paranoia is off)",
                         "track %d: %d sectors were not read alike often "
                         "enough: read once more, plainly (paranoia is off)"),
                     n, (int)secure_sectors_count(s, SECTOR_EXHAUSTED))
             : say_n(r, MADRIP_LOG_INFO, n, MADRIP_M_EXHAUSTED_PARANOIA,
                     (unsigned long)(int)secure_sectors_count(s,
                                                              SECTOR_EXHAUSTED),
                     NN_("track %d: %d sector was not read alike often enough: "
                         "read with paranoia",
                         "track %d: %d sectors were not read alike often "
                         "enough: read with paranoia"),
                     n, (int)secure_sectors_count(s, SECTOR_EXHAUSTED)));
    for (size_t k = 0; k < count && st == MADRIP_OK; k++) {
        struct patch p = {d->base.f, d->base.path,
                          (int64_t)ranges[k].first * MADRIP_SECTOR_BYTES};
        madrip_read_stats stats;
        madrip_read_stats_init(&stats);
        st = read_part(r, n, ranges[k].first, ranges[k].count, r->o.paranoia,
                       patch_sink, &p, &stats, err);
        r->clock += ranges[k].count;
        pub->sectors_paranoia += ranges[k].count;
        d->base.stats.read_errors += stats.read_errors;
        d->base.stats.skips += stats.skips;
        d->base.stats.fixups += stats.fixups;
        d->base.stats.drift += stats.drift;
        d->base.stats.cache_errors += stats.cache_errors;
    }
    free(ranges);
    if (st != MADRIP_OK)
        return st;
    bool changed = count > 0;
    for (int32_t i = 0; i < t->length && st == MADRIP_OK; i++) {
        const int16_t *a = secure_sectors_audio(s, i);
        if (!a)
            continue;
        changed = true;
        if (madrip_fseek64(d->base.f, (int64_t)i * MADRIP_SECTOR_BYTES,
                           SEEK_SET) != 0 ||
            fwrite(a, 1, MADRIP_SECTOR_BYTES, d->base.f) != MADRIP_SECTOR_BYTES)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), d->base.path);
    }
    if (st == MADRIP_OK && changed)
        st = rescan(r, n, t, &d->base, err);
    pub->sectors_differed = secure_sectors_differed(s);
    if (st == MADRIP_OK)
        pub->first_read_shift =
            secure_first_read_shift(s, kept_frames, d->base.f);
    secure_sectors_free(s);
    d->sectors = NULL;
    *finished = st == MADRIP_OK;
    return st;
}

/* Re-read's tally and what it says, for track @d, its rounds done. */
static void reread_done(madrip_rip *r, struct ripped *d)
{
    madrip_rip_track *pub = &d->pub;
    int n = pub->number;
    int passes = secure_passes(r->o.secure_read, r->o.passes);
    pub->agreeing = passes;
    pub->reads_differed = pub->sectors_differed > 0;
    pub->secure_fallback = pub->sectors_paranoia > 0;
    if (!pub->sectors_differed)
        say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_READ_SAME,
            N_("track %d: read the same %d times (CRC32 %08X)"), n, passes,
            d->base.sums.crc32);
    else {
        if (pub->first_read_shift)
            say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_FIRST_READ_SHIFT,
                N_("track %d: its first read was %+d samples off the reads "
                   "kept"),
                n, pub->first_read_shift);
        if (pub->sectors_paranoia)
            say_n(r, MADRIP_LOG_WARNING, n, MADRIP_M_DIFFERED_PARANOIA,
                  (unsigned long)pub->sectors_differed,
                  NN_("track %d: %d sector read differently: %d read again, "
                      "until %d reads agreed, but for those read once more "
                      "(CRC32 %08X kept)",
                      "track %d: %d sectors read differently: %d read again, "
                      "until %d reads agreed, but for those read once more "
                      "(CRC32 %08X kept)"),
                  n, pub->sectors_differed, pub->sectors_reread, passes,
                  d->base.sums.crc32);
        else
            say_n(r, MADRIP_LOG_INFO, n, MADRIP_M_DIFFERED,
                  (unsigned long)pub->sectors_differed,
                  NN_("track %d: %d sector read differently: %d read again, "
                      "until %d reads agreed (CRC32 %08X kept)",
                      "track %d: %d sectors read differently: %d read again, "
                      "until %d reads agreed (CRC32 %08X kept)"),
                  n, pub->sectors_differed, pub->sectors_reread, passes,
                  d->base.sums.crc32);
    }
}

/* Secure reads: each track no database vouched for in the disc's first
 * pass read again, round after round over them all, until enough of its
 * reads agree (secure.h).  Between two reads of a track, other audio is
 * read, a minute of it at least, for the drive's cache to have let go of
 * the first. */
static madrip_status secure_reads(madrip_rip *r, madrip_error *err)
{
    int pending = 0;
    for (int i = 0; i < r->ripped_count; i++)
        pending += r->ripped[i].pending;
    if (!pending)
        return MADRIP_OK;
    bool reread = r->o.secure_read == MADRIP_SECURE_REREAD;
    int passes = secure_passes(r->o.secure_read, r->o.passes);
    if (reread)
        say_n(r, MADRIP_LOG_INFO, -1, MADRIP_M_SECURE_PLAIN,
              (unsigned long)pending,
              NN_("%d track no database vouched for: read again plainly, "
                  "until %d of the reads agree",
                  "%d tracks no database vouched for: read again plainly, "
                  "until %d of the reads agree"),
              pending, passes);
    else
        say_n(r, MADRIP_LOG_INFO, -1, MADRIP_M_SECURE_PARANOIA,
              (unsigned long)pending,
              NN_("%d track no database vouched for: read again with "
                  "paranoia, until %d of the reads agree",
                  "%d tracks no database vouched for: read again with "
                  "paranoia, until %d of the reads agree"),
              pending, passes);
    while (pending) {
        for (int i = 0; i < r->ripped_count; i++) {
            struct ripped *d = &r->ripped[i];
            if (!d->pending)
                continue;
            madrip_rip_track *pub = &d->pub;
            int n = pub->number;
            const madrip_track *t = madrip_toc_track(&r->toc, n);
            uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
            if (pub->by_sectors) {
                bool finished;
                madrip_status st = reread_round(r, d, t, &finished, err);
                if (st != MADRIP_OK)
                    return st;
                if (!finished)
                    continue;
                d->pending = false;
                pending--;
                reread_done(r, d);
                d->held = d->base;
                memset(&d->base, 0, sizeof(d->base));
                bool silent;
                if ((st = track_ready(r, d, t, &silent, err)) != MADRIP_OK)
                    return st;
                continue;
            }
            space_reads(r, d, t, 0);
            if (cancelled(r))
                return madrip_fail_cancelled(err);
            bool paranoia = !reread || d->step == SECURE_FALLBACK;
            struct progress progress = {r, n, 0, 1, true};
            struct track_read tr = {0};
            madrip_status st =
                read_once(r, n, t, d, frames,
                          paranoia ? r->o.paranoia : MADRIP_PARANOIA_OFF, 2,
                          &progress, &tr, NULL, err);
            if (st != MADRIP_OK) {
                track_read_free(&tr);
                return st;
            }
            record_read(r, d, t, &tr, paranoia);
            secure_step step = secure_next(d->reads, (int)pub->read_count,
                                           r->o.secure_read, passes);
            if (step == SECURE_AGAIN || step == SECURE_FALLBACK) {
                if (step == SECURE_FALLBACK && tr.stats.c2_sectors)
                    say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_FALLBACK_C2,
                        N_("track %d: the drive's C2 pointers flag sectors: "
                           "read with paranoia"),
                        n);
                else if (step == SECURE_FALLBACK)
                    say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_FALLBACK,
                        N_("track %d: its plain reads do not agree often "
                           "enough: read with paranoia"),
                        n);
                d->step = step;
                track_read_free(&tr);
                continue;
            }
            d->pending = false;
            pending--;
            pub->secure_unresolved = step == SECURE_GIVE_UP;
            pub->secure_fallback = reread && paranoia;
            secure_tally(d);
            if (pub->secure_unresolved)
                say(r, MADRIP_LOG_WARNING, n, NULL, MADRIP_M_NO_AGREEMENT,
                    N_("track %d: no %d of its %zu reads agree: the last kept, "
                       "which is not exact"),
                    n, passes, pub->read_count);
            else if (pub->reads_differed)
                say(r, MADRIP_LOG_WARNING, n, NULL, MADRIP_M_SOME_AGREE,
                    N_("track %d: %d of its %zu reads give CRC32 %08X, the one "
                       "kept; the others differ"),
                    n, pub->agreeing, pub->read_count, tr.sums.crc32);
            else if (!pub->secure_fallback)
                say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_READ_SAME,
                    N_("track %d: read the same %d times (CRC32 %08X)"), n,
                    pub->agreeing, tr.sums.crc32);
            d->held = tr;
            bool silent;
            if ((st = track_ready(r, d, t, &silent, err)) != MADRIP_OK)
                return st;
        }
    }
    return MADRIP_OK;
}

/* Track @done's read @use (freed here) to its files, or the disc's one,
 * measured and checked. */
static madrip_status write_track(madrip_rip *r, struct ripped *done,
                                 const madrip_track *t, struct track_read *use,
                                 bool *silent, madrip_error *err)
{
    madrip_rip_track *pub = &done->pub;
    int n = pub->number;
    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    struct progress progress = {r, n, 1, 1, true};
    status_phase(r, n, MADRIP_RIP_WRITING);
    const char *paths[MADRIP_RIP_MAX_FORMATS];
    for (size_t i = 0; i < r->output_count; i++)
        paths[i] = done->paths[i];
    madrip_status st = MADRIP_OK;
    done->sums = use->sums;
    done->stats = use->stats;
    if (!madrip_drive_is_image(r->drive) && use->seconds > 0)
        pub->speed =
            (double)t->length / use->seconds / MADRIP_SECTORS_PER_SECOND;
    *silent = done->sums.silent;
    if (n == 0 && *silent) {
        /* Silence before track 1: the cue sheet's PREGAP, not a file.
         * (@use may be done->held, cleared below.) */
        track_read_free(use);
        madrip_tags_free(done->tags);
        for (size_t i = 0; i < MADRIP_RIP_MAX_FORMATS; i++)
            free(done->paths[i]);
        memset(done, 0, sizeof(*done));
        r->ripped_count--;
        goto out;
    }

    if (r->o.test) {
        /* Nothing written: checked alone, the read kept till then. */
        r->checking = use;
        st = verify_track(r, n, t, done, err);
        r->checking = NULL;
        track_read_free(use);
        if (st != MADRIP_OK)
            return st;
        settle_track(pub);
        if (r->cb.track_done)
            r->cb.track_done(r->cb.callback_data, pub);
        return MADRIP_OK;
    }

    /* The read kept, to the files: the checksums took the audio as read;
     * the files and ReplayGain take it as written, de-emphasised if it is
     * to be. */
    pub->deemphasized =
        r->o.deemphasis == MADRIP_RIP_DEEMPHASIS_FORCE ||
        (r->o.deemphasis == MADRIP_RIP_DEEMPHASIS_AUTO && t->preemphasis);
    madrip_writer *writer = r->image;
    madrip_error e;
    if (!writer &&
        !(writer = madrip_writer_open(r->output_count, r->outputs, paths,
                                      done->tags, frames, &e))) {
        st = madrip_wrap(err, &e, N_("track %d"), n);
        goto out;
    }
    madrip_writer_set_cancel(writer, cancelled, r);
    madrip_tee written;
    madrip_tee_init(&written);
    madrip_tee_add(&written, madrip_writer_sink, writer);
    if (r->rg) {
        if ((st = madrip_replaygain_start_track(r->rg, err)) != MADRIP_OK) {
            if (!r->image)
                madrip_writer_abort(writer);
            goto out;
        }
        madrip_tee_add(&written, madrip_replaygain_sink, r->rg);
    }
    const int32_t sectors = (int32_t)(frames / MADRIP_FRAMES_PER_SECTOR);
    madrip_deemphasis deemph;
    madrip_deemphasis_init(&deemph, madrip_tee_sink, &written);
    madrip_pcm_sink to =
        pub->deemphasized ? madrip_deemphasis_sink : madrip_tee_sink;
    void *to_opaque = pub->deemphasized ? (void *)&deemph : (void *)&written;
    enum { CHUNK = 4096 };
    int16_t *buf = malloc(CHUNK * 4);
    if (!buf)
        st = madrip_fail_memory(err);
    else if (fflush(use->f) != 0 || fseek(use->f, 0, SEEK_SET) != 0)
        st = madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_READ,
                         N_("%s: cannot read"), use->path);
    for (uint64_t left = frames; st == MADRIP_OK && left;) {
        size_t want = left < CHUNK ? (size_t)left : CHUNK;
        if (fread(buf, 4, want, use->f) != want)
            st = madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_DAMAGED,
                             N_("%s: cut short or damaged"), use->path);
        else if (madrip_pcm_feed(to, to_opaque, buf, want, &e) != MADRIP_OK)
            /* The files' writer's error, or ReplayGain's. */
            st = madrip_wrap(err, &e, N_("track %d"), n);
        left -= want;
        if (st == MADRIP_OK)
            on_progress(&progress,
                        (int32_t)((frames - left) / MADRIP_FRAMES_PER_SECTOR),
                        sectors);
        if (st == MADRIP_OK && cancelled(r))
            st = madrip_fail_cancelled(err);
    }
    free(buf);
    if (st != MADRIP_OK) {
        if (!r->image) /* the disc's file is let go by the caller */
            madrip_writer_abort(writer);
        goto out;
    }
    if (!r->image && (st = madrip_writer_finish(writer, &e)) != MADRIP_OK) {
        st = madrip_wrap(err, &e, N_("track %d"), n);
        goto out;
    }

    if (r->rg) {
        if ((st = madrip_replaygain_end_track(r->rg, &done->gain, err)) !=
            MADRIP_OK)
            goto out;
        /* A track's own file has its gain; the disc's, the album's. */
        if (!r->image) {
            if ((st = madrip_gain_to_tags(&done->gain, false, r->o.true_peak,
                                          done->tags, err)) != MADRIP_OK)
                goto out;
            update_tags(r, done);
        }
    }
    /* Checked with the read kept, its samples there to take again. */
    r->checking = use;
    st = verify_track(r, n, t, done, err);
    r->checking = NULL;
    track_read_free(use);
    if (st != MADRIP_OK)
        return st;
    if (pub->stats->cache_errors)
        say_n(r, MADRIP_LOG_WARNING, n, MADRIP_M_CACHE,
              (unsigned long)pub->stats->cache_errors,
              NN_("track %d: paranoia found the drive answering from its cache "
                  "(%d time): some of its checks were not of the disc",
                  "track %d: paranoia found the drive answering from its cache "
                  "(%d times): some of its checks were not of the disc"),
              n, pub->stats->cache_errors);
    if (pub->stats->skips)
        say_n(r, MADRIP_LOG_WARNING, n, MADRIP_M_SKIPPED,
              (unsigned long)pub->stats->skips,
              NN_("track %d: %d sector could not be read back the same and was "
                  "skipped: the rip is not exact",
                  "track %d: %d sectors could not be read back the same and "
                  "were skipped: the rip is not exact"),
              n, pub->stats->skips);
    settle_track(pub);
    if (r->cb.track_done)
        r->cb.track_done(r->cb.callback_data, pub);
    return MADRIP_OK;

out:
    track_read_free(use);
    return st;
}

static madrip_status rip_track(madrip_rip *r, int n, madrip_error *err)
{
    bool silent;
    return rip_audio(r, n, madrip_toc_track(&r->toc, n), &silent, err);
}

/* The audio before track 1's INDEX 01, when there is some (the disc's
 * first track is audio and starts after sector 0): track 0 if it is not
 * digital silence, which is the cue sheet's PREGAP. */
static madrip_status rip_htoa(madrip_rip *r, madrip_error *err)
{
    const madrip_track *first = &r->toc.tracks[0];
    if (!r->toc.track_count || !first->audio || first->start <= 0) {
        snprintf(r->htoa_note, sizeof(r->htoa_note), "none");
        return MADRIP_OK;
    }
    madrip_track hidden = {0};
    hidden.number = 0;
    hidden.start = 0;
    hidden.length = first->start;
    hidden.audio = true;
    hidden.channels = first->channels;
    hidden.preemphasis = first->preemphasis;
    hidden.pregap = -1;
    bool silent = false;
    madrip_status st = rip_audio(r, 0, &hidden, &silent, err);
    if (st != MADRIP_OK)
        return st;
    int s = first->start / MADRIP_SECTORS_PER_SECOND;
    if (silent) {
        snprintf(r->htoa_note, sizeof(r->htoa_note),
                 "%02d:%02d.%02d of digital silence: the cue sheet's PREGAP",
                 s / 60, s % 60, first->start % MADRIP_SECTORS_PER_SECOND);
        say(r, MADRIP_LOG_INFO, 0, NULL, MADRIP_M_HTOA_SILENCE,
            N_("before track 1, %02d:%02d.%02d of digital silence: the cue "
               "sheet's PREGAP"),
            s / 60, s % 60, first->start % MADRIP_SECTORS_PER_SECOND);
    } else {
        snprintf(r->htoa_note, sizeof(r->htoa_note),
                 "%02d:%02d.%02d of audio: ripped as track 0", s / 60, s % 60,
                 first->start % MADRIP_SECTORS_PER_SECOND);
        say(r, MADRIP_LOG_INFO, 0, NULL, MADRIP_M_HTOA,
            N_("a hidden track before track 1: %02d:%02d.%02d of audio: "
               "ripped as track 0"),
            s / 60, s % 60, first->start % MADRIP_SECTORS_PER_SECOND);
    }
    return MADRIP_OK;
}

/* The disc's own tags, for its one file: the release's album tags over
 * what the disc says, and the options' over them. */
static madrip_tags *album_tags(const madrip_rip *r)
{
    madrip_tags *tags = madrip_tags_new(NULL);
    bool ok = tags != NULL;
    if (ok && r->toc.mcn[0])
        ok = tags_set(tags, "BARCODE", r->toc.mcn);
    if (ok && r->release)
        ok = tags_merge(tags, madrip_release_album_tags(r->release));
    if (ok && r->o.tags)
        ok = tags_merge(tags, r->o.tags);
    if (ok)
        ok = apply_edits(tags, r->album_edits);
    if (!ok) {
        madrip_tags_free(tags);
        return NULL;
    }
    return tags;
}

/* The disc to one file per format: what is before track 1's INDEX 01,
 * then every track of the audio session, each checked as ever. */
static char *album_dir_for(const madrip_rip *r, size_t i);

static madrip_status rip_image(madrip_rip *r, madrip_error *err)
{
    const madrip_track *first = madrip_toc_track(&r->toc, r->first_audio);
    const madrip_track *last = madrip_toc_track(&r->toc, r->last_audio);
    bool before = r->toc.tracks[0].number == r->first_audio && first->start > 0;
    r->image_start = before ? 0 : first->start;
    int32_t end = last->start + last->length;
    snprintf(r->htoa_note, sizeof(r->htoa_note), "%s",
             before ? "in the file, as track 1's pregap" : "none");

    if (!(r->image_tags = album_tags(r)))
        return madrip_fail_memory(err);
    /* Named as the album: the cue sheet and log are beside it, so named. */
    madrip_error e;
    char *name = NULL;
    madrip_template *naming = madrip_template_parse(
        r->o.album_naming ? r->o.album_naming : MADRIP_TEMPLATE_ALBUM_DEFAULT,
        &e);
    madrip_tags *named = madrip_tags_copy(r->image_tags, NULL);
    madrip_status st = !naming ? madrip_error_forward(err, &e)
                       : !named || !add_naming_tags(r, named)
                           ? madrip_fail_memory(err)
                           : madrip_template_path(naming, named, &name, err);
    madrip_tags_free(named);
    madrip_template_free(naming);
    for (size_t i = 0; i < r->output_count && st == MADRIP_OK; i++) {
        const madrip_encoder_info *enc = madrip_output_encoder(r->outputs[i]);
        if (r->to_stdout) {
            r->image_paths[i] = madrip_strdup("-");
        } else {
            /* In the album's directory for its format, as the tracks
             * would be: several formats never share one. */
            char *dir = album_dir_for(r, i);
            size_t n =
                dir ? strlen(dir) + strlen(name) + strlen(enc->extension) + 3
                    : 0;
            if (dir && (r->image_paths[i] = malloc(n)))
                snprintf(r->image_paths[i], n, "%s/%s.%s", dir, name,
                         enc->extension);
            free(dir);
        }
        if (!r->image_paths[i])
            st = madrip_fail_memory(err);
        else if (!r->to_stdout)
            st = madrip_path_make_parents(r->image_paths[i], err);
    }
    free(name);
    if (st != MADRIP_OK)
        return st;

    const char *paths[MADRIP_RIP_MAX_FORMATS];
    for (size_t i = 0; i < r->output_count; i++)
        paths[i] = r->image_paths[i];
    r->image = madrip_writer_open(
        r->output_count, r->outputs, paths, r->image_tags,
        (uint64_t)(end - r->image_start) * MADRIP_FRAMES_PER_SECTOR, &e);
    if (!r->image)
        return madrip_error_forward(err, &e);
    madrip_writer_set_cancel(r->image, cancelled, r);

    if (before) {
        /* What is before track 1: in the file, as it is. */
        struct progress progress = {r, 0, 0, 1, false};
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.cancel = cancelled;
        ro.cancel_data = r;
        ro.paranoia = r->o.paranoia;
        ro.max_retries = r->o.max_retries;
        ro.sink = madrip_writer_sink;
        ro.sink_data = r->image;
        ro.progress = on_progress;
        ro.progress_data = &progress;
        ro.offset = r->offset;
        st = madrip_read_audio(r->drive, 0, first->start, &ro, NULL, &e);
        if (st != MADRIP_OK)
            return madrip_wrap(err, &e, N_("before track 1"));
    }
    r->image_next = 0;
    for (int n = r->first_audio; n <= r->last_audio; n++) {
        const madrip_track *t = madrip_toc_track(&r->toc, n);
        if (t && t->audio && (st = rip_track(r, n, err)) != MADRIP_OK)
            return st;
    }
    if ((st = secure_reads(r, err)) != MADRIP_OK)
        return st;
    madrip_writer *w = r->image;
    r->image = NULL;
    if ((st = madrip_writer_finish(w, &e)) != MADRIP_OK)
        return madrip_error_forward(err, &e);
    return MADRIP_OK;
}

/* --------------------------------------------------------------------- */
/* The cue sheet and the log                                              */

static void text_duration(madrip_strbuf *t, int32_t sectors)
{
    int32_t s = sectors / MADRIP_SECTORS_PER_SECOND;
    madrip_strbuf_addf(t, "%02d:%02d.%02d", s / 60, s % 60,
                       sectors % MADRIP_SECTORS_PER_SECOND);
}

static const char *paranoia_name(int level, bool image)
{
    if (level < 0)
        level = image ? MADRIP_PARANOIA_OFF : MADRIP_PARANOIA_FULL;
    return level == MADRIP_PARANOIA_OFF       ? "off"
           : level == MADRIP_PARANOIA_OVERLAP ? "overlap"
                                              : "full";
}

/* "; 40 of digital silence, ...", for the AccurateRip summary. */
/* The tracks AccurateRip vouched for with their samples shifted, and
 * the shift if they all have the same (else 0). */
static int ar_shifted(const madrip_rip *r, int32_t *shift)
{
    int n = 0;
    bool same = true;
    *shift = 0;
    for (int i = 0; i < r->ripped_count; i++) {
        const madrip_rip_track *p = &r->ripped[i].pub;
        if (!p->ar_checked || !p->verified || !p->shifted ||
            p->verified_by != MADRIP_VERIFY_ACCURATERIP)
            continue;
        same = same && (!n || p->shift == *shift);
        *shift = p->shift;
        n++;
    }
    if (!same)
        *shift = 0;
    return n;
}

/* A gain for the log: "-6.20 dB, peak 0.988525, true peak 0.995120,
 * -11.80 LUFS", with '.' whatever the locale. */
static void gain_text(const madrip_gain *g, char *out, size_t size)
{
    char gain[32], peak[32], true_peak[32], loudness[32];
    madrip_fixed(gain, sizeof(gain), g->gain, 2, true);
    madrip_fixed(peak, sizeof(peak), g->peak, 6, false);
    madrip_fixed(true_peak, sizeof(true_peak), g->true_peak, 6, false);
    madrip_fixed(loudness, sizeof(loudness), g->loudness, 2, false);
    snprintf(out, size, "%s dB, peak %s, true peak %s, %s LUFS", gain, peak,
             true_peak, loudness);
}

static void silence_note(int silent, char *note, size_t size)
{
    note[0] = '\0';
    if (silent)
        snprintf(note, size,
                 "; %d of digital silence, which AccurateRip "
                 "does not check",
                 silent);
}

/* The log: what was done, in order, and what came of it. */
/* A format's options, for the log: " (flac:compression-level=8, ...". */
struct logged_options {
    madrip_strbuf *t;
    const char *name;
    int count;
};

/* Whether @d's kept read, its last, was a plain one, not paranoia's. */
static bool last_read_plain(const madrip_rip_track *d)
{
    const madrip_rip_track_read *x =
        d->read_count ? madrip_rip_track_read_at(d, d->read_count - 1) : NULL;
    return x && !x->paranoia;
}

static madrip_status log_option(void *opaque, const char *key,
                                const char *value, madrip_error *err)
{
    struct logged_options *l = opaque;
    madrip_strbuf_addf(l->t, "%s%s:%s=%s", l->count++ ? ", " : " (", l->name,
                       key, value);
    (void)err;
    return MADRIP_OK;
}

static void build_log(const madrip_rip *r, madrip_strbuf *t)
{
    const madrip_rip_options *o = &r->o;
    char when[64] = "";
    struct tm utc;
    if (madrip_gmtime(time(NULL), &utc))
        strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", &utc);
    char app[MADRIP_APP_NAME_MAX + MADRIP_APP_VERSION_MAX + 64];
    madrip_ctx_application(r->ctx, true, app, sizeof(app));
    madrip_strbuf_addf(t, "%s, rip log, %s\n\n", app, when);

    madrip_drive_info info;
    madrip_error err;
    bool image = madrip_drive_is_image(r->drive);
    madrip_strbuf_addf(t, "%-16s%s", image ? "Image:" : "Drive:",
                       madrip_drive_device(r->drive));
    if (madrip_drive_get_info(r->drive, &info, &err) == MADRIP_OK &&
        info.vendor[0])
        madrip_strbuf_addf(t, " (%s %s %s)", info.vendor, info.model,
                           info.revision);
    madrip_strbuf_addf(t, "\n%-16s%+d samples (%s)\n",
                       "Read offset:", r->offset, r->offset_source);
    if (r->drive->fallback)
        madrip_strbuf_addf(
            t,
            "%-16s%d sectors at a time: reads of %d failed, smaller "
            "ones did not\n",
            "Reads:", madrip_drive_get_max_read(r->drive),
            r->drive->fallback_from);
    else if (r->drive->max_read > 0)
        madrip_strbuf_addf(
            t, "%-16s%d sectors at a time (this drive's own setting)\n",
            "Reads:", madrip_drive_get_max_read(r->drive));
    madrip_strbuf_addf(t, "%-16s%s",
                       "Paranoia:", paranoia_name(o->paranoia, image));
    if (strcmp(paranoia_name(o->paranoia, image), "off") != 0)
        madrip_strbuf_addf(t, ", %d retries",
                           o->max_retries > 0 ? o->max_retries : 20);
    {
        int passes = secure_passes(o->secure_read, o->passes);
        if (passes == 1)
            madrip_strbuf_addf(
                t,
                "\n%-16sparanoia, one read (a plain first read the "
                "databases do not vouch for: one paranoia read after "
                "the disc's first pass)",
                "Secure reads:");
        else
            madrip_strbuf_addf(
                t,
                "\n%-16s%s, after the disc's first pass, until %d reads "
                "agree",
                "Secure reads:",
                o->secure_read == MADRIP_SECURE_REREAD
                    ? "re-read plainly, sector by sector (paranoia for "
                      "sectors that never agree)"
                    : "paranoia",
                passes);
    }
    if (r->repair_note[0])
        madrip_strbuf_addf(t, "\n%-16s%s", "Repair:", r->repair_note);
    {
        char asked[32], paranoia[48] = "";
        speed_name(o->speed, "as the drive is", asked, sizeof(asked));
        if (o->paranoia_speed != -1) {
            char p[24];
            speed_name(o->paranoia_speed, "", p, sizeof(p));
            snprintf(paranoia, sizeof(paranoia), "; paranoia's reads: %s", p);
        }
        madrip_strbuf_addf(t, "\n%-16s%s%s",
                           "Read speed:", image ? "none: a disc image" : asked,
                           image ? "" : paranoia);
    }
    madrip_subchannel sub = madrip_drive_subchannel(r->drive);
    madrip_strbuf_addf(
        t, "\n%-16s%s\n", "C2 pointers:",
        image ? "none: a disc image"
        : madrip_drive_has_c2(r->drive)
            ? "the drive gives them: read with plain reads, a sector "
              "flagged sends its track to paranoia (no flag proves "
              "nothing)"
            : "the drive does not give them");
    madrip_strbuf_addf(t, "%-16s%s\n", "Pregaps:",
                       image                          ? "from the image"
                       : sub == MADRIP_SUBCHANNEL_RAW ? "Q sub-channel, raw P-W"
                       : sub == MADRIP_SUBCHANNEL_Q
                           ? "Q sub-channel, formatted"
                           : "unknown (no Q sub-channel)");

    madrip_disc_ids ids;
    if (madrip_disc_ids_compute_into(&r->toc, &ids, &err) == MADRIP_OK) {
        madrip_strbuf_addf(t, "%-16s%s\n", "MusicBrainz ID:", ids.musicbrainz);
        if (r->musicbrainz_url[0])
            madrip_strbuf_addf(t, "%-16snot in MusicBrainz; to add it: %s\n",
                               "", r->musicbrainz_url);
        madrip_strbuf_addf(t, "%-16s%s\n", "freedb ID:", ids.freedb);
        madrip_strbuf_addf(t, "%-16s%03d-%08x-%08x-%08x\n",
                           "AccurateRip ID:", ids.audio_tracks,
                           ids.accuraterip_id1, ids.accuraterip_id2,
                           ids.accuraterip_cddb);
    }
    if (r->toc.mcn[0])
        madrip_strbuf_addf(t, "%-16s%s\n", "MCN:", r->toc.mcn);
    if (r->release)
        madrip_strbuf_addf(t, "%-16s%s [%s, %s]\n",
                           "Release:", madrip_release_description(r->release),
                           madrip_release_provider(r->release),
                           madrip_release_exact(r->release) ? "by disc ID"
                                                            : "picked");
    else
        madrip_strbuf_addf(t, "%-16s%s\n", "Release:", "none");
    madrip_strbuf_addf(t, "%-16s", "Formats:");
    for (size_t i = 0; i < r->output_count; i++)
        madrip_strbuf_addf(t, "%s%s", i ? ", " : "",
                           madrip_output_encoder(r->outputs[i])->name);
    /* How they were set. */
    struct logged_options logged = {t, NULL, 0};
    for (size_t i = 0; i < r->output_count; i++) {
        logged.name = madrip_output_encoder(r->outputs[i])->name;
        named_apply(o->format_options, logged.name, log_option, &logged,
                    "format_options", NULL);
    }
    madrip_strbuf_addf(t, "%s\n", logged.count ? ")" : "");
    madrip_strbuf_addf(t, "%-16s%s\n", "ReplayGain:",
                       !o->replaygain ? "off"
                       : o->true_peak
                           ? "2.0 (EBU R 128, -18 LUFS), true peak"
                           : "2.0 (EBU R 128, -18 LUFS), sample peak");
    madrip_strbuf_addf(
        t, "%-16s%s\n", "De-emphasis:",
        o->deemphasis == MADRIP_RIP_DEEMPHASIS_NEVER   ? "never: kept as read"
        : o->deemphasis == MADRIP_RIP_DEEMPHASIS_FORCE ? "every track (forced)"
                                                       : "where flagged");
    madrip_strbuf_addf(t, "%-16s%s\n", "Layout:",
                       o->single_file ? "one file for the disc"
                                      : "one file per track");
    madrip_strbuf_addf(t, "%-16s%s\n", "Before track 1:", r->htoa_note);
    madrip_strbuf_addf(
        t, "%-16s%s\n", "Data tracks:",
        o->data_tracks == MADRIP_DATA_RAW ? "raw: every 2352-byte sector"
        : o->data_tracks == MADRIP_DATA_ISO
            ? "ISO: the 2048 bytes of user data of each sector, its "
              "addresses counted from the track"
        : o->data_tracks == MADRIP_DATA_DIRECTORY
            ? "directory: the ISO's files, copied out"
            : "not kept");
    madrip_strbuf_addf(t, "%-16s%s\n", "Cover art:", r->cover_note);
    madrip_strbuf_addf(t, "%-16s", "Verification:");
    for (size_t i = 0; i < o->verify_count; i++)
        madrip_strbuf_addf(t, "%s%s", i ? ", then " : "",
                           madrip_verify_method_name(o->verify[i]));
    madrip_strbuf_addf(t, "%s\n",
                       o->verify_count ? ", until one vouches for a track"
                                       : "none");
    madrip_strbuf_addf(t, "%-16s%s\n", "AccurateRip:",
                       !verifies_by(r, MADRIP_VERIFY_ACCURATERIP) ? "not asked"
                       : !r->ar && r->offline ? "not asked: offline"
                       : !r->ar               ? "could not be asked"
                       : madrip_accuraterip_count(r->ar)
                           ? "the disc is in the database"
                           : "the disc is not in the database");
    madrip_strbuf_addf(t, "%-16s%s\n", "CTDB:",
                       !verifies_by(r, MADRIP_VERIFY_CTDB) ? "not asked"
                       : !r->ctdb && r->offline ? "not asked: offline"
                       : !r->ctdb               ? "could not be asked"
                       : madrip_ctdb_count(r->ctdb)
                           ? "the disc is in the database"
                           : "the disc is not in the database");

    madrip_strbuf_addf(
        t, "\nTrack   Start  Length  Duration  Pregap    Type   ISRC\n");
    for (int i = 0; i < r->toc.track_count; i++) {
        const madrip_track *k = &r->toc.tracks[i];
        madrip_strbuf_addf(t, "%5d  %6d  %6d  ", k->number, k->start,
                           k->length);
        text_duration(t, k->length);
        madrip_strbuf_addf(t, "  ");
        if (k->pregap < 0)
            madrip_strbuf_addf(t, "%-8s", "?");
        else
            text_duration(t, k->start - k->pregap +
                                 (i == 0 ? MADRIP_LEAD_IN_SECTORS : 0));
        madrip_strbuf_addf(t, "  %-5s  %s\n", k->audio ? "audio" : "data",
                           k->isrc);
    }
    madrip_strbuf_addf(t, "Lead-out %6d\n", r->toc.leadout);
    /* Index points after INDEX 01, where tracks have them: each one's
     * sector, and how far into its track. */
    bool indexes = false;
    for (int i = 0; i < r->toc.track_count; i++) {
        const madrip_track *k = &r->toc.tracks[i];
        for (int x = 0; x < k->index_count; x++) {
            if (!indexes)
                madrip_strbuf_addf(t, "\nIndex points after INDEX 01:\n");
            indexes = true;
            madrip_strbuf_addf(t, "  Track %2d, INDEX %02d: sector %6d, ",
                               k->number, x + 2, (int)k->index_starts[x]);
            text_duration(t, k->index_starts[x] - k->start);
            madrip_strbuf_addf(t, " into it\n");
        }
    }

    int exact = 0;
    for (int i = 0; i < r->ripped_count; i++) {
        const madrip_rip_track *d = &r->ripped[i].pub;
        madrip_strbuf_addf(t, "\nTrack %02d\n", d->number);
        for (size_t k = 0; k < d->path_count; k++)
            madrip_strbuf_addf(t, "  File:         %s\n", d->paths[k]);
        madrip_strbuf_addf(
            t,
            "  Read:         %d sectors, %d read errors, %d fixups, "
            "%d drift, %d skipped\n",
            d->stats->sectors, d->stats->read_errors, d->stats->fixups,
            d->stats->drift, d->stats->skips);
        if (d->speed > 0) {
            char speed[32];
            madrip_fixed(speed, sizeof(speed), (double)d->speed, 1, false);
            madrip_strbuf_addf(t, "  Speed:        %sx\n", speed);
        }
        if (d->stats->cache_errors)
            madrip_strbuf_addf(
                t,
                "  Cache:        paranoia found the drive answering "
                "from its cache (%d times): some of its checks were "
                "not of the disc\n",
                d->stats->cache_errors);
        exact += track_exact(d);
        madrip_strbuf_addf(t, "  CRC32:        %08X\n", d->sums->crc32);
        if (d->number == 0)
            madrip_strbuf_addf(
                t, "  AccurateRip:  has none of what is before track 1");
        else
            madrip_strbuf_addf(t, "  AccurateRip:  v1 %08X, v2 %08X",
                               d->sums->accuraterip_v1,
                               d->sums->accuraterip_v2);
        if (!d->ar_checked)
            madrip_strbuf_addf(t, "\n");
        else if (d->ar->accurate)
            madrip_strbuf_addf(
                t, ": accurate, confidence %d (v2) + %d (v1) of %d\n",
                d->ar->confidence_v2, d->ar->confidence_v1, d->ar->total);
        else if (d->ar->silent)
            madrip_strbuf_addf(t,
                               ": digital silence, which it does not check\n");
        else if (d->ar->in_database)
            madrip_strbuf_addf(t, ": no match among %d rips\n", d->ar->total);
        else
            madrip_strbuf_addf(t, ": not in the database\n");
        if (d->number == 0)
            madrip_strbuf_addf(
                t, "  CTDB:         has none of what is before track 1\n");
        else {
            madrip_strbuf_addf(t, "  CTDB:         CRC %08X",
                               d->sums->ctdb_crc32);
            if (!d->ctdb_checked)
                madrip_strbuf_addf(t, "\n");
            else if (d->ctdb->accurate &&
                     d->ctdb->confidence_unshifted != d->ctdb->confidence) {
                const madrip_ctdb_result *c = d->ctdb;
                madrip_strbuf_addf(
                    t, ": accurate, confidence %d of %d (%d at this offset",
                    c->confidence, c->total, c->confidence_unshifted);
                /* Where the others matched: the shift most did at, the
                 * rest. */
                if (c->shift_confidence)
                    madrip_strbuf_addf(t, ", %d at %+d samples",
                                       c->shift_confidence, c->shift);
                if (c->shift_confidence &&
                    c->confidence_unshifted + c->shift_confidence <
                        c->confidence)
                    madrip_strbuf_addf(t, ", %d at others",
                                       c->confidence - c->confidence_unshifted -
                                           c->shift_confidence);
                madrip_strbuf_addf(t, ")\n");
            } else if (d->ctdb->accurate)
                madrip_strbuf_addf(t, ": accurate, confidence %d of %d\n",
                                   d->ctdb->confidence, d->ctdb->total);
            else if (d->ctdb->in_database)
                madrip_strbuf_addf(t, ": no match among %d rips\n",
                                   d->ctdb->total);
            else
                madrip_strbuf_addf(t, ": not in the database\n");
        }
        if (d->kept)
            madrip_strbuf_addf(
                t, "  Kept:         from the rip before, not read again: "
                   "its files were there, their audio as the databases' "
                   "rips\n");
        else if (d->plain && !d->plain_failed)
            madrip_strbuf_addf(
                t,
                "  Paranoia:     not needed: read plainly%s, and the "
                "databases' rips vouch for it\n",
                d->stats->c2 ? ", its C2 pointers flagging no sector" : "");
        if (d->read_count > 1) {
            /* Read again after the disc's first pass. */
            for (size_t k = 0; k < d->read_count; k++) {
                const madrip_rip_track_read *x = madrip_rip_track_read_at(d, k);
                madrip_strbuf_addf(t, "  %-14s%08X, %s",
                                   k ? "" : "Reads:", x->crc32,
                                   x->paranoia ? "paranoia" : "plain");
                if (x->c2_sectors)
                    madrip_strbuf_addf(t,
                                       ", C2 pointers flagging %d sectors (not "
                                       "counted)",
                                       x->c2_sectors);
                madrip_strbuf_addf(
                    t, "%s%s\n", k ? "" : ", the disc's first pass",
                    k == d->read_count - 1 &&
                            !(d->by_sectors && d->sectors_differed)
                        ? ", kept"
                        : "");
            }
            if (d->by_sectors && !d->sectors_differed)
                madrip_strbuf_addf(t,
                                   "  Sectors:      each read alike %d times\n",
                                   d->agreeing);
            else if (d->by_sectors)
                madrip_strbuf_addf(
                    t,
                    "  Sectors:      %d read differently, or flagged by "
                    "C2: %d read again in %d round%s, until %d reads of "
                    "each agreed%s\n"
                    "  Kept:         %08X: the second read, with those "
                    "sectors as their reads agreed%s\n",
                    d->sectors_differed, d->sectors_reread, d->sector_rounds,
                    d->sector_rounds == 1 ? "" : "s", d->agreeing,
                    d->sectors_paranoia ? "; for some they never did" : "",
                    d->sums->crc32,
                    d->sectors_paranoia ? ", or as their last read gave them"
                                        : "");
            if (d->by_sectors && d->first_read_shift)
                madrip_strbuf_addf(
                    t,
                    "  First read:   %+d samples off the reads kept, all "
                    "of it: the drive lost its place, or framed the disc "
                    "otherwise than when it seeks (a CD-R's track joins "
                    "may make it)\n",
                    d->first_read_shift);
            if (d->by_sectors && d->sectors_paranoia)
                madrip_strbuf_addf(
                    t,
                    "  Last read:    %d sectors, whose plain reads did not "
                    "agree, %s\n",
                    d->sectors_paranoia,
                    paranoia_level(r) == MADRIP_PARANOIA_OFF
                        ? "read once more, plainly (paranoia is off)"
                        : "read with paranoia");
            if (!d->by_sectors)
                madrip_strbuf_addf(
                    t,
                    "  Agreeing:     %d of %zu reads give the kept read's "
                    "CRC32%s\n",
                    d->agreeing, d->read_count,
                    d->secure_unresolved
                        ? ": fewer than asked, so the last is kept, and the "
                          "track is NOT exact"
                    : d->secure_fallback
                        ? ": the plain reads did not agree often enough, or "
                          "C2 flagged errors, so paranoia's read is kept"
                    : d->reads_differed ? "; the others differ"
                                        : "");
            if (d->cache_hits)
                madrip_strbuf_addf(
                    t,
                    "  Cache:        the drive answered from its "
                    "cache %d times, just before a read again: more "
                    "other audio was read first\n",
                    d->cache_hits);
            if (d->secure_cache_risk)
                madrip_strbuf_addf(
                    t, "  Cache:        too little other audio could be "
                       "read between its reads: one may be the drive's "
                       "cache's, not the disc's\n");
        }
        char pressing[128] = "";
        if (d->verified && d->shifted)
            snprintf(pressing, sizeof(pressing),
                     ", another pressing's rips: %d of %d, its samples "
                     "%+d from this one's",
                     d->shift_confidence, d->shift_total, d->shift);
        madrip_strbuf_addf(
            t, "  Verified:     %s%s%s\n",
            d->verified        ? (d->verified_by == MADRIP_VERIFY_ACCURATERIP
                                      ? "by AccurateRip"
                                      : "by the CTDB")
            : d->contradicted  ? "NO: a database knows it, and none of its "
                                 "rips matches"
            : !o->verify_count ? "no: no database asked"
            : databases_had(r) ? "no: no database knows it"
            : r->offline       ? "no: no database asked, offline"
                               : "no: no database could be asked",
            pressing,
            !d->verified && !d->contradicted && d->number
                ? paranoia_level(r) == MADRIP_PARANOIA_OFF || last_read_plain(d)
                      ? " (read without paranoia)"
                      : " (paranoia's read: see Read above)"
                : "");
        if (d->repaired_samples)
            madrip_strbuf_addf(t,
                               "  Repaired:     %" PRId64
                               " samples, from the CTDB's parity "
                               "data: the checksums above are the repaired "
                               "audio's\n",
                               d->repaired_samples);
        const madrip_track *k = d->number ? madrip_toc_track(&r->toc, d->number)
                                          : &r->toc.tracks[0];
        if (k && (k->preemphasis || d->deemphasized))
            madrip_strbuf_addf(t, "  Emphasis:     %s%s\n",
                               !k->preemphasis ? "not flagged; "
                               : k->preemphasis_in_q
                                   ? "pre-emphasis, in the Q "
                                     "sub-channel; "
                                   : "pre-emphasis, in the TOC; ",
                               d->deemphasized ? "de-emphasised as written"
                                               : "kept as read (FLAGS PRE)");
        if (o->replaygain && d->gain->valid) {
            char gain[160];
            gain_text(d->gain, gain, sizeof(gain));
            madrip_strbuf_addf(t, "  ReplayGain:   %s\n", gain);
        } else if (o->replaygain)
            madrip_strbuf_addf(t, "  ReplayGain:   silence\n");
    }

    for (int i = 0; i < r->data_count; i++) {
        const madrip_rip_track *d = &r->data[i].pub;
        const madrip_data_result *x = d->data;
        madrip_strbuf_addf(t, "\nTrack %02d (data, %s)\n", d->number,
                           x->mode == 1   ? "Mode 1"
                           : x->mode == 2 ? "Mode 2, CD-ROM XA"
                                          : "mode not known");
        madrip_strbuf_addf(t, "  File:         %s\n", d->paths[0]);
        if (d->hfs && d->kept_as == MADRIP_DATA_ISO)
            madrip_strbuf_addf(
                t,
                "  HFS:          a Mac hybrid: kept as an ISO, which "
                "mounts as its ISO 9660 side or its HFS side%s\n",
                o->data_tracks == MADRIP_DATA_DIRECTORY
                    ? " (madrip cannot copy out HFS's files)"
                    : "");
        else if (d->hfs)
            madrip_strbuf_addf(
                t, "  HFS:          a Mac hybrid: kept raw, whole%s\n",
                o->data_tracks == MADRIP_DATA_RAW
                    ? ""
                    : ", as its HFS side is not where its partition map "
                      "says");
        madrip_strbuf_addf(
            t, "  Read:         %d of %d sectors (%s), %d read errors\n",
            x->sectors, x->length,
            d->kept_as == MADRIP_DATA_RAW ? "raw"
            : x->cooked                   ? "user data, as the drive reads it"
                                          : "user data, from the raw sectors",
            x->read_errors);
        if (x->left_out)
            madrip_strbuf_addf(t,
                               "  Left out:     the last %d: run-out, not user "
                               "data\n",
                               x->left_out);
        if (x->edc_checked && !x->edc_errors)
            madrip_strbuf_addf(
                t, "  EDC:          %d sectors, each as its EDC says\n",
                x->edc_checked);
        else if (x->edc_checked)
            madrip_strbuf_addf(
                t,
                "  EDC:          %d of %d sectors NOT as their EDC "
                "says: misread\n",
                x->edc_errors, x->edc_checked);
        else
            madrip_strbuf_addf(t, "  EDC:          none to check (%s)\n",
                               x->cooked
                                   ? "the drive's own reads, which it checks"
                                   : "sectors without one");
        if (d->extracted)
            madrip_strbuf_addf(
                t,
                "  Files:        %d in %d directories, %" PRId64 " bytes, "
                "with %s's names%s\n",
                d->files->files, d->files->directories + 1, d->files->bytes,
                d->files->names,
                d->files->skipped ? "; some not made: symbolic links, or "
                                    "names the same as another's"
                                  : "");
        if (d->kept_as != MADRIP_DATA_RAW) {
            const madrip_iso_relocation *iso = d->iso;
            if (d->iso_problem)
                madrip_strbuf_addf(t, "  Addresses:    left as read: %s\n",
                                   ripped_pub(d)->iso_problem_log);
            else if (iso->shift)
                madrip_strbuf_addf(
                    t,
                    "  Addresses:    %d moved %d sectors, to count "
                    "from the track, not the disc%s%s%s\n",
                    iso->addresses, iso->shift,
                    iso->outside ? "; some point before it, at an "
                                   "earlier session, and were left"
                                 : "",
                    iso->unchanged[0] ? "; left: " : "", iso->unchanged);
            else
                madrip_strbuf_addf(
                    t, "  Addresses:    count from the track already\n");
        }
        madrip_strbuf_addf(t, "  CRC32:        %08X%s\n", x->crc32,
                           d->extracted ? " (of the ISO they were copied from)"
                                        : "");
    }

    madrip_strbuf_addf(t, "\n");
    if (r->album_gain && r->album.valid) {
        char gain[160];
        gain_text(&r->album, gain, sizeof(gain));
        madrip_strbuf_addf(t, "Album ReplayGain: %s\n", gain);
    }
    if (r->checked || r->silent) {
        char note[96];
        silence_note(r->silent, note, sizeof(note));
        int32_t shift;
        int shifted = ar_shifted(r, &shift);
        madrip_strbuf_addf(t, "AccurateRip:  %d of %d tracks accurate",
                           r->accurate + shifted, r->checked);
        /* Those matched shifted: where. */
        if (shifted && r->accurate)
            madrip_strbuf_addf(t, ": %d at this offset, %d at ", r->accurate,
                               shifted);
        else if (shifted)
            madrip_strbuf_addf(t, ", at ");
        if (shifted && shift)
            madrip_strbuf_addf(t, "%+d samples", shift);
        else if (shifted)
            madrip_strbuf_addf(t, "other offsets");
        madrip_strbuf_addf(t, "%s\n", note);
    }
    if (r->ctdb_checked)
        madrip_strbuf_addf(t, "CTDB:         %d of %d tracks accurate\n",
                           r->ctdb_accurate, r->ctdb_checked);
    if (o->verify_count && r->ripped_count) {
        madrip_strbuf_addf(
            t,
            "Verified:     %d of %d tracks: %d by AccurateRip, %d by the "
            "CTDB\n",
            r->verified, r->ripped_count,
            r->verified_by[MADRIP_VERIFY_ACCURATERIP],
            r->verified_by[MADRIP_VERIFY_CTDB]);
        if (r->contradicted)
            madrip_strbuf_addf(
                t,
                "Contradicted: %d tracks a database knows, none of "
                "whose rips match\n",
                r->contradicted);
    }
    if (r->ripped_count || !r->data_count)
        madrip_strbuf_addf(
            t, "Result:       %d of %d tracks read exactly%s\n", exact,
            r->ripped_count,
            exact == r->ripped_count ? "" : "; the others had sectors skipped");
    else /* data tracks alone */
        madrip_strbuf_addf(t, "Result:       %d data track%s kept, %s\n",
                           r->data_count, r->data_count == 1 ? "" : "s",
                           r->data_misread
                               ? "some sectors not as their EDC says: "
                                 "misread"
                               : "every sector as its EDC says");
}

/* @file's path relative to @dir, both with '/'. */
static char *relative_to(const char *dir, const char *file)
{
    size_t dl = strlen(dir);
    if (strncmp(file, dir, dl) == 0 && file[dl] == '/')
        return madrip_strdup(file + dl + 1);
    /* Elsewhere: up from @dir to the directories they share, then down. */
    size_t common = 0;
    for (size_t i = 0; dir[i] && dir[i] == file[i]; i++)
        if (dir[i] == '/')
            common = i + 1;
    const char *rest = dir + common;
    size_t ups = *rest ? 1 : 0;
    for (const char *c = rest; *c; c++)
        ups += *c == '/';
    char *rel = malloc(ups * 3 + strlen(file + common) + 1);
    if (!rel)
        return NULL;
    rel[0] = '\0';
    for (size_t k = 0; k < ups; k++)
        strcat(rel, "../");
    strcat(rel, file + common);
    return rel;
}

static char *dir_of(const char *path)
{
    const char *slash = strrchr(path, '/');
    size_t n = slash ? (size_t)(slash - path) : 1;
    char *d = malloc(n + 1);
    if (d) {
        memcpy(d, slash ? path : ".", n);
        d[n] = '\0';
    }
    return d;
}

/* The cue sheet's and log's name, without its extension. */
static madrip_status album_file_name(const madrip_rip *r, char **name,
                                     madrip_error *err)
{
    madrip_error e;
    madrip_template *naming = madrip_template_parse(
        r->o.album_naming ? r->o.album_naming : MADRIP_TEMPLATE_ALBUM_DEFAULT,
        &e);
    if (!naming)
        return madrip_error_forward(err, &e);
    madrip_status st;
    madrip_tags *tags = r->image_tags ? madrip_tags_copy(r->image_tags, NULL)
                        : r->ripped_count
                            ? madrip_tags_copy(r->ripped[0].tags, NULL)
                            : album_tags(r);
    st = tags && add_naming_tags(r, tags)
             ? madrip_template_path(naming, tags, name, err)
             : madrip_fail_memory(err);
    madrip_tags_free(tags);
    madrip_template_free(naming);
    return st;
}

static madrip_status write_data(void *opaque, const unsigned char *data,
                                size_t size, madrip_error *err)
{
    return fwrite(data, 1, size, opaque) == size
               ? MADRIP_OK
               : madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                             N_("%s: cannot write"), "data");
}

static madrip_status file_crc32(const char *path, uint32_t *crc,
                                madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    unsigned char *buf = malloc(1 << 16);
    *crc = 0;
    size_t n;
    while (buf && (n = fread(buf, 1, 1 << 16, f)) > 0)
        *crc = madrip_crc32(*crc, buf, n);
    bool ok = buf && !ferror(f);
    fclose(f);
    free(buf);
    return ok    ? MADRIP_OK
           : buf ? madrip_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                               N_("%s: cannot read"), path)
                 : madrip_fail_memory(err);
}

/* The files of the ISO at @*path into a directory of the same name, the
 * ISO then removed and @*path the directory; or, if they cannot be, the
 * ISO kept as "NAME - Track NN.iso". */
static madrip_status extract_data(madrip_rip *r, int n, char **path,
                                  struct ripped *own, madrip_error *err)
{
    madrip_rip_track *t = &own->pub;
    /* "DIR/.NAME - Track NN.iso.part" */
    char *slash = strrchr(*path, '/');
    size_t len = strlen(*path);
    char *target = malloc(len + 1), *iso = malloc(len + 1);
    if (!slash || !target || !iso) {
        free(target);
        free(iso);
        return madrip_fail_memory(err);
    }
    size_t at = (size_t)(slash - *path) + 1;
    memcpy(target, *path, at);
    memcpy(target + at, *path + at + 1, len - at - 1);
    target[len - 1 - strlen(".iso.part")] = '\0'; /* the directory */
    snprintf(iso, len + 1, "%s.iso", target);

    madrip_error e;
    if (madrip_iso_extract_into(*path, target, &own->files, &e) == MADRIP_OK) {
        t->extracted = true;
        madrip_remove(*path);
        free(iso);
        free(*path);
        *path = target;
        return MADRIP_OK;
    }
    if (!own->pub.iso_problem)
        iso_problem(own, &e);
    say(r, MADRIP_LOG_WARNING, n, &e, MADRIP_M_ISO_KEPT,
        N_("track %d: its files could not be copied out (%s): kept as an ISO"),
        n, e.message);
    free(target);
    if (madrip_rename(*path, iso) != 0) {
        madrip_status st =
            madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                             N_("%s: cannot write"), iso);
        free(iso);
        return st;
    }
    free(*path);
    *path = iso;
    return MADRIP_OK;
}

/* The album's directory for format @i, as its first audio track's file
 * would be named: where the disc's one file goes, and a rip of data
 * tracks alone (the first format's), beside where the audio would.  The
 * format's base directory if the disc has no audio. */
static char *album_dir_for(const madrip_rip *r, size_t i)
{
    const madrip_track *t =
        r->first_audio ? madrip_toc_track(&r->toc, r->first_audio) : NULL;
    madrip_tags *tags = t ? track_tags(r, t) : NULL;
    if (!tags)
        return madrip_strdup(r->dirs[i]);
    const madrip_encoder_info *enc = madrip_output_encoder(r->outputs[i]);
    char codec[16];
    size_t k = 0;
    for (; enc->name[k] && k < sizeof(codec) - 1; k++)
        codec[k] = (char)madrip_ascii_toupper((unsigned char)enc->name[k]);
    codec[k] = '\0';
    char *name = NULL;
    madrip_error e;
    if (!tags_set(tags, "CODEC", codec) || !tags_set(tags, "FORMAT", codec) ||
        !add_naming_tags(r, tags) ||
        madrip_template_path(r->naming, tags, &name, &e) != MADRIP_OK) {
        madrip_tags_free(tags);
        return madrip_strdup(r->dirs[i]);
    }
    madrip_tags_free(tags);
    size_t n = strlen(r->dirs[i]) + strlen(name) + 2;
    char *path = malloc(n);
    if (path)
        snprintf(path, n, "%s/%s", r->dirs[i], name);
    free(name);
    char *dir = path ? dir_of(path) : NULL;
    free(path);
    return dir;
}

static char *album_dir(const madrip_rip *r)
{
    return album_dir_for(r, 0);
}

/* Data track @n to one file, beside the first format's log. */
static madrip_status rip_data(madrip_rip *r, int n, madrip_error *err)
{
    char *name = NULL;
    madrip_status st = album_file_name(r, &name, err);
    if (st != MADRIP_OK)
        return st;
    char *dir = r->ripped_count     ? dir_of(r->ripped[0].paths[0])
                : r->image_paths[0] ? dir_of(r->image_paths[0])
                                    : album_dir(r);
    size_t size = dir ? strlen(dir) + strlen(name) + 32 : 0;
    char *path = dir ? malloc(size) : NULL;
    struct ripped *d = &r->data[r->data_count];
    if (!path) {
        free(dir);
        free(name);
        return madrip_fail_memory(err);
    }
    /* A hybrid's HFS side: madrip cannot read its files.  Where its
     * volume counts from the track, as Toast made them, an ISO keeps
     * both sides (it mounts as either), so ISO and directory both make
     * one; else it is kept raw, whole. */
    madrip_data_mode mode = r->o.data_tracks;
    const madrip_track *track = madrip_toc_track(&r->toc, n);
    bool hfs = madrip_data_track_has_hfs(r->drive, track->start);
    bool hfs_whole = hfs && madrip_data_track_hfs_in_track(
                                r->drive, track->start, track->length);
    if (hfs && mode != MADRIP_DATA_RAW && hfs_whole) {
        say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_HFS,
            N_("track %d has an HFS side (a Mac hybrid): kept as an ISO, which "
               "mounts as either side"),
            n);
        mode = MADRIP_DATA_ISO;
    } else if (hfs && mode != MADRIP_DATA_RAW) {
        say(r, MADRIP_LOG_WARNING, n, NULL, MADRIP_M_HFS_RAW,
            N_("track %d has an HFS side (a Mac hybrid) that is not where its "
               "partition map says: it is kept raw"),
            n);
        mode = MADRIP_DATA_RAW;
    }
    bool to_dir = mode == MADRIP_DATA_DIRECTORY;
    /* A directory's files come from the ISO, read beside it first. */
    snprintf(path, size, "%s/%s%s - Track %02d.%s", dir, to_dir ? "." : "",
             name, n,
             mode == MADRIP_DATA_RAW ? "bin"
             : to_dir                ? "iso.part"
                                     : "iso");
    free(dir);
    free(name);

    memset(d, 0, sizeof(*d));
    wire_track(d);
    d->paths[0] = path;
    st = madrip_path_make_parents(path, err);
    FILE *f = st == MADRIP_OK ? madrip_fopen(path, "wb") : NULL;
    if (!f) {
        if (st == MADRIP_OK)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                  N_("%s: cannot create"), path);
        free(path);
        d->paths[0] = NULL;
        return st;
    }
    struct progress p = {r, n, 0, 1, false};
    madrip_data_options dopt;
    madrip_data_options_init(&dopt);
    dopt.mode = mode;
    dopt.max_retries = r->o.max_retries;
    dopt.sink = write_data;
    dopt.sink_data = f;
    dopt.progress = on_progress;
    dopt.progress_data = &p;
    dopt.cancel = progress_cancelled;
    dopt.cancel_data = &p;
    st =
        madrip_read_data_track_into(r->drive, &r->toc, n, &dopt, &d->data, err);
    if (fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    if (st != MADRIP_OK) {
        if (st == MADRIP_ERR_WRITE)
            madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                             N_("%s: cannot write"), path);
        madrip_remove(path);
        free(path);
        d->paths[0] = NULL;
        return st;
    }
    /* An ISO that mounts: its addresses counted from the track. */
    if (mode == MADRIP_DATA_ISO || to_dir) {
        madrip_error e;
        if (madrip_iso_relocate_into(path, d->data.start, &d->iso, &e) !=
            MADRIP_OK) {
            iso_problem(d, &e);
            say_error(r, MADRIP_LOG_WARNING, n, &e);
        }
        if (d->iso.addresses &&
            (st = file_crc32(path, &d->data.crc32, err)) != MADRIP_OK) {
            free(path);
            d->paths[0] = NULL;
            return st;
        }
    }
    if (to_dir && (st = extract_data(r, n, &path, d, err)) != MADRIP_OK) {
        free(path);
        d->paths[0] = NULL;
        return st;
    }
    d->paths[0] = path;
    d->pub.number = n;
    d->pub.is_data = true;
    d->pub.kept_as = d->pub.extracted || !to_dir ? mode : MADRIP_DATA_ISO;
    d->pub.hfs = hfs;
    d->pub.first_session = track->session <= 1;
    d->pub.path_count = 1;
    d->stats.sectors = d->data.sectors;
    d->stats.read_errors = d->data.read_errors;
    d->sums.crc32 = d->data.crc32;
    r->data_count++;
    if (d->data.edc_errors) {
        r->data_misread++;
        say_n(r, MADRIP_LOG_WARNING, n, MADRIP_M_EDC,
              (unsigned long)d->data.edc_errors,
              NN_("track %d: %d sector is not as its EDC says, read again as "
                  "often as a read error is: misread, not exact",
                  "track %d: %d sectors are not as their EDC says, read again "
                  "as often as a read error is: misread, not exact"),
              n, d->data.edc_errors);
    }
    if (d->data.left_out)
        say_n(r, MADRIP_LOG_INFO, n, MADRIP_M_RUN_OUT,
              (unsigned long)d->data.left_out,
              NN_("track %d: its last %d sector is run-out, not user data: "
                  "left out of the ISO",
                  "track %d: its last %d sectors are run-out, not user data: "
                  "left out of the ISO"),
              n, d->data.left_out);
    settle_track(&d->pub);
    if (r->cb.track_done)
        r->cb.track_done(r->cb.callback_data, &d->pub);
    return MADRIP_OK;
}

/* The log, and (for a whole disc) the cue sheet, next to each format's
 * first track. */
/* " (track 56)", " (tracks 3, 7-9, 56)": the tracks a rip of some of
 * them took, for its log's name, so that it leaves a whole rip's log
 * be.  " (14 tracks)" where the list would make too long a file name. */
static char *tracks_note_of(const bool *took, size_t name_len)
{
    int count = 0;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++)
        count += took[n];
    madrip_strbuf t = {0};
    madrip_strbuf_addf(&t, " (track%s ", count == 1 ? "" : "s");
    bool first = true;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        if (!took[n])
            continue;
        int last = n;
        while (last < MADRIP_MAX_TRACKS && took[last + 1])
            last++;
        madrip_strbuf_addf(&t, "%s%d", first ? "" : ", ", n);
        if (last > n)
            madrip_strbuf_addf(&t, "-%d", last);
        first = false;
        n = last;
    }
    madrip_strbuf_addf(&t, ")");
    /* A file name's 255 bytes, ".log" included. */
    if (!t.failed && name_len + t.len + 4 > 255) {
        madrip_strbuf_free(&t);
        madrip_strbuf_addf(&t, " (%d tracks)", count);
    }
    if (t.failed) {
        free(t.s);
        return NULL;
    }
    return t.s;
}

static char *tracks_note(const madrip_rip *r, size_t name_len)
{
    bool took[MADRIP_MAX_TRACKS + 1] = {false};
    for (int i = 0; i < r->ripped_count; i++)
        took[r->ripped[i].pub.number] = r->ripped[i].pub.number > 0;
    for (int i = 0; i < r->data_count; i++)
        took[r->data[i].pub.number] = true;
    return tracks_note_of(took, name_len);
}

static madrip_status write_reports(madrip_rip *r, bool whole, madrip_error *err)
{
    if (r->to_stdout || (!r->ripped_count && !r->data_count))
        return MADRIP_OK;
    char *name = NULL;
    madrip_status st = album_file_name(r, &name, err);
    if (st != MADRIP_OK)
        return st;
    /* Some of the tracks: the log says which in its name. */
    char *log_name = NULL;
    if (!whole) {
        char *note = tracks_note(r, strlen(name));
        size_t n = note ? strlen(name) + strlen(note) + 1 : 0;
        if (note && (log_name = malloc(n)))
            snprintf(log_name, n, "%s%s", name, note);
        free(note);
        if (!log_name) {
            free(name);
            return madrip_fail_memory(err);
        }
    }

    madrip_strbuf log = {0};
    build_log(r, &log);
    char sum[MADRIP_RIP_LOG_CHECKSUM_SIZE];
    if (log.failed || madrip_rip_log_checksum(log.s, log.len, sum, sizeof(sum),
                                              err) != MADRIP_OK) {
        free(name);
        free(log_name);
        free(log.s);
        return madrip_fail_memory(err);
    }

    char comment[MADRIP_APP_NAME_MAX + MADRIP_APP_VERSION_MAX + 2];
    madrip_ctx_application(r->ctx, false, comment, sizeof(comment));
    /* Only data tracks: one log, beside the first. */
    size_t logs = r->ripped_count ? r->output_count : 1;
    for (size_t k = 0; k < logs && st == MADRIP_OK; k++) {
        char *dir = dir_of(r->ripped_count ? r->ripped[0].paths[k]
                                           : r->data[0].paths[0]);
        size_t n =
            dir ? strlen(dir) + strlen(log_name ? log_name : name) + 8 : 0;
        char *path = dir ? malloc(n) : NULL;
        if (!path) {
            free(dir);
            st = madrip_fail_memory(err);
            break;
        }

        snprintf(path, n, "%s/%s.log", dir, log_name ? log_name : name);
        st = madrip_path_make_parents(path, err);
        FILE *f = st == MADRIP_OK ? madrip_fopen(path, "wb") : NULL;
        if (!f && st == MADRIP_OK)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                  N_("%s: cannot create"), path);
        bool ok = f && fwrite(log.s, 1, log.len, f) == log.len &&
                  fprintf(f, "%s\n", sum) >= 0;
        if (f && fclose(f) != 0)
            ok = false;
        if (st == MADRIP_OK && !ok)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
        if (st == MADRIP_OK && k == 0 && !(r->log_path = madrip_strdup(path)))
            st = madrip_fail_memory(err);
        if (st == MADRIP_OK)
            st = save_cover(r, dir, !whole, err);

        if (st == MADRIP_OK && r->image_tags) {
            /* One file: every track in it. */
            madrip_cue_file files[MADRIP_MAX_TRACKS + 1];
            int count = 0;
            for (int i = 0; i < r->ripped_count; i++) {
                files[count].number = r->ripped[i].pub.number;
                files[count].data_mode = 0;
                files[count].path = r->image_paths[k];
                files[count].deemphasized = r->ripped[i].pub.deemphasized;
                files[count++].tags = r->ripped[i].tags;
            }
            char *file = relative_to(dir, r->image_paths[k]);
            snprintf(path, n, "%s/%s.cue", dir, name);
            st = file ? madrip_cue_write_image(path, &r->toc, r->image_tags,
                                               file, r->image_start, files,
                                               (size_t)count, comment, err)
                      : madrip_fail_memory(err);
            free(file);
            r->cue_sheet = st == MADRIP_OK;
        } else if (st == MADRIP_OK && whole) {
            /* The audio tracks', and the data tracks kept raw (a
             * mixed-mode disc's, an Enhanced CD's in its own session), in
             * the order of the disc. */
            madrip_cue_file files[2 * MADRIP_MAX_TRACKS + 1];
            char *rel[2 * MADRIP_MAX_TRACKS + 1] = {NULL};
            int count = 0, wanted = 0, a = 0, x = 0;
            while (a < r->ripped_count || x < r->data_count) {
                const madrip_rip_track *dt =
                    x < r->data_count ? &r->data[x].pub : NULL;
                bool data = dt && (a == r->ripped_count ||
                                   dt->number < r->ripped[a].pub.number);
                if (data) {
                    x++;
                    if (dt->kept_as != MADRIP_DATA_RAW ||
                        (dt->data->mode != 1 && dt->data->mode != 2))
                        continue;
                    rel[wanted] = relative_to(dir, dt->paths[0]);
                    files[wanted].number = dt->number;
                    files[wanted].path = rel[wanted];
                    files[wanted].tags = NULL;
                    files[wanted].deemphasized = false;
                    files[wanted].data_mode = dt->data->mode;
                } else {
                    const struct ripped *rp = &r->ripped[a++];
                    rel[wanted] = relative_to(dir, rp->paths[k]);
                    files[wanted].number = rp->pub.number;
                    files[wanted].path = rel[wanted];
                    files[wanted].tags = rp->tags;
                    files[wanted].deemphasized = rp->pub.deemphasized;
                    files[wanted].data_mode = 0;
                }
                count += rel[wanted] != NULL;
                wanted++;
            }
            snprintf(path, n, "%s/%s.cue", dir, name);
            if (count != wanted)
                st = madrip_fail_memory(err);
            else
                st = madrip_cue_write(path, &r->toc, r->ripped[0].tags, files,
                                      (size_t)count, comment, err);
            for (int i = 0; i < wanted; i++)
                free(rel[i]);
            r->cue_sheet = st == MADRIP_OK;
        }
        free(path);
        free(dir);
    }
    if (!whole)
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_NO_CUE,
            N_("only some tracks were ripped, so there is no cue sheet"));
    free(name);
    free(log_name);
    free(log.s);
    return st;
}

/* --------------------------------------------------------------------- */
/* The rip                                                                */

/* What a rip's files there already come to: the first, and how many
 * more. */
struct taken {
    char *first;
    int more;
};

/* Note @path (taken over) if it is there. */
static void note_taken(struct taken *t, char *path)
{
    int64_t age;
    if (path && madrip_file_age(path, &age) && !t->first)
        t->first = path;
    else {
        t->more += path && madrip_file_age(path, &age);
        free(path);
    }
}

/* @dir/@name@suffix, noted if it is there. */
static void note_taken_in(struct taken *t, const char *dir, const char *name,
                          const char *suffix)
{
    size_t n = strlen(dir) + strlen(name) + strlen(suffix) + 2;
    char *path = malloc(n);
    if (path)
        snprintf(path, n, "%s/%s%s", dir, name, suffix);
    note_taken(t, path);
}

/* The files the rip would write, refused if any is there already (unless
 * overwrite), before anything is read: two discs no database knows are
 * named alike.  Each chosen track's in each format (or the one file),
 * the hidden track's if there may be one, each data track's however it
 * ends up kept, and the log beside the first, named for the tracks if
 * they are some.  Not the cover, which save_cover() leaves be. */
static madrip_status check_unwritten(madrip_rip *r, const bool *chosen,
                                     bool whole, madrip_error *err)
{
    if (r->o.overwrite || r->to_stdout || (r->o.resume && !r->o.single_file))
        return MADRIP_OK;
    char *name = NULL;
    madrip_status st = album_file_name(r, &name, err);
    if (st != MADRIP_OK)
        return st;
    /* Some tracks: the log's name says which, as write_reports() has it. */
    char *log_name = NULL;
    if (!whole) {
        bool took[MADRIP_MAX_TRACKS + 1] = {false};
        bool data = r->o.data_tracks != MADRIP_DATA_NONE;
        for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
            const madrip_track *t = madrip_toc_track(&r->toc, n);
            took[n] = chosen[n] && t && (t->audio || data);
        }
        char *note = tracks_note_of(took, strlen(name));
        size_t n = note ? strlen(name) + strlen(note) + 1 : 0;
        if (note && (log_name = malloc(n)))
            snprintf(log_name, n, "%s%s", name, note);
        free(note);
        if (!log_name) {
            free(name);
            return madrip_fail_memory(err);
        }
    }
    /* Track 0, ripped (and kept unless silent) with track 1. */
    const madrip_track *first = &r->toc.tracks[0];
    bool hidden = !r->o.single_file && r->toc.track_count && first->audio &&
                  first->start > 0 && first->number == r->first_audio &&
                  chosen[first->number];
    struct taken taken = {NULL, 0};
    char *data_dir = NULL; /* beside the first format's log */
    for (size_t i = 0; i < r->output_count && st == MADRIP_OK; i++) {
        const madrip_encoder_info *enc = madrip_output_encoder(r->outputs[i]);
        char *beside = NULL; /* the first file: the log goes beside it */
        if (r->o.single_file) {
            size_t n =
                strlen(r->dirs[i]) + strlen(name) + strlen(enc->extension) + 3;
            if ((beside = malloc(n)))
                snprintf(beside, n, "%s/%s.%s", r->dirs[i], name,
                         enc->extension);
            note_taken(&taken, beside ? madrip_strdup(beside) : NULL);
        }
        for (int n = hidden ? 0 : 1;
             n <= MADRIP_MAX_TRACKS && !r->o.single_file && st == MADRIP_OK;
             n++) {
            madrip_track zero = {0};
            const madrip_track *t = madrip_toc_track(&r->toc, n);
            if (n == 0) {
                zero.number = 0;
                zero.audio = true;
                t = &zero;
            } else if (!chosen[n] || !t->audio) {
                continue;
            }
            madrip_tags *tags = track_tags(r, t);
            if (tags && n == 0 && !madrip_tags_get(tags, "TITLE") &&
                !tags_set(tags, "TITLE", "Hidden track")) {
                madrip_tags_free(tags);
                tags = NULL;
            }
            char *path = NULL;
            st = tags ? track_path(r, i, tags, &path, err)
                      : madrip_fail_memory(err);
            madrip_tags_free(tags);
            if (st == MADRIP_OK && n > 0 && !beside)
                beside = madrip_strdup(path);
            note_taken(&taken, path);
        }
        char *dir = beside ? dir_of(beside) : NULL;
        if (st == MADRIP_OK && dir)
            note_taken_in(&taken, dir, log_name ? log_name : name, ".log");
        if (i == 0)
            data_dir = dir;
        else
            free(dir);
        free(beside);
    }
    /* Data tracks: raw, an ISO, or a directory, as they turn out. */
    if (!data_dir && st == MADRIP_OK)
        data_dir = album_dir(r);
    for (int n = 1; n <= MADRIP_MAX_TRACKS && st == MADRIP_OK && data_dir &&
                    r->o.data_tracks != MADRIP_DATA_NONE;
         n++) {
        const madrip_track *t = madrip_toc_track(&r->toc, n);
        if (!chosen[n] || !t || t->audio)
            continue;
        char suffix[32];
        for (int k = 0; k < 3; k++) {
            snprintf(suffix, sizeof(suffix), " - Track %02d%s", n,
                     k == 0   ? ".bin"
                     : k == 1 ? ".iso"
                              : "");
            note_taken_in(&taken, data_dir, name, suffix);
        }
    }
    free(data_dir);
    free(log_name);
    free(name);
    if (st == MADRIP_OK && taken.first) {
        if (!taken.more)
            st = madrip_fail(err, MADRIP_ERR_EXISTS, MADRIP_E_EXISTS,
                             N_("%s is there already: it is not written over"),
                             taken.first);
        else
            st = madrip_fail_n(
                err, MADRIP_ERR_EXISTS, MADRIP_E_EXISTS_MORE,
                (unsigned long)taken.more,
                NN_("%s is there already, and %d more of the rip's files: they "
                    "are not written over",
                    "%s is there already, and %d more of the rip's files: they "
                    "are not written over"),
                taken.first, taken.more);
    }
    free(taken.first);
    return st;
}

/* Undo what verify_track() counted of @pub, to check it again. */
static void forget_verified(madrip_rip *r, struct ripped *d)
{
    madrip_rip_track *pub = &d->pub;
    if (pub->ar_checked) {
        if (d->ar.silent && !d->ar.accurate) {
            r->silent--;
        } else {
            r->checked--;
            r->accurate -= d->ar.accurate;
        }
    }
    if (pub->ctdb_checked) {
        r->ctdb_checked--;
        r->ctdb_accurate -= d->ctdb.accurate;
    }
    if (pub->verified) {
        r->verified--;
        r->verified_by[pub->verified_by]--;
    } else if (r->o.verify_count) {
        r->unverified--;
        r->contradicted -= pub->contradicted;
    }
    pub->ar_checked = pub->ctdb_checked = false;
    pub->verified = pub->contradicted = pub->shifted = false;
    memset(&d->ar, 0, sizeof(d->ar));
    memset(&d->ctdb, 0, sizeof(d->ctdb));
    d->ar.size = sizeof(d->ar);
    d->ctdb.size = sizeof(d->ctdb);
}

/* Remove what a repair wrote into @dir, and @dir. */
static void remove_repair_dir(const madrip_repair_report *rep, const char *dir)
{
    for (size_t i = 0; rep && i < rep->written_count; i++)
        madrip_remove(rep->written[i]);
    madrip_rmdir(dir);
}

static const char *base_name(const char *path)
{
    const char *b = path;
    for (const char *p = path; *p; p++)
        if (*p == '/' || *p == '\\')
            b = p + 1;
    return b;
}

/* Tracks of a whole rip the CTDB contradicts, repaired from its parity
 * data (madrip_repair_files()) into a directory beside each format's
 * files, then moved over them; their checksums read again from the
 * files, checked again, and the cue sheets and log written again. */
static madrip_status repair_rip(madrip_rip *r, bool whole, madrip_error *err)
{
    if (!r->o.repair || r->o.test || r->to_stdout || !whole || !r->cue_sheet ||
        !verifies_by(r, MADRIP_VERIFY_CTDB) || !r->ctdb ||
        !madrip_ctdb_count(r->ctdb))
        return MADRIP_OK;
    bool wanted = false;
    for (int i = 0; i < r->ripped_count; i++) {
        const madrip_rip_track *pub = &r->ripped[i].pub;
        if (pub->number && !pub->verified && pub->ctdb_checked &&
            pub->ctdb->in_database)
            wanted = true;
    }
    if (!wanted)
        return MADRIP_OK;
    for (int i = 0; i < r->ripped_count; i++)
        if (r->ripped[i].pub.deemphasized) {
            snprintf(r->repair_note, sizeof(r->repair_note),
                     "not tried: de-emphasised tracks are not the audio "
                     "the CTDB's parity data is of");
            return MADRIP_OK;
        }
    for (size_t k = 0; k < r->output_count; k++)
        if (!madrip_output_encoder(r->outputs[k])->lossless) {
            snprintf(r->repair_note, sizeof(r->repair_note),
                     "not tried: %s is not lossless; madrip repair can "
                     "repair the rip's lossless files",
                     madrip_output_encoder(r->outputs[k])->name);
            say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_REPAIR_LOSSY,
                N_("the CTDB contradicts some tracks; the rip is not all "
                   "lossless, so it is not repaired"));
            return MADRIP_OK;
        }
    say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_REPAIRING,
        N_("the CTDB contradicts some tracks: repairing them from its parity "
           "data"));
    char *name = NULL;
    madrip_status st = album_file_name(r, &name, err);
    if (st != MADRIP_OK)
        return st;
    bool any = false;
    for (size_t k = 0; k < r->output_count && st == MADRIP_OK; k++) {
        char *dir = dir_of(r->ripped[0].paths[k]);
        size_t n = dir ? strlen(dir) + strlen(name) + 8 : 0;
        char *cue = dir ? malloc(n) : NULL;
        char *tmp = dir ? join_dir(dir, ".madrip-repair") : NULL;
        if (!cue || !tmp) {
            free(dir);
            free(cue);
            free(tmp);
            st = madrip_fail_memory(err);
            break;
        }
        snprintf(cue, n, "%s/%s.cue", dir, name);
        status_phase(r, 0, MADRIP_RIP_REPAIRING);
        madrip_repair_options ro;
        madrip_repair_options_init(&ro);
        ro.cue = cue;
        ro.log = r->log_path;
        ro.out_dir = tmp;
        ro.ctdb_server = r->o.ctdb_server;
        ro.ctdb_parity_server = r->o.ctdb_parity_server;
        ro.cancel = cancelled;
        ro.cancel_data = r;
        madrip_error e;
        madrip_repair_report *rep = madrip_repair_files(r->ctx, &ro, &e);
        if (!rep) {
            if (e.status == MADRIP_ERR_CANCELLED)
                st = madrip_error_forward(err, &e);
            char why[sizeof(r->repair_note) - sizeof("failed: ")];
            madrip_error_log(&e, why, sizeof(why));
            snprintf(r->repair_note, sizeof(r->repair_note), "failed: %s", why);
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_REPAIR_FAILED,
                N_("the repair failed: %s"), e.message);
            madrip_rmdir(tmp);
        } else if (rep->outcome != MADRIP_REPAIR_DONE) {
            if (rep->outcome == MADRIP_REPAIR_NOT_NEEDED) {
                snprintf(r->repair_note, sizeof(r->repair_note),
                         "not needed: an entry's rips are this rip");
                say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_REPAIR_NOT_NEEDED,
                    N_("repair: not needed: an entry's rips are this rip"));
            } else {
                char why[sizeof(r->repair_note) - sizeof("none: ")];
                madrip_error_log(&rep->why, why, sizeof(why));
                snprintf(r->repair_note, sizeof(r->repair_note), "none: %s",
                         why);
                say(r, MADRIP_LOG_INFO, -1, &rep->why, MADRIP_M_REPAIR_NONE,
                    N_("no repair: %s"), rep->why.message);
            }
            remove_repair_dir(rep, tmp);
        } else {
            /* The disc's one file over the rip's; or each repaired
             * track's. */
            const char *image = r->image_paths[k];
            const char *from = NULL;
            for (size_t w = 0; image && w < rep->written_count && !from; w++)
                if (strcmp(base_name(rep->written[w]), base_name(image)) == 0)
                    from = rep->written[w];
            if (image && (!from || madrip_rename(from, image) != 0))
                st = madrip_fail_file(err, MADRIP_ERR_WRITE,
                                      MADRIP_E_FILE_REPLACE,
                                      N_("%s: cannot replace it"), image);
            for (size_t j = 0; j < rep->track_count && st == MADRIP_OK; j++) {
                const madrip_repair_track *rt = madrip_repair_track_at(rep, j);
                struct ripped *d = NULL;
                for (int i = 0; i < r->ripped_count && !d; i++)
                    if (r->ripped[i].pub.number == rt->number)
                        d = &r->ripped[i];
                if (!rt->samples_fixed || !d)
                    continue;
                if (image) {
                    d->pub.repaired_samples = rt->samples_fixed;
                    any = true;
                    continue;
                }
                if (!d->paths[k])
                    continue;
                from = NULL;
                for (size_t w = 0; w < rep->written_count && !from; w++)
                    if (strcmp(base_name(rep->written[w]),
                               base_name(d->paths[k])) == 0)
                        from = rep->written[w];
                if (!from || madrip_rename(from, d->paths[k]) != 0) {
                    st = madrip_fail_file(
                        err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REPLACE,
                        N_("%s: cannot replace it"), d->paths[k]);
                    break;
                }
                d->pub.repaired_samples = rt->samples_fixed;
                any = true;
            }
            if (k == 0)
                snprintf(r->repair_note, sizeof(r->repair_note),
                         "from the CTDB's parity data, entry %u (%d of %d "
                         "rips)%s: %" PRId64 " samples",
                         rep->entry_id, rep->confidence, rep->total,
                         rep->offset ? ", another pressing's" : "",
                         (rep->words_fixed / 2));
            remove_repair_dir(rep, tmp);
        }
        madrip_repair_report_free(rep);
        free(dir);
        free(cue);
        free(tmp);
        if (!any)
            break; /* the first format's tells for all */
    }
    if (st != MADRIP_OK || !any) {
        free(name);
        return st;
    }

    /* The repaired tracks' checksums, from their files, checked again. */
    char *dir = dir_of(r->ripped[0].paths[0]);
    size_t n = dir ? strlen(dir) + strlen(name) + 8 : 0;
    char *cue = dir ? malloc(n) : NULL;
    if (!cue) {
        free(dir);
        free(name);
        return madrip_fail_memory(err);
    }
    snprintf(cue, n, "%s/%s.cue", dir, name);
    madrip_verify_options vo;
    madrip_verify_options_init(&vo);
    vo.cue = cue;
    vo.log = r->log_path;
    vo.verify_count = 0;
    madrip_error e;
    madrip_verify_report *vr = madrip_verify_files(r->ctx, &vo, &e);
    free(dir);
    free(cue);
    free(name);
    if (!vr)
        return madrip_wrap(err, &e, N_("the repaired rip"));
    for (int i = 0; i < r->ripped_count; i++) {
        struct ripped *d = &r->ripped[i];
        madrip_rip_track *pub = &d->pub;
        if (!pub->repaired_samples)
            continue;
        for (size_t j = 0; j < vr->count; j++) {
            const madrip_verify_track *vt = madrip_verify_track_at(vr, j);
            if (vt->number == pub->number) {
                d->sums = vt->sums;
                break;
            }
        }
        forget_verified(r, d);
        r->cap_track = -1; /* its samples as read are not the files' */
        verify_track(r, pub->number, madrip_toc_track(&r->toc, pub->number), d,
                     err);
        settle_track(pub);
        r->repaired++;
        if (pub->verified)
            say(r, MADRIP_LOG_INFO, pub->number, NULL, MADRIP_M_REPAIRED,
                N_("track %d: %" PRId64 " samples repaired from the CTDB's "
                   "parity data: verified"),
                pub->number, pub->repaired_samples);
        else
            say(r, MADRIP_LOG_WARNING, pub->number, NULL,
                MADRIP_M_REPAIRED_UNVERIFIED,
                N_("track %d: %" PRId64 " samples repaired from the CTDB's "
                   "parity data, but it is still not verified"),
                pub->number, pub->repaired_samples);
    }
    madrip_verify_report_free(vr);
    free(r->log_path);
    r->log_path = NULL;
    return write_reports(r, whole, err);
}

static madrip_status rip_run_in(madrip_rip *r, const int *tracks, size_t count,
                                madrip_error *err)
{
    if (!r)
        return madrip_fail_arguments(err, __func__);
    if (!r->drive)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__, "madrip_rip_open");
    r->completed = false;
    if (check_cancel(r, err) != MADRIP_OK)
        return MADRIP_ERR_CANCELLED;

    /* What is refused before anything is read leaves the session to run
     * again: another selection, or overwrite set. */
    if (!tracks != !count)
        return madrip_fail_arguments(err, __func__);
    bool chosen[MADRIP_MAX_TRACKS + 1] = {false};
    for (size_t i = 0; i < count; i++) {
        if (tracks[i] < 1 || tracks[i] > MADRIP_MAX_TRACKS)
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_NO_TRACK,
                               N_("the disc has no track %d"), tracks[i]);
        chosen[tracks[i]] = true;
    }
    int audio_chosen = 0;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        const madrip_track *t = madrip_toc_track(&r->toc, n);
        bool data = r->o.data_tracks != MADRIP_DATA_NONE;
        if (!tracks)
            chosen[n] = t && (t->audio || data);
        if (chosen[n] && (!t || (!t->audio && !data)))
            return (t ? madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    MADRIP_E_TRACK_DATA_OPTION,
                                    N_("track %d is a data track, which "
                                       "data_tracks raw or iso keeps"),
                                    n)
                      : madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    MADRIP_E_NO_TRACK,
                                    N_("the disc has no track %d"), n));
        audio_chosen += chosen[n] && t->audio;
        if (r->o.single_file && t && t->audio && !chosen[n])
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_SINGLE_FILE_ALL,
                               N_("one file holds the whole disc: track %d "
                                  "cannot be left out"),
                               n);
    }
    if (r->audio_count == 0)
        return madrip_fail(err, MADRIP_ERR_NOT_AUDIO, MADRIP_E_NO_AUDIO,
                           N_("no audio tracks"));
    if (r->to_stdout && !r->o.test && audio_chosen > 1 && !r->o.single_file &&
        strcmp(madrip_output_encoder(r->outputs[0])->name, "pcm") != 0)
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_STDOUT_TRACKS,
            N_("standard output takes one %s track, or several of pcm"),
            madrip_output_encoder(r->outputs[0])->name);

    /* A whole rip: every track of the audio session. */
    bool whole_chosen = true;
    for (int i = 0, audio = 0; i < r->toc.track_count; i++) {
        if (r->toc.tracks[i].audio) {
            audio = 1;
            whole_chosen = whole_chosen && chosen[r->toc.tracks[i].number];
        } else if (audio) {
            break;
        }
    }
    madrip_status st = check_unwritten(r, chosen, whole_chosen, err);
    if (st != MADRIP_OK)
        return st;
    if (r->ran)
        reset_run(r); /* the last run's tracks and reports go */
    r->ran = true;
    if (r->o.test && r->o.directory && *r->o.directory) {
        /* For the reads' temporary files. */
        char *dot = join_dir(r->o.directory, ".");
        st = dot ? madrip_path_make_parents(dot, err) : MADRIP_ERR_NO_MEMORY;
        free(dot);
        if (st != MADRIP_OK)
            return st == MADRIP_ERR_NO_MEMORY ? madrip_fail_memory(err) : st;
    }
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        char *dot = join_dir(r->dirs[i], ".");
        st = dot ? madrip_path_make_parents(dot, err) : MADRIP_ERR_NO_MEMORY;
        free(dot);
        if (st != MADRIP_OK)
            return st == MADRIP_ERR_NO_MEMORY ? madrip_fail_memory(err) : st;
    }

    /* The pregaps, for the cue sheet (a drive's from its Q sub-channel). */
    if (!r->to_stdout) {
        madrip_read_options ro;
        madrip_read_options_init(&ro);
        ro.cancel = cancelled;
        ro.cancel_data = r;
        ro.max_retries = r->o.max_retries;
        madrip_error e;
        if (madrip_read_pregaps(r->drive, &r->toc, &ro, &e) != MADRIP_OK)
            say(r, MADRIP_LOG_WARNING, -1, &e, MADRIP_M_PREGAPS_FAILED,
                N_("%s; the cue sheet will lack the pregaps"), e.message);
    }

    if (verifies_by(r, MADRIP_VERIFY_ACCURATERIP) &&
        (st = fetch_accuraterip(r, err)) != MADRIP_OK)
        return st;
    if (verifies_by(r, MADRIP_VERIFY_CTDB) &&
        (st = fetch_ctdb(r, err)) != MADRIP_OK)
        return st;
    if ((st = resolve_offset(r, err)) != MADRIP_OK)
        return st;
    if (!r->o.test && (st = fetch_cover(r, err)) != MADRIP_OK)
        return st;
    if (r->o.replaygain && !r->o.test) {
        madrip_error e;
        if (!(r->rg = madrip_replaygain_new(&e)))
            return madrip_error_forward(err, &e);
    }
    if (r->to_stdout && r->rg)
        say(r, MADRIP_LOG_INFO, -1, NULL, MADRIP_M_STDOUT_REPLAYGAIN,
            N_("standard output cannot be tagged afterwards: the ReplayGain is "
               "only shown"));

    status_start(r, chosen);
    /* Before track 1, when it is ripped (not to standard output, which
     * could not take back silence). */
    snprintf(r->htoa_note, sizeof(r->htoa_note), "not read");
    if (r->o.single_file) {
        if ((st = rip_image(r, err)) != MADRIP_OK)
            return st;
    } else if (r->toc.track_count && chosen[r->toc.tracks[0].number] &&
               r->toc.tracks[0].number == r->first_audio && !r->to_stdout &&
               (st = rip_htoa(r, err)) != MADRIP_OK)
        return st;
    for (int n = 1; n <= MADRIP_MAX_TRACKS && !r->o.single_file; n++) {
        const madrip_track *t = madrip_toc_track(&r->toc, n);
        if (chosen[n] && t->audio && (st = rip_track(r, n, err)) != MADRIP_OK)
            return st;
    }
    if (!r->o.single_file && (st = secure_reads(r, err)) != MADRIP_OK)
        return st;
    status_reads_done(r);
    /* Data tracks, beside the audio's log. */
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        const madrip_track *t = madrip_toc_track(&r->toc, n);
        if (chosen[n] && !t->audio) {
            if (r->o.test) {
                say(r, MADRIP_LOG_INFO, n, NULL, MADRIP_M_DATA_TEST,
                    N_("track %d, data, is not read in a test"), n);
                continue;
            }
            if (r->to_stdout) {
                say(r, MADRIP_LOG_WARNING, n, NULL, MADRIP_M_DATA_STDOUT,
                    N_("track %d, data, is not kept: the audio goes to "
                       "standard output"),
                    n);
                continue;
            }
            if ((st = rip_data(r, n, err)) != MADRIP_OK)
                return st;
        }
    }

    /* Album gain: over every track ripped, so for some it covers those. */
    if (r->rg && r->ripped_count) {
        if ((st = madrip_replaygain_album(r->rg, &r->album, err)) != MADRIP_OK)
            return st;
        r->album_gain = true;
        /* The disc's one file: the album's gain is its own too. */
        if (r->image_tags) {
            if ((st = madrip_gain_to_tags(&r->album, false, r->o.true_peak,
                                          r->image_tags, err)) != MADRIP_OK ||
                (st = madrip_gain_to_tags(&r->album, true, r->o.true_peak,
                                          r->image_tags, err)) != MADRIP_OK)
                return st;
            for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
                madrip_error e;
                if (madrip_output_update_tags(r->outputs[i], r->image_paths[i],
                                              r->image_tags, &e) != MADRIP_OK)
                    say_error(r, MADRIP_LOG_WARNING, -1, &e);
            }
        }
        for (int i = 0; i < r->ripped_count && !r->image_tags; i++) {
            if ((st = madrip_gain_to_tags(&r->album, true, r->o.true_peak,
                                          r->ripped[i].tags, err)) != MADRIP_OK)
                return st;
            update_tags(r, &r->ripped[i]);
        }
    }

    /* A cue sheet needs every track of the audio session. */
    bool whole = r->ripped_count > 0;
    int audio_end = -1;
    for (int i = 0; i < r->toc.track_count; i++) {
        if (r->toc.tracks[i].audio)
            audio_end = i;
        else if (audio_end >= 0)
            break;
    }
    for (int i = 0; i <= audio_end; i++)
        if (r->toc.tracks[i].audio && !chosen[r->toc.tracks[i].number])
            whole = false;
    /* A speed left as it was, but changed for paranoia's reads: the
     * fastest again. */
    if (r->o.speed == -1 && r->speed_set != -1 &&
        r->speed_set != MADRIP_SPEED_MAX) {
        madrip_error se;
        madrip_drive_set_speed(r->drive, MADRIP_SPEED_MAX, &se);
        r->speed_set = MADRIP_SPEED_MAX;
    }
    if ((st = write_reports(r, whole, err)) != MADRIP_OK)
        return st;
    if ((st = repair_rip(r, whole, err)) != MADRIP_OK)
        return st;
    r->completed = true;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_run(madrip_rip *r, const int *tracks, size_t count,
                             madrip_error *err)
{
    madrip_status st = enter(r, "madrip_rip_run()", err);
    if (st != MADRIP_OK)
        return st;
    return leave(r, rip_run_in(r, tracks, count, err), err);
}

const madrip_rip_summary *madrip_rip_summary_get(const madrip_rip *r)
{
    if (!r)
        return NULL;
    madrip_rip_summary *s = r->summary;
    memset(s, 0, sizeof(*s));
    s->size = sizeof(*s);
    s->tracks = r->ripped_count;
    for (int i = 0; i < r->ripped_count; i++)
        s->exact += track_exact(&r->ripped[i].pub);
    s->checked = r->checked;
    s->accurate = r->accurate;
    s->silent = r->silent;
    s->ctdb_checked = r->ctdb_checked;
    s->ctdb_accurate = r->ctdb_accurate;
    s->offset = r->offset;
    s->offset_from = r->offset_from;
    s->album_gain = r->album_gain;
    s->album = r->album;
    s->cue_sheet = r->cue_sheet;
    s->cover_art = r->cover != NULL;
    s->log_path = r->log_path;
    s->data_tracks = r->data_count;
    s->data_misread = r->data_misread;
    s->verified = r->verified;
    for (int i = 0; i < VERIFY_METHODS; i++)
        s->verified_by[i] = r->verified_by[i];
    s->unverified = r->unverified;
    s->contradicted = r->contradicted;
    s->repaired = r->repaired;
    /* Nothing ripped, or a run that ended early (cancelled, refused,
     * failed), is not a good rip whatever its tracks say. */
    s->ok = r->completed && s->tracks + s->data_tracks > 0 &&
            s->exact == s->tracks && !s->contradicted && !s->data_misread;
    s->accurate_shifted = ar_shifted(r, &s->accurate_shift);
    return s;
}

const madrip_rip_track_read *madrip_rip_track_read_at(const madrip_rip_track *t,
                                                      size_t index)
{
    if (!t || index >= t->read_count)
        return NULL;
    return &ripped_pub(t)->reads[index];
}

size_t madrip_rip_track_count(const madrip_rip *r)
{
    return r ? (size_t)r->ripped_count + (size_t)r->data_count : 0;
}

const madrip_rip_track *madrip_rip_track_at(const madrip_rip *r, size_t index)
{
    if (!r)
        return NULL;
    if (index < (size_t)r->ripped_count)
        return &r->ripped[index].pub;
    index -= (size_t)r->ripped_count;
    return index < (size_t)r->data_count ? &r->data[index].pub : NULL;
}
