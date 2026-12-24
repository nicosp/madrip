/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What the library writes and reads of its own, not in its API, so this
 * links its objects: rip logs, as madrip verify and repair read them
 * (lib/src/ripfiles.c), and cue sheets (lib/src/report.c).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "ripfiles.h"

#include <madrip/madrip.h>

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
        madrip_status st_ = (call);                                            \
        if (st_ != MADRIP_OK) {                                                \
            fprintf(stderr, "%s:%d: %s: %s (%s)\n", __FILE__, __LINE__, #call, \
                    madrip_status_string(st_), (err).message);                 \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_NEW(var, call, err)                                              \
    do {                                                                       \
        if (!((var) = (call))) {                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* madrip's rip log, of the real Enhanced CD's layout: its TOC, a track's
 * CRC32, one de-emphasised; another ripper's log refused. */
static void test_rip_logs(void)
{
    const char *text =
        "madrip 0.1.0, rip log, 2026-11-30 18:06:59 UTC\n\n"
        "Track   Start  Length  Duration  Pregap    Type   ISRC\n"
        "    1       0   13530  03:00.30  00:02.00  audio  \n"
        "    2   13530  229141  50:55.16  00:02.00  audio  \n"
        "    3  242671   12655  02:48.55  00:00.02  audio  GBARL9900128\n"
        "    4  266726   60648  13:28.48  ?         data   \n"
        "Lead-out 327374\n\n"
        "Track 01\n  File:         01.flac\n  CRC32:        29886475\n"
        "  AccurateRip:  v1 A9D10D29, v2 4C4F9E42\n\n"
        "Track 02\n  CRC32:        E5BD5D16\n"
        "  Emphasis:     pre-emphasis, in the TOC; de-emphasised as "
        "written\n\n"
        "Track 04\n  CRC32:        12345678\n\n"
        "Result:       3 of 3 tracks read exactly\n";
    madrip_rip_log *log = NULL;
    madrip_error err;
    CHECK_NEW(log, madrip_log_parse(text, strlen(text), &err), err);
    if (!log)
        return;
    CHECK(log->has_toc && log->toc.track_count == 4 &&
          log->toc.first_track == 1 && log->toc.leadout == 327374);
    /* Track 1's counts the two seconds before sector 0. */
    CHECK(log->toc.tracks[0].pregap == 0);
    CHECK(log->toc.tracks[1].pregap == 13530 - 150);
    CHECK(log->toc.tracks[2].start == 242671 &&
          log->toc.tracks[2].length == 12655 && log->toc.tracks[2].audio);
    CHECK(!log->toc.tracks[3].audio && log->toc.tracks[3].pregap == 266726);
    CHECK(log->tracks[1].has_crc && log->tracks[1].crc32 == 0x29886475 &&
          !log->tracks[1].deemphasized);
    CHECK(log->tracks[2].has_crc && log->tracks[2].deemphasized);
    CHECK(!log->tracks[3].has_crc);
    madrip_disc_ids *ids = NULL;
    CHECK_NEW(ids, madrip_disc_ids_compute(&log->toc, &err), err);
    CHECK(ids && ids->audio_tracks == 3);
    madrip_free(ids);
    char toc[MADRIP_CTDB_TOC_SIZE];
    CHECK_OK(madrip_ctdb_toc(&log->toc, toc, sizeof(toc), &err), err);
    CHECK(strcmp(toc, "0:13530:242671:-266726:327374") == 0);

    const char *eac = "Exact Audio Copy V1.6 from 23. October 2020\r\n";
    free(log);
    CHECK(!madrip_log_parse(eac, strlen(eac), &err) &&
          err.status == MADRIP_ERR_PARSE);
}

/* A cue sheet's index points: from the file's start.  The TOC is the
 * test image's with sub-channel data (test_lib reads it). */
static void test_cue_indexes(void)
{
    madrip_toc toc;
    memset(&toc, 0, sizeof(toc));
    toc.first_track = 1;
    toc.track_count = 3;
    toc.leadout = 2200;
    const int32_t starts[] = {0, 450, 1500}, pregaps[] = {0, 300, 1467};
    for (int i = 0; i < 3; i++) {
        toc.tracks[i].number = i + 1;
        toc.tracks[i].start = starts[i];
        toc.tracks[i].length = (i < 2 ? starts[i + 1] : 2200) - starts[i];
        toc.tracks[i].audio = true;
        toc.tracks[i].pregap = pregaps[i];
    }
    toc.tracks[1].index_count = 2;
    toc.tracks[1].index_starts[0] = 900;
    toc.tracks[1].index_starts[1] = 1200;
    toc.tracks[2].index_count = 1;
    toc.tracks[2].index_starts[0] = 2000;
    madrip_error err;
    const char *cue = "test-internal-indexes.cue";
    CHECK_OK(madrip_cue_write_image(cue, &toc, NULL, "disc.wav", 0, NULL, 0,
                                    NULL, &err),
             err);
    FILE *f = fopen(cue, "rb");
    char text[2048] = "";
    if (f) {
        text[fread(text, 1, sizeof(text) - 1, f)] = '\0';
        fclose(f);
    }
    CHECK(strstr(text, "  TRACK 02 AUDIO\r\n") &&
          strstr(text, "    INDEX 01 00:06:00\r\n"
                       "    INDEX 02 00:12:00\r\n"
                       "    INDEX 03 00:16:00\r\n"));
    CHECK(strstr(text, "    INDEX 01 00:20:00\r\n"
                       "    INDEX 02 00:26:50\r\n"));
    remove(cue);
}

/* Logs and cue sheets that say sectors no disc has: not believed. */
static void test_far_sectors(void)
{
    static const char head[] =
        "madrip 0.1.0, rip log, x\n\n"
        "Track   Start  Length  Duration  Pregap    Type   ISRC\n";
    char text[8192];
    size_t n = (size_t)snprintf(text, sizeof(text), "%s", head);
    for (int i = 0; i < 99; i++)
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "%d %d 10 00:00.10 00:00.00 audio\n", i + 1,
                              2000000000 + 10 * i);
    snprintf(text + n, sizeof(text) - n, "Lead-out 2000000990\n");
    madrip_error err;
    madrip_rip_log *log = NULL;
    CHECK_NEW(log, madrip_log_parse(text, strlen(text), &err), err);
    CHECK(log && !log->has_toc);
    free(log);
    static const char *const beyond[] = {
        "1 0 2147483647 00:00.10 00:00.00 audio\nLead-out 5\n",
        "1 -2147483648 10 00:00.10 00:03.00 audio\nLead-out 5\n",
        "1 0 10 00:00.10 00:00.00 audio\nLead-out 99999999999999999999\n"};
    for (size_t i = 0; i < sizeof(beyond) / sizeof(*beyond); i++) {
        snprintf(text, sizeof(text), "%s%s", head, beyond[i]);
        CHECK_NEW(log, madrip_log_parse(text, strlen(text), &err), err);
        CHECK(log && !log->has_toc);
        free(log);
    }

    /* A program's own TOC: refused, not written past the IDs' text. */
    static madrip_toc toc;
    madrip_toc_init(&toc);
    toc.first_track = 1;
    toc.track_count = 99;
    toc.leadout = 2000000990;
    for (int i = 0; i < 99; i++) {
        toc.tracks[i].number = i + 1;
        toc.tracks[i].audio = true;
        toc.tracks[i].start = 2000000000 + 10 * i;
        toc.tracks[i].length = 10;
    }
    CHECK(!madrip_disc_ids_compute(&toc, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    /* The furthest there may be: whole. */
    for (int i = 0; i < 99; i++)
        toc.tracks[i].start = MADRIP_MAX_SECTORS - 990 + 10 * i;
    toc.leadout = MADRIP_MAX_SECTORS;
    madrip_disc_ids *ids = NULL;
    CHECK_NEW(ids, madrip_disc_ids_compute(&toc, &err), err);
    CHECK(ids && strlen(ids->musicbrainz_toc) == strlen("1 99") + 100 * 8);
    madrip_free(ids);

    /* PREGAPs that add up past any disc. */
    n = (size_t)snprintf(text, sizeof(text), "FILE \"a.wav\" WAVE\n");
    for (int i = 0; i < 60; i++)
        n += (size_t)snprintf(text + n, sizeof(text) - n,
                              "  TRACK %02d AUDIO\n    PREGAP 900:59:74\n"
                              "    INDEX 01 00:00:00\n",
                              i + 1);
    struct cue *c = calloc(1, sizeof(*c));
    CHECK(c != NULL);
    if (c) {
        CHECK(ripfiles_parse_cue("a.cue", text, c, &err) == MADRIP_ERR_PARSE &&
              err.code == MADRIP_E_CUE_BAD);
        ripfiles_cue_free(c);
    }
    free(c);
}

/* The cue sheet @text, parsed: what it says of it. */
static madrip_status parse_cue(const char *text, struct cue *c,
                               madrip_error *err)
{
    char copy[1024];
    snprintf(copy, sizeof(copy), "%s", text);
    memset(c, 0, sizeof(*c));
    return ripfiles_parse_cue("a.cue", copy, c, err);
}

/* PREGAPs and POSTGAPs: silence that no file holds, within one too. */
static void test_cue_gaps(void)
{
    madrip_error err;
    struct cue *c = calloc(1, sizeof(*c));
    CHECK(c != NULL);
    if (!c)
        return;
    CHECK_OK(parse_cue("FILE \"a.wav\" WAVE\n"
                       "  TRACK 01 AUDIO\n"
                       "    PREGAP 00:00:10\n"
                       "    INDEX 01 00:00:00\n"
                       "    POSTGAP 00:00:05\n"
                       "  TRACK 02 AUDIO\n"
                       "    PREGAP 00:00:20\n"
                       "    INDEX 00 00:01:00\n"
                       "    INDEX 01 00:02:00\n"
                       "  TRACK 03 AUDIO\n"
                       "    INDEX 01 00:03:00\n"
                       "    POSTGAP 00:00:03\n"
                       "FILE \"b.wav\" WAVE\n"
                       "  TRACK 04 AUDIO\n"
                       "    PREGAP 00:00:04\n"
                       "    INDEX 01 00:00:00\n"
                       "    POSTGAP 00:00:07\n",
                       c, &err),
             err);
    CHECK(c->files[0].lead == 10 && c->files[0].inner == 25);
    CHECK(c->files[1].lead == 7 && c->files[1].inner == 0);
    CHECK(c->tail == 7);
    CHECK(c->gap_count == 1 && c->gaps[0].file == 0 && c->gaps[0].at == 75 &&
          c->gaps[0].length == 25);
    CHECK(c->tracks[0].index1 == 0 && c->tracks[0].silence == 10);
    CHECK(c->tracks[1].index0 == 100 && c->tracks[1].index1 == 175 &&
          c->tracks[1].silence == 20);
    CHECK(c->tracks[2].index1 == 250 && c->tracks[2].silence == 0);
    CHECK(c->tracks[3].index1 == 0 && c->tracks[3].silence == 4);

    /* The file's own frames, and none in the silence. */
    enum { S = MADRIP_FRAMES_PER_SECTOR };
    c->files[0].base = 10;
    c->files[0].frames = 300 * S;
    uint64_t at = 0;
    CHECK(!ripfiles_frame_in(c, 0, 10 * S - 1, &at));
    CHECK(ripfiles_frame_in(c, 0, 10 * S, &at) && at == 0);
    CHECK(ripfiles_frame_in(c, 0, 85 * S - 1, &at) && at == 75 * S - 1);
    CHECK(!ripfiles_frame_in(c, 0, 85 * S, &at));
    CHECK(!ripfiles_frame_in(c, 0, 110 * S - 1, &at));
    CHECK(ripfiles_frame_in(c, 0, 110 * S, &at) && at == 75 * S);
    CHECK(ripfiles_frame_in(c, 0, 335 * S - 1, &at) && at == 300 * S - 1);
    CHECK(!ripfiles_frame_in(c, 0, 335 * S, &at));
    ripfiles_cue_free(c);

    /* Where they cannot be: a PREGAP after its track's INDEX or twice, a
     * POSTGAP before it or twice, an INDEX after a POSTGAP; and an INDEX
     * before the last, with silence between them or not. */
    static const char *const bad[] = {
        "    INDEX 01 00:00:00\n    PREGAP 00:02:00\n",
        "    INDEX 00 00:00:00\n    PREGAP 00:02:00\n    INDEX 01 00:01:00\n",
        "    PREGAP 00:02:00\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n",
        "    PREGAP 00:00:00\n    PREGAP 00:02:00\n    INDEX 01 00:00:00\n",
        "    POSTGAP 00:02:00\n    INDEX 01 00:00:00\n",
        "    INDEX 01 00:00:00\n    POSTGAP 00:02:00\n    POSTGAP 00:02:00\n",
        "    INDEX 01 00:00:00\n    POSTGAP 00:02:00\n    INDEX 01 00:01:00\n",
        "    INDEX 01 00:00:00\n    POSTGAP\n",
        "    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    PREGAP 00:02:00\n"
        "    INDEX 01 00:05:00\n  TRACK 03 AUDIO\n    INDEX 01 00:04:00\n",
        "    INDEX 01 00:05:00\n  TRACK 02 AUDIO\n    INDEX 01 00:04:00\n",
        "    INDEX 01 00:05:00\n  TRACK 02 AUDIO\n    INDEX 00 00:04:00\n"
        "    INDEX 01 00:06:00\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        char text[512];
        snprintf(text, sizeof(text),
                 "FILE \"a.wav\" WAVE\n  TRACK 01 AUDIO\n%s", bad[i]);
        CHECK(parse_cue(text, c, &err) != MADRIP_OK);
        ripfiles_cue_free(c);
    }
    free(c);
}

#ifdef MADRIP_HAVE_FLAC
static madrip_status no_sink(void *opaque, const int16_t *samples,
                             size_t frames, madrip_error *err)
{
    (void)samples;
    (void)err;
    *(uint64_t *)opaque += frames;
    return MADRIP_OK;
}

/* The small FLAC file at @path without its MD5, as some encoders leave
 * it: read whole, but cut short or damaged, not. */
static void test_flac_without_md5(const char *path)
{
    static char copy[] = "test-internal.flac";
    unsigned char d[4096];
    FILE *f = fopen(path, "rb");
    size_t n = f ? fread(d, 1, sizeof(d), f) : 0;
    if (f)
        fclose(f);
    CHECK(n > 42 && n < sizeof(d));
    if (n <= 42 || n == sizeof(d))
        return;
    memset(d + 26, 0, 16);
    for (int how = 0; how < 3; how++) {
        if (how == 1)
            d[25]++; /* a frame longer, by its STREAMINFO */
        if (how == 2) {
            d[25]--;
            d[n - 1] ^= 1; /* the last frame's CRC */
        }
        f = fopen(copy, "wb");
        CHECK(f && fwrite(d, 1, n, f) == n);
        if (f)
            fclose(f);
        struct cue_file cf = {.path = copy, .type = "WAVE", .has_audio = true};
        uint64_t frames = 0;
        madrip_error err;
        CHECK_OK(ripfiles_probe(NULL, &cf, &err), err);
        madrip_status st = ripfiles_read_file(&cf, no_sink, &frames, &err);
        if (how == 0) {
            CHECK_OK(st, err);
            CHECK(frames == cf.frames);
        } else {
            CHECK(st == MADRIP_ERR_PARSE && err.code == MADRIP_E_FILE_DAMAGED);
        }
    }
    remove(copy);
}
#endif

int main(int argc, char **argv)
{
    test_rip_logs();
    test_far_sectors();
    test_cue_gaps();
    test_cue_indexes();
#ifdef MADRIP_HAVE_FLAC
    if (argc > 1)
        test_flac_without_md5(argv[1]);
#else
    (void)argc;
    (void)argv;
#endif
    if (failures)
        fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
