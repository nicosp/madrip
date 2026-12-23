/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * app/src/tagfile.c: tags written into a finished file by its container.
 * Ogg and APEv2 here on streams it makes, of every shape the rewriting
 * must keep (a comment header over many pages, a chained stream, an
 * ID3v1 tag after the APEv2 one); real encoders' files in
 * test_tagfile.py, with
 *   test_tagfile --tag KIND FILE TAGS [COVER]
 * which tags FILE with TAGS's KEY=VALUE lines (UTF-8: Windows' command
 * line is not) and COVER, a JPEG or PNG; "-" for none.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include "buffer.h"
#include "tagfile.h"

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

#define FILE_NAME "test-tagfile.data"

/* --------------------------------------------------------------------- */
/* Bytes                                                                 */

typedef struct buf {
    unsigned char *data;
    size_t len, cap;
} buf;

static void put(buf *b, const void *p, size_t n)
{
    if (b->len + n > b->cap) {
        size_t c = b->cap ? b->cap : 1024;
        while (c < b->len + n)
            c *= 2;
        unsigned char *d = realloc(b->data, c);
        if (!d) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        b->data = d;
        b->cap = c;
    }
    if (n)
        memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void put_le32(buf *b, uint32_t v)
{
    unsigned char q[4] = {(unsigned char)v, (unsigned char)(v >> 8),
                          (unsigned char)(v >> 16), (unsigned char)(v >> 24)};
    put(b, q, 4);
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           (uint32_t)p[3];
}

static void write_file(const char *path, const buf *b)
{
    FILE *f = fopen(path, "wb");
    if (!f || fwrite(b->data, 1, b->len, f) != b->len || fclose(f) != 0) {
        fprintf(stderr, "cannot write %s\n", path);
        exit(1);
    }
}

static buf read_file(const char *path)
{
    buf b = {0};
    FILE *f = fopen(path, "rb");
    if (!f)
        return b;
    unsigned char q[65536];
    size_t n;
    while ((n = fread(q, 1, sizeof(q), f)) > 0)
        put(&b, q, n);
    fclose(f);
    return b;
}

/* --------------------------------------------------------------------- */
/* Ogg, made and read back                                               */

static uint32_t ogg_crc(const unsigned char *p, size_t n)
{
    uint32_t crc = 0;
    for (size_t i = 0; i < n; i++) {
        crc ^= (uint32_t)p[i] << 24;
        for (int k = 0; k < 8; k++)
            crc = crc & 0x80000000u ? (crc << 1) ^ 0x04c11db7u : crc << 1;
    }
    return crc;
}

/* One page of @serial: the packets of @sizes (whole, each from @data in
 * turn), with @flags and @granule. */
static void page(buf *out, uint32_t serial, uint32_t seq, unsigned char flags,
                 uint64_t granule, const unsigned char *const *data,
                 const size_t *sizes, size_t count)
{
    unsigned char h[27 + 255];
    size_t segs = 0;
    for (size_t i = 0; i < count; i++) {
        size_t n = sizes[i];
        for (; n >= 255; n -= 255)
            h[27 + segs++] = 255;
        h[27 + segs++] = (unsigned char)n;
    }
    memcpy(h, "OggS", 4);
    h[4] = 0;
    h[5] = flags;
    for (int i = 0; i < 8; i++)
        h[6 + i] = (unsigned char)(granule >> (8 * i));
    for (int i = 0; i < 4; i++) {
        h[14 + i] = (unsigned char)(serial >> (8 * i));
        h[18 + i] = (unsigned char)(seq >> (8 * i));
        h[22 + i] = 0;
    }
    h[26] = (unsigned char)segs;
    size_t at = out->len;
    put(out, h, 27 + segs);
    for (size_t i = 0; i < count; i++)
        put(out, data[i], sizes[i]);
    uint32_t crc = ogg_crc(out->data + at, out->len - at);
    for (int i = 0; i < 4; i++)
        out->data[at + 22 + (size_t)i] = (unsigned char)(crc >> (8 * i));
}

/* A packet of @n bytes: @magic, then bytes from @fill on. */
static unsigned char *packet(const char *magic, size_t magic_len, size_t n,
                             unsigned char fill)
{
    unsigned char *p = malloc(n);
    memcpy(p, magic, magic_len);
    for (size_t i = magic_len; i < n; i++)
        p[i] = (unsigned char)(fill + (unsigned char)i);
    return p;
}

/* A comment header: @magic, vendor "a vendor", @n comments of @c. */
static buf comment_packet(const char *magic, size_t magic_len,
                          const char *const *c, size_t n, bool vorbis)
{
    buf b = {0};
    put(&b, magic, magic_len);
    put_le32(&b, 8);
    put(&b, "a vendor", 8);
    put_le32(&b, (uint32_t)n);
    for (size_t i = 0; i < n; i++) {
        put_le32(&b, (uint32_t)strlen(c[i]));
        put(&b, c[i], strlen(c[i]));
    }
    if (vorbis)
        put(&b, "\x01", 1);
    return b;
}

#define AUDIO_PACKETS 9
#define AUDIO_SIZE 300

/* An Ogg Vorbis stream of @serial: the identification header's page;
 * the comment and setup headers on one page; three audio pages of three
 * packets each, the last ending the stream.  @comments as its comments.
 * Its packets in @packets (5 + AUDIO_PACKETS), for comparing. */
static void vorbis_stream(buf *out, uint32_t serial, const char *const *c,
                          size_t n, unsigned char *packets[], size_t sizes[])
{
    packets[0] = packet("\x01vorbis", 7, 30, 1);
    sizes[0] = 30;
    buf cm = comment_packet("\x03vorbis", 7, c, n, true);
    packets[1] = cm.data;
    sizes[1] = cm.len;
    packets[2] = packet("\x05vorbis", 7, 700, 7);
    sizes[2] = 700;
    for (size_t i = 0; i < AUDIO_PACKETS; i++) {
        packets[3 + i] = packet("", 0, AUDIO_SIZE, (unsigned char)(40 + i));
        sizes[3 + i] = AUDIO_SIZE;
    }
    page(out, serial, 0, 2, 0, (const unsigned char *const *)packets, sizes, 1);
    page(out, serial, 1, 0, 0, (const unsigned char *const *)packets + 1,
         sizes + 1, 2);
    for (int p = 0; p < 3; p++)
        page(out, serial, (uint32_t)(2 + p), p == 2 ? 4 : 0,
             (uint64_t)(p + 1) * 1024,
             (const unsigned char *const *)packets + 3 + 3 * p,
             sizes + 3 + 3 * p, 3);
}

/* What a stream's pages hold, read back: every page's CRC and sequence
 * number checked; its packets. */
typedef struct read_stream {
    uint32_t serial;
    size_t pages;
    unsigned char *packets[64];
    size_t sizes[64];
    size_t count;
    uint64_t last_granule;
    bool ended, ok;
} read_stream;

static void free_stream(read_stream *r)
{
    for (size_t i = 0; i < r->count; i++)
        free(r->packets[i]);
}

/* Each stream of @b, in @streams (at most @max); how many. */
static size_t read_ogg(const buf *b, read_stream *streams, size_t max)
{
    size_t count = 0;
    buf partial[8] = {{0}};
    for (size_t at = 0; at < b->len;) {
        const unsigned char *h = b->data + at;
        if (b->len - at < 27 || memcmp(h, "OggS", 4) != 0) {
            CHECK(false && "not a page");
            break;
        }
        size_t segs = h[26], body = 0;
        for (size_t i = 0; i < segs; i++)
            body += h[27 + i];
        size_t size = 27 + segs + body;
        CHECK(size <= b->len - at);
        if (size > b->len - at)
            break;
        unsigned char *copy = malloc(size);
        memcpy(copy, h, size);
        memset(copy + 22, 0, 4);
        CHECK(ogg_crc(copy, size) == le32(h + 22));
        free(copy);
        uint32_t serial = le32(h + 14);
        size_t s = 0;
        while (s < count && !(streams[s].serial == serial && !streams[s].ended))
            s++;
        if (s == count) {
            CHECK(h[5] & 2); /* a stream begins */
            CHECK(count < max);
            if (count == max)
                break;
            memset(&streams[s], 0, sizeof(streams[s]));
            streams[s].serial = serial;
            streams[s].ok = true;
            partial[s].len = 0;
            count++;
        }
        read_stream *r = &streams[s];
        CHECK(le32(h + 18) == r->pages);
        r->pages++;
        const unsigned char *d = h + 27 + segs;
        for (size_t i = 0; i < segs; i++) {
            put(&partial[s], d, h[27 + i]);
            d += h[27 + i];
            if (h[27 + i] < 255 && r->count < 64) {
                r->packets[r->count] = malloc(partial[s].len + 1);
                memcpy(r->packets[r->count], partial[s].data, partial[s].len);
                r->sizes[r->count++] = partial[s].len;
                partial[s].len = 0;
            }
        }
        uint64_t g = 0;
        for (int i = 7; i >= 0; i--)
            g = g << 8 | h[6 + i];
        r->last_granule = g;
        if (h[5] & 4)
            r->ended = true;
        at += size;
    }
    for (size_t i = 0; i < 8; i++)
        free(partial[i].data);
    return count;
}

/* The comments of comment header @p (@n bytes, @magic_len of magic):
 * "KEY=value" each, in @out; its vendor's length checked. */
static size_t comments_of(const unsigned char *p, size_t n, size_t magic_len,
                          char *out[], size_t max, bool vorbis)
{
    size_t at = magic_len;
    CHECK(le32(p + at) == 8 && memcmp(p + at + 4, "a vendor", 8) == 0);
    at += 12;
    uint32_t count = le32(p + at);
    at += 4;
    size_t k = 0;
    for (uint32_t i = 0; i < count && at + 4 <= n; i++) {
        uint32_t len = le32(p + at);
        if (k < max) {
            out[k] = malloc(len + 1);
            memcpy(out[k], p + at + 4, len);
            out[k][len] = '\0';
            k++;
        }
        at += 4 + len;
    }
    CHECK(at + (vorbis ? 1 : 0) == n);
    if (vorbis)
        CHECK(p[n - 1] == 1);
    return k;
}

static void free_strings(char *s[], size_t n)
{
    for (size_t i = 0; i < n; i++)
        free(s[i]);
}

static madrip_tags *make_tags(const char *const *kv, size_t n)
{
    madrip_tags *t = madrip_tags_new(NULL);
    for (size_t i = 0; i < n; i++) {
        const char *eq = strchr(kv[i], '=');
        char key[64];
        snprintf(key, sizeof(key), "%.*s", (int)(eq - kv[i]), kv[i]);
        madrip_tags_add(t, key, eq + 1, NULL);
    }
    return t;
}

/* A 4x2 PNG's bytes: what a picture is, to tagfile.c; never decoded. */
static const unsigned char png[] = {
    0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n', 0,    0,    0,
    13,   'I', 'H', 'D', 'R',  0,    0,    0,    4,    0,    0,
    0,    2,   8,   2,   0,    0,    0,    0x12, 0x34, 0x56, 0x78};

static int b64(int c)
{
    return c >= 'A' && c <= 'Z'   ? c - 'A'
           : c >= 'a' && c <= 'z' ? c - 'a' + 26
           : c >= '0' && c <= '9' ? c - '0' + 52
           : c == '+'             ? 62
           : c == '/'             ? 63
                                  : -1;
}

/* METADATA_BLOCK_PICTURE's value decoded: a FLAC PICTURE block. */
static buf unbase64(const char *s)
{
    buf b = {0};
    uint32_t v = 0;
    int bits = 0;
    for (; *s && *s != '='; s++) {
        v = v << 6 | (uint32_t)b64(*s);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            unsigned char c = (unsigned char)(v >> bits);
            put(&b, &c, 1);
        }
    }
    return b;
}

