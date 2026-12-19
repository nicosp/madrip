/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A rip session against the test image: test_rip DISC.cue DISC.bin.
 * No network: no AccurateRip, and CD-Text for metadata.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* mkdir, chmod, geteuid */
#endif

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <madrip/madrip.h>

#ifdef _WIN32
#include <windows.h>
/* fopen() for a UTF-8 path, as madrip opens them: the album's name, and so
 * the log's, is not ASCII. */
static FILE *utf8_fopen(const char *path, const char *mode)
{
    wchar_t wpath[1024], wmode[8];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024) ||
        !MultiByteToWideChar(CP_UTF8, 0, mode, -1, wmode, 8))
        return NULL;
    return _wfopen(wpath, wmode);
}
#define fopen utf8_fopen
#endif

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_OK(call, err)                                                    \
    do {                                                                       \
        if ((call) != MADRIP_OK) {                                             \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* A constructor's call: what it makes, set in @var, NULL a failure. */
#define CHECK_NEW(var, call, err)                                              \
    do {                                                                       \
        if (!((var) = (call))) {                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define SECTOR 2352
/* make_image.py's layout: (start, length) of each track's INDEX 01. */
static const int32_t starts[] = {0, 0, 450, 1500};
static const int32_t lengths[] = {0, 450, 1050, 700};

static const char *cue;
static unsigned char *disc; /* the image's audio */

struct seen {
    int progress, done_tracks[8], done_count;
    int progress_track;
    int64_t last_done, last_total;
    int uncoded; /* messages without a code, size or text */
    int backwards; /* progress that went back within a track */
    int stop_after; /* progress calls before stopping; 0: never */
    int stop_done;  /* tracks done before stopping; 0: never */
    /* With stop_after: madrip_rip_cancel() on it, not the callback. */
    madrip_rip *cancel_rip;
    char infos[1024];
};

static char *slurp_text(const char *path);

static void on_progress(void *opaque, int track, int64_t done, int64_t total)
{
    struct seen *s = opaque;
    s->progress++;
    if (track == s->progress_track && done < s->last_done &&
        total == s->last_total)
        s->backwards++;
    s->progress_track = track;
    s->last_done = done;
    s->last_total = total;
    if (s->cancel_rip && s->progress >= s->stop_after)
        madrip_rip_cancel(s->cancel_rip);
}

static bool on_cancelled(void *opaque)
{
    const struct seen *s = opaque;
    return (!s->cancel_rip && s->stop_after && s->progress >= s->stop_after) ||
           (s->stop_done && s->done_count >= s->stop_done);
}

static void on_message(void *opaque, const madrip_rip_message *m)
{
    struct seen *s = opaque;
    /* Every message has its code, and its size. */
    if (m->code == MADRIP_CODE_NONE || m->size != sizeof(*m) || !m->text)
        s->uncoded++;
    if (m->level == MADRIP_LOG_INFO) {
        size_t n = strlen(s->infos);
        snprintf(s->infos + n, sizeof(s->infos) - n, "%s\n", m->text);
    }
}

static void on_done(void *opaque, const madrip_rip_track *t)
{
    struct seen *s = opaque;
    if (s->done_count < 8)
        s->done_tracks[s->done_count++] = t->number;
    CHECK(t->path_count == 2);
    CHECK(t->stats->skips == 0);
    /* No database asked: exact, and nothing to vouch for it. */
    CHECK(t->exact && t->result == MADRIP_TRACK_UNVERIFIED);
}

static void options(madrip_rip_options *o, const char *dir)
{
    madrip_rip_options_init(o);
    o->device = cue;
    o->formats = "pcm,wav";
    o->directory = dir;
    o->naming = "%tracknumber%";
    o->providers = "cdtext";
    o->verify_count = 0; /* no database: no network */
    o->deemphasis = MADRIP_RIP_DEEMPHASIS_NEVER; /* track 2's, compared */
    /* The directories are the last run's: test_kept() leaves them be. */
    o->overwrite = true;
}

static unsigned char *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    unsigned char *buf = NULL;
    size_t cap = 0, n = 0;
    for (;;) {
        if (n == cap) {
            cap = cap ? 2 * cap : 1 << 20;
            unsigned char *b = realloc(buf, cap);
            if (!b)
                break;
            buf = b;
        }
        size_t got = fread(buf + n, 1, cap - n, f);
        n += got;
        if (!got)
            break;
    }
    fclose(f);
    *size = n;
    return buf;
}

static bool exists(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

static void test_options(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    madrip_rip *rip = NULL;

    madrip_rip_options_init(&o);
    CHECK(o.offset_auto && o.paranoia == MADRIP_PARANOIA_AUTO && o.replaygain &&
          o.true_peak);
    CHECK(o.verify_count == 2 && o.verify[0] == MADRIP_VERIFY_ACCURATERIP &&
          o.skip_unbuilt_providers && !o.formats);

    struct {
        const char *formats, *naming, *directory;
        bool offset_far;
    } bad[] = {
        {"ogg", NULL, NULL, false},    {"wav,wav", NULL, NULL, false},
        {"wav,", NULL, NULL, false},   {"wav", "$if(%title%", NULL, false},
        {"wav,pcm", NULL, "-", false}, {"wav", NULL, NULL, true},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        options(&o, "rip-work/bad");
        o.formats = bad[i].formats;
        if (bad[i].naming)
            o.naming = bad[i].naming;
        o.directory = bad[i].directory;
        if (bad[i].offset_far) {
            o.offset_auto = false;
            o.offset = MADRIP_MAX_OFFSET + 1;
        }
        CHECK(!(rip = madrip_rip_new(ctx, &o, NULL, &err)) &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(rip == NULL);
    }
    /* A format's option it does not take stops it, as do lines that are
     * not NAME.KEY=VALUE, whichever option they are in. */
    options(&o, "rip-work/bad");
    o.format_options = "wav.loudness=11";
    CHECK(!(rip = madrip_rip_new(ctx, &o, NULL, &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strstr(err.message, "format_options wav.loudness: ") != NULL);
    static const char *const garbled[] = {"wav", "wav.tags", ".tags=1",
                                          "wav.=1", "wav=x.tags=1"};
    for (size_t i = 0; i < sizeof(garbled) / sizeof(garbled[0]); i++) {
        options(&o, "rip-work/bad");
        o.format_options = garbled[i];
        CHECK(!(rip = madrip_rip_new(ctx, &o, NULL, &err)) &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT &&
              strstr(err.message, "is not NAME.KEY=VALUE") != NULL);
        options(&o, "rip-work/bad");
        o.provider_options = garbled[i];
        CHECK(!(rip = madrip_rip_new(ctx, &o, NULL, &err)) &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
        options(&o, "rip-work/bad");
        o.drive_options = garbled[i];
        CHECK(!(rip = madrip_rip_new(ctx, &o, NULL, &err)) &&
              err.status == MADRIP_ERR_INVALID_ARGUMENT);
    }
    /* Nothing is made before the rip runs. */
    CHECK(!exists("rip-work/bad"));
}

/* The session keeps copies of the options' strings: the caller's may
 * change, or go, once madrip_rip_new() returns. */
static void test_copied(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    char device[1024], dir[64], formats[16], naming[32];
    snprintf(device, sizeof(device), "%s", cue);
    snprintf(dir, sizeof(dir), "rip-work/copied");
    snprintf(formats, sizeof(formats), "pcm,wav");
    snprintf(naming, sizeof(naming), "%%tracknumber%%");
    options(&o, dir);
    o.device = device;
    o.formats = formats;
    o.naming = naming;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    memset(device, 'x', sizeof(device) - 1);
    memset(dir, 'x', sizeof(dir) - 1);
    memset(formats, 'x', sizeof(formats) - 1);
    memset(naming, 'x', sizeof(naming) - 1);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    const int selected[] = {1};
    CHECK_OK(madrip_rip_run(rip, selected, 1, &err), err);
    CHECK(exists("rip-work/copied/pcm/01.pcm"));
    CHECK(exists("rip-work/copied/wav/01.wav"));
    madrip_rip_free(rip);
}

static void test_some(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    struct seen s = {0};
    options(&o, "rip-work/some");
    /* Set in order, the last winning; another format's let be, and the
     * case of a name is its own. */
    o.format_options = "WAV.tags=false\r\n\nwav.tags=true\nflac.nonsense=1";
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &s;
    cb.progress = on_progress;
    cb.message = on_message;
    cb.track_done = on_done;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (!rip)
        return;
    CHECK(madrip_rip_toc(rip) == NULL);
    /* Out of order: no disc open yet. */
    CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_STATE);
    CHECK(madrip_rip_lookup(rip, &err) == MADRIP_ERR_STATE);
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK(madrip_rip_open(rip, &err) == MADRIP_ERR_STATE);
    const madrip_toc *toc = madrip_rip_toc(rip);
    CHECK(toc && toc->track_count == 3);
    CHECK(madrip_rip_drive(rip) != NULL);

    /* CD-Text: one release, by disc ID, chosen. */
    CHECK_OK(madrip_rip_lookup(rip, &err), err);
    CHECK(madrip_rip_release_count(rip) == 1);
    CHECK(madrip_rip_chosen(rip) == madrip_rip_release_at(rip, 0));
    CHECK(madrip_rip_choose(rip, 1, &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_rip_choose(rip, SIZE_MAX, &err), err);
    CHECK(madrip_rip_chosen(rip) == NULL);
    CHECK_OK(madrip_rip_choose(rip, 0, &err), err);

    const int selected[] = {2};
    CHECK_OK(madrip_rip_run(rip, selected, 1, &err), err);
    CHECK(s.done_count == 1 && s.done_tracks[0] == 2);
    CHECK(s.progress > 0 && s.progress_track == 2);
    CHECK(s.last_total > 0 && s.last_done == s.last_total);
    CHECK(strstr(s.infos, "no cue sheet") != NULL);

    const madrip_rip_track *t = madrip_rip_track_at(rip, 0);
    CHECK(t && t->number == 2 && madrip_rip_track_at(rip, 1) == NULL);
    CHECK(madrip_rip_track_count(rip) == 1 &&
          madrip_rip_track_count(NULL) == 0);
    if (t) {
        CHECK(strcmp(t->paths[0], "rip-work/some/pcm/02.pcm") == 0);
        CHECK(strcmp(t->paths[1], "rip-work/some/wav/02.wav") == 0);
        CHECK(t->gain->valid);
        CHECK(!t->ar_checked);
        size_t size = 0;
        unsigned char *pcm = read_all(t->paths[0], &size);
        CHECK(pcm && size == (size_t)lengths[2] * SECTOR &&
              memcmp(pcm, disc + (size_t)starts[2] * SECTOR, size) == 0);
        free(pcm);
    }
    madrip_rip_summary sum = *madrip_rip_summary_get(rip);
    CHECK(sum.tracks == 1 && sum.exact == 1 && sum.checked == 0);
    CHECK(sum.offset == 0 && sum.offset_from == MADRIP_RIP_OFFSET_FROM_IMAGE);
    CHECK(sum.album_gain && !sum.cue_sheet);
    CHECK(sum.log_path && exists(sum.log_path));
    /* The formats' options it was given, in the log. */
    char *log = sum.log_path ? slurp_text(sum.log_path) : NULL;
    CHECK(log && strstr(log, "pcm, wav (wav:tags=false, wav:tags=true)\n"));
    free(log);
    /* Again: the last run's results go, not added to. */
    CHECK_OK(madrip_rip_run(rip, selected, 1, &err), err);
    sum = *madrip_rip_summary_get(rip);
    CHECK(sum.tracks == 1 && sum.exact == 1 && sum.ok);
    CHECK(madrip_rip_track_at(rip, 1) == NULL);
    madrip_rip_free(rip);
}

static void test_whole(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    struct seen s = {0};
    options(&o, "rip-work/whole");
    o.formats = "pcm";
    o.replaygain = false;
    o.providers = "none";
    o.offset_auto = false;
    o.offset = 0;
    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_tags_set(tags, "ALBUM", "Given", NULL);
    o.tags = tags;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &s;
    cb.message = on_message;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK_OK(madrip_rip_lookup(rip, &err), err);
        CHECK(madrip_rip_release_count(rip) == 0);
        /* A track not on the disc, or no track a disc has; no tracks,
         * or a count without them. */
        const int selected[] = {4}, none[] = {0}, past[] = {100};
        CHECK(madrip_rip_run(rip, selected, 1, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(err.code == MADRIP_E_NO_TRACK);
        CHECK(madrip_rip_run(rip, none, 1, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_rip_run(rip, past, 1, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_rip_run(rip, selected, 0, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(madrip_rip_run(rip, NULL, 2, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        /* Twice, and out of order: tracks 1 and 2, once each. */
        const int twice[] = {2, 1, 2};
        CHECK_OK(madrip_rip_run(rip, twice, 3, &err), err);
        madrip_rip_summary sum = *madrip_rip_summary_get(rip);
        CHECK(sum.tracks == 2);
        madrip_rip_free(rip);
    }
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
        madrip_rip_summary sum = *madrip_rip_summary_get(rip);
        CHECK(sum.tracks == 3 && sum.exact == 3);
        CHECK(sum.cue_sheet && !sum.album_gain);
        CHECK(sum.offset_from == MADRIP_RIP_OFFSET_FROM_GIVEN);
        /* Named from the tags given. */
        CHECK(sum.log_path &&
              strcmp(sum.log_path,
                     "rip-work/whole/Unknown Artist - Given.log") == 0);
        CHECK(exists("rip-work/whole/Unknown Artist - Given.cue"));
        madrip_rip_free(rip);
    }
    madrip_tags_free(tags);
}

/* A rip's files there already (test_whole()'s): not written over
 * without overwrite, and nothing read. */
static void test_kept(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    struct seen s = {0};
    options(&o, "rip-work/whole");
    o.formats = "pcm";
    o.providers = "none";
    o.overwrite = false;
    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_tags_set(tags, "ALBUM", "Given", NULL);
    o.tags = tags;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &s;
    cb.progress = on_progress;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_EXISTS);
        CHECK(err.code == MADRIP_E_EXISTS_MORE &&
              strstr(err.message, "rip-work/whole/01.pcm is there already, "
                                  "and 3 more of the rip's files"));
        CHECK(s.progress == 0);
        /* Nothing ripped: not a good rip. */
        CHECK(!madrip_rip_summary_get(rip)->ok);
        /* Refused before reading: the session runs again, overwriting. */
        o.overwrite = true;
        CHECK_OK(madrip_rip_set_options(rip, &o, &err), err);
        CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
        CHECK(s.progress > 0);
        madrip_rip_free(rip);
    }
    /* One file for the disc, which is not there; its log is. */
    o.overwrite = false;
    o.single_file = true;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_EXISTS);
        CHECK(strstr(err.message, "rip-work/whole/Unknown Artist - "
                                  "Given.log is there already: "));
        madrip_rip_free(rip);
    }
    /* Its one file is never kept: resume does not write over it. */
    o.resume = true;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_EXISTS);
        madrip_rip_free(rip);
    }
    o.resume = false;
    CHECK(!exists("rip-work/whole/Unknown Artist - Given.pcm"));
    /* Some tracks, named otherwise: only their log, named for them, is
     * there already. */
    o.single_file = false;
    const int two[] = {2};
    for (int pass = 0; pass < 2; pass++) {
        o.naming = pass ? "b%tracknumber%" : "a%tracknumber%";
        o.overwrite = pass == 0;
        CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
        if (!rip)
            break;
        CHECK_OK(madrip_rip_open(rip, &err), err);
        if (pass == 0) {
            CHECK_OK(madrip_rip_run(rip, two, 1, &err), err);
        } else {
            CHECK(madrip_rip_run(rip, two, 1, &err) == MADRIP_ERR_EXISTS);
            CHECK(strstr(err.message, "rip-work/whole/Unknown Artist - Given "
                                      "(track 2).log is there already: "));
            CHECK(!exists("rip-work/whole/b02.pcm"));
        }
        madrip_rip_free(rip);
    }
    madrip_tags_free(tags);
}

/* Stopped after three sectors: by the cancel callback, or by
 * madrip_rip_cancel(). */
static void test_cancel(madrip_ctx *ctx)
{
    for (int by_call = 0; by_call < 2; by_call++) {
        madrip_error err;
        madrip_rip_options o;
        struct seen s = {0};
        options(&o, "rip-work/cancel");
        o.providers = "none";
        s.stop_after = 3;
        madrip_rip_callbacks cb;
        madrip_rip_callbacks_init(&cb);
        cb.callback_data = &s;
        cb.progress = on_progress;
        cb.cancel = on_cancelled;
        cb.message = on_message;
        cb.track_done = on_done;
        madrip_rip *rip = NULL;
        CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
        if (!rip)
            return;
        if (by_call)
            s.cancel_rip = rip;
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_CANCELLED);
        CHECK(s.done_count == 0);
        CHECK(s.progress == 3);
        /* Stopped: not a good rip, though no track it ripped was bad. */
        CHECK(!madrip_rip_summary_get(rip)->ok);
        /* The track stopped has no files left. */
        CHECK(!exists("rip-work/cancel/pcm/01.pcm"));
        CHECK(!exists("rip-work/cancel/wav/01.wav"));
        /* A cancel lasts. */
        if (by_call)
            CHECK(madrip_rip_lookup(rip, &err) == MADRIP_ERR_CANCELLED);
        madrip_rip_free(rip);
    }
    /* Stopped after a track, exact, was done: still not a good rip. */
    madrip_error err;
    madrip_rip_options o;
    struct seen s = {0};
    options(&o, "rip-work/cancel-later");
    o.providers = "none";
    s.stop_done = 1;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &s;
    cb.cancel = on_cancelled;
    cb.track_done = on_done;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK(madrip_rip_run(rip, NULL, 0, &err) == MADRIP_ERR_CANCELLED);
    const madrip_rip_summary *sum = madrip_rip_summary_get(rip);
    CHECK(sum->tracks >= 1 && sum->exact == sum->tracks);
    CHECK(!sum->ok);
    madrip_rip_free(rip);
}

/* What a callback of the session's own may do to it: read it, not
 * change it; free it, which the call under way does as it returns. */
struct reentry {
    madrip_rip *rip;
    bool free_it;
    int tried;   /* the changes tried, on the first track done */
    int refused; /* of them, refused with MADRIP_ERR_STATE */
    bool read;   /* its tracks read from the callback */
};

static void reenter(void *callback_data, const madrip_rip_track *track)
{
    struct reentry *e = callback_data;
    if (e->tried)
        return;
    madrip_error err;
    madrip_rip_options o;
    options(&o, "rip-work/reentry");
    const int one[] = {1};
    madrip_status st[] = {
        madrip_rip_open(e->rip, &err),
        madrip_rip_lookup(e->rip, &err),
        madrip_rip_search(e->rip, "a", "b", NULL, &err),
        madrip_rip_run(e->rip, one, 1, &err),
        madrip_rip_choose(e->rip, SIZE_MAX, &err),
        madrip_rip_set_options(e->rip, &o, &err),
        madrip_rip_set_album_tags(e->rip, NULL, &err),
        madrip_rip_set_track_tags(e->rip, 1, NULL, &err),
    };
    e->tried = (int)(sizeof(st) / sizeof(st[0]));
    for (int i = 0; i < e->tried; i++)
        e->refused += st[i] == MADRIP_ERR_STATE;
    e->read = madrip_rip_track_at(e->rip, 0) == track &&
              madrip_rip_toc(e->rip) != NULL;
    if (e->free_it)
        madrip_rip_free(e->rip);
}

static void test_reentry(madrip_ctx *ctx)
{
    for (int free_it = 0; free_it < 2; free_it++) {
        madrip_error err;
        madrip_rip_options o;
        options(&o, "rip-work/reentry");
        o.providers = "none";
        struct reentry e = {NULL, free_it != 0, 0, 0, false};
        madrip_rip_callbacks cb;
        madrip_rip_callbacks_init(&cb);
        cb.callback_data = &e;
        cb.track_done = reenter;
        CHECK_NEW(e.rip, madrip_rip_new(ctx, &o, &cb, &err), err);
        if (!e.rip)
            return;
        CHECK_OK(madrip_rip_open(e.rip, &err), err);
        madrip_status st = madrip_rip_run(e.rip, NULL, 0, &err);
        CHECK(e.tried == 8 && e.refused == 8 && e.read);
        if (free_it) {
            /* Freed as the run returned, which it stopped: ASan sees to
             * the rest. */
            CHECK(st == MADRIP_ERR_CANCELLED && err.code == MADRIP_E_CANCELLED);
        } else {
            CHECK(st == MADRIP_OK);
            CHECK(madrip_rip_track_at(e.rip, 2) != NULL);
            /* Once it returns, the session is the caller's again. */
            CHECK_OK(madrip_rip_choose(e.rip, SIZE_MAX, &err), err);
            madrip_rip_free(e.rip);
        }
    }
}

static char *slurp_text(const char *path)
{
    size_t size = 0;
    unsigned char *data = read_all(path, &size);
    char *text = data ? realloc(data, size + 1) : NULL;
    if (text)
        text[size] = '\0';
    else
        free(data);
    return text;
}

/* Structs of another version than this test's (see test_lib.c's
 * check_sizes()): every field is the first version's, so the oldest is
 * as long as its last field's end; 0 is refused, and so is a size short
 * of that. */
static void test_sizes(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    options(&o, "rip-work/sizes");
    o.formats = "pcm";
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    CHECK(cb.size == sizeof(cb) && !cb.callback_data && !cb.track_done &&
          !cb.status);

    o.size = 0;
    CHECK(!madrip_rip_new(ctx, &o, &cb, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    o.size = offsetof(madrip_rip_options, repair);
    CHECK(!madrip_rip_new(ctx, &o, &cb, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    o.size = sizeof(o);
    cb.size = 0;
    CHECK(!madrip_rip_new(ctx, &o, &cb, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    cb.size = sizeof(cb);

    /* The first version's, allocated as long as it is (the compiler not
     * told how long, or it would warn of it). */
    size_t first = offsetof(madrip_rip_options, repair) + sizeof(o.repair);
    volatile size_t length = first;
    madrip_rip_options *old = malloc(length);
    madrip_rip *rip = NULL;
    if (old) {
        madrip_rip_options_init_sized(old, first);
        CHECK(old->size == first && old->paranoia == MADRIP_PARANOIA_AUTO &&
              old->cover_size == 500 && !old->cover_art_server);
        memcpy((char *)old + sizeof(old->size), (char *)&o + sizeof(o.size),
               first - sizeof(o.size));
        CHECK_NEW(rip, madrip_rip_new(ctx, old, &cb, &err), err);
        free(old);
    }
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK(madrip_rip_set_options(rip, &o, &err) == MADRIP_OK);
    o.size = 0;
    CHECK(madrip_rip_set_options(rip, &o, &err) == MADRIP_ERR_INVALID_ARGUMENT);
    const int one[] = {1};
    CHECK_OK(madrip_rip_run(rip, one, 1, &err), err);

    /* The summary: the session's, of the library's size; none without
     * a session. */
    const madrip_rip_summary *whole = madrip_rip_summary_get(rip);
    CHECK(whole && whole->size == sizeof(*whole) && whole->tracks == 1);
    CHECK(madrip_rip_summary_get(NULL) == NULL);
    madrip_rip_free(rip);

    /* Verifying and repairing. */
    madrip_verify_options vo;
    madrip_verify_options_init(&vo);
    CHECK(vo.size == sizeof(vo) && vo.verify_count == 2 && vo.find_log);
    vo.cue = cue;
    vo.size = 0;
    CHECK(!madrip_verify_files(ctx, &vo, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    madrip_repair_options ro;
    madrip_repair_options_init(&ro);
    CHECK(ro.size == sizeof(ro) && ro.find_log);
    ro.cue = cue;
    ro.out_dir = "rip-work/sizes-repaired";
    ro.size = 0;
    CHECK(!madrip_repair_files(ctx, &ro, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
}

/* A directory to rip into that cannot be made: the rip says why. */
static madrip_status rip_into(madrip_ctx *ctx, const char *dir)
{
    madrip_error err;
    madrip_rip_options o;
    options(&o, dir);
    o.formats = "pcm";
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    if (!rip)
        return MADRIP_OK;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    madrip_status st = madrip_rip_run(rip, NULL, 0, &err);
    CHECK(st == err.status);
    madrip_rip_free(rip);
    return st;
}

static void test_unwritable(madrip_ctx *ctx)
{
    /* Under a file. */
    FILE *f = fopen("rip-work/a-file", "wb");
    CHECK(f != NULL);
    if (f)
        fclose(f);
    CHECK(rip_into(ctx, "rip-work/a-file/rip") == MADRIP_ERR_NOT_FOUND);
#ifndef _WIN32
    /* Under a directory not to be written to, but by root. */
    if (geteuid() == 0)
        return;
    mkdir("rip-work/read-only", 0755);
    CHECK(chmod("rip-work/read-only", 0555) == 0);
    CHECK(rip_into(ctx, "rip-work/read-only/rip") == MADRIP_ERR_PERMISSION);
    chmod("rip-work/read-only", 0755);
#endif
}

/* Tags edited by hand, over the release's (CD-Text's here). */
static void test_edits(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    options(&o, "rip-work/edited");
    o.formats = "pcm";
    o.naming = "%tracknumber%[ - %title%]";
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK_OK(madrip_rip_lookup(rip, &err), err);

    madrip_tags *album = madrip_tags_new(NULL), *two = madrip_tags_new(NULL),
                *three = madrip_tags_new(NULL);
    madrip_tags_set(album, "ALBUM", "Edited Album", NULL);
    madrip_tags_set(two, "TITLE", "Edited Two", NULL);
    madrip_tags_set(three, "TITLE", "", NULL); /* out */
    CHECK_OK(madrip_rip_set_album_tags(rip, album, &err), err);
    CHECK_OK(madrip_rip_set_track_tags(rip, 2, two, &err), err);
    CHECK_OK(madrip_rip_set_track_tags(rip, 3, three, &err), err);
    CHECK(madrip_rip_set_track_tags(rip, 100, two, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_tags_free(album);
    madrip_tags_free(two);
    madrip_tags_free(three);

    CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
    CHECK(exists("rip-work/edited/01 - First.pcm"));
    CHECK(exists("rip-work/edited/02 - Edited Two.pcm"));
    CHECK(exists("rip-work/edited/03.pcm"));
    madrip_rip_summary sum = *madrip_rip_summary_get(rip);
    CHECK(sum.log_path && strcmp(sum.log_path, "rip-work/edited/The Testers "
                                               "- Edited Album.log") == 0);
    char *sheet = slurp_text("rip-work/edited/The Testers - Edited Album.cue");
    CHECK(sheet && strstr(sheet, "TITLE \"Edited Album\"\r\n"));
    CHECK(sheet && strstr(sheet, "TRACK 02 AUDIO\r\n    TITLE \"Edited Two\""));
    CHECK(sheet && !strstr(sheet, "TITLE \"Third\""));
    free(sheet);
    /* After the rip, for the next. */
    CHECK_OK(madrip_rip_set_album_tags(rip, NULL, &err), err);
    madrip_rip_free(rip);
}

/* The settings changed after the disc was read and its tags edited:
 * the session takes the new options and keeps the rest; a bad change
 * leaves it as it was; after the rip, none. */
static void test_set_options(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o, o2, bad;
    options(&o, "rip-work/before");
    o.formats = "pcm";
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK_OK(madrip_rip_lookup(rip, &err), err);
    madrip_tags *two = madrip_tags_new(NULL);
    madrip_tags_set(two, "TITLE", "Edited Two", NULL);
    CHECK_OK(madrip_rip_set_track_tags(rip, 2, two, &err), err);
    madrip_tags_free(two);

    bad = o;
    bad.formats = "wav,nonesuch";
    CHECK(madrip_rip_set_options(rip, &bad, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    bad = o;
    bad.naming = "$if(";
    CHECK(madrip_rip_set_options(rip, &bad, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    options(&o2, "rip-work/after");
    o2.formats = "wav";
    o2.naming = "%tracknumber%[ - %title%]";
    o2.device = "elsewhere.cue"; /* ignored: the drive is open */
    CHECK_OK(madrip_rip_set_options(rip, &o2, &err), err);
    CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
    CHECK(exists("rip-work/after/01 - First.wav"));
    CHECK(exists("rip-work/after/02 - Edited Two.wav"));
    CHECK(!exists("rip-work/before/01.pcm"));
    madrip_rip_free(rip);
}

/* A test, then the rip, in one session: the disc is read and looked up
 * once. */
static void test_then_rip(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    options(&o, "rip-work/tested");
    o.test = true;
    remove("rip-work/tested/pcm/01.pcm"); /* the last time's */
    remove("rip-work/tested/wav/03.wav");
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK_OK(madrip_rip_lookup(rip, &err), err);
    CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
    madrip_rip_summary sum = *madrip_rip_summary_get(rip);
    CHECK(sum.tracks == 3 && sum.ok);
    CHECK(!exists("rip-work/tested/pcm/01.pcm"));

    o.test = false;
    CHECK_OK(madrip_rip_set_options(rip, &o, &err), err);
    CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
    sum = *madrip_rip_summary_get(rip);
    CHECK(sum.tracks == 3 && sum.ok);
    CHECK(exists("rip-work/tested/pcm/01.pcm"));
    CHECK(exists("rip-work/tested/wav/03.wav"));
    madrip_rip_free(rip);
}

/* The method names, parsed; a rip of the image with none: every track
 * read, none verified (no database asked), and the progress never goes
 * back. */
static void test_verify_methods(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    struct seen s = {0};
    madrip_verify_method m[MADRIP_VERIFY_MAX];
    size_t count = 99;
    CHECK_OK(madrip_verify_parse(MADRIP_VERIFY_DEFAULT, m, MADRIP_VERIFY_MAX,
                                 &count, &err),
             err);
    CHECK(count == 2 && m[0] == MADRIP_VERIFY_ACCURATERIP &&
          m[1] == MADRIP_VERIFY_CTDB);
    CHECK_OK(madrip_verify_parse("none", m, MADRIP_VERIFY_MAX, &count, &err),
             err);
    CHECK(count == 0);
    CHECK(madrip_verify_parse("ctdb,ctdb", m, MADRIP_VERIFY_MAX, &count,
                              &err) == MADRIP_ERR_INVALID_ARGUMENT &&
          count == 0);
    /* No more than there is room for. */
    CHECK(madrip_verify_parse("accuraterip,ctdb", m, 1, &count, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          count == 0);
    CHECK(madrip_verify_parse("double-read", m, MADRIP_VERIFY_MAX, &count,
                              &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strcmp(madrip_verify_method_name(MADRIP_VERIFY_CTDB), "ctdb") == 0);

    options(&o, "rip-work/verify-none");
    o.formats = "pcm";
    o.providers = "none";
    s.progress_track = -1;
    madrip_rip_callbacks cb;
    madrip_rip_callbacks_init(&cb);
    cb.callback_data = &s;
    cb.progress = on_progress;
    cb.message = on_message;
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
    if (!rip)
        return;
    CHECK_OK(madrip_rip_open(rip, &err), err);
    CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
    madrip_rip_summary sum = *madrip_rip_summary_get(rip);
    CHECK(sum.tracks == 3 && sum.exact == 3 && sum.verified == 0 &&
          sum.unverified == 0 && sum.contradicted == 0 && sum.ok);
    CHECK(s.backwards == 0);
    CHECK(s.uncoded == 0);
    CHECK(s.last_done == s.last_total);
    madrip_rip_free(rip);
}

/* What the status callback told, call by call. */
struct status_seen {
    int calls, bad, phases[4];
    int64_t last_done, last_total, last_elapsed;
};

static void on_status(void *opaque, const madrip_rip_status *st)
{
    struct status_seen *s = opaque;
    if (st->size != sizeof(*st) || st->phase < 0 || st->phase > 3) {
        s->bad++;
        return;
    }
    s->phases[st->phase]++;
    /* Its sectors never go back, its total never shrinks, nor is done
     * past it; its track's progress within the track's. */
    if (st->sectors_done < s->last_done || st->sectors_total < s->last_total ||
        st->sectors_done > st->sectors_total ||
        st->elapsed_ms < s->last_elapsed || st->track_done > st->track_total ||
        st->speed < 0 || st->c2_sectors || st->skips || st->sectors_differed ||
        (st->phase == MADRIP_RIP_REREADING && st->round < 1) ||
        (st->phase == MADRIP_RIP_READING && st->round != 0) ||
        /* A read's total, known from its start. */
        ((st->phase == MADRIP_RIP_READING ||
          st->phase == MADRIP_RIP_REREADING) &&
         st->track_total <= 0))
        s->bad++;
    s->last_done = st->sectors_done;
    s->last_total = st->sectors_total;
    s->last_elapsed = st->elapsed_ms;
    s->calls++;
}

/* How a rip is going: its reads, re-reads and writing, in sectors that
 * add up. */
static void test_status(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_rip_options o;
    options(&o, "rip-work/status");
    o.formats = "pcm";
    for (int reread = 0; reread < 2; reread++) {
        o.secure_read = reread ? MADRIP_SECURE_REREAD : MADRIP_SECURE_PARANOIA;
        struct status_seen s = {0};
        madrip_rip_callbacks cb;
        madrip_rip_callbacks_init(&cb);
        cb.callback_data = &s;
        cb.status = on_status;
        madrip_rip *rip = NULL;
        CHECK_NEW(rip, madrip_rip_new(ctx, &o, &cb, &err), err);
        if (!rip)
            return;
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
        if (!reread) {
            /* Callbacks without status are no version's: 0.1's have it. */
            madrip_rip_callbacks cb2 = cb;
            cb2.size = offsetof(madrip_rip_callbacks, track_done) +
                       sizeof(cb2.track_done);
            CHECK(!madrip_rip_new(ctx, &o, &cb2, &err) &&
                  err.status == MADRIP_ERR_INVALID_ARGUMENT);
        }
        int64_t sectors = lengths[1] + lengths[2] + lengths[3];
        CHECK(s.calls > 0 && s.bad == 0);
        CHECK(s.phases[MADRIP_RIP_READING] >= 3 &&
              s.phases[MADRIP_RIP_WRITING] >= 3);
        /* Re-read reads each track twice at least, which the total
         * comes to count. */
        CHECK(reread ? s.phases[MADRIP_RIP_REREADING] >= 3 &&
                           s.last_total >= 2 * sectors
                     : s.phases[MADRIP_RIP_REREADING] == 0 &&
                           s.last_total == sectors);
        CHECK(s.last_done == s.last_total);
        madrip_rip_free(rip);
    }
}

/* An application's own name, in the cue sheet's REM COMMENT and the
 * log's first line, which madrip_verify_files() still reads as a log of
 * libmadrip's. */
static void test_application(void)
{
    madrip_error err;
    madrip_ctx *ctx = NULL;
    CHECK_NEW(ctx, madrip_ctx_new(&err), err);
    if (!ctx)
        return;
    CHECK(madrip_ctx_set_application(ctx, "", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_application(ctx, "say \"hi\"", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_application(ctx, "two\nlines", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_application(ctx, "discrip", "", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_application(NULL, "discrip", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_ctx_set_application(ctx, "discrip", "1.2", &err), err);

    madrip_rip_options o;
    options(&o, "rip-work/app");
    o.formats = "pcm";
    madrip_rip *rip = NULL;
    CHECK_NEW(rip, madrip_rip_new(ctx, &o, NULL, &err), err);
    char *log = NULL, *sheet = NULL, *cue_path = NULL;
    if (rip) {
        CHECK_OK(madrip_rip_open(rip, &err), err);
        CHECK_OK(madrip_rip_run(rip, NULL, 0, &err), err);
        const madrip_rip_summary *sum = madrip_rip_summary_get(rip);
        if (sum && sum->log_path) {
            log = slurp_text(sum->log_path);
            cue_path = malloc(strlen(sum->log_path) + 1);
            if (cue_path) {
                strcpy(cue_path, sum->log_path);
                strcpy(cue_path + strlen(cue_path) - 3, "cue");
                sheet = slurp_text(cue_path);
            }
        }
        madrip_rip_free(rip);
    }
    char want[128];
    snprintf(want, sizeof(want), "discrip 1.2 (libmadrip %s), rip log, ",
             madrip_version());
    CHECK(log && strncmp(log, want, strlen(want)) == 0);
    CHECK(sheet && strstr(sheet, "REM COMMENT \"discrip 1.2\"\r\n"));
    if (cue_path) {
        madrip_verify_options vo;
        madrip_verify_options_init(&vo);
        vo.cue = cue_path;
        vo.verify_count = 0;
        madrip_verify_report *r = NULL;
        CHECK_NEW(r, madrip_verify_files(ctx, &vo, &err), err);
        CHECK(r && r->toc_from_log && r->log_path && !r->log_foreign &&
              r->log_check == MADRIP_RIP_LOG_CHECK_OK);
        madrip_verify_report_free(r);
    }
    /* NULL: madrip again. */
    CHECK_OK(madrip_ctx_set_application(ctx, NULL, "ignored", &err), err);
    free(log);
    free(sheet);
    free(cue_path);
    madrip_ctx_free(ctx);
}

int main(int argc, char **argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: test_rip DISC.cue DISC.bin\n");
        return 2;
    }
    cue = argv[1];
    size_t size = 0;
    disc = read_all(argv[2], &size);
    if (!disc || size != (size_t)(starts[3] + lengths[3]) * SECTOR) {
        fprintf(stderr, "%s: not the test image\n", argv[2]);
        return 1;
    }
    madrip_error err;
    madrip_ctx *ctx = NULL;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    test_options(ctx);
    test_some(ctx);
    test_copied(ctx);
    test_whole(ctx);
    test_kept(ctx);
    test_cancel(ctx);
    test_reentry(ctx);
    test_edits(ctx);
    test_unwritable(ctx);
    test_sizes(ctx);
    test_set_options(ctx);
    test_then_rip(ctx);
    test_verify_methods(ctx);
    test_status(ctx);
    test_application();
    madrip_ctx_free(ctx);
    free(disc);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
