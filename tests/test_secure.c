/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Secure reads' rules (lib/src/secure.c): when reads agree enough, when
 * to read again, when re-read gives up for paranoia, and what is read
 * between two reads of a track.
 */

#include "secure.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* Reads from a string: a letter a plain read of that CRC, an upper-case
 * one paranoia's, '!' before a letter a plain read C2 flagged. */
static int reads_of(const char *s, madrip_rip_track_read *out)
{
    int n = 0;
    for (; *s; s++) {
        memset(&out[n], 0, sizeof(out[n]));
        if (*s == '!') {
            out[n].c2_sectors = 3;
            s++;
        }
        out[n].paranoia = *s >= 'A' && *s <= 'Z';
        out[n].crc32 = (uint32_t)(*s | 0x20);
        n++;
    }
    return n;
}

static secure_step next(const char *s, madrip_secure_read algorithm, int passes)
{
    madrip_rip_track_read r[MADRIP_RIP_MAX_READS];
    int n = reads_of(s, r);
    return secure_next(r, n, algorithm, secure_passes(algorithm, passes));
}

/* A sector's audio, all @v. */
static const int16_t *audio_of(int16_t v)
{
    static int16_t a[MADRIP_SECTOR_BYTES / 2];
    for (size_t i = 0; i < sizeof(a) / sizeof(a[0]); i++)
        a[i] = v;
    return a;
}

/* Re-read, sector by sector. */
static void sectors(void)
{
    /* Ten sectors, two reads to agree: the first pass (CRCs only), the
     * base (in its file), and sectors 3 and 7 read otherwise by it. */
    secure_sectors *s = secure_sectors_new(10, 2);
    CHECK(s && secure_sectors_count(s, SECTOR_OPEN) == 10);
    for (int32_t i = 0; i < 10; i++)
        CHECK(secure_sectors_add(s, i, 100 + (uint32_t)i, false, NULL, false));
    CHECK(secure_sectors_count(s, SECTOR_OPEN) == 10);
    for (int32_t i = 0; i < 10; i++) {
        uint32_t crc = 100 + (uint32_t)i + (i == 3 || i == 7 ? 50 : 0);
        CHECK(secure_sectors_add(s, i, crc, false, NULL, true));
    }
    CHECK(secure_sectors_count(s, SECTOR_SETTLED) == 8);
    CHECK(secure_sectors_count(s, SECTOR_OPEN) == 2);
    CHECK(secure_sectors_differed(s) == 2);
    secure_range r[4];
    /* Apart by 3: merged across a gap of 3, not of 2. */
    CHECK(secure_sectors_ranges(s, SECTOR_OPEN, 3, r, 4) == 1);
    CHECK(r[0].first == 3 && r[0].count == 5);
    CHECK(secure_sectors_ranges(s, SECTOR_OPEN, 2, r, 4) == 2);
    CHECK(r[0].first == 3 && r[0].count == 1 && r[1].first == 7);
    /* Sector 3 read again as the first pass had it: settled, its audio
     * kept to go over the base's.  Sector 7 as the base had it: the
     * base's stands. */
    CHECK(secure_sectors_wants(s, 3, 103));
    CHECK(secure_sectors_add(s, 3, 103, false, audio_of(3), false));
    CHECK(!secure_sectors_wants(s, 7, 157));
    CHECK(secure_sectors_add(s, 7, 157, false, NULL, false));
    CHECK(secure_sectors_count(s, SECTOR_SETTLED) == 10);
    CHECK(secure_sectors_audio(s, 3) && secure_sectors_audio(s, 3)[5] == 3);
    CHECK(!secure_sectors_audio(s, 7) && !secure_sectors_audio(s, 2));
    secure_sectors_free(s);

    /* C2 flags do not count: a sector flagged twice and read alike
     * twice more settles on its fourth read, the most for two passes. */
    s = secure_sectors_new(1, 2);
    CHECK(secure_sectors_add(s, 0, 1, true, NULL, false));
    CHECK(secure_sectors_add(s, 0, 1, true, NULL, true));
    CHECK(secure_sectors_differed(s) == 1);
    CHECK(secure_sectors_add(s, 0, 1, false, audio_of(1), false));
    CHECK(secure_sectors_state(s, 0) == SECTOR_OPEN);
    CHECK(secure_sectors_add(s, 0, 1, false, audio_of(1), false));
    CHECK(secure_sectors_state(s, 0) == SECTOR_SETTLED);
    CHECK(secure_sectors_audio(s, 0) != NULL);
    secure_sectors_free(s);

    /* Reads that never agree: exhausted after four, for paranoia. */
    s = secure_sectors_new(2, 2);
    for (uint32_t k = 0; k < 4; k++) {
        CHECK(
            secure_sectors_add(s, 0, k, false, k ? audio_of(1) : NULL, k == 1));
        CHECK(secure_sectors_add(s, 1, 9, false, NULL, k == 1));
    }
    CHECK(secure_sectors_state(s, 0) == SECTOR_EXHAUSTED);
    CHECK(secure_sectors_state(s, 1) == SECTOR_SETTLED);
    CHECK(secure_sectors_ranges(s, SECTOR_EXHAUSTED, 0, r, 4) == 1 &&
          r[0].first == 0 && r[0].count == 1);
    /* A read after it settled changes nothing. */
    CHECK(secure_sectors_add(s, 1, 10, false, audio_of(2), false));
    CHECK(secure_sectors_state(s, 1) == SECTOR_SETTLED &&
          !secure_sectors_audio(s, 1));
    secure_sectors_free(s);

    /* Three passes, three of four alike: one more read settles it. */
    s = secure_sectors_new(1, 3);
    CHECK(secure_sectors_add(s, 0, 5, false, NULL, false));
    CHECK(secure_sectors_add(s, 0, 5, false, NULL, true));
    CHECK(secure_sectors_add(s, 0, 6, false, audio_of(6), false));
    CHECK(secure_sectors_state(s, 0) == SECTOR_OPEN);
    CHECK(secure_sectors_add(s, 0, 5, false, audio_of(5), false));
    CHECK(secure_sectors_state(s, 0) == SECTOR_SETTLED);
    CHECK(!secure_sectors_audio(s, 0));
    secure_sectors_free(s);
}