/* --------------------------------------------------------------------- */

static void test_kinds(void)
{
    enum app_tag_kind k;
    CHECK(app_tag_kind_parse("auto", "m4a", &k) && k == APP_TAGS_MP4);
    CHECK(app_tag_kind_parse("auto", "OPUS", &k) && k == APP_TAGS_OGG);
    CHECK(app_tag_kind_parse("auto", "ape", &k) && k == APP_TAGS_APEV2);
    CHECK(app_tag_kind_parse("auto", "mp3", &k) && k == APP_TAGS_ID3V2);
    CHECK(app_tag_kind_parse("auto", "aac", &k) && k == APP_TAGS_NONE);
    CHECK(app_tag_kind_parse("auto", NULL, &k) && k == APP_TAGS_NONE);
    CHECK(app_tag_kind_parse("FLAC", NULL, &k) && k == APP_TAGS_FLAC);
    CHECK(app_tag_kind_parse("none", "flac", &k) && k == APP_TAGS_NONE);
    CHECK(!app_tag_kind_parse("vorbis", NULL, &k));
    CHECK(strcmp(app_tag_kind_name(APP_TAGS_APEV2), "apev2") == 0);
    /* ALAC is always built, and so its MP4 tags. */
    CHECK(app_tag_kind_available(APP_TAGS_MP4));
    CHECK(app_tag_kind_available(APP_TAGS_OGG));
}

