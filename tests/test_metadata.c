/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Disc IDs and the metadata providers: test_metadata DISC.cue LATIN1.cue
 * SERVER, the second being the same disc with an ISO-8859-1 cue sheet, and
 * where SERVER is the fake MusicBrainz test_metadata.py runs (or "-" to
 * skip the network part).
 */

#define _POSIX_C_SOURCE 200809L /* clock_gettime */

#ifndef _WIN32
#include <pthread.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef __linux__
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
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

static bool is(const madrip_tags *t, const char *key, const char *want)
{
    const char *v = madrip_tags_get(t, key);
    if (v && want && strcmp(v, want) == 0)
        return true;
    fprintf(stderr, "%s is \"%s\", not \"%s\"\n", key, v ? v : "(none)",
            want ? want : "(none)");
    return false;
}

/* How many values @key has. */
static int values(const madrip_tags *t, const char *key)
{
    int n = 0;
    const char *k;
    for (size_t i = 0; madrip_tags_at(t, i, &k, NULL); i++)
        n += strcmp(k, key) == 0;
    return n;
}

/* --------------------------------------------------------------------- */

/* Five's "Invincible" (RCA 74321 71392 2), an Enhanced CD: 55 audio tracks
 * and a data track.  MusicBrainz knows it by this disc ID, and AccurateRip
 * has it under both sets of IDs. */
static const int32_t invincible[] = {
    0,      13530,  28338,  43628,  56895,  72465,  91880,  110735,
    130030, 145275, 161048, 180510, 193305, 208620, 227170, 227558,
    227945, 228333, 228720, 229108, 229495, 229883, 230270, 230658,
    231045, 231433, 231820, 232208, 232595, 232983, 233370, 233758,
    234145, 234533, 234920, 235308, 235695, 236083, 236470, 236858,
    237245, 237633, 238020, 238408, 238795, 239183, 239570, 239958,
    240345, 240733, 241120, 241508, 241895, 242282, 242671, 266726,
};