#define RE MADRIP_SECURE_REREAD
#define PA MADRIP_SECURE_PARANOIA

/* zlib's CRC-32, as checksum.c's madrip_crc32(), which secure.c uses. */
uint32_t madrip_crc32(uint32_t crc, const void *data, size_t size);
uint32_t madrip_crc32(uint32_t crc, const void *data, size_t size)
{
    const unsigned char *p = data;
    crc = ~crc;
    while (size--) {
        crc ^= *p++;
        for (int k = 0; k < 8; k++)
            crc = crc & 1 ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
    }
    return ~crc;
}

enum { TRACK = 40, FRAMES = TRACK * 588 };

/* A track's kept audio, as stereo frames: noise, or silence. */
static uint32_t kept_audio[FRAMES];

static bool kept_of(void *opaque, int64_t frame, int32_t frames, uint32_t *out)
{
    (void)opaque;
    if (frame < 0 || frame + frames > FRAMES)
        return false;
    memcpy(out, kept_audio + frame, (size_t)frames * 4);
    return true;
}

/* The track read first @shift samples off the kept audio (past its ends
 * more of the same), or with every sector otherwise (@garbled), then
 * twice as kept: the first read's shift as found. */
static int32_t found_shift(int32_t shift, bool silent, bool garbled)
{
    /* The track, with a shift past the range's worth either side. */
    enum { MARGIN = SECURE_SHIFT_RANGE + 1 };
    uint32_t x = 12345;
    static uint32_t around[FRAMES + 2 * MARGIN];
    for (size_t i = 0; i < sizeof(around) / sizeof(around[0]); i++) {
        x = x * 1103515245u + 12345u;
        around[i] = silent ? 0 : x;
    }
    memcpy(kept_audio, around + MARGIN, FRAMES * 4);
    secure_sectors *s = secure_sectors_new(TRACK, 2);
    for (int32_t i = 0; i < TRACK; i++) {
        uint32_t first[588];
        memcpy(first, around + MARGIN + i * 588 + shift, sizeof(first));
        if (garbled)
            first[i % 588] ^= 1;
        uint32_t crc = madrip_crc32(0, first, sizeof(first));
        uint32_t kept = madrip_crc32(0, kept_audio + i * 588, sizeof(first));
        CHECK(secure_sectors_add(s, i, crc, false, NULL, false));
        CHECK(secure_sectors_add(s, i, kept, false, NULL, true));
        CHECK(secure_sectors_add(s, i, kept, false, NULL, false));
    }
    int32_t got = secure_first_read_shift(s, kept_of, NULL);
    secure_sectors_free(s);
    return got;
}

/* A first read all of it shifted is found so; not one otherwise. */
static void first_read(void)
{
    CHECK(found_shift(6, false, false) == 6);
    CHECK(found_shift(-300, false, false) == -300);
    CHECK(found_shift(SECURE_SHIFT_RANGE, false, false) == SECURE_SHIFT_RANGE);
    CHECK(found_shift(-SECURE_SHIFT_RANGE, false, false) ==
          -SECURE_SHIFT_RANGE);
    CHECK(found_shift(SECURE_SHIFT_RANGE + 1, false, false) == 0);
    CHECK(found_shift(6, false, true) == 0);
    /* Read alike: nothing differed. */
    CHECK(found_shift(0, false, false) == 0);
    /* Silence: every shift alike, so none says. */
    CHECK(found_shift(6, true, false) == 0);
}