/* Tag @path as @kind with @kv, and @picture. */
static madrip_status tag(enum app_tag_kind kind, const char *path,
                         const char *const *kv, size_t n,
                         const madrip_picture *picture, madrip_error *err)
{
    madrip_tags *t = make_tags(kv, n);
    madrip_status st = app_tag_file(kind, path, t, picture, err);
    madrip_tags_free(t);
    return st;
}

static void test_vorbis(void)
{
    static const char *const old[] = {"TITLE=Old", "ARTIST=Gone"};
    buf b = {0};
    unsigned char *packets[5 + AUDIO_PACKETS];
    size_t sizes[5 + AUDIO_PACKETS];
    vorbis_stream(&b, 0x1234, old, 2, packets, sizes);
    /* A chained stream after it, of another serial: as it is. */
    size_t chain_at = b.len;
    unsigned char *other[5 + AUDIO_PACKETS];
    size_t other_sizes[5 + AUDIO_PACKETS];
    vorbis_stream(&b, 0x9999, old, 1, other, other_sizes);
    buf chained = {0};
    put(&chained, b.data + chain_at, b.len - chain_at);
    write_file(FILE_NAME, &b);
    free(b.data);

    madrip_error err;
    static const char *const kv[] = {"TITLE=Café", "ARTIST=One", "ARTIST=Two",
                                     "REPLAYGAIN_TRACK_GAIN=-1.5 dB"};
    CHECK_OK(tag(APP_TAGS_OGG, FILE_NAME, kv, 4, NULL, &err), err);
    buf got = read_file(FILE_NAME);
    read_stream rs[2];
    CHECK(read_ogg(&got, rs, 2) == 2);
    CHECK(rs[0].serial == 0x1234 && rs[0].ended);
    CHECK(rs[0].count == 3 + AUDIO_PACKETS);
    CHECK(rs[0].last_granule == 3 * 1024);
    /* Every packet as it was, the comment header's but. */
    for (size_t i = 0; i < rs[0].count && i < 3 + AUDIO_PACKETS; i++)
        if (i != 1)
            CHECK(rs[0].sizes[i] == sizes[i] &&
                  memcmp(rs[0].packets[i], packets[i], sizes[i]) == 0);
    char *c[16];
    size_t n = comments_of(rs[0].packets[1], rs[0].sizes[1], 7, c, 16, true);
    CHECK(n == 4);
    if (n == 4) {
        CHECK(strcmp(c[0], "TITLE=Café") == 0);
        CHECK(strcmp(c[1], "ARTIST=One") == 0);
        CHECK(strcmp(c[2], "ARTIST=Two") == 0);
        /* Vorbis keeps ReplayGain as it is. */
        CHECK(strcmp(c[3], "REPLAYGAIN_TRACK_GAIN=-1.5 dB") == 0);
    }
    free_strings(c, n);
    /* The comment and setup headers on pages of their own, as the audio
     * is: one more than the one they shared. */
    CHECK(rs[0].pages == 6);
    /* The chained stream, byte for byte. */
    CHECK(got.len >= chained.len && memcmp(got.data + got.len - chained.len,
                                           chained.data, chained.len) == 0);
    free_stream(&rs[0]);
    free_stream(&rs[1]);
    free(got.data);

    /* Far more than a page: the comment header over pages of its own,
     * the pages after it numbered on.  With a cover. */
    char *big = malloc(100001);
    memcpy(big, "COMMENT=", 8);
    memset(big + 8, 'x', 100000 - 8);
    big[100000] = '\0';
    const char *kv2[] = {"TITLE=Big", big};
    madrip_picture pic = {png, sizeof(png), "image/png", 4, 2, 24};
    CHECK_OK(tag(APP_TAGS_OGG, FILE_NAME, kv2, 2, &pic, &err), err);
    got = read_file(FILE_NAME);
    CHECK(read_ogg(&got, rs, 2) == 2);
    CHECK(rs[0].count == 3 + AUDIO_PACKETS);
    CHECK(rs[0].pages > 6);
    n = comments_of(rs[0].packets[1], rs[0].sizes[1], 7, c, 16, true);
    CHECK(n == 3);
    if (n == 3) {
        CHECK(strcmp(c[1], big) == 0);
        CHECK(strncmp(c[2], "METADATA_BLOCK_PICTURE=", 23) == 0);
        buf block = unbase64(c[2] + 23);
        /* type 3, "image/png", no description, 4x2x24, the bytes */
        CHECK(block.len == 32 + 9 + sizeof(png));
        if (block.len == 32 + 9 + sizeof(png)) {
            CHECK(be32(block.data) == 3 && be32(block.data + 4) == 9);
            CHECK(memcmp(block.data + 8, "image/png", 9) == 0);
            CHECK(be32(block.data + 17) == 0 && be32(block.data + 21) == 4);
            CHECK(be32(block.data + 25) == 2 && be32(block.data + 29) == 24);
            CHECK(be32(block.data + 37) == sizeof(png));
            CHECK(memcmp(block.data + 41, png, sizeof(png)) == 0);
        }
        free(block.data);
    }
    free_strings(c, n);
    for (size_t i = 2; i < rs[0].count && i < 3 + AUDIO_PACKETS; i++)
        CHECK(memcmp(rs[0].packets[i], packets[i], sizes[i]) == 0);
    free_stream(&rs[0]);
    free_stream(&rs[1]);
    free(got.data);

    /* Small again, no cover given: the one it has kept. */
    CHECK_OK(tag(APP_TAGS_OGG, FILE_NAME, kv, 1, NULL, &err), err);
    got = read_file(FILE_NAME);
    CHECK(read_ogg(&got, rs, 2) == 2);
    CHECK(rs[0].pages == 6);
    n = comments_of(rs[0].packets[1], rs[0].sizes[1], 7, c, 16, true);
    CHECK(n == 2 && strcmp(c[0], "TITLE=Café") == 0 &&
          strncmp(c[1], "METADATA_BLOCK_PICTURE=", 23) == 0);
    free_strings(c, n);
    free_stream(&rs[0]);
    free_stream(&rs[1]);
    CHECK(memcmp(got.data + got.len - chained.len, chained.data, chained.len) ==
          0);
    free(got.data);

    free(big);
    free(chained.data);
    for (size_t i = 0; i < 3 + AUDIO_PACKETS; i++) {
        free(packets[i]);
        free(other[i]);
    }
    remove(FILE_NAME);
}