static void test_disc_ids(const madrip_toc *image)
{
    madrip_error err;
    madrip_disc_ids *got = NULL;

    /* The test image, against an independent computation (Python's
     * hashlib and base64). */
    CHECK_NEW(got, madrip_disc_ids_compute(image, &err), err);
    if (!got)
        return;
    madrip_disc_ids ids = *got;
    CHECK(ids.size == sizeof(ids));
    madrip_free(got);
    CHECK(strcmp(ids.musicbrainz, "KG.NY06lnFMeS7Ks1mw0UPzgJX4-") == 0);
    CHECK(strcmp(ids.musicbrainz_toc, "1 3 2350 150 600 1650") == 0);
    CHECK(ids.audio_tracks == 3);
    /* MusicBrainz's page adding it, as libdiscid gives it. */
    char url[MADRIP_MUSICBRAINZ_URL_SIZE];
    CHECK(madrip_disc_ids_musicbrainz_url(&ids, NULL, url, sizeof(url)));
    CHECK(strcmp(url, "https://musicbrainz.org/cdtoc/attach?id=KG.NY06lnFM"
                      "eS7Ks1mw0UPzgJX4-&tracks=3&toc=1+3+2350+150+600+"
                      "1650") == 0);
    CHECK(madrip_disc_ids_musicbrainz_url(&ids, "http://mb.test", url,
                                          sizeof(url)) &&
          strncmp(url, "http://mb.test/cdtoc/attach?", 28) == 0);
    CHECK(!madrip_disc_ids_musicbrainz_url(&ids, NULL, url, 90) &&
          url[0] == '\0');
    CHECK(!madrip_disc_ids_musicbrainz_url(&ids, NULL, url, 40));
    CHECK(!madrip_disc_ids_musicbrainz_url(NULL, NULL, url, sizeof(url)));
    /* No data track: both sets of AccurateRip IDs agree. */
    CHECK(ids.accuraterip_id1 == ids.accuraterip_session_id1);
    CHECK(ids.accuraterip_cddb == ids.accuraterip_session_cddb);
    /* 0 + 450 + 1500 + 2200, and 1 * 1 + 450 * 2 + 1500 * 3 + 2200 * 4. */
    CHECK(ids.accuraterip_id1 == 4150);
    CHECK(ids.accuraterip_id2 == 14201);
    CHECK(strcmp(ids.ctdb_toc, "0:450:1500:2200") == 0);
    /* No audio before track 1's INDEX 01. */
    CHECK(madrip_toc_hidden_sectors(image) == 0);
    CHECK(madrip_toc_hidden_sectors(NULL) == 0);

    madrip_toc toc;
    memset(&toc, 0, sizeof(toc));
    int n = (int)(sizeof(invincible) / sizeof(invincible[0]));
    toc.first_track = 1;
    toc.track_count = n;
    toc.leadout = 327374;
    for (int i = 0; i < n; i++) {
        toc.tracks[i].number = i + 1;
        toc.tracks[i].start = invincible[i];
        toc.tracks[i].audio = i < n - 1;
        int32_t end = i + 1 < n ? invincible[i + 1] : toc.leadout;
        /* The last audio track ends before the Enhanced CD gap. */
        toc.tracks[i].length = end - invincible[i] - (i == n - 2 ? 11400 : 0);
    }
    CHECK_NEW(got, madrip_disc_ids_compute(&toc, &err), err);
    if (!got)
        return;
    ids = *got;
    madrip_free(got);
    CHECK(strcmp(ids.musicbrainz, "XordmM7gRA2t_3zhgO3Dx2oJl4o-") == 0);
    CHECK(strcmp(ids.freedb, "fb110c38") == 0);
    CHECK(ids.audio_tracks == 55);
    CHECK(ids.accuraterip_id1 == 0x00ade123u);
    CHECK(ids.accuraterip_id2 == 0x162f4656u);
    CHECK(ids.accuraterip_cddb == 0xfb110c38u);
    CHECK(ids.accuraterip_session_id1 == 0x00acc7b3u);
    CHECK(ids.accuraterip_session_id2 == 0x15f1b5d6u);
    CHECK(ids.accuraterip_session_cddb == 0xe60d4c37u);
    /* The data track's start after a '-'. */
    char last[32];
    snprintf(last, sizeof(last), ":-%d:%d", invincible[n - 1], toc.leadout);
    CHECK(strncmp(ids.ctdb_toc, "0:", 2) == 0 &&
          strcmp(ids.ctdb_toc + strlen(ids.ctdb_toc) - strlen(last), last) ==
              0);
    /* Audio before track 1, a hidden track's; none before a data track. */
    toc.tracks[0].start = 33;
    CHECK(madrip_toc_hidden_sectors(&toc) == 33);
    toc.tracks[0].audio = false;
    CHECK(madrip_toc_hidden_sectors(&toc) == 0);

    toc.track_count = 0;
    CHECK(!madrip_disc_ids_compute(&toc, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
}

/* --------------------------------------------------------------------- */

static void test_registry(void)
{
    madrip_error err;
    for (size_t i = 0; madrip_provider_get(i); i++)
        CHECK(madrip_provider_get(i)->size == sizeof(madrip_provider_info));
    CHECK(madrip_provider_find("musicbrainz") &&
          madrip_provider_find("musicbrainz")->network);
    CHECK(madrip_provider_find("cdtext") &&
          !madrip_provider_find("cdtext")->network);
    CHECK(madrip_provider_find("ctdb") &&
          madrip_provider_find("ctdb")->network &&
          !madrip_provider_find("ctdb")->search);
    CHECK(madrip_provider_find("nope") == NULL);

    madrip_provider *p;
    CHECK(!(p = madrip_provider_new(ctx, "nope", &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    if (!madrip_provider_find("musicbrainz")->available) {
        /* Built without libcurl: asking for it says so. */
        CHECK(!(p = madrip_provider_new(ctx, "musicbrainz", &err)) &&
              err.status == MADRIP_ERR_UNSUPPORTED);
        CHECK(p == NULL);
        CHECK(strstr(err.message, "libcurl") != NULL);
        CHECK_NEW(p, madrip_provider_new(ctx, "cdtext", &err), err);
        madrip_provider_free(p);
        return;
    }
    CHECK_NEW(p, madrip_provider_new(ctx, "musicbrainz", &err), err);
    CHECK(madrip_provider_set_option(p, "server", "ftp://x", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_provider_set_option(p, "interval", "-1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_provider_set_option(p, "colour", "red", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_provider_set_option(p, "server", "https://x.test/", &err),
             err);
    madrip_provider_free(p);
    CHECK_NEW(p, madrip_provider_new(ctx, "cdtext", &err), err);
    CHECK(madrip_provider_set_option(p, "x", "y", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_provider_free(p);
}

static void test_cdtext(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    madrip_provider *p;
    madrip_releases *found = NULL;
    CHECK_NEW(p, madrip_provider_new(ctx, "cdtext", &err), err);
    CHECK_NEW(found, madrip_provider_lookup(p, drive, toc, &err), err);
    CHECK(madrip_releases_count(found) == 1);
    const madrip_release *r = madrip_releases_at(found, 0);
    if (r) {
        CHECK(madrip_release_exact(r));
        CHECK(strcmp(madrip_release_provider(r), "cdtext") == 0);
        const madrip_tags *album = madrip_release_album_tags(r);
        CHECK(is(album, "ALBUM", "Noise Caf\xc3\xa9"));
        CHECK(is(album, "ALBUMARTIST", "The Testers"));
        CHECK(is(madrip_release_track_tags(r, 1), "TITLE", "First"));
        CHECK(is(madrip_release_track_tags(r, 1), "ARTIST", "A. Singer"));
        CHECK(is(madrip_release_track_tags(r, 1), "WRITER", "W. Riter"));
        CHECK(is(madrip_release_track_tags(r, 3), "TITLE", "Third"));
        /* No performer of its own: the album's. */
        CHECK(is(madrip_release_track_tags(r, 3), "ARTIST", "The Testers"));
        CHECK(madrip_release_track_tags(r, 4) == NULL);
        CHECK(strstr(madrip_release_description(r), "Noise Caf") != NULL);
    }
    madrip_releases_free(found);

    /* It needs the drive. */
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    madrip_provider_free(p);

    /* All of it, as the disc has it: a cue sheet's one block. */
    madrip_cdtext *text = NULL;
    CHECK_NEW(text, madrip_cdtext_read(drive, &err), err);
    CHECK(madrip_cdtext_block_count(text) == 1);
    CHECK(madrip_cdtext_language(text, 0) != NULL &&
          madrip_cdtext_language(text, 1) == NULL);
    const char *v = madrip_cdtext_get(text, 0, 0, MADRIP_CDTEXT_TITLE);
    CHECK(v && strcmp(v, "Noise Caf\xc3\xa9") == 0);
    v = madrip_cdtext_get(text, 0, 1, MADRIP_CDTEXT_SONGWRITER);
    CHECK(v && strcmp(v, "W. Riter") == 0);
    v = madrip_cdtext_get(text, 0, 2, MADRIP_CDTEXT_PERFORMER);
    CHECK(v && strcmp(v, "The Testers") == 0);
    CHECK(madrip_cdtext_get(text, 0, 3, MADRIP_CDTEXT_PERFORMER) == NULL);
    CHECK(madrip_cdtext_get(text, 1, 0, MADRIP_CDTEXT_TITLE) == NULL);
    CHECK(madrip_cdtext_get(text, 0, 100, MADRIP_CDTEXT_TITLE) == NULL);
    const char *name = "x";
    CHECK(madrip_cdtext_genre(text, 0, &name) == 0 && name == NULL);
    int first = 0, last = 0;
    madrip_cdtext_tracks(text, &first, &last);
    CHECK(first == 1 && last == 3);
    madrip_cdtext_free(text);
    madrip_cdtext_free(NULL);
    CHECK(!madrip_cdtext_read(NULL, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
}

/* --------------------------------------------------------------------- */

static madrip_provider *musicbrainz(const char *server, const char *path)
{
    madrip_error err;
    madrip_provider *p = NULL;
    char url[512];
    snprintf(url, sizeof(url), "%s/%s", server, path);
    CHECK_NEW(p, madrip_provider_new(ctx, "musicbrainz", &err), err);
    CHECK_OK(madrip_provider_set_option(p, "server", url, &err), err);
    CHECK_OK(madrip_provider_set_option(p, "interval", "0", &err), err);
    return p;
}

/* Cancels from its fifth call on: once the request is answered, as the
 * lookup waits to ask again. */
static int cancel_calls;

static bool cancel_fifth(void *opaque)
{
    (void)opaque;
    return ++cancel_calls >= 5;
}

/* A lookup of @path in a context of its own, as it leaves its context
 * unable to ask MusicBrainz for a while: what it fails with, and in how
 * many seconds. */
static madrip_status lookup_alone(const char *server, const char *path,
                                  const madrip_toc *toc,
                                  madrip_cancel_cb cancel, double *seconds,
                                  madrip_error *err)
{
    madrip_error e;
    madrip_ctx *alone = NULL;
    madrip_provider *p = NULL;
    char url[512];
    snprintf(url, sizeof(url), "%s/%s", server, path);
    CHECK_NEW(alone, madrip_ctx_new(&e), e);
    CHECK_OK(madrip_ctx_set_user_agent(alone, "madrip-test/1.0", &e), e);
    CHECK_NEW(p, madrip_provider_new(alone, "musicbrainz", &e), e);
    CHECK_OK(madrip_provider_set_option(p, "server", url, &e), e);
    if (cancel)
        madrip_provider_set_cancel(p, cancel, NULL);
    time_t start = time(NULL);
    madrip_releases *found = madrip_provider_lookup(p, NULL, toc, err);
    *seconds = difftime(time(NULL), start);
    madrip_status st = found ? MADRIP_OK : err->status;
    madrip_releases_free(found);
    madrip_provider_free(p);
    madrip_ctx_free(alone);
    return st;
}

static void check_exact(const madrip_releases *found)
{
    CHECK(madrip_releases_count(found) == 2);
    const madrip_release *r = madrip_releases_at(found, 0);
    if (!r)
        return;
    CHECK(madrip_release_exact(r));
    const madrip_tags *a = madrip_release_album_tags(r);
    CHECK(is(a, "ALBUM", "Noise Caf\xc3\xa9"));
    CHECK(is(a, "ALBUMARTIST", "The Testers & Ms. Guest"));
    CHECK(is(a, "ALBUMARTISTSORT", "Testers, The & Guest, Ms"));
    CHECK(values(a, "MUSICBRAINZ_ALBUMARTISTID") == 2);
    CHECK(is(a, "MUSICBRAINZ_ALBUMID", "11111111-1111-4111-8111-111111111111"));
    CHECK(is(a, "MUSICBRAINZ_RELEASEGROUPID",
             "22222222-2222-4222-8222-222222222222"));
    CHECK(is(a, "MUSICBRAINZ_DISCID", "KG.NY06lnFMeS7Ks1mw0UPzgJX4-"));
    CHECK(is(a, "DATE", "2026-05-01"));
    CHECK(is(a, "ORIGINALDATE", "2025-11-30"));
    CHECK(is(a, "ORIGINALYEAR", "2025"));
    CHECK(is(a, "RELEASETYPE", "album"));
    CHECK(values(a, "RELEASETYPE") == 2); /* album, live */
    CHECK(is(a, "RELEASESTATUS", "official"));
    CHECK(is(a, "RELEASECOUNTRY", "GB"));
    CHECK(is(a, "BARCODE", "0724384960650"));
    CHECK(madrip_tags_get(a, "ASIN") == NULL); /* null in the JSON */
    CHECK(is(a, "LABEL", "Test Records"));
    CHECK(is(a, "CATALOGNUMBER", "TEST 001"));
    CHECK(is(a, "RELEASECOMMENT", "first pressing"));
    CHECK(is(a, "SCRIPT", "Latn"));
    CHECK(is(a, "MEDIA", "CD"));
    CHECK(madrip_tags_get(a, "DISCSUBTITLE") == NULL); /* "" */
    CHECK(is(a, "DISCNUMBER", "1"));
    CHECK(is(a, "DISCTOTAL", "1"));
    CHECK(is(a, "TRACKTOTAL", "3"));

    const madrip_tags *t1 = madrip_release_track_tags(r, 1);
    CHECK(
        is(t1, "TITLE", "First Track")); /* the track's, not the recording's */
    CHECK(is(t1, "ARTIST", "A. Singer feat. Ms. Guest"));
    CHECK(is(t1, "ARTISTSORT", "Singer, A. feat. Guest, Ms"));
    CHECK(is(t1, "ARTISTS", "A. Singer"));
    CHECK(values(t1, "ARTISTS") == 2);
    CHECK(values(t1, "MUSICBRAINZ_ARTISTID") == 2);
    CHECK(
        is(t1, "MUSICBRAINZ_TRACKID", "44444444-0000-4000-8000-000000000001"));
    CHECK(is(t1, "MUSICBRAINZ_RELEASETRACKID",
             "33333333-0000-4000-8000-000000000001"));
    CHECK(is(t1, "ISRC", "GBAYE2600099"));
    CHECK(is(t1, "TRACKNUMBER", "1"));
    /* Track 3's credit comes from its recording. */
    CHECK(is(madrip_release_track_tags(r, 3), "ARTIST", "The Testers"));
    CHECK(is(madrip_release_track_tags(r, 3), "TITLE", "Third: Track?"));

    /* The second release: this disc is its second medium. */
    r = madrip_releases_at(found, 1);
    if (!r)
        return;
    CHECK(madrip_release_exact(r));
    a = madrip_release_album_tags(r);
    CHECK(is(a, "DISCNUMBER", "2"));
    CHECK(is(a, "DISCTOTAL", "2"));
    CHECK(is(a, "DISCSUBTITLE", "The Album"));
    CHECK(madrip_tags_get(a, "BARCODE") == NULL);
    CHECK(is(madrip_release_track_tags(r, 2), "TITLE", "Second Track"));
    CHECK(strstr(madrip_release_description(r), "CD 2/2") != NULL);
}

static bool cancel_now(void *opaque)
{
    (void)opaque;
    return true;
}

static void test_drive_offsets(const char *server)
{
    madrip_error err;
    char url[512];
    madrip_drive_info info;
    memset(&info, 0, sizeof(info));
    strcpy(info.vendor, "Optiarc");
    strcpy(info.model, "DVD RW AD-7740H");
    bool found = false;
    int32_t offset = 0;
    uint32_t submissions = 0;
    snprintf(url, sizeof(url), "%s/ar", server);
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = url;
    /* Twice: the second from the context's copy. */
    for (int i = 0; i < 2; i++) {
        CHECK_OK(madrip_offset_lookup(ctx, &info, &fo, &found, &offset,
                                      &submissions, &err),
                 err);
        CHECK(found && offset == 48 && submissions == 255);
    }
    strcpy(info.model, "DVD RW AD-9999");
    CHECK_OK(madrip_offset_lookup(ctx, &info, &fo, &found, &offset, NULL, &err),
             err);
    CHECK(!found);
    snprintf(url, sizeof(url), "%s/unknown-ar", server);
    CHECK(madrip_offset_lookup(ctx, &info, &fo, &found, &offset, NULL, &err) ==
          MADRIP_ERR_NETWORK);
    /* A disc image's empty information: not asked, so not the server's
     * failure. */
    madrip_drive_info none;
    memset(&none, 0, sizeof(none));
    found = true;
    CHECK_OK(madrip_offset_lookup(ctx, &none, &fo, &found, &offset, NULL, &err),
             err);
    CHECK(!found);
    /* Cancelled, by its options; and options of a size not known. */
    fo.cancel = cancel_now;
    CHECK(madrip_offset_lookup(ctx, &info, &fo, &found, &offset, NULL, &err) ==
          MADRIP_ERR_CANCELLED);
    madrip_fetch_options small;
    madrip_fetch_options_init(&small);
    small.size = sizeof(small.size);
    CHECK(madrip_offset_lookup(ctx, &info, &small, &found, &offset, NULL,
                               &err) == MADRIP_ERR_INVALID_ARGUMENT);
}

#ifdef __linux__
static double now_s(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double cancel_at;

static bool cancel_later(void *opaque)
{
    (void)opaque;
    return now_s() >= cancel_at;
}

/* Cancelled while it is still connecting, not 20 s later: to a socket
 * whose queue of connections is full, so Linux drops what more come
 * (their SYNs), never refusing them. */
static void test_cancel_connecting(const madrip_toc *toc)
{
    int server = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof(a);
    int fill[4];
    int filled = 0;
    if (server < 0 || bind(server, (struct sockaddr *)&a, sizeof(a)) != 0 ||
        listen(server, 0) != 0 ||
        getsockname(server, (struct sockaddr *)&a, &len) != 0) {
        fprintf(stderr, "test_cancel_connecting: no socket; skipped\n");
        if (server >= 0)
            close(server);
        return;
    }
    /* What the queue holds, never accepted. */
    for (; filled < 4; filled++) {
        fill[filled] = socket(AF_INET, SOCK_STREAM, 0);
        if (fill[filled] < 0)
            break;
        fcntl(fill[filled], F_SETFL, O_NONBLOCK);
        connect(fill[filled], (struct sockaddr *)&a, sizeof(a));
    }
    char url[64];
    snprintf(url, sizeof(url), "http://127.0.0.1:%u",
             (unsigned)ntohs(a.sin_port));
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = url;
    fo.cancel = cancel_later;
    madrip_error err;
    double start = now_s();
    cancel_at = start + 0.5;
    madrip_accuraterip *ar = madrip_accuraterip_fetch(ctx, toc, &fo, &err);
    double took = now_s() - start;
    CHECK(!ar && err.status == MADRIP_ERR_CANCELLED);
    CHECK(took < 3);
    if (ar || err.status != MADRIP_ERR_CANCELLED || took >= 3)
        fprintf(stderr, "  %.1f s: %s\n", took, err.message);
    madrip_accuraterip_free(ar);
    /* No cancel: the context's timeout, 1 s here, gives up on it. */
    fo.cancel = NULL;
    CHECK_OK(madrip_ctx_set_network_timeout(ctx, 1, &err), err);
    start = now_s();
    ar = madrip_accuraterip_fetch(ctx, toc, &fo, &err);
    took = now_s() - start;
    CHECK(!ar && err.status == MADRIP_ERR_NETWORK);
    CHECK(took > 0.5 && took < 5);
    if (ar || err.status != MADRIP_ERR_NETWORK || took <= 0.5 || took >= 5)
        fprintf(stderr, "  %.1f s: %s\n", took, err.message);
    madrip_accuraterip_free(ar);
    CHECK_OK(madrip_ctx_set_network_timeout(ctx, 0, &err), err);
    while (filled--)
        close(fill[filled]);
    close(server);
}
#endif

/* Offline: nothing is asked of the server (test_metadata.py counts what
 * it is asked), every request failing at once; and the timeout's range. */
static void test_offline(const madrip_toc *toc, const char *server)
{
    madrip_error err;
    char url[512];
    snprintf(url, sizeof(url), "%s/ar", server);
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = url;
    madrip_ctx_set_offline(ctx, true);
    madrip_accuraterip *ar = madrip_accuraterip_fetch(ctx, toc, &fo, &err);
    CHECK(!ar && err.status == MADRIP_ERR_OFFLINE);
    madrip_accuraterip_free(ar);
    madrip_provider *p = musicbrainz(server, "exact");
    if (p) {
        madrip_releases *found = madrip_provider_lookup(p, NULL, toc, &err);
        CHECK(!found && err.status == MADRIP_ERR_OFFLINE);
        madrip_releases_free(found);
        madrip_provider_free(p);
    }
    CHECK(strcmp(madrip_status_string(MADRIP_ERR_OFFLINE), "offline") == 0);
    madrip_ctx_set_offline(ctx, false);
    madrip_ctx_set_offline(NULL, true); /* nothing */

    CHECK(madrip_ctx_set_network_timeout(ctx, -1, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_network_timeout(ctx, MADRIP_NETWORK_TIMEOUT_MAX + 1,
                                         &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_ctx_set_network_timeout(NULL, 5, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(
        madrip_ctx_set_network_timeout(ctx, MADRIP_NETWORK_TIMEOUT_MAX, &err),
        err);
    CHECK_OK(madrip_ctx_set_network_timeout(ctx, 0, &err), err);
}

static void test_musicbrainz(const madrip_toc *toc, const char *server)
{
    madrip_error err;
    madrip_releases *found = NULL;

    /* Three lookups in a row: test_metadata.py checks that they shared a
     * connection. */
    for (int i = 0; i < 3; i++) {
        madrip_provider *p = musicbrainz(server, "exact");
        CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
        check_exact(found);
        madrip_releases_free(found);
        madrip_provider_free(p);
    }

    /* A close TOC only: not exact, the medium found by its track count. */
    madrip_provider *p = musicbrainz(server, "toc");
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 1);
    const madrip_release *r = madrip_releases_at(found, 0);
    if (r) {
        CHECK(!madrip_release_exact(r));
        CHECK(madrip_tags_get(madrip_release_album_tags(r),
                              "MUSICBRAINZ_DISCID") == NULL);
        CHECK(is(madrip_release_track_tags(r, 3), "TITLE", "Three"));
    }
    madrip_releases_free(found);
    madrip_provider_free(p);

    /* Unknown: nothing, and not an error. */
    p = musicbrainz(server, "unknown");
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 0);
    madrip_releases_free(found);
    madrip_provider_free(p);

    /* Busy (503) once, then fine: retried. */
    p = musicbrainz(server, "busy");
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 2);
    madrip_releases_free(found);
    madrip_provider_free(p);

    /* Errors. */
    p = musicbrainz(server, "error");
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_NETWORK);
    CHECK(found == NULL);
    CHECK(strstr(err.message, "500") != NULL);
    madrip_provider_free(p);
    p = musicbrainz(server, "garbage");
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_PARSE);
    madrip_provider_free(p);
    p = musicbrainz(server, "exact");
    madrip_provider_set_cancel(p, cancel_now, NULL);
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_CANCELLED);
    madrip_provider_free(p);
    p = musicbrainz("http://127.0.0.1:9", "nothing-listens");
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_NETWORK);
    madrip_provider_free(p);

    /* Busy for half a minute: cancelled as it waits, not after. */
    double seconds;
    CHECK(lookup_alone(server, "slow", toc, cancel_fifth, &seconds, &err) ==
          MADRIP_ERR_CANCELLED);
    CHECK(seconds < 10);
    /* So long that it is not waited for: the next lookup in that context
     * fails at once too, rather than wait. */
    madrip_ctx *alone = NULL;
    CHECK_NEW(alone, madrip_ctx_new(&err), err);
    CHECK_OK(madrip_ctx_set_user_agent(alone, "madrip-test/1.0", &err), err);
    CHECK(madrip_ctx_set_user_agent(alone, "a\r\nX-Evil: 1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_NEW(p, madrip_provider_new(alone, "musicbrainz", &err), err);
    char url[512];
    snprintf(url, sizeof(url), "%s/toolong", server);
    CHECK_OK(madrip_provider_set_option(p, "server", url, &err), err);
    time_t start = time(NULL);
    CHECK(!madrip_provider_lookup(p, NULL, toc, &err) &&
          err.code == MADRIP_E_SERVER_ANSWER);
    CHECK(!madrip_provider_lookup(p, NULL, toc, &err) &&
          err.status == MADRIP_ERR_NETWORK && err.code == MADRIP_E_SERVER_BUSY);
    CHECK(difftime(time(NULL), start) < 10);
    madrip_provider_free(p);
    madrip_ctx_free(alone);
    /* Busy for two minutes: not waited for, but said. */
    CHECK(lookup_alone(server, "toolong", toc, NULL, &seconds, &err) ==
          MADRIP_ERR_NETWORK);
    CHECK(strstr(err.message, "503") != NULL);
    CHECK(seconds < 10);
}

static madrip_provider *ctdb(const char *server, const char *path)
{
    madrip_error err;
    char url[256];
    snprintf(url, sizeof(url), "%s/%s", server, path);
    madrip_provider *p = NULL;
    CHECK_NEW(p, madrip_provider_new(ctx, "ctdb", &err), err);
    if (p)
        CHECK_OK(madrip_provider_set_option(p, "server", url, &err), err);
    return p;
}

/* A search by artist and title, by the library's own call: the two
 * releases with a CD of the disc's 3 tracks, neither exact. */
static void test_search(const madrip_toc *toc, const char *server)
{
    madrip_error err;
    madrip_releases *found = NULL;
    madrip_provider *p = musicbrainz(server, "search");
    CHECK_NEW(found,
              madrip_provider_search(p, toc, "The Testers", "Noise Caf\xc3\xa9",
                                     &err),
              err);
    CHECK(madrip_releases_count(found) == 2);
    for (size_t i = 0; i < madrip_releases_count(found); i++) {
        const madrip_release *r = madrip_releases_at(found, i);
        CHECK(!madrip_release_exact(r) &&
              strcmp(madrip_release_provider(r), "musicbrainz") == 0);
    }
    madrip_releases_free(found);
    CHECK(!madrip_provider_search(p, toc, "", NULL, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    madrip_provider_free(p);

    /* CD-Text has nothing to search. */
    p = NULL;
    CHECK_NEW(p, madrip_provider_new(ctx, "cdtext", &err), err);
    CHECK(!madrip_provider_search(p, toc, "The Testers", NULL, &err) &&
          err.status == MADRIP_ERR_UNSUPPORTED);
    madrip_provider_free(p);
}

/* The CTDB's entries for the disc, fetched by the library's own call;
 * none for a disc it does not know, which is no error. */
static void test_ctdb_fetch(const madrip_toc *toc, const char *server)
{
    madrip_error err;
    char url[256];
    madrip_fetch_options o;
    madrip_fetch_options_init(&o);
    o.server = url;
    madrip_ctdb *db = NULL;
    snprintf(url, sizeof(url), "%s/ctdb", server);
    CHECK_NEW(db, madrip_ctdb_fetch(ctx, toc, &o, &err), err);
    CHECK(madrip_ctdb_count(db) == 2);
    madrip_ctdb_free(db);
    db = NULL;
    snprintf(url, sizeof(url), "%s/unknown-ctdb", server);
    CHECK_NEW(db, madrip_ctdb_fetch(ctx, toc, &o, &err), err);
    CHECK(madrip_ctdb_count(db) == 0);
    madrip_ctdb_free(db);
}

static void test_ctdb(const madrip_toc *toc, const char *server)
{
    madrip_error err;
    madrip_releases *found = NULL;

    /* Discogs's and freedb's, by relevance: freedb's disc under a second
     * genre, the one with nothing to tag with and the source madrip does
     * not know left out; MusicBrainz's, the musicbrainz provider's. */
    madrip_provider *p = ctdb(server, "ctdbmeta");
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 3);
    const madrip_release *r = madrip_releases_at(found, 0);
    if (r) {
        CHECK(strcmp(madrip_release_provider(r), "ctdb") == 0);
        CHECK(madrip_release_exact(r));
        CHECK(strcmp(madrip_release_description(r),
                     "freedb: Testers \xe2\x80\x93 Test Disc (2001, Misc)") ==
              0);
        const madrip_tags *a = madrip_release_album_tags(r);
        CHECK(is(a, "ALBUMARTIST", "Testers") && is(a, "GENRE", "Misc"));
        CHECK(is(madrip_release_track_tags(r, 3), "TITLE", "Three"));
    }
    r = madrip_releases_at(found, 1);
    if (r) {
        CHECK(!madrip_release_exact(r)); /* relevance 60 */
        CHECK(strcmp(madrip_release_description(r),
                     "Discogs 929815: The Testers \xe2\x80\x93 Test Disc & "
                     "More (2001-03-04, GB, Test Tones, TT 1, 0123456789012, "
                     "CD 1/2)") == 0);
        const madrip_tags *a = madrip_release_album_tags(r);
        CHECK(is(a, "DISCOGS_RELEASE_ID", "929815"));
        CHECK(is(a, "ORIGINALYEAR", "1999") && is(a, "DISCTOTAL", "2"));
        CHECK(is(a, "DISCSUBTITLE", "The First"));
        CHECK(values(a, "LABEL") == 2 && values(a, "CATALOGNUMBER") == 2);
        CHECK(madrip_tags_get(a, "MUSICBRAINZ_ALBUMID") == NULL);
        const madrip_tags *t = madrip_release_track_tags(r, 1);
        CHECK(is(t, "TITLE", "Caf\xc3\xa9 \xe2\x80\x99One\xe2\x80\x99"));
        CHECK(is(t, "ARTIST", "The Testers") && is(t, "TRACKNUMBER", "1"));
        CHECK(is(madrip_release_track_tags(r, 2), "ARTIST", "Ms. Guest"));
        CHECK(is(madrip_release_track_tags(r, 3), "TITLE", "Three > Two"));
    }
    r = madrip_releases_at(found, 2);
    if (r) {
        CHECK(!madrip_release_exact(r)); /* no tracks */
        CHECK(strcmp(madrip_release_description(r),
                     "Discogs 44: Somebody \xe2\x80\x93 Few Tracks (2016, US, "
                     "S-S Records, SS085)") == 0);
        CHECK(is(madrip_release_album_tags(r), "ORIGINALYEAR", "1983"));
        CHECK(madrip_release_track_tags(r, 1) == NULL);
    }
    madrip_releases_free(found);

    /* MusicBrainz's too, when asked for: of relevance 100, after freedb's. */
    madrip_provider *mb = ctdb(server, "ctdbmeta");
    CHECK_OK(madrip_provider_set_option(mb, "musicbrainz", "true", &err), err);
    CHECK_NEW(found, madrip_provider_lookup(mb, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 4);
    r = madrip_releases_at(found, 1);
    if (r) {
        CHECK(madrip_release_exact(r));
        CHECK(is(madrip_release_album_tags(r), "MUSICBRAINZ_ALBUMID",
                 "ca4b1392-c58f-43e2-996b-6f9fcbc6c1a5"));
        CHECK(
            is(madrip_release_track_tags(r, 1), "TITLE", "One (MusicBrainz)"));
    }
    madrip_releases_free(found);
    madrip_provider_free(mb);

    /* Options. */
    CHECK(madrip_provider_set_option(p, "server", "ftp://x", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_provider_set_option(p, "discogs", "maybe", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_provider_set_option(p, "colour", "red", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_provider_set_option(p, "discogs", "false", &err), err);
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 1); /* freedb's */
    madrip_releases_free(found);
    madrip_provider_free(p);

    /* Unknown: nothing, and not an error. */
    p = ctdb(server, "unknown-ctdb");
    CHECK_NEW(found, madrip_provider_lookup(p, NULL, toc, &err), err);
    CHECK(madrip_releases_count(found) == 0);
    madrip_releases_free(found);
    madrip_provider_free(p);

    p = ctdb("http://127.0.0.1:9", "nothing-listens");
    CHECK(!(found = madrip_provider_lookup(p, NULL, toc, &err)) &&
          err.status == MADRIP_ERR_NETWORK);
    madrip_provider_free(p);
}

#ifndef _WIN32
static const char *threads_server;
static const madrip_toc *threads_toc;

static void *asks(void *opaque)
{
    bool *ok = opaque;
    char url[512];
    snprintf(url, sizeof(url), "%s/ctdb", threads_server);
    madrip_fetch_options fo;
    madrip_fetch_options_init(&fo);
    fo.server = url;
    *ok = true;
    for (int i = 0; i < 60 && *ok; i++) {
        madrip_error err;
        madrip_ctdb *db = madrip_ctdb_fetch(ctx, threads_toc, &fo, &err);
        *ok = db && madrip_ctdb_count(db) > 0;
        madrip_ctdb_free(db);
    }
    return NULL;
}

/* One context, asked with by several threads at once. */
static void test_threads(const madrip_toc *toc, const char *server)
{
    enum { THREADS = 6 };
    pthread_t t[THREADS];
    bool ok[THREADS] = {false}, started[THREADS];
    threads_server = server;
    threads_toc = toc;
    for (int i = 0; i < THREADS; i++)
        started[i] = pthread_create(&t[i], NULL, asks, &ok[i]) == 0;
    for (int i = 0; i < THREADS; i++) {
        CHECK(started[i]);
        if (started[i])
            pthread_join(t[i], NULL);
        CHECK(ok[i]);
    }
}
#endif

int main(int argc, char **argv)
{
    bool threads = argc == 5 && strcmp(argv[4], "threads") == 0;
    if (argc != 4 && !threads) {
        fprintf(stderr, "usage: test_metadata DISC.cue LATIN1.cue SERVER "
                        "[threads]\n");
        return 2;
    }

    madrip_error err;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    CHECK_OK(madrip_ctx_set_user_agent(ctx, "madrip-test/1.0", &err), err);
    madrip_drive *drive = NULL;
    madrip_toc toc;
    CHECK_NEW(drive, madrip_drive_open(ctx, argv[1], &err), err);
    if (!drive)
        return 1;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);

    if (threads) {
#ifndef _WIN32
        test_threads(&toc, argv[3]);
#endif
        madrip_drive_close(drive);
        madrip_ctx_free(ctx);
        return failures ? 1 : 0;
    }

    test_disc_ids(&toc);
    test_registry();
    test_cdtext(drive, &toc);
    if (strcmp(argv[3], "-") != 0) {
        test_musicbrainz(&toc, argv[3]);
        test_ctdb(&toc, argv[3]);
        test_search(&toc, argv[3]);
        test_ctdb_fetch(&toc, argv[3]);
        test_drive_offsets(argv[3]);
        test_offline(&toc, argv[3]);
    }
#ifdef __linux__
    if (madrip_provider_find("musicbrainz")->available) /* with libcurl */
        test_cancel_connecting(&toc);
#endif

    /* A Latin-1 cue sheet gives the same text. */
    madrip_drive *latin1 = NULL;
    CHECK_NEW(latin1, madrip_drive_open(ctx, argv[2], &err), err);
    if (latin1) {
        madrip_toc toc1;
        madrip_toc_init(&toc1);
        CHECK_OK(madrip_read_toc(latin1, &toc1, &err), err);
        test_cdtext(latin1, &toc1);
        madrip_drive_close(latin1);
    }

    madrip_drive_close(drive);
    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