int main(void)
{
    /* Passes: the defaults and the bounds. */
    CHECK(secure_passes(PA, 0) == 1);
    CHECK(secure_passes(RE, 0) == 2);
    CHECK(secure_passes(RE, 1) == 2);
    CHECK(secure_passes(PA, 99) == MADRIP_PASSES_MAX);

    /* Re-read, two (EAC's Test & Copy): the first pass's read, then one
     * that agrees. */
    CHECK(next("a", RE, 2) == SECURE_AGAIN);
    CHECK(next("aa", RE, 2) == SECURE_DONE);
    CHECK(next("ab", RE, 2) == SECURE_AGAIN);
    CHECK(next("aba", RE, 2) == SECURE_DONE);
    CHECK(next("abcd", RE, 2) == SECURE_FALLBACK); /* four, none twice */
    CHECK(next("abcdE", RE, 2) == SECURE_DONE);    /* paranoia's, kept */
    /* C2 flagged: the drive says it erred, so paranoia at once. */
    CHECK(next("!a", RE, 2) == SECURE_FALLBACK);
    CHECK(next("a!a", RE, 2) == SECURE_FALLBACK);

    /* Four that must agree: three do and one does not, so one more read;
     * if it agrees, four of five do, and it is kept (the one that
     * differed is reported). */
    CHECK(next("aaab", RE, 4) == SECURE_AGAIN);
    CHECK(next("aaaba", RE, 4) == SECURE_DONE);
    CHECK(next("aaabb", RE, 4) == SECURE_AGAIN);
    {
        madrip_rip_track_read r[MADRIP_RIP_MAX_READS];
        int n = reads_of("aaaba", r);
        CHECK(secure_agreeing(r, n, 'a') == 4);
        CHECK(secure_agreeing(r, n, 'b') == 1);
    }
    /* Up to twice as many: eight, then paranoia. */
    CHECK(next("aaabbbcd", RE, 4) == SECURE_FALLBACK);
    CHECK(next("aaabbba", RE, 4) == SECURE_DONE); /* four a's */

    /* Paranoia, one: its first read kept, whatever the plain one said. */
    CHECK(next("A", PA, 1) == SECURE_DONE);
    CHECK(next("a", PA, 1) == SECURE_AGAIN);
    CHECK(next("aB", PA, 1) == SECURE_DONE);
    /* Paranoia, two: the first pass's plain read counts, so paranoia's
     * agreeing with it is enough; the kept read is paranoia's. */
    CHECK(next("aA", PA, 2) == SECURE_DONE);
    CHECK(next("aB", PA, 2) == SECURE_AGAIN);
    CHECK(next("aBB", PA, 2) == SECURE_DONE);
    CHECK(next("AA", PA, 2) == SECURE_DONE);
    CHECK(next("aBCD", PA, 2) == SECURE_GIVE_UP); /* four, none twice */
    /* A plain read C2 flagged does not count. */
    CHECK(next("!aA", PA, 2) == SECURE_AGAIN);
    CHECK(next("!aAA", PA, 2) == SECURE_DONE);

    /* Spacing: a minute of other audio between two reads of a track. */
    madrip_toc toc;
    memset(&toc, 0, sizeof(toc));
    toc.first_track = 1;
    toc.track_count = 3;
    int32_t at = 0;
    const int32_t lengths[] = {20000, 3000, 20000};
    for (int i = 0; i < 3; i++) {
        toc.tracks[i].number = i + 1;
        toc.tracks[i].start = at;
        toc.tracks[i].length = lengths[i];
        toc.tracks[i].audio = true;
        at += lengths[i];
    }
    toc.leadout = at;
    int32_t start, length;
    /* Enough read since: none needed. */
    CHECK(!secure_spacer(&toc, 2, SECURE_SPACING, &start, &length));
    /* The last track, nothing read since: from the disc's start. */
    CHECK(secure_spacer(&toc, 3, 0, &start, &length));
    CHECK(start == 0 && length == SECURE_SPACING);
    /* The first: from the end, only what is missing. */
    CHECK(secure_spacer(&toc, 1, 1000, &start, &length));
    CHECK(length == SECURE_SPACING - 1000 && start == at - length);
    /* One track: nothing else to read. */
    toc.track_count = 1;
    toc.tracks[0].length = at;
    CHECK(!secure_spacer(&toc, 1, 0, &start, &length) && length == 0);

    sectors();
    first_read();

    if (failures)
        fprintf(stderr, "%d failed\n", failures);
    return failures != 0;
}