static void test_opus(void)
{
    buf b = {0};
    unsigned char *head = packet("OpusHead", 8, 19, 1);
    size_t head_size = 19;
    static const char *const old[] = {"TITLE=Old",
                                      "METADATA_BLOCK_PICTURE=AAAA"};
    buf tags = comment_packet("OpusTags", 8, old, 2, false);
    unsigned char *audio = packet("", 0, 200, 9);
    size_t audio_size = 200;
    page(&b, 7, 0, 2, 0, (const unsigned char *const *)&head, &head_size, 1);
    page(&b, 7, 1, 0, 0, (const unsigned char *const *)&tags.data, &tags.len,
         1);
    page(&b, 7, 2, 4, 960, (const unsigned char *const *)&audio, &audio_size,
         1);
    write_file(FILE_NAME, &b);
    free(b.data);

    madrip_error err;
    static const char *const kv[] = {
        "TITLE=New", "REPLAYGAIN_TRACK_GAIN=-13.23 dB",
        "REPLAYGAIN_TRACK_PEAK=1.0", "REPLAYGAIN_ALBUM_GAIN=+2 dB"};
    CHECK_OK(tag(APP_TAGS_OGG, FILE_NAME, kv, 4, NULL, &err), err);
    buf got = read_file(FILE_NAME);
    read_stream rs[1];
    CHECK(read_ogg(&got, rs, 1) == 1);
    CHECK(rs[0].count == 3);
    char *c[8];
    size_t n = comments_of(rs[0].packets[1], rs[0].sizes[1], 8, c, 8, false);
    CHECK(n == 4);
    if (n == 4) {
        CHECK(strcmp(c[0], "TITLE=New") == 0);
        /* To R128 gains, -23 LUFS, Q7.8; the peak not Opus's. */
        CHECK(strcmp(c[1], "R128_TRACK_GAIN=-4667") == 0);
        CHECK(strcmp(c[2], "R128_ALBUM_GAIN=-768") == 0);
        CHECK(strcmp(c[3], "METADATA_BLOCK_PICTURE=AAAA") == 0);
    }
    free_strings(c, n);
    CHECK(rs[0].sizes[2] == 200 && memcmp(rs[0].packets[2], audio, 200) == 0);
    free_stream(&rs[0]);
    free(got.data);
    free(head);
    free(tags.data);
    free(audio);
    remove(FILE_NAME);
}

