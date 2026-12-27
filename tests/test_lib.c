/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * libmadrip against the image make_image.py writes: test_lib DISC.cue
 * DISC.bin.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* chmod, geteuid */
#endif

#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#endif

#include <madrip/madrip.h>

static int failures;
static madrip_ctx *ctx;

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
        madrip_status st_ = (call);                                            \
        if (st_ != MADRIP_OK) {                                                \
            fprintf(stderr, "%s:%d: %s: %s (%s)\n", __FILE__, __LINE__, #call, \
                    madrip_status_string(st_), (err).message);                 \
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

static unsigned char *bin;
static long bin_size;

static void load_bin(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fseek(f, 0, SEEK_END);
    bin_size = ftell(f);
    fseek(f, 0, SEEK_SET);
    bin = malloc((size_t)bin_size);
    if (!bin || fread(bin, 1, (size_t)bin_size, f) != (size_t)bin_size) {
        fprintf(stderr, "%s: cannot read\n", path);
        exit(1);
    }
    fclose(f);
}

/* Compares what the library delivers with the .bin, byte for byte. */
struct compare {
    long offset; /* in bin */
    long mismatches;
    long calls;
    long short_calls;
};

static madrip_status compare_sink(void *opaque, const int16_t *samples,
                                  size_t frames, madrip_error *err)
{
    (void)err;
    struct compare *c = opaque;
    c->calls++;
    if (frames != MADRIP_FRAMES_PER_SECTOR)
        c->short_calls++;
    for (size_t i = 0; i < frames * MADRIP_CHANNELS; i++) {
        /* The image holds little-endian samples. */
        long at = c->offset + (long)i * 2;
        if (at + 1 >= bin_size) {
            c->mismatches++;
            continue;
        }
        int16_t want = (int16_t)(uint16_t)(bin[at] | (bin[at + 1] << 8));
        if (samples[i] != want)
            c->mismatches++;
    }
    c->offset += (long)(frames * MADRIP_CHANNELS * 2);
    return MADRIP_OK;
}

static void check_toc(madrip_drive *drive, madrip_toc *toc)
{
    madrip_error err;
    madrip_toc_init(toc);
    CHECK_OK(madrip_read_toc(drive, toc, &err), err);
    CHECK(toc->first_track == 1);
    CHECK(toc->track_count == 3);
    CHECK(toc->leadout == 2200);
    CHECK(strcmp(toc->mcn, "0724384960650") == 0);

    static const int32_t starts[] = {0, 450, 1500};
    static const int32_t lengths[] = {450, 1050, 700};
    for (int i = 0; i < 3; i++) {
        const madrip_track *t = madrip_toc_track(toc, i + 1);
        CHECK(t != NULL);
        if (!t)
            continue;
        CHECK(t->number == i + 1);
        CHECK(t->audio);
        CHECK(t->start == starts[i]);
        CHECK(t->length == lengths[i]);
        CHECK(t->channels == 2);
        CHECK(t->preemphasis == (i == 1));
        CHECK(t->copy_permitted == (i == 1));
    }
    CHECK(strcmp(toc->tracks[0].isrc, "GBAYE2600001") == 0);
    /* The cue sheet's INDEX 00: track 2 has a two-second pregap. */
    CHECK(toc->tracks[0].pregap == 0);
    CHECK(toc->tracks[1].pregap == 450 - 150);
    CHECK(toc->tracks[2].pregap == 1500);
    madrip_error err2;
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    CHECK_OK(madrip_read_pregaps(drive, toc, &ro, &err2), err2);
    CHECK(toc->tracks[1].pregap == 300); /* an image keeps its own */
    CHECK(madrip_drive_subchannel(drive) == MADRIP_SUBCHANNEL_NONE);
    CHECK(toc->tracks[1].isrc[0] == '\0');
    CHECK(madrip_toc_track(toc, 0) == NULL);
    CHECK(madrip_toc_track(toc, 4) == NULL);
}

static void check_track(madrip_drive *drive, const madrip_toc *toc, int n,
                        int paranoia)
{
    madrip_error err;
    struct compare c = {0};
    madrip_read_stats *stats = NULL;
    madrip_read_options o;
    madrip_read_options_init(&o);
    o.paranoia = paranoia;
    o.sink = compare_sink;
    o.sink_data = &c;

    const madrip_track *t = madrip_toc_track(toc, n);
    c.offset = (long)t->start * MADRIP_SECTOR_BYTES;
    CHECK_OK(madrip_read_track(drive, toc, n, &o, &stats, &err), err);
    CHECK(stats && stats->size == sizeof(*stats));
    if (!stats)
        return;
    if (c.mismatches)
        fprintf(stderr, "track %d, paranoia %d: %ld samples differ\n", n,
                paranoia, c.mismatches);
    CHECK(c.mismatches == 0);
    CHECK(c.calls == t->length);
    CHECK(c.short_calls == 0);
    CHECK(stats->sectors == t->length);
    CHECK(stats->skips == 0);
    madrip_free(stats);
}

static bool cancel_after_10(void *opaque)
{
    const struct compare *c = opaque;
    return c->calls >= 10;
}

static madrip_status failing_sink(void *opaque, const int16_t *s, size_t frames,
                                  madrip_error *err)
{
    (void)err;
    (void)opaque;
    (void)s;
    (void)frames;
    return MADRIP_ERR_SINK;
}

static madrip_status discard_data(void *opaque, const unsigned char *data,
                                  size_t size, madrip_error *err)
{
    (void)opaque;
    (void)data;
    (void)size;
    (void)err;
    return MADRIP_OK;
}

/* A sink that says why it stops. */
static madrip_status full_sink(void *opaque, const int16_t *s, size_t frames,
                               madrip_error *err)
{
    (void)opaque;
    (void)s;
    (void)frames;
    snprintf(err->message, sizeof(err->message), "the disk is full");
    err->status = MADRIP_ERR_WRITE;
    return MADRIP_ERR_WRITE;
}

/* Compares with the .bin shifted by a read offset: silence before the
 * disc and past its end. */
struct shifted {
    long frame;     /* the disc frame the next one should be */
    long end_frame; /* the end of what can be read */
    long mismatches;
    long frames;
};

static madrip_status shifted_sink(void *opaque, const int16_t *samples,
                                  size_t frames, madrip_error *err)
{
    (void)err;
    struct shifted *c = opaque;
    for (size_t i = 0; i < frames; i++, c->frame++) {
        for (int ch = 0; ch < 2; ch++) {
            int16_t want = 0;
            if (c->frame >= 0 && c->frame < c->end_frame) {
                long at = (c->frame * 2 + ch) * 2;
                want = (int16_t)(uint16_t)(bin[at] | (bin[at + 1] << 8));
            }
            if (samples[2 * i + (size_t)ch] != want)
                c->mismatches++;
        }
    }
    c->frames += (long)frames;
    return MADRIP_OK;
}

static void check_offsets(madrip_drive *drive, const madrip_toc *toc)
{
    static const int32_t offsets[] = {48,    -48,  588,   -588, 600,
                                      -1000, 2939, -5880, 5880};
    madrip_error err;
    for (size_t k = 0; k < sizeof(offsets) / sizeof(offsets[0]); k++) {
        for (int n = 1; n <= 3; n++) {
            for (int paranoia = 0; paranoia <= 2; paranoia += 2) {
                const madrip_track *t = madrip_toc_track(toc, n);
                struct shifted c = {(long)t->start * MADRIP_FRAMES_PER_SECTOR +
                                        offsets[k],
                                    2200L * MADRIP_FRAMES_PER_SECTOR, 0, 0};
                madrip_read_options o;
                madrip_read_options_init(&o);
                o.paranoia = paranoia;
                o.offset = offsets[k];
                o.sink = shifted_sink;
                o.sink_data = &c;
                CHECK_OK(madrip_read_track(drive, toc, n, &o, NULL, &err), err);
                if (c.mismatches)
                    fprintf(stderr,
                            "track %d, offset %d, paranoia %d: %ld "
                            "samples differ\n",
                            n, offsets[k], paranoia, c.mismatches);
                CHECK(c.mismatches == 0);
                CHECK(c.frames == (long)t->length * MADRIP_FRAMES_PER_SECTOR);
            }
        }
    }

    madrip_read_options o;
    madrip_read_options_init(&o);
    struct shifted c = {0, 0, 0, 0};
    o.sink = shifted_sink;
    o.sink_data = &c;
    o.offset = MADRIP_MAX_OFFSET + 1;
    CHECK(madrip_read_track(drive, toc, 1, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
}

/* Each context's messages, libcdio's included, go to its own handler. */
struct log_count {
    int messages;
    int libcdio;
};

static void count_log(void *opaque, madrip_log_level level, const char *m)
{
    (void)level;
    struct log_count *c = opaque;
    c->messages++;
    c->libcdio += strncmp(m, "libcdio: ", 9) == 0;
}

static void check_contexts(void)
{
    madrip_error err;
    madrip_ctx *a = NULL, *b = NULL;
    struct log_count ca = {0, 0}, cb = {0, 0};
    CHECK_NEW(a, madrip_ctx_new(&err), err);
    CHECK_NEW(b, madrip_ctx_new(&err), err);
    madrip_ctx_set_log_handler(a, count_log, &ca);
    madrip_ctx_set_log_handler(b, count_log, &cb);

    madrip_drive *d = NULL;
    CHECK(!(d = madrip_drive_open(a, "does-not-exist.cue", &err)) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK(ca.libcdio > 0 && cb.messages == 0);
    int seen = ca.messages;
    CHECK(!(d = madrip_drive_open(b, "does-not-exist.cue", &err)) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK(cb.libcdio > 0 && ca.messages == seen);

    /* Once a call is over, no context is the thread's: what reaches
     * libcdio without one (an ISO's files) tells no one. */
    FILE *f = fopen("not-an.iso", "wb");
    if (f) {
        fputs("not an ISO 9660 image\n", f);
        fclose(f);
    }
    int a_seen = ca.messages, b_seen = cb.messages;
    madrip_iso_extraction *x = NULL;
    CHECK(madrip_iso_extract("not-an.iso", "not-an-iso.d", &x, &err) !=
              MADRIP_OK &&
          !x);
    CHECK(ca.messages == a_seen && cb.messages == b_seen);
    remove("not-an.iso");

    /* Without a context, nothing opens. */
    CHECK(!(d = madrip_drive_open(NULL, "x.cue", &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(!madrip_drive_list(NULL, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    madrip_ctx_free(a);
    madrip_ctx_free(b);
    madrip_ctx_free(NULL);
}

static void sleep_ms(long ms)
{
#ifdef _WIN32
    Sleep((DWORD)ms);
#else
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    nanosleep(&ts, NULL);
#endif
}

static void watch_event(void *opaque, madrip_watch_event event,
                        const char *device)
{
    (void)event;
    (void)device;
    ++*(int *)opaque;
}

/* A watch starts and stops, where the system can tell it of discs, and
 * refuses what it cannot take.  It reports changes only, which a test
 * machine's drives do not have. */
static void check_watch(void)
{
    madrip_error err;
    int events = 0;
    madrip_watch_options o;
    madrip_watch_options_init(&o);
    CHECK(o.size == sizeof(o) && !o.callback && !o.callback_data &&
          !o.methods && o.method_count == 0);
    madrip_watch *w;
    CHECK(!(w = madrip_watch_new(ctx, &o, &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT); /* no callback */
    o.callback = watch_event;
    o.callback_data = &events;
    CHECK(!madrip_watch_new(NULL, &o, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(!madrip_watch_new(ctx, NULL, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    o.size = 1;
    CHECK(!madrip_watch_new(ctx, &o, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    o.size = sizeof(o);

    /* Every method described; those of this system available. */
    size_t available = 0, methods = 0;
    for (; madrip_watch_method_get(methods); methods++) {
        const madrip_watch_method_info *m = madrip_watch_method_get(methods);
        CHECK(m->size == sizeof(*m) && m->name && *m->name && m->description);
        CHECK(m->method == (madrip_watch_method)methods);
        available += m->available;
    }
    CHECK(methods == 4);
#if defined(__linux__) || defined(__APPLE__) || defined(_WIN32)
    CHECK(available > 0);
#endif

    /* Methods: none, or one unknown, refused; one not of this system
     * says so. */
    madrip_watch_method only[2] = {(madrip_watch_method)99};
    o.methods = only;
    o.method_count = 0;
    CHECK(!madrip_watch_new(ctx, &o, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    o.method_count = 1;
    CHECK(!madrip_watch_new(ctx, &o, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
#ifdef __APPLE__
    only[0] = MADRIP_WATCH_WINDOWS;
#else
    only[0] = MADRIP_WATCH_DISKARBITRATION;
#endif
    CHECK(!madrip_watch_new(ctx, &o, &err) &&
          err.status == MADRIP_ERR_UNSUPPORTED &&
          strstr(err.message, "this system"));

#ifdef __linux__
    /* The kernel's events, where udev's would come first: kept, unless
     * the machine's kernel polls no drive (then it says so). */
    only[0] = MADRIP_WATCH_KERNEL;
    if ((w = madrip_watch_new(ctx, &o, &err))) {
        CHECK(madrip_watch_get_method(w) == MADRIP_WATCH_KERNEL);
        madrip_watch_free(w);
    } else {
        fprintf(stderr, "no kernel watch: %s\n", err.message);
        CHECK(err.status == MADRIP_ERR_UNSUPPORTED);
    }
#endif

    /* Every method there is, in order: one starts, or each says why
     * not. */
    o.methods = NULL;
    o.method_count = 0;
    if ((w = madrip_watch_new(ctx, &o, &err))) {
        CHECK(madrip_watch_method_get((size_t)madrip_watch_get_method(w))
                  ->available);
        sleep_ms(100);
        madrip_watch_free(w);
    } else {
        fprintf(stderr, "no watch: %s\n", err.message);
        CHECK(err.status == MADRIP_ERR_UNSUPPORTED && err.message[0]);
    }
    CHECK(events == 0);
    madrip_watch_free(NULL);
}

static madrip_status count_sink(void *opaque, const int16_t *s, size_t frames,
                                madrip_error *err)
{
    (void)err;
    (void)s;
    *(size_t *)opaque += frames;
    return MADRIP_OK;
}

/* Options of another version than this test's: what a caller built
 * against another libmadrip has, its size set by the _init it was built
 * with.  Every field there is now is the first version's, so the oldest
 * is as long as its last field's end: shorter than sizeof, which pads
 * it.  A size short of that, or 0, is refused. */
static void check_sizes(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    size_t first = offsetof(madrip_read_options, cancel_data) + sizeof(void *);
    CHECK(first <= sizeof(madrip_read_options));
    /* Allocated as long as that version's, no more: the sanitizers say
     * if the library goes past it.  The compiler is not told how long, or
     * it would warn of it. */
    volatile size_t length = first;
    madrip_read_options *o = malloc(length);
    size_t frames = 0;
    if (o) {
        madrip_read_options_init_sized(o, first);
        CHECK(o->size == first && o->paranoia == MADRIP_PARANOIA_AUTO &&
              !o->c2);
        o->sink = count_sink;
        o->sink_data = &frames;
        CHECK_OK(madrip_read_track(drive, toc, 1, o, NULL, &err), err);
        CHECK(frames ==
              (size_t)toc->tracks[0].length * MADRIP_FRAMES_PER_SECTOR);
        free(o);
    }

    /* Defaults only for the fields there; nothing past the size. */
    madrip_read_options big;
    unsigned char *bytes = (unsigned char *)&big;
    size_t part = offsetof(madrip_read_options, max_retries);
    memset(&big, 0xAA, sizeof(big));
    madrip_read_options_init_sized(&big, part);
    CHECK(big.size == part && big.paranoia == MADRIP_PARANOIA_AUTO);
    bool kept = true;
    for (size_t i = part; i < sizeof(big); i++)
        kept = kept && bytes[i] == 0xAA;
    CHECK(kept);
    part = offsetof(madrip_read_options, paranoia);
    memset(&big, 0xAA, sizeof(big));
    madrip_read_options_init_sized(&big, part);
    CHECK(big.size == part && bytes[part] == 0xAA);

    /* Too short to be any version's. */
    madrip_read_options_init(&big);
    big.sink = count_sink;
    big.sink_data = &frames;
    big.size = first - 1;
    CHECK(madrip_read_track(drive, toc, 1, &big, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    big.size = 0;
    CHECK(madrip_read_track(drive, toc, 1, &big, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_toc copy = *toc;
    CHECK(madrip_read_pregaps(drive, &copy, &big, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
}

static void check_errors(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    struct compare c = {0};
    madrip_read_options o;
    madrip_read_options_init(&o);
    o.sink = compare_sink;
    o.sink_data = &c;

    /* Cancelling: the statistics have what was read. */
    madrip_read_stats *stats = NULL;
    o.cancel = cancel_after_10;
    o.cancel_data = &c;
    CHECK(madrip_read_track(drive, toc, 1, &o, &stats, &err) ==
          MADRIP_ERR_CANCELLED);
    CHECK(err.status == MADRIP_ERR_CANCELLED);
    CHECK(c.calls == 10);
    CHECK(stats && stats->sectors == 10);
    madrip_free(stats);
    o.cancel = NULL;

    /* Refused before reading: the statistics handed out all the same. */
    stats = NULL;
    CHECK(madrip_read_track(drive, toc, 99, &o, &stats, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          stats && stats->sectors == 0);
    madrip_free(stats);

    /* A failing sink. */
    o.sink = failing_sink;
    CHECK(madrip_read_track(drive, toc, 1, &o, NULL, &err) == MADRIP_ERR_SINK &&
          err.message[0] != '\0');
    /* Its own error, as it gave it. */
    o.sink = full_sink;
    CHECK(madrip_read_track(drive, toc, 1, &o, NULL, &err) ==
              MADRIP_ERR_WRITE &&
          strstr(err.message, "the disk is full") != NULL);
    o.sink = compare_sink;

    /* A data track's read: options required, of a size known, with a
     * sink; and not of an audio track. */
    madrip_data_options dopt;
    madrip_data_options_init(&dopt);
    CHECK(dopt.mode == MADRIP_DATA_RAW && dopt.max_retries == 0);
    CHECK(madrip_read_data_track(drive, toc, 1, NULL, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_read_data_track(drive, toc, 1, &dopt, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT); /* no sink */
    dopt.sink = discard_data;
    CHECK(madrip_read_data_track(drive, toc, 1, &dopt, NULL, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          strstr(err.message, "audio") != NULL);
    dopt.size = sizeof(dopt.size);
    CHECK(madrip_read_data_track(drive, toc, 1, &dopt, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* Out of range. */
    CHECK(madrip_read_track(drive, toc, 4, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_read_audio(drive, 2100, 101, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_read_audio(drive, -1, 10, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_read_audio(drive, 0, 0, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* The very last sectors of the disc read. */
    c.offset = 2190L * MADRIP_SECTOR_BYTES;
    c.mismatches = 0;
    CHECK_OK(madrip_read_audio(drive, 2190, 10, &o, NULL, &err), err);
    CHECK(c.mismatches == 0);

    /* No sink. */
    o.sink = NULL;
    CHECK(madrip_read_track(drive, toc, 1, &o, NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* Opening something that is not there. */
    madrip_drive *none;
    CHECK(!(none = madrip_drive_open(ctx, "does-not-exist.cue", &err)) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK(none == NULL);
    CHECK(err.message[0] != '\0');
}

/* Why an image does not open: not there, a file where a directory would
 * be, or not to be read. */
static void check_open_errors(const char *cue)
{
    madrip_error err;
    char path[4096];
    snprintf(path, sizeof(path), "%s/x.cue", cue);
    CHECK(!madrip_drive_open(ctx, path, &err) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK(!madrip_drive_open(ctx, "no-such-dir/x.bin", &err) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    /* A file that is there but no cue sheet: libcdio says nothing more. */
    FILE *f = fopen("test-lib-garbage.cue", "wb");
    if (f) {
        fputs("garbage\n", f);
        fclose(f);
    }
    CHECK(!madrip_drive_open(ctx, "test-lib-garbage.cue", &err) &&
          err.status == MADRIP_ERR_OPEN);
    remove("test-lib-garbage.cue");
#ifndef _WIN32
    /* Root reads it anyway. */
    if (geteuid() == 0)
        return;
    const char *locked = "test-lib-locked.cue";
    f = fopen(locked, "wb");
    if (f)
        fclose(f);
    CHECK(f && chmod(locked, 0) == 0);
    CHECK(!madrip_drive_open(ctx, locked, &err) &&
          err.status == MADRIP_ERR_PERMISSION);
    chmod(locked, 0600);
    remove(locked);
#endif
}

/* The libraries libmadrip says it uses, not itself: the optional ones
 * where this build has them. */
/* The headers' version and the running library's: the same here. */
static void test_version(void)
{
    CHECK(strcmp(madrip_version(), MADRIP_VERSION_STRING) == 0);
    CHECK(MADRIP_CHECK_VERSION(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR,
                               MADRIP_VERSION_MICRO));
    CHECK(MADRIP_CHECK_VERSION(0, 1, 0));
    CHECK(!MADRIP_CHECK_VERSION(MADRIP_VERSION_MAJOR + 1, 0, 0));
    CHECK(!MADRIP_CHECK_VERSION(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR + 1,
                                0));
    CHECK(!MADRIP_CHECK_VERSION(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR,
                                MADRIP_VERSION_MICRO + 1));
    CHECK(MADRIP_VERSION_CUR ==
          MADRIP_VERSION_ENCODE(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR));
    CHECK(MADRIP_VERSION_MIN_REQUIRED == MADRIP_VERSION_CUR &&
          MADRIP_VERSION_MAX_ALLOWED == MADRIP_VERSION_CUR);
    CHECK(MADRIP_VERSION_0_1 < MADRIP_VERSION_ENCODE(0, 2) &&
          MADRIP_VERSION_ENCODE(0, 255) < MADRIP_VERSION_ENCODE(1, 0));

    CHECK(madrip_check_version(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR,
                               MADRIP_VERSION_MICRO));
    CHECK(madrip_check_version(MADRIP_VERSION_MAJOR, 0, 0));
    CHECK(!madrip_check_version(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR + 1,
                                0));
    CHECK(!madrip_check_version(MADRIP_VERSION_MAJOR, MADRIP_VERSION_MINOR,
                                MADRIP_VERSION_MICRO + 1));
    if (MADRIP_VERSION_MINOR > 0) /* an older minor: any micro */
        CHECK(madrip_check_version(MADRIP_VERSION_MAJOR,
                                   MADRIP_VERSION_MINOR - 1, 99));
    /* Another major version's API is not this one's, older or newer. */
    CHECK(!madrip_check_version(MADRIP_VERSION_MAJOR + 1, 0, 0));
    CHECK(!madrip_check_version(MADRIP_VERSION_MAJOR - 1, 0, 0));
}

static void test_components(void)
{
    const madrip_component *c;
    bool flac = false, lame = false, curl = false, cdio = false;
    size_t n = 0;
    for (; (c = madrip_component_get(n)); n++) {
        CHECK(c->size == sizeof(*c) && MADRIP_HAS_FIELD(c, license));
        CHECK(c->name && c->license && c->version[0]);
        CHECK(strncmp(c->name, "libmadrip", 9) != 0);
        CHECK(madrip_component_get(n) == c); /* the same, each time */
        flac = flac || strcmp(c->name, "libFLAC") == 0;
        lame = lame || strcmp(c->name, "LAME") == 0;
        curl = curl || strcmp(c->name, "libcurl") == 0;
        cdio = cdio || strcmp(c->name, "libcdio") == 0;
    }
    CHECK(n >= 4 && cdio); /* the four every build has */
    CHECK(!madrip_component_get(n));
    CHECK(!madrip_component_get(SIZE_MAX));
    CHECK(flac == madrip_encoder_find(NULL, "flac")->available);
    CHECK(lame == madrip_encoder_find(NULL, "mp3")->available);
    CHECK(curl == madrip_provider_find("musicbrainz")->available);
}

/* Pregaps and pre-emphasis from raw P-W sub-channel, as from a drive: a
 * cdrdao image with it (make_image.py's subchannel.toc).  Its TOC's
 * pregaps are cleared first, so that what is found came from Q: track 2's
 * of two seconds, track 3's of 33 frames, the last frame of each damaged,
 * MCN frames among the rest; track 3 pre-emphasised in Q only. */
/* A mixed-mode disc's data track, track 1, read through the public
 * function: what was read handed out, of this header's size; nothing
 * handed out when the read fails. */
static void check_data_track(const char *path)
{
    madrip_error err;
    madrip_drive *drive = NULL;
    madrip_toc toc;
    CHECK_NEW(drive, madrip_drive_open(ctx, path, &err), err);
    if (!drive)
        return;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);
    const madrip_track *t = madrip_toc_track(&toc, 1);
    CHECK(t && !t->audio);
    madrip_data_options o;
    madrip_data_options_init(&o);
    o.sink = discard_data;
    madrip_data_result *r = NULL;
    CHECK_OK(madrip_read_data_track(drive, &toc, 1, &o, &r, &err), err);
    CHECK(r && r->size == sizeof(*r) && MADRIP_HAS_FIELD(r, edc_errors));
    if (r && t) {
        CHECK(r->mode == 1 && r->start == t->start && r->sectors == r->length &&
              r->sectors > 0);
        CHECK(r->read_errors == 0 && r->edc_errors == 0 &&
              r->edc_checked == r->sectors);
    }
    madrip_free(r);
    /* Not wanted: read all the same. */
    CHECK_OK(madrip_read_data_track(drive, &toc, 1, &o, NULL, &err), err);
    /* Failed: nothing, however it started. */
    static madrip_data_result before;
    r = &before;
    CHECK(madrip_read_data_track(drive, &toc, 2, &o, &r, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          !r);
    madrip_drive_close(drive);
}

/* Audio read from where a disc has none: a data track's sectors are not
 * audio, whether all of them are asked for or a few after the audio, and
 * reading with an offset stops where the audio does, as reading a track
 * does.  @mixed has data track 1 before the audio; @enhanced data track 4
 * after it. */
struct tail {
    size_t frames, nonzero_after;
    size_t from; /* frames before the part that must be silence */
};

static madrip_status tail_sink(void *opaque, const int16_t *s, size_t frames,
                               madrip_error *err)
{
    (void)err;
    struct tail *t = opaque;
    for (size_t i = 0; i < frames; i++, t->frames++)
        if (t->frames >= t->from && (s[2 * i] || s[2 * i + 1]))
            t->nonzero_after++;
    return MADRIP_OK;
}

static char *file_text(const char *path);

static void check_not_audio(const char *mixed, const char *enhanced)
{
    madrip_error err;
    madrip_toc toc;
    size_t frames = 0;
    madrip_read_options o;
    madrip_read_options_init(&o);
    o.sink = count_sink;
    o.sink_data = &frames;

    madrip_drive *drive = NULL;
    CHECK_NEW(drive, madrip_drive_open(ctx, mixed, &err), err);
    if (!drive)
        return;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);
    int32_t audio = toc.tracks[1].start;
    CHECK(!toc.tracks[0].audio && toc.tracks[1].audio && audio > 100);
    /* Mixed mode: one session, the data track first. */
    CHECK(toc.size == sizeof(toc) && toc.session_count == 1);
    for (int i = 0; i < toc.track_count; i++)
        CHECK(toc.tracks[i].session == 1);
    /* A TOC not made ready is refused, and left as it was. */
    static madrip_toc unready;
    unready.track_count = 7;
    CHECK(madrip_read_toc(drive, &unready, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_INVALID_ARGUMENTS && unready.track_count == 7);
    madrip_toc_init(&unready);
    CHECK(unready.size == sizeof(unready) && unready.track_count == 0);
    CHECK(madrip_read_audio(drive, 0, 10, &o, NULL, &err) ==
              MADRIP_ERR_NOT_AUDIO &&
          err.code == MADRIP_E_SECTOR_NOT_AUDIO &&
          strstr(err.message, "sector 0 ") != NULL);
    CHECK(madrip_read_audio(drive, audio - 5, 10, &o, NULL, &err) ==
              MADRIP_ERR_NOT_AUDIO &&
          err.code == MADRIP_E_SECTOR_NOT_AUDIO);
    CHECK(frames == 0);
    CHECK_OK(madrip_read_audio(drive, audio, 10, &o, NULL, &err), err);
    CHECK(frames == 10 * MADRIP_FRAMES_PER_SECTOR);
    /* What is before the audio, with a negative offset, is silence. */
    struct tail t = {0, 0, 0};
    o.sink = tail_sink;
    o.sink_data = &t;
    o.offset = -2 * MADRIP_FRAMES_PER_SECTOR;
    t.from = 0;
    CHECK_OK(madrip_read_audio(drive, audio, 1, &o, NULL, &err), err);
    CHECK(t.frames == MADRIP_FRAMES_PER_SECTOR && t.nonzero_after == 0);
    madrip_drive_close(drive);

    drive = NULL;
    CHECK_NEW(drive, madrip_drive_open(ctx, enhanced, &err), err);
    if (!drive)
        return;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);
    CHECK(toc.track_count == 4 && !toc.tracks[3].audio);
    /* An Enhanced CD: its data track in the second session. */
    CHECK(toc.session_count == 2 && toc.tracks[0].session == 1 &&
          toc.tracks[2].session == 1 && toc.tracks[3].session == 2);
    /* Its cue sheet has the data track, after REM SESSION 02. */
    madrip_cue_sheet *c = NULL;
    CHECK_NEW(c, madrip_cue_sheet_new(ctx, &toc, &err), err);
    if (c) {
        static const char *names[] = {"01.flac", "02.flac", "03.flac"};
        for (int n = 1; n <= 3; n++)
            CHECK_OK(madrip_cue_sheet_add_track(c, n, names[n - 1],
                                                MADRIP_CUE_AUDIO, NULL, &err),
                     err);
        CHECK_OK(madrip_cue_sheet_add_track(c, 4, "04.bin",
                                            MADRIP_CUE_DATA_MODE2, NULL, &err),
                 err);
        CHECK_OK(madrip_cue_sheet_write(c, "test-lib-enhanced.cue", &err), err);
        char *text = file_text("test-lib-enhanced.cue");
        /* The second session's line alone. */
        const char *one = text ? strstr(text, "FILE \"01.flac\"") : NULL;
        CHECK(one && !strstr(text, "REM SESSION 01") &&
              strstr(one, "    INDEX 01 00:00:00\r\nREM SESSION "
                          "02\r\nFILE \"04.bin\" BINARY\r\n  TRACK "
                          "04 MODE2/2352\r\n    INDEX 01 00:00:00\r\n"));
        CHECK(text && !strstr(text, "REM DATA"));
        free(text);
    }
    madrip_cue_sheet_free(c);
    /* Without the data track's file, and with one file for the disc: a
     * remark of where it is, after the gap that the image leaves out. */
    for (int image = 0; image < 2; image++) {
        CHECK_NEW(c, madrip_cue_sheet_new(ctx, &toc, &err), err);
        if (!c)
            break;
        if (image)
            CHECK_OK(madrip_cue_sheet_set_image(c, "disc.flac", 0, &err), err);
        for (int n = 1; n <= 3 && !image; n++)
            CHECK_OK(madrip_cue_sheet_add_track(c, n, "a.flac",
                                                MADRIP_CUE_AUDIO, NULL, &err),
                     err);
        CHECK_OK(madrip_cue_sheet_write(c, "test-lib-enhanced.cue", &err), err);
        char *text = file_text("test-lib-enhanced.cue");
        char want[80];
        snprintf(want, sizeof(want),
                 "REM DATA TRACK 04 START %d LENGTH %d\r\nFILE ",
                 (int)toc.tracks[3].start + 11400, (int)toc.tracks[3].length);
        CHECK(text && strstr(text, want) && !strstr(text, "TRACK 04 M") &&
              !strstr(text, "REM SESSION"));
        free(text);
        madrip_cue_sheet_free(c);
    }
    int32_t data = toc.tracks[3].start;
    o.offset = 0;
    CHECK(madrip_read_audio(drive, data, 100, &o, NULL, &err) ==
              MADRIP_ERR_NOT_AUDIO &&
          err.code == MADRIP_E_SECTOR_NOT_AUDIO);
    CHECK(madrip_read_audio(drive, data - 5, 10, &o, NULL, &err) ==
              MADRIP_ERR_NOT_AUDIO &&
          strstr(err.message, "sector ") != NULL);
    /* The audio's last sectors, read with an offset past them: what would
     * be the data track's is silence. */
    o.offset = 2 * MADRIP_FRAMES_PER_SECTOR;
    t = (struct tail){0, 0, 8 * MADRIP_FRAMES_PER_SECTOR};
    CHECK_OK(madrip_read_audio(drive, data - 10, 10, &o, NULL, &err), err);
    CHECK(t.frames == 10 * MADRIP_FRAMES_PER_SECTOR && t.nonzero_after == 0);
    madrip_drive_close(drive);
}

/* A file's text, NUL-terminated, malloc'd; NULL if it cannot be read. */
static char *file_text(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    char *t = malloc(65536);
    size_t n = t ? fread(t, 1, 65535, f) : 0;
    fclose(f);
    if (t)
        t[n] = '\0';
    return t;
}

/* The public cue sheet writer, for a disc ripped without a session: a
 * file a track, then one file; what it refuses. */
static void check_cue_sheet(const madrip_toc *toc)
{
    madrip_error err;
    madrip_cue_sheet *c = NULL;
    CHECK(!madrip_cue_sheet_new(ctx, NULL, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_ctx_set_application(ctx, "discrip", "1.2", &err), err);
    CHECK_NEW(c, madrip_cue_sheet_new(ctx, toc, &err), err);
    CHECK_OK(madrip_ctx_set_application(ctx, NULL, NULL, &err), err);
    if (!c)
        return;
    madrip_tags *album = madrip_tags_new(NULL), *two = madrip_tags_new(NULL);
    madrip_tags_set(album, "ALBUM", "Noise", NULL);
    madrip_tags_set(album, "ALBUMARTIST", "The Testers", NULL);
    madrip_tags_set(two, "TITLE", "Second", NULL);
    CHECK_OK(madrip_cue_sheet_set_album(c, album, &err), err);
    madrip_tags_free(album); /* copied */
    CHECK(madrip_cue_sheet_add_track(c, 4, "04.wav", MADRIP_CUE_AUDIO, NULL,
                                     &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_cue_sheet_add_track(c, 1, "01.bin", MADRIP_CUE_DATA_MODE1,
                                     NULL,
                                     &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_cue_sheet_add_track(c, 0, "00.wav", MADRIP_CUE_AUDIO, NULL,
                                     &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_cue_sheet_add_track(c, 1, "01.flac", MADRIP_CUE_AUDIO, NULL,
                                        &err),
             err);
    CHECK_OK(madrip_cue_sheet_add_track(
                 c, 2, "02.flac", MADRIP_CUE_AUDIO_DEEMPHASIZED, two, &err),
             err);
    madrip_tags_free(two);
    const char *path = "test-lib-public.cue";
    CHECK(madrip_cue_sheet_write(c, path, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          strstr(err.message, "track 3's is missing"));
    CHECK_OK(madrip_cue_sheet_add_track(c, 3, "03.flac", MADRIP_CUE_AUDIO, NULL,
                                        &err),
             err);
    CHECK_OK(madrip_cue_sheet_write(c, path, &err), err);
    char *text = file_text(path);
    CHECK(text && strstr(text, "REM COMMENT \"discrip 1.2\"\r\n") &&
          strstr(text, "CATALOG 0724384960650\r\n") &&
          strstr(text, "PERFORMER \"The Testers\"\r\nTITLE \"Noise\"\r\n"));
    /* Track 2's pregap at the end of track 1's file; de-emphasised, so
     * no PRE. */
    CHECK(text && strstr(text, "FILE \"01.flac\" WAVE\r\n  TRACK 01 AUDIO\r\n"
                               "    ISRC GBAYE2600001\r\n    INDEX 01 "
                               "00:00:00\r\n  TRACK 02 AUDIO\r\n    TITLE "
                               "\"Second\"\r\n    FLAGS DCP\r\n    INDEX 00 "
                               "00:04:00\r\nFILE \"02.flac\" WAVE\r\n"));
    free(text);
    /* One file: the tracks' files not used. */
    CHECK_OK(madrip_cue_sheet_set_image(c, "disc.flac", 0, &err), err);
    CHECK_OK(madrip_cue_sheet_write(c, path, &err), err);
    text = file_text(path);
    CHECK(text && strstr(text, "FILE \"disc.flac\" WAVE\r\n") &&
          !strstr(text, "01.flac") &&
          strstr(text, "  TRACK 02 AUDIO\r\n    TITLE \"Second\"\r\n    "
                       "FLAGS DCP\r\n    INDEX 00 00:04:00\r\n    INDEX 01 "
                       "00:06:00\r\n"));
    free(text);
    remove(path);
    madrip_cue_sheet_free(c);
    madrip_cue_sheet_free(NULL);
}

static void check_subchannel(const char *path)
{
    madrip_error err;
    madrip_drive *drive = NULL;
    madrip_toc toc;
    CHECK_NEW(drive, madrip_drive_open(ctx, path, &err), err);
    if (!drive)
        return;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);
    CHECK(toc.track_count == 3 && toc.leadout == 2200);
    CHECK(toc.tracks[1].start == 450 && toc.tracks[2].start == 1500);
    for (int i = 0; i < toc.track_count; i++) {
        CHECK(!toc.tracks[i].preemphasis);
        toc.tracks[i].pregap = -1;
    }
    CHECK_OK(madrip_read_pregaps(drive, &toc, NULL, &err), err);
    CHECK(madrip_drive_subchannel(drive) == MADRIP_SUBCHANNEL_RAW);
    CHECK(toc.tracks[0].pregap == 0);
    CHECK(toc.tracks[1].pregap == 300);
    CHECK(toc.tracks[2].pregap == 1467);
    CHECK(!toc.tracks[1].preemphasis);
    CHECK(toc.tracks[2].preemphasis && toc.tracks[2].preemphasis_in_q);
    /* Index points after INDEX 01.  The frame before two of them is
     * damaged: they may begin a sector earlier, which is said; they are
     * placed at the first sector known to be in them. */
    CHECK(toc.tracks[0].index_count == 0);
    CHECK(toc.tracks[1].index_count == 2 &&
          toc.tracks[1].index_starts[0] == 900 &&
          toc.tracks[1].index_starts[1] == 1200);
    CHECK(toc.tracks[2].index_count == 1 &&
          toc.tracks[2].index_starts[0] == 2000);
    /* In a cue sheet: test_internal (the cue sheet writers are the
     * library's own). */
    madrip_drive_close(drive);
}

/* A rip log's checksum line: in the room given, or refused; checked
 * against the text before it. */
static void test_log_checksum(void)
{
    madrip_error err;
    const char *text = "madrip 0.1.0, rip log\n\nResult: exact\n";
    char line[MADRIP_RIP_LOG_CHECKSUM_SIZE];
    CHECK_OK(
        madrip_rip_log_checksum(text, strlen(text), line, sizeof(line), &err),
        err);
    CHECK(strncmp(line, "==== madrip log checksum (SHA-256) ", 35) == 0 &&
          strlen(line) == 35 + 64 + 5);
    char short_line[40] = "x"; /* windows.h has a macro small */
    CHECK(madrip_rip_log_checksum(text, strlen(text), short_line,
                                  sizeof(short_line),
                                  &err) == MADRIP_ERR_INVALID_ARGUMENT &&
          short_line[0] == '\0');

    char signed_log[256];
    snprintf(signed_log, sizeof(signed_log), "%s%s\n", text, line);
    madrip_rip_log_check result = MADRIP_RIP_LOG_CHECK_UNSIGNED;
    CHECK_OK(
        madrip_rip_log_verify(signed_log, strlen(signed_log), &result, &err),
        err);
    CHECK(result == MADRIP_RIP_LOG_CHECK_OK);
    signed_log[7] = 'X';
    CHECK_OK(
        madrip_rip_log_verify(signed_log, strlen(signed_log), &result, &err),
        err);
    CHECK(result == MADRIP_RIP_LOG_CHECK_CHANGED);
    CHECK_OK(madrip_rip_log_verify(text, strlen(text), &result, &err), err);
    CHECK(result == MADRIP_RIP_LOG_CHECK_UNSIGNED);
}

int main(int argc, char **argv)
{
    if (argc != 6) {
        fprintf(stderr, "usage: test_lib DISC.cue DISC.bin SUBCHANNEL.toc "
                        "MIXED.cue ENHANCED.cue\n");
        return 2;
    }
    load_bin(argv[2]);
    test_components();
    test_version();
    test_log_checksum();

    CHECK(strcmp(madrip_version(), MADRIP_VERSION_STRING) == 0);

    madrip_error err;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    madrip_drive *drive = NULL;
    CHECK_NEW(drive, madrip_drive_open(ctx, argv[1], &err), err);
    if (!drive)
        return 1;
    CHECK(madrip_drive_is_image(drive));
    CHECK(strcmp(madrip_drive_device(drive), argv[1]) == 0);
    /* An image has no C2 pointers, and no speed to set. */
    CHECK(!madrip_drive_has_c2(drive) && !madrip_drive_has_c2(NULL));
    CHECK(madrip_drive_set_speed(drive, 8, &err) == MADRIP_ERR_UNSUPPORTED);
    CHECK(madrip_drive_set_speed(drive, MADRIP_SPEED_MAX, &err) ==
          MADRIP_ERR_UNSUPPORTED);
    CHECK(madrip_drive_set_speed(NULL, 8, &err) == MADRIP_ERR_INVALID_ARGUMENT);

    madrip_drive_info info;
    CHECK_OK(madrip_drive_get_info(drive, &info, &err), err);
    CHECK(info.vendor[0] == '\0');

    madrip_toc toc;
    check_toc(drive, &toc);
    check_cue_sheet(&toc);
    for (int n = 1; n <= 3; n++) {
        check_track(drive, &toc, n, -1);
        check_track(drive, &toc, n, MADRIP_PARANOIA_OFF);
        check_track(drive, &toc, n, MADRIP_PARANOIA_FULL);
    }
    check_track(drive, &toc, 2, MADRIP_PARANOIA_OVERLAP);
    check_offsets(drive, &toc);

    /* A drive's most a read asks for: the same audio, in smaller reads,
     * with paranoia or without; 0 is madrip's own again. */
    CHECK(madrip_drive_get_max_read(drive) == MADRIP_DEFAULT_READ_SECTORS);
    CHECK(madrip_drive_get_max_read(NULL) == MADRIP_DEFAULT_READ_SECTORS);
    CHECK(madrip_drive_set_max_read(drive, MADRIP_MAX_READ_SECTORS + 1, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_drive_set_max_read(drive, -1, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_drive_set_max_read(drive, MADRIP_MIN_READ_SECTORS - 1, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_drive_set_max_read(NULL, 4, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    static const int most[] = {MADRIP_MIN_READ_SECTORS, 13,
                               MADRIP_DEFAULT_READ_SECTORS, 40,
                               MADRIP_MAX_READ_SECTORS};
    for (size_t k = 0; k < sizeof(most) / sizeof(most[0]); k++) {
        CHECK_OK(madrip_drive_set_max_read(drive, most[k], &err), err);
        CHECK(madrip_drive_get_max_read(drive) == most[k]);
        for (int n = 1; n <= 3; n++) {
            check_track(drive, &toc, n, MADRIP_PARANOIA_OFF);
            check_track(drive, &toc, n, MADRIP_PARANOIA_FULL);
        }
    }
    CHECK_OK(madrip_drive_set_max_read(drive, 0, &err), err);
    CHECK(madrip_drive_get_max_read(drive) == MADRIP_DEFAULT_READ_SECTORS);
    check_errors(drive, &toc);
    check_sizes(drive, &toc);
    check_contexts();
    check_open_errors(argv[1]);
    check_watch();

    madrip_drive_close(drive);
    free(bin);
    check_subchannel(argv[3]);
    check_data_track(argv[4]);
    check_not_audio(argv[4], argv[5]);

    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
