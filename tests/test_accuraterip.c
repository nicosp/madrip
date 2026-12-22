/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AccurateRip entries, verification, drive offsets and finding the
 * offset, against the test image: test_accuraterip DISC.cue DISC.bin.
 * The entries are built here from the .bin, as the database would hold
 * them for a disc pressed with its audio @shift samples later.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctdb_private.h"
#include "internal.h"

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
static long bin_frames;

static uint32_t word_at(long frame)
{
    if (frame < 0 || frame >= bin_frames)
        return 0;
    const unsigned char *p = bin + frame * 4;
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

/* The database's checksum of a track, its audio @shift samples on. */
static void track_crcs(const madrip_track *t, bool first, bool last, long shift,
                       uint32_t *v1, uint32_t *v2, uint32_t *crc450)
{
    long frames = (long)t->length * 588, base = (long)t->start * 588 + shift;
    long from = first ? 2940 : 1, to = last ? frames - 2940 : frames;
    uint32_t lo = 0, hi = 0, c450 = 0;
    for (long i = 1; i <= frames; i++) {
        if (i >= from && i <= to) {
            uint64_t p = (uint64_t)word_at(base + i - 1) * (uint64_t)i;
            lo += (uint32_t)p;
            hi += (uint32_t)(p >> 32);
        }
    }
    for (long i = 0; i < 588; i++)
        c450 += (uint32_t)(i + 1) * word_at(base + 450 * 588 + i);
    *v1 = lo;
    *v2 = lo + hi;
    *crc450 = c450;
}

static void put32(unsigned char *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

/* A pressing's dBAR entry: v2 checksums (or v1), all with @confidence. */
static size_t pressing(unsigned char *out, const madrip_toc *toc, long shift,
                       bool v2, unsigned char confidence)
{
    out[0] = 3;
    put32(out + 1, 0x1111);
    put32(out + 5, 0x2222);
    put32(out + 9, 0x3333);
    for (int i = 0; i < 3; i++) {
        uint32_t c1, c2, c450;
        track_crcs(&toc->tracks[i], i == 0, i == 2, shift, &c1, &c2, &c450);
        unsigned char *e = out + 13 + 9 * i;
        e[0] = confidence;
        put32(e + 1, v2 ? c2 : c1);
        put32(e + 5, c450);
    }
    return 13 + 27;
}

static madrip_status checksum_sink(void *opaque, const int16_t *s,
                                   size_t frames, madrip_error *err)
{
    (void)err;
    return madrip_checksum_feed(opaque, s, frames, err);
}

/* madrip_checksum_new(), which only fails out of memory: then stop. */
static madrip_checksum *new_checksum(uint64_t frames, bool first, bool last)
{
    madrip_error err;
    madrip_checksum *c = madrip_checksum_new(frames, first, last, &err);
    if (!c) {
        fprintf(stderr, "madrip_checksum_new: %s\n", err.message);
        exit(1);
    }
    return c;
}

/* What the databases say of a track, as libmadrip hands it out (its
 * size this header's), copied and freed. */
static madrip_accuraterip_result
ar_check(const madrip_accuraterip *db, int number, const madrip_checksums *sums)
{
    madrip_accuraterip_result r = {0};
    madrip_error err;
    madrip_accuraterip_result *got =
        madrip_accuraterip_verify(db, number, sums, &err);
    CHECK(got && got->size == sizeof(*got) && err.status == MADRIP_OK);
    if (got)
        r = *got;
    madrip_free(got);
    return r;
}

static madrip_ctdb_result ctdb_check(const madrip_ctdb *db, int number,
                                     uint32_t crc)
{
    madrip_ctdb_result r = {0};
    madrip_error err;
    madrip_checksums sums = {0};
    sums.ctdb_crc32 = crc;
    madrip_ctdb_result *got = madrip_ctdb_verify(db, number, &sums, &err);
    CHECK(got && got->size == sizeof(*got) && MADRIP_HAS_FIELD(got, total));
    /* One CRC: unshifted alone. */
    CHECK(got && MADRIP_HAS_FIELD(got, confidence_unshifted) &&
          got->confidence_unshifted == got->confidence);
    if (got)
        r = *got;
    madrip_free(got);
    return r;
}

static void test_verify(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    unsigned char data[4 * 40];
    size_t n = pressing(data, toc, 0, true, 7);
    n += pressing(data + n, toc, 0, false, 3);
    n += pressing(data + n, toc, 1000, true, 50); /* another pressing */
    madrip_accuraterip *db = NULL;
    CHECK_NEW(db, madrip_accuraterip_parse(data, n, &err), err);
    CHECK(madrip_accuraterip_count(db) == 3);

    for (int t = 1; t <= 3; t++) {
        const madrip_track *tr = madrip_toc_track(toc, t);
        madrip_checksum *c =
            new_checksum((uint64_t)tr->length * 588, t == 1, t == 3);
        madrip_read_options o;
        madrip_read_options_init(&o);
        o.sink = checksum_sink;
        o.sink_data = c;
        CHECK_OK(madrip_read_track(drive, toc, t, &o, NULL, &err), err);
        madrip_checksums sums;
        madrip_checksum_result(c, &sums);
        madrip_checksum_free(c);

        madrip_accuraterip_result r;
        r = ar_check(db, t, &sums);
        CHECK(r.in_database && r.accurate);
        CHECK(r.version == 2);
        CHECK(r.confidence_v2 == 7 && r.confidence_v1 == 3);
        CHECK(r.confidence == 10 && r.total == 60);

        /* A rip that differs. */
        sums.accuraterip_v1 ^= 1;
        sums.accuraterip_v2 ^= 1;
        r = ar_check(db, t, &sums);
        CHECK(r.in_database && !r.accurate && r.total == 60);
    }
    madrip_accuraterip_result r;
    madrip_checksums none = {0, 0, 0, true, 0};
    r = ar_check(db, 4, &none);
    CHECK(!r.in_database && !r.accurate);
    /* Checksums of 0: digital silence, which the database does not hold. */
    CHECK(r.silent);
    madrip_checksums some = {1, 2, 3, false, 3};
    r = ar_check(db, 1, &some);
    CHECK(!r.silent);
    madrip_accuraterip_free(db);

    /* Truncated or empty files. */
    CHECK(!(db = madrip_accuraterip_parse(data, 20, &err)) &&
          err.status == MADRIP_ERR_PARSE);
    CHECK(db == NULL);
    unsigned char zero_tracks[13] = {0};
    CHECK(!(db = madrip_accuraterip_parse(zero_tracks, 13, &err)) &&
          err.status == MADRIP_ERR_PARSE);
    CHECK_NEW(db, madrip_accuraterip_parse(NULL, 0, &err), err);
    CHECK(madrip_accuraterip_count(db) == 0);
    madrip_accuraterip_free(db);
}

static void test_detect(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    /* Tracks 1 and 2 are long enough to look around their sector 450
     * (track 3, 700 sectors, is not: 451 + 10 sectors are needed). */
    static const long shifts[] = {48, -30, 667, -1200, 5000};
    for (size_t k = 0; k < sizeof(shifts) / sizeof(shifts[0]); k++) {
        unsigned char data[2 * 40];
        size_t n = pressing(data, toc, shifts[k], true, 20);
        /* A second pressing, fewer rips. */
        n += pressing(data + n, toc, shifts[k] - 600, true, 5);
        madrip_accuraterip *db = NULL;
        CHECK_NEW(db, madrip_accuraterip_parse(data, n, &err), err);

        madrip_offset_candidate c[4];
        size_t count = 0;
        madrip_read_options o;
        madrip_read_options_init(&o);
        CHECK_OK(madrip_offset_detect(drive, toc, db, &o, c, 4, &count, &err),
                 err);
        CHECK(count == 2);
        if (count >= 1) {
            if (c[0].offset != shifts[k])
                fprintf(stderr, "shift %ld: found %d\n", shifts[k],
                        c[0].offset);
            CHECK(c[0].offset == shifts[k]);
            CHECK(c[0].tracks == 2 && c[0].confidence == 40);
        }
        if (count >= 2)
            CHECK(c[1].offset == shifts[k] - 600 && c[1].confidence == 10);

        /* Corrected by what was found, the rip matches. */
        const madrip_track *t2 = madrip_toc_track(toc, 2);
        madrip_checksum *ck =
            new_checksum((uint64_t)t2->length * 588, false, false);
        o.offset = (int32_t)shifts[k];
        o.sink = checksum_sink;
        o.sink_data = ck;
        CHECK_OK(madrip_read_track(drive, toc, 2, &o, NULL, &err), err);
        madrip_checksums sums;
        madrip_checksum_result(ck, &sums);
        madrip_checksum_free(ck);
        madrip_accuraterip_result r;
        r = ar_check(db, 2, &sums);
        CHECK(r.accurate && r.confidence == 20);
        madrip_accuraterip_free(db);
    }

    /* Nothing to find. */
    madrip_accuraterip *empty = NULL;
    CHECK_NEW(empty, madrip_accuraterip_parse(NULL, 0, &err), err);
    madrip_offset_candidate c[1];
    size_t count = 9;
    madrip_read_options o;
    madrip_read_options_init(&o);
    CHECK_OK(madrip_offset_detect(drive, toc, empty, &o, c, 1, &count, &err),
             err);
    CHECK(count == 0);
    /* No options: the defaults. */
    count = 9;
    CHECK_OK(madrip_offset_detect(drive, toc, empty, NULL, c, 1, &count, &err),
             err);
    CHECK(count == 0);
    madrip_accuraterip_free(empty);
}

static void test_drive_offsets(void)
{
    /* Two DriveOffsets.bin records. */
    unsigned char data[2 * 69] = {0};
    data[0] = 48;
    memcpy(data + 2, "Optiarc  - DVD RW AD-7740H", 26);
    data[35] = 255;
    data[69] = (unsigned char)(-1164 & 0xFF);
    data[70] = (unsigned char)((-1164 >> 8) & 0xFF);
    memcpy(data + 71, "PLEXTOR  - DVDR   PX-716A", 25);
    data[69 + 35] = 0x2C;
    data[69 + 36] = 0x01; /* 300 */

    madrip_drive_info info;
    memset(&info, 0, sizeof(info));
    strcpy(info.vendor, "Optiarc");
    strcpy(info.model, "DVD RW AD-7740H");
    int32_t offset = 0;
    uint32_t submissions = 0;
    CHECK(madrip_offset_find(data, sizeof(data), &info, &offset, &submissions));
    CHECK(offset == 48 && submissions == 255);
    /* Spacing and case do not matter. */
    strcpy(info.vendor, "PLEXTOR");
    strcpy(info.model, "dvdr px-716a");
    CHECK(madrip_offset_find(data, sizeof(data), &info, &offset, &submissions));
    CHECK(offset == -1164 && submissions == 300);
    strcpy(info.model, "DVDR PX-712A");
    CHECK(!madrip_offset_find(data, sizeof(data), &info, &offset, NULL));
    info.vendor[0] = '\0';
    CHECK(!madrip_offset_find(data, sizeof(data), &info, &offset, NULL));
}

/* The CTDB: its TOC, the frames its CRCs leave out, and its answers. */
/* Where an entry's parity file is asked for: never over http by itself
 * when the CTDB is asked over https. */
static void test_parity_url(void)
{
#define REAL "https://s3.amazonaws.com/p.cuetools.net"
    static const struct {
        const char *given, *server, *parity, *want; /* NULL: refused */
        madrip_code code;
    } cases[] = {
        {"http://p.cuetools.net/7", NULL, NULL, REAL "/7", 0},
        {"HTTP://P.cuetools.net/7", "", "", REAL "/7", 0},
        {"https://p.cue.tools/7", NULL, NULL, REAL "/7", 0},
        {"http://p.cuetools.net/7", "http://db.cuetools.net", NULL, REAL "/7",
         0},
        {"http://p.cuetools.net/7", NULL, "https://m.example/p//",
         "https://m.example/p/7", 0},
        {"http://p.cuetools.net/7", NULL, "http://p.cuetools.net",
         "http://p.cuetools.net/7", 0},
        {"/parity/7", NULL, NULL, "https://db.cue.tools/parity/7", 0},
        {"/parity/7", "http://h:1/", NULL, "http://h:1/parity/7", 0},
        {"https://other.example/7", NULL, NULL, "https://other.example/7", 0},
        {"http://other.example/7", "http://h:1", NULL, "http://other.example/7",
         0},
        {"http://other.example/7", NULL, NULL, NULL, MADRIP_E_CTDB_PARITY_HTTP},
        {"http://p.cuetools.net.example/7", NULL, NULL, NULL,
         MADRIP_E_CTDB_PARITY_HTTP},
        {"ftp://p.cuetools.net/7", NULL, NULL, NULL, MADRIP_E_CTDB_PARITY},
        {"http://p.cuetools.net", NULL, NULL, NULL, MADRIP_E_CTDB_PARITY},
        {"http://p.cuetools.net/7", NULL, "m.example", NULL,
         MADRIP_E_OPTION_URL},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        ctdb_entry e = {.id = 7};
        snprintf(e.parity_url, sizeof(e.parity_url), "%s", cases[i].given);
        char url[128] = "";
        madrip_error err;
        madrip_status st = ctdb_parity_url(&e, cases[i].server, cases[i].parity,
                                           url, sizeof(url), &err);
        if (cases[i].want)
            CHECK(st == MADRIP_OK && strcmp(url, cases[i].want) == 0);
        else
            CHECK(st != MADRIP_OK && err.code == cases[i].code);
    }
    ctdb_entry e = {.parity_url = "http://p.cuetools.net/7"};
    char small[16];
    madrip_error err;
    CHECK(ctdb_parity_url(&e, NULL, NULL, small, sizeof(small), &err) !=
          MADRIP_OK);
#undef REAL
}

static void test_ctdb(void)
{
    /* Three audio tracks and an Enhanced CD's data track, ending as the
     * real disc's do: its audio is 255326 sectors, so the last track
     * leaves 10 + 6 out. */
    madrip_toc toc;
    memset(&toc, 0, sizeof(toc));
    toc.first_track = 1;
    toc.track_count = 4;
    toc.leadout = 327374;
    const int32_t starts[] = {0, 13530, 242671, 266726};
    const int32_t lengths[] = {13530, 229141, 12655, 60648};
    for (int i = 0; i < 4; i++) {
        toc.tracks[i].number = i + 1;
        toc.tracks[i].start = toc.tracks[i].pregap = starts[i];
        toc.tracks[i].length = lengths[i];
        toc.tracks[i].audio = i < 3;
    }
    madrip_error err;
    char s[MADRIP_CTDB_TOC_SIZE];
    CHECK_OK(madrip_ctdb_toc(&toc, s, sizeof(s), &err), err);
    CHECK(strcmp(s, "0:13530:242671:-266726:327374") == 0);
    CHECK(madrip_ctdb_toc(&toc, s, 10, &err) == MADRIP_ERR_INVALID_ARGUMENT);

    uint64_t a, b;
    madrip_ctdb_track_window(&toc, 1, &a, &b);
    CHECK(a == 10 * 588 && b == 0);
    madrip_ctdb_track_window(&toc, 2, &a, &b);
    CHECK(a == 0 && b == 0);
    madrip_ctdb_track_window(&toc, 3, &a, &b);
    CHECK(a == 0 && b == 16 * 588);
    madrip_ctdb_track_window(&toc, 4, &a, &b); /* no 4th audio track */
    CHECK(a == 0 && b == 0);

    /* A mixed-mode disc, data first: the audio is counted from its own
     * first track, as CUETools' AudioLength - Pregap is.  40003 - 20005
     * sectors leave 8 over: 18 sectors skipped (not 13, from 0). */
    madrip_toc mixed;
    memset(&mixed, 0, sizeof(mixed));
    mixed.first_track = 1;
    mixed.track_count = 3;
    mixed.leadout = 40003;
    const int32_t mstarts[] = {0, 20005, 30005, 40003};
    for (int i = 0; i < 3; i++) {
        mixed.tracks[i].number = i + 1;
        mixed.tracks[i].start = mixed.tracks[i].pregap = mstarts[i];
        mixed.tracks[i].length = mstarts[i + 1] - mstarts[i];
        mixed.tracks[i].audio = i > 0;
    }
    madrip_ctdb_track_window(&mixed, 1, &a, &b);
    CHECK(a == 10 * 588 && b == 0);
    madrip_ctdb_track_window(&mixed, 2, &a, &b);
    CHECK(a == 0 && b == 18 * 588);

    /* The window's CRC is that of the frames it covers alone. */
    int16_t samples[2 * 30];
    for (int i = 0; i < 60; i++)
        samples[i] = (int16_t)(i * 997 - 20000);
    madrip_checksums cs, ms;
    madrip_checksum *c = new_checksum(30, false, false);
    madrip_checksum_set_ctdb(c, 3, 5);
    madrip_checksum_feed(c, samples, 10, NULL);
    madrip_checksum_feed(c, samples + 20, 20, NULL);
    madrip_checksum_result(c, &cs);
    madrip_checksum_free(c);
    madrip_checksum *middle = new_checksum(22, false, false);
    madrip_checksum_feed(middle, samples + 6, 22, NULL);
    madrip_checksum_result(middle, &ms);
    madrip_checksum_free(middle);
    CHECK(cs.ctdb_crc32 == ms.crc32 && ms.ctdb_crc32 == ms.crc32);
    CHECK(cs.ctdb_crc32 != cs.crc32);

    /* An answer: two entries, and two it cannot read (a CRC that is not
     * hex, an element that only starts like one), left out. */
    const char *xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<ctdb xmlns=\"http://db.cuetools.net/ns/mmd-1.0#\">\n"
        " <entry confidence=\"71\" crc32=\"00895376\" id=\"26838\" "
        "stride=\"5880\" toc=\"0:13530:242671:-266726:327374\" "
        "trackcrcs=\"8cea3d17 47d5f2c2 37346E8E\"/>\n"
        " <entry confidence='2' trackcrcs='8cea3d17 00000001 37346e8e' />\n"
        " <entry confidence=\"9\" trackcrcs=\"8cea3d17 xyz 1\"/>\n"
        " <entryx confidence=\"9\" trackcrcs=\"8cea3d17\"/>\n"
        "</ctdb>\n";
    madrip_ctdb *db = NULL;
    CHECK_NEW(db, madrip_ctdb_parse(xml, strlen(xml), &err), err);
    CHECK(madrip_ctdb_count(db) == 2);
    madrip_ctdb_result r;
    r = ctdb_check(db, 1, 0x8cea3d17);
    CHECK(r.in_database && r.accurate && r.confidence == 73 && r.total == 73);
    r = ctdb_check(db, 2, 0x47d5f2c2);
    CHECK(r.accurate && r.confidence == 71 && r.total == 73);
    r = ctdb_check(db, 3, 0x37346e8e);
    CHECK(r.accurate && r.confidence == 73);
    r = ctdb_check(db, 2, 0x12345678);
    CHECK(r.in_database && !r.accurate && r.confidence == 0 && r.total == 73);
    r = ctdb_check(db, 4, 0x8cea3d17);
    CHECK(!r.in_database && !r.accurate);
    madrip_ctdb_free(db);

    db = NULL;
    CHECK(!(db = madrip_ctdb_parse("<html>", 6, &err)) &&
          err.status == MADRIP_ERR_PARSE && !db);
    /* More entries, and more rips of each, than any disc has: as many as
     * any might, and no sum of them overflows. */
    {
        static const char entry[] =
            "<entry confidence=\"999999999\" trackcrcs=\"00000001\"/>";
        enum { ENTRIES = 5000 };
        char *many = malloc(ENTRIES * sizeof(entry) + 16);
        CHECK(many != NULL);
        if (many) {
            size_t n = (size_t)sprintf(many, "<ctdb>");
            for (int i = 0; i < ENTRIES; i++, n += sizeof(entry) - 1)
                memcpy(many + n, entry, sizeof(entry));
            CHECK_NEW(db, madrip_ctdb_parse(many, n, &err), err);
            CHECK(madrip_ctdb_count(db) == 1000);
            madrip_checksums sums = {0};
            sums.ctdb_crc32 = 1;
            madrip_ctdb_result *all = NULL;
            CHECK_NEW(all, madrip_ctdb_verify(db, 1, &sums, &err), err);
            CHECK(all && all->accurate && all->confidence == 1000000000 &&
                  all->total == all->confidence);
            madrip_free(all);
            madrip_ctdb_free(db);
            db = NULL;
        }
        free(many);
    }
    CHECK_NEW(db, madrip_ctdb_parse("<ctdb/>", 7, &err), err);
    CHECK(db && madrip_ctdb_count(db) == 0);
    r = ctdb_check(db, 1, 0);
    CHECK(!r.in_database);
    madrip_ctdb_free(db);
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fprintf(stderr, "usage: test_accuraterip DISC.cue DISC.bin\n");
        return 2;
    }
    FILE *f = fopen(argv[2], "rb");
    if (!f) {
        perror(argv[2]);
        return 1;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    fseek(f, 0, SEEK_SET);
    bin = malloc((size_t)size);
    if (!bin || fread(bin, 1, (size_t)size, f) != (size_t)size)
        return 1;
    fclose(f);
    bin_frames = size / 4;

    madrip_error err;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    madrip_drive *drive = NULL;
    madrip_toc toc;
    CHECK_NEW(drive, madrip_drive_open(ctx, argv[1], &err), err);
    if (!drive)
        return 1;
    madrip_toc_init(&toc);
    CHECK_OK(madrip_read_toc(drive, &toc, &err), err);

    test_verify(drive, &toc);
    test_detect(drive, &toc);
    test_drive_offsets();
    test_ctdb();
    test_parity_url();

    madrip_drive_close(drive);
    free(bin);
    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