static void test_ogg_refused(void)
{
    madrip_error err;
    static const char *const kv[] = {"TITLE=x"};
    buf b = {0};
    put(&b, "RIFF not Ogg at all, but long enough to read a page of", 54);
    write_file(FILE_NAME, &b);
    CHECK(tag(APP_TAGS_OGG, FILE_NAME, kv, 1, NULL, &err) == MADRIP_ERR_PARSE);
    CHECK(err.code == MADRIP_E_FILE_FORMAT);
    buf same = read_file(FILE_NAME);
    CHECK(same.len == b.len && memcmp(same.data, b.data, b.len) == 0);
    free(same.data);
    free(b.data);

    /* Cut short in its last page: damaged, left as it is. */
    b = (buf){0};
    unsigned char *packets[5 + AUDIO_PACKETS];
    size_t sizes[5 + AUDIO_PACKETS];
    vorbis_stream(&b, 1, kv, 1, packets, sizes);
    for (size_t i = 0; i < 3 + AUDIO_PACKETS; i++)
        free(packets[i]);
    b.len -= 10;
    write_file(FILE_NAME, &b);
    CHECK(tag(APP_TAGS_OGG, FILE_NAME, kv, 1, NULL, &err) == MADRIP_ERR_PARSE);
    CHECK(err.code == MADRIP_E_FILE_DAMAGED);
    same = read_file(FILE_NAME);
    CHECK(same.len == b.len && memcmp(same.data, b.data, b.len) == 0);
    free(same.data);
    free(b.data);

    /* Missing. */
    remove(FILE_NAME);
    CHECK(tag(APP_TAGS_OGG, FILE_NAME, kv, 1, NULL, &err) != MADRIP_OK);
    CHECK(err.code == MADRIP_E_FILE_OPEN);
}

/* The APEv2 tag at the end of @b, before @tail bytes: its items, as
 * "Key=value" (a cover's value its size), in @out; -1 if none. */
static long ape_items(const buf *b, size_t tail, size_t *start, char *out[],
                      size_t max)
{
    if (b->len < tail + 32)
        return -1;
    const unsigned char *f = b->data + b->len - tail - 32;
    if (memcmp(f, "APETAGEX", 8) != 0)
        return -1;
    uint32_t size = le32(f + 12), count = le32(f + 16);
    CHECK(le32(f + 8) == 2000);
    CHECK(le32(f + 20) == 0x80000000u);
    const unsigned char *h = b->data + b->len - tail - size - 32;
    CHECK(memcmp(h, "APETAGEX", 8) == 0 && le32(h + 12) == size &&
          le32(h + 16) == count && le32(h + 20) == 0xA0000000u);
    *start = (size_t)(h - b->data);
    const unsigned char *p = h + 32;
    size_t k = 0;
    for (uint32_t i = 0; i < count; i++) {
        uint32_t len = le32(p), flags = le32(p + 4);
        const char *key = (const char *)p + 8;
        const unsigned char *v = p + 8 + strlen(key) + 1;
        if (k < max) {
            char text[512];
            if (flags == 2)
                snprintf(text, sizeof(text), "%s=<%u bytes: %s>", key,
                         (unsigned)len, (const char *)v);
            else {
                /* NULs between values shown as '|' */
                size_t m = len < 400 ? len : 400;
                char vv[401];
                for (size_t j = 0; j < m; j++)
                    vv[j] = v[j] ? (char)v[j] : '|';
                vv[m] = '\0';
                snprintf(text, sizeof(text), "%s=%s", key, vv);
            }
            out[k++] = app_strdup(text);
        }
        p = v + len;
    }
    CHECK(p == f);
    return (long)k;
}

static void test_ape(void)
{
    madrip_error err;
    buf audio = {0};
    for (int i = 0; i < 1000; i++) {
        unsigned char c = (unsigned char)(i * 7);
        put(&audio, &c, 1);
    }
    for (int with_id3 = 0; with_id3 < 2; with_id3++) {
        buf b = {0};
        put(&b, audio.data, audio.len);
        buf id3 = {0};
        if (with_id3) {
            put(&id3, "TAG", 3);
            for (int i = 0; i < 125; i++)
                put(&id3, "v", 1);
            put(&b, id3.data, id3.len);
        }
        write_file(FILE_NAME, &b);
        free(b.data);
        static const char *const kv[] = {"TITLE=Café",
                                         "ARTIST=One",
                                         "ARTIST=Two",
                                         "TRACKNUMBER=3",
                                         "TRACKTOTAL=12",
                                         "DATE=2026",
                                         "MUSICBRAINZ_ALBUMID=abc",
                                         "BAD\x01KEY=x"};
        madrip_picture pic = {png, sizeof(png), "image/png", 4, 2, 24};
        CHECK_OK(tag(APP_TAGS_APEV2, FILE_NAME, kv, 8, &pic, &err), err);
        buf got = read_file(FILE_NAME);
        size_t start = 0;
        char *items[16];
        long n = ape_items(&got, id3.len, &start, items, 16);
        CHECK(n == 6);
        CHECK(start == audio.len && memcmp(got.data, audio.data, start) == 0);
        if (with_id3)
            CHECK(memcmp(got.data + got.len - 128, id3.data, 128) == 0);
        if (n == 6) {
            CHECK(strcmp(items[0], "Track=3/12") == 0);
            CHECK(strcmp(items[1], "Title=Café") == 0);
            CHECK(strcmp(items[2], "Artist=One|Two") == 0);
            CHECK(strcmp(items[3], "Year=2026") == 0);
            CHECK(strcmp(items[4], "MUSICBRAINZ_ALBUMID=abc") == 0);
            char want[64];
            snprintf(want, sizeof(want),
                     "Cover Art (Front)=<%u bytes: "
                     "cover.png>",
                     (unsigned)(10 + sizeof(png)));
            CHECK(strcmp(items[5], want) == 0);
        }
        free_strings(items, n > 0 ? (size_t)n : 0);
        free(got.data);

        /* Again, fewer and no cover given: one tag, the cover kept. */
        static const char *const kv2[] = {"TITLE=Short"};
        CHECK_OK(tag(APP_TAGS_APEV2, FILE_NAME, kv2, 1, NULL, &err), err);
        got = read_file(FILE_NAME);
        n = ape_items(&got, id3.len, &start, items, 16);
        CHECK(n == 2 && start == audio.len);
        if (n == 2) {
            CHECK(strcmp(items[0], "Title=Short") == 0);
            CHECK(strncmp(items[1], "Cover Art (Front)=<", 19) == 0);
        }
        free_strings(items, n > 0 ? (size_t)n : 0);
        CHECK(got.len == audio.len + 32 + 8 + 6 + 5 + 8 + 18 + 10 +
                             sizeof(png) + 32 + id3.len);
        free(got.data);
        free(id3.data);
    }
    free(audio.data);
    remove(FILE_NAME);
}

/* An ID3v2 tag longer, by its header, than its file: refused, and the
 * file not padded to what it says. */
static void test_id3_too_long(void)
{
    if (!app_tag_kind_available(APP_TAGS_ID3V2))
        return;
    buf b = {0};
    put(&b, "ID3\x04\x00\x00\x7f\x7f\x7f\x7f", 10);
    put(&b, "TIT2", 4);
    write_file(FILE_NAME, &b);
    static const char *const kv[] = {"TITLE=T"};
    madrip_error err;
    CHECK(tag(APP_TAGS_ID3V2, FILE_NAME, kv, 1, NULL, &err) ==
          MADRIP_ERR_PARSE);
    buf same = read_file(FILE_NAME);
    CHECK(same.len == b.len && memcmp(same.data, b.data, b.len) == 0);
    free(same.data);
    free(b.data);
}

/* buffer.c, which these and the rest of the library write with. */
static void test_buffer(void)
{
    app_buf b = {0};
    char *s = app_buf_take(&b);
    CHECK(s && !*s); /* nothing put: "" */
    free(s);
    /* Past its first room, by bytes and by text, at every size around. */
    for (size_t n = 250; n < 260; n++) {
        char want[600];
        memset(want, 'x', n);
        app_buf_put(&b, want, n);
        CHECK(b.len == n && b.data[n] == 0);
        app_buf_printf(&b, "%d %s", 42, "is");
        app_buf_puts(&b, "");
        app_buf_puts(&b, "!");
        snprintf(want + n, sizeof(want) - n, "42 is!");
        s = app_buf_take(&b);
        CHECK(s && strcmp(s, want) == 0);
        CHECK(!b.data && !b.len && !b.cap);
        free(s);
    }
    /* More than there can be: failed from then on. */
    app_buf_puts(&b, "a");
    app_buf_put(&b, "a", SIZE_MAX / 2);
    CHECK(b.failed && b.len == 1);
    app_buf_puts(&b, "b");
    CHECK(b.len == 1 && !app_buf_take(&b) && !b.data);
}

/* --tag KIND FILE TAGS [COVER] */
static int tag_tool(int argc, char **argv)
{
    enum app_tag_kind kind;
    if (argc < 5 || !app_tag_kind_parse(argv[2], NULL, &kind)) {
        fprintf(stderr, "usage: test_tagfile --tag KIND FILE TAGS [COVER]\n");
        return 2;
    }
    madrip_tags *t = madrip_tags_new(NULL);
    buf text = read_file(argv[4]);
    put(&text, "", 1);
    for (char *line = (char *)text.data; line && *line;) {
        char *nl = strchr(line, '\n');
        if (nl)
            *nl = '\0';
        char *eq = strchr(line, '=');
        if (eq) {
            *eq = '\0';
            madrip_tags_add(t, line, eq + 1, NULL);
        }
        line = nl ? nl + 1 : NULL;
    }
    free(text.data);
    buf cover = {0};
    madrip_picture pic = {0};
    if (argc > 5 && strcmp(argv[5], "-") != 0) {
        cover = read_file(argv[5]);
        if (!madrip_picture_probe(cover.data, cover.len, &pic)) {
            fprintf(stderr, "%s: not a JPEG or PNG\n", argv[5]);
            return 2;
        }
    }
    madrip_error err;
    madrip_status st =
        app_tag_file(kind, argv[3], t, pic.data ? &pic : NULL, &err);
    madrip_tags_free(t);
    free(cover.data);
    if (st != MADRIP_OK) {
        fprintf(stderr, "%s\n", err.message);
        return st == MADRIP_ERR_PARSE ? 3 : 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--tag") == 0)
        return tag_tool(argc, argv);
    test_buffer();
    test_kinds();
    test_vorbis();
    test_opus();
    test_ogg_refused();
    test_ape();
    test_id3_too_long();
    if (failures) {
        fprintf(stderr, "%d failures\n", failures);
        return 1;
    }
    printf("ok\n");
    return 0;
}
