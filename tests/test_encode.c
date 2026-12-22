/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tags, the writer and its encoders, checksums and ReplayGain:
 * test_encode DISC.cue DISC.bin WORKDIR.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* mkdir */
#endif

#include <errno.h>
#include <locale.h>
#include <math.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#define make_dir(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <unistd.h>
#define make_dir(p) mkdir((p), 0777)
#endif

#include <FLAC/metadata.h>
#include <FLAC/stream_decoder.h>

#include <madrip/madrip.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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

#define NEAR(a, b, tol) (fabs((a) - (b)) <= (tol))

static unsigned char *bin;
static long bin_size;
static const char *work;

static unsigned char *read_file(const char *path, long *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *size = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *data = malloc((size_t)*size + 1);
    if (data && fread(data, 1, (size_t)*size, f) != (size_t)*size) {
        free(data);
        data = NULL;
    }
    fclose(f);
    return data;
}

/* Someone's own file named @path.tmp, made (@before); then there still, as
 * it was, when @path's tags were rewritten, and removed. */
static void bystander(const char *path, bool before)
{
    char name[1024];
    snprintf(name, sizeof(name), "%s.tmp", path);
    if (before) {
        FILE *f = fopen(name, "wb");
        CHECK(f && fputs("mine", f) >= 0);
        if (f)
            fclose(f);
        return;
    }
    long size = 0;
    unsigned char *data = read_file(name, &size);
    CHECK(data && size == 4 && memcmp(data, "mine", 4) == 0);
    free(data);
    remove(name);
}

static void path_of(char *buf, size_t size, const char *name)
{
    snprintf(buf, size, "%s/%s", work, name);
}

static int16_t bin_sample(long index)
{
    return (int16_t)(uint16_t)(bin[2 * index] | bin[2 * index + 1] << 8);
}

/* --------------------------------------------------------------------- */

static void test_tags(void)
{
    madrip_tags *t = madrip_tags_new(NULL);
    CHECK(t != NULL);
    CHECK(madrip_tags_set(t, "title", "One", NULL) == MADRIP_OK);
    CHECK(madrip_tags_add(t, "Artists", "A", NULL) == MADRIP_OK);
    CHECK(madrip_tags_add(t, "ARTISTS", "B", NULL) == MADRIP_OK);
    CHECK(madrip_tags_count(t) == 3);
    CHECK(strcmp(madrip_tags_get(t, "TITLE"), "One") == 0);
    CHECK(strcmp(madrip_tags_get(t, "Title"), "One") == 0);
    const char *k, *v;
    CHECK(madrip_tags_at(t, 0, &k, &v) && strcmp(k, "TITLE") == 0);
    CHECK(madrip_tags_at(t, 2, &k, &v) && strcmp(v, "B") == 0);
    CHECK(!madrip_tags_at(t, 3, &k, &v));

    /* set replaces every value. */
    CHECK(madrip_tags_set(t, "ARTISTS", "C", NULL) == MADRIP_OK);
    CHECK(madrip_tags_count(t) == 2);
    CHECK(madrip_tags_set(t, "TITLE", NULL, NULL) == MADRIP_OK);
    CHECK(madrip_tags_get(t, "TITLE") == NULL);

    /* Invalid keys. */
    CHECK(madrip_tags_set(t, "", "x", NULL) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_tags_set(t, "A=B", "x", NULL) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_tags_set(t, "caf\xc3\xa9", "x", NULL) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* merge keeps src's several values and replaces dst's. */
    madrip_tags *src = madrip_tags_new(NULL);
    CHECK(madrip_tags_add(src, "GENRE", "Rock", NULL) == MADRIP_OK);
    CHECK(madrip_tags_add(src, "GENRE", "Pop", NULL) == MADRIP_OK);
    CHECK(madrip_tags_add(src, "ARTISTS", "D", NULL) == MADRIP_OK);
    CHECK(madrip_tags_merge(t, src, NULL) == MADRIP_OK);
    CHECK(madrip_tags_count(t) == 3);
    CHECK(strcmp(madrip_tags_get(t, "ARTISTS"), "D") == 0);
    madrip_tags *copy = madrip_tags_copy(t, NULL);
    CHECK(copy && madrip_tags_count(copy) == 3);
    madrip_tags_free(copy);
    madrip_tags_free(src);
    madrip_tags_free(t);
}

/* --------------------------------------------------------------------- */

/* Decoding a FLAC file back, comparing with the .bin. */
struct decode {
    long bin_offset; /* in samples */
    long mismatches;
    uint64_t frames;
};

static FLAC__StreamDecoderWriteStatus
decode_write(const FLAC__StreamDecoder *d, const FLAC__Frame *frame,
             const FLAC__int32 *const buffer[], void *client)
{
    (void)d;
    struct decode *c = client;
    for (uint32_t i = 0; i < frame->header.blocksize; i++) {
        for (int ch = 0; ch < 2; ch++) {
            long at = c->bin_offset + (long)(c->frames + i) * 2 + ch;
            if (2 * at + 1 >= bin_size || buffer[ch][i] != bin_sample(at))
                c->mismatches++;
        }
    }
    c->frames += frame->header.blocksize;
    return FLAC__STREAM_DECODER_WRITE_STATUS_CONTINUE;
}

static void decode_error(const FLAC__StreamDecoder *d,
                         FLAC__StreamDecoderErrorStatus status, void *client)
{
    (void)d;
    (void)client;
    fprintf(stderr, "FLAC decoding error: %s\n",
            FLAC__StreamDecoderErrorStatusString[status]);
    failures++;
}

static void check_flac_audio(const char *path, long first_sector,
                             int32_t sectors)
{
    struct decode c = {(long)first_sector * MADRIP_SECTOR_BYTES / 2, 0, 0};
    FLAC__StreamDecoder *d = FLAC__stream_decoder_new();
    FLAC__stream_decoder_set_md5_checking(d, true);
    CHECK(FLAC__stream_decoder_init_file(d, path, decode_write, NULL,
                                         decode_error, &c) ==
          FLAC__STREAM_DECODER_INIT_STATUS_OK);
    CHECK(FLAC__stream_decoder_process_until_end_of_stream(d));
    /* finish checks the MD5 that STREAMINFO carries. */
    CHECK(FLAC__stream_decoder_finish(d));
    FLAC__stream_decoder_delete(d);
    CHECK(c.mismatches == 0);
    CHECK(c.frames == (uint64_t)sectors * MADRIP_FRAMES_PER_SECTOR);

    FLAC__StreamMetadata info;
    CHECK(FLAC__metadata_get_streaminfo(path, &info));
    CHECK(info.data.stream_info.sample_rate == 44100);
    CHECK(info.data.stream_info.channels == 2);
    CHECK(info.data.stream_info.bits_per_sample == 16);
    CHECK(info.data.stream_info.total_samples == c.frames);
}

/* The value of @key in the file's Vorbis comments, or NULL; free it. */
static char *flac_tag(const char *path, const char *key)
{
    FLAC__StreamMetadata *tags = NULL;
    if (!FLAC__metadata_get_tags(path, &tags))
        return NULL;
    char *value = NULL;
    int i = FLAC__metadata_object_vorbiscomment_find_entry_from(tags, 0, key);
    if (i >= 0) {
        char *name;
        FLAC__metadata_object_vorbiscomment_entry_to_name_value_pair(
            tags->data.vorbis_comment.comments[i], &name, &value);
        free(name);
    }
    FLAC__metadata_object_delete(tags);
    return value;
}

static bool tag_is(const char *path, const char *key, const char *want)
{
    char *v = flac_tag(path, key);
    bool same = v && strcmp(v, want) == 0;
    if (!same)
        fprintf(stderr, "%s: %s is \"%s\", not \"%s\"\n", path, key,
                v ? v : "(none)", want);
    free(v);
    return same;
}

static madrip_status count_sink(void *opaque, const int16_t *s, size_t frames,
                                madrip_error *err)
{
    (void)err;
    (void)s;
    *(uint64_t *)opaque += frames;
    return MADRIP_OK;
}

/* The writer, and the frames counted, fed the same audio. */
struct written {
    madrip_writer *writer;
    uint64_t counted;
};

static madrip_status write_and_count(void *opaque, const int16_t *s,
                                     size_t frames, madrip_error *err)
{
    (void)err;
    struct written *w = opaque;
    madrip_status st = madrip_writer_feed(w->writer, s, frames, err);
    return st != MADRIP_OK ? st : count_sink(&w->counted, s, frames, err);
}

/* A new filter in place of @old (NULL for none): it only fails out of
 * memory, and then the test stops. */
static madrip_deemphasis *new_deemphasis(madrip_deemphasis *old,
                                         madrip_pcm_sink next, void *next_data)
{
    madrip_error err;
    madrip_deemphasis_free(old);
    madrip_deemphasis *d = madrip_deemphasis_new(next, next_data, &err);
    if (!d) {
        fprintf(stderr, "madrip_deemphasis_new: %s\n", err.message);
        exit(1);
    }
    return d;
}

/* New checksums in place of @old (NULL for none), the same way. */
static madrip_checksum *new_checksum(madrip_checksum *old, uint64_t frames,
                                     bool first, bool last)
{
    madrip_error err;
    madrip_checksum_free(old);
    madrip_checksum *c = madrip_checksum_new(frames, first, last, &err);
    if (!c) {
        fprintf(stderr, "madrip_checksum_new: %s\n", err.message);
        exit(1);
    }
    return c;
}

/* What a picture is: PNG and JPEG, with their dimensions. */
/* De-emphasis: what it does to a tone, as the 50/15 us curve says. */
struct collected {
    int16_t *samples;
    size_t frames, room;
};

static madrip_status collect(void *opaque, const int16_t *samples,
                             size_t frames, madrip_error *err)
{
    (void)err;
    struct collected *c = opaque;
    if (c->frames + frames > c->room)
        return MADRIP_ERR_SINK;
    memcpy(c->samples + c->frames * 2, samples, frames * 4);
    c->frames += frames;
    return MADRIP_OK;
}

/* The gain, in dB, of a tone of @hz through the filter, once settled. */
static double deemphasis_db(double hz, double amplitude)
{
    enum { N = 44100 };
    static int16_t in[N * 2], out[N * 2];
    for (int i = 0; i < N; i++)
        in[2 * i] = in[2 * i + 1] =
            (int16_t)floor(amplitude * sin(2 * M_PI * hz * i / 44100.0) + 0.5);
    struct collected c = {out, 0, N};
    madrip_deemphasis *d = new_deemphasis(NULL, collect, &c);
    CHECK(madrip_deemphasis_feed(d, in, 1000, NULL) == 0); /* in pieces */
    CHECK(madrip_deemphasis_feed(d, in + 2000, N - 1000, NULL) == 0);
    madrip_deemphasis_free(d);
    CHECK(c.frames == N);
    double sin2 = 0, sout2 = 0;
    for (int i = N / 2; i < N; i++) {
        sin2 += (double)in[2 * i] * in[2 * i];
        sout2 += (double)out[2 * i + 1] * out[2 * i + 1];
    }
    return 10 * log10(sout2 / sin2);
}

static void test_deemphasis(void)
{
    /* The curve's: -0.370 dB at 1 kHz, -7.602 dB at 10 kHz. */
    double db1 = deemphasis_db(1000, 12000), db10 = deemphasis_db(10000, 12000);
    if (fabs(db1 + 0.370) > 0.02 || fabs(db10 + 7.602) > 0.02) {
        fprintf(stderr, "de-emphasis: %.3f dB at 1 kHz, %.3f dB at 10 kHz\n",
                db1, db10);
        failures++;
    }
    /* Direct current passes as it is. */
    static int16_t dc[2000 * 2], out[2000 * 2];
    for (int i = 0; i < 4000; i++)
        dc[i] = 1000;
    struct collected c = {out, 0, 2000};
    madrip_deemphasis *d = new_deemphasis(NULL, collect, &c);
    CHECK(madrip_deemphasis_feed(d, dc, 2000, NULL) == 0);
    CHECK(out[3998] == 1000 && out[3999] == 1000);
    /* Full scale stays within 16 bits, without wrapping round. */
    static int16_t loud[2000 * 2];
    for (int i = 0; i < 2000; i++)
        loud[2 * i] = loud[2 * i + 1] = (i / 3) % 2 ? 32767 : -32768;
    c.frames = 0;
    d = new_deemphasis(d, collect, &c);
    CHECK(madrip_deemphasis_feed(d, loud, 2000, NULL) == 0);
    bool wrapped = false;
    for (int i = 10; i < 2000; i++)
        wrapped = wrapped || (loud[2 * i] > 0 && out[2 * i] < -16000) ||
                  (loud[2 * i] < 0 && out[2 * i] > 16000 &&
                   loud[2 * i - 2] < 0 && loud[2 * i - 4] < 0);
    CHECK(!wrapped);
    /* The next sink's error stops it. */
    struct collected small = {out, 0, 10};
    d = new_deemphasis(d, collect, &small);
    CHECK(madrip_deemphasis_feed(d, dc, 2000, NULL) != 0);
    madrip_deemphasis_free(d);
    /* It needs a sink to pass its samples to. */
    madrip_error err;
    CHECK(madrip_deemphasis_new(NULL, NULL, &err) == NULL &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
}

static void test_picture_probe(void)
{
    /* PNG: the signature and IHDR, 640x480, 8-bit RGB. */
    static const unsigned char png[33] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0,
        0,    13,  'I', 'H', 'D',  'R',  0,    0,    2, 128,
        0,    0,   1,   224, 8,    2,    0,    0,    0};
    madrip_picture p;
    CHECK(madrip_picture_probe(png, sizeof(png), &p));
    CHECK(strcmp(p.mime, "image/png") == 0 && p.width == 640 &&
          p.height == 480 && p.depth == 24 && p.data == png &&
          p.size == sizeof(png));
    /* JPEG: SOI, an APP0 to skip, then SOF0: 8 bits, 300 high, 500 wide,
     * 3 components. */
    static const unsigned char jpeg[] = {0xFF, 0xD8, 0xFF, 0xE0, 0,  4,    'J',
                                         'F',  0xFF, 0xC0, 0,    11, 8,    1,
                                         44,   1,    244,  3,    1,  0x22, 0};
    CHECK(madrip_picture_probe(jpeg, sizeof(jpeg), &p));
    CHECK(strcmp(p.mime, "image/jpeg") == 0 && p.width == 500 &&
          p.height == 300 && p.depth == 24);
    /* Neither, or cut short. */
    static const unsigned char gif[] = "GIF89a";
    CHECK(!madrip_picture_probe(gif, sizeof(gif), &p));
    CHECK(!madrip_picture_probe(png, 20, &p));
    CHECK(!madrip_picture_probe(jpeg, 10, &p));
    CHECK(!madrip_picture_probe(NULL, 0, &p));
}

static const unsigned char *find_bytes(const unsigned char *hay, size_t n,
                                       const void *needle, size_t len);
static size_t id3_size(const unsigned char *p);

/* A picture given to an output is in what it writes, until NULL takes it
 * away; one without its data or type is refused. */
static void test_set_picture(madrip_tags *tags)
{
    madrip_error err;
    static const unsigned char png[33] = {
        0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n', 0, 0,
        0,    13,  'I', 'H', 'D',  'R',  0,    0,    2, 128,
        0,    0,   1,   224, 8,    2,    0,    0,    0};
    madrip_picture pic;
    CHECK(madrip_picture_probe(png, sizeof(png), &pic));
    madrip_output *out = NULL;
    CHECK_NEW(out, madrip_output_new(NULL, "flac", &err), err);
    if (!out)
        return;
    CHECK(madrip_output_set_picture(NULL, &pic, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_picture bad = pic;
    bad.mime = NULL;
    CHECK(madrip_output_set_picture(out, &bad, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    static int16_t silence[MADRIP_FRAMES_PER_SECTOR * 2];
    for (int with = 1; with >= 0; with--) {
        CHECK_OK(madrip_output_set_picture(out, with ? &pic : NULL, &err), err);
        char path[1024];
        path_of(path, sizeof(path), with ? "cover.flac" : "nocover.flac");
        const char *paths[] = {path};
        madrip_writer *w = NULL;
        CHECK_NEW(w,
                  madrip_writer_open(1, &out, paths, tags,
                                     MADRIP_FRAMES_PER_SECTOR, &err),
                  err);
        if (!w)
            continue;
        CHECK(madrip_writer_feed(w, silence, MADRIP_FRAMES_PER_SECTOR, NULL) ==
              MADRIP_OK);
        CHECK_OK(madrip_writer_finish(w, &err), err);
        long size = 0;
        unsigned char *d = read_file(path, &size);
        bool has = d && find_bytes(d, (size_t)size, "image/png", 9) &&
                   find_bytes(d, (size_t)size, png, sizeof(png));
        CHECK(d && has == (with == 1));
        free(d);
    }
    madrip_output_free(out);
}

static uint32_t le32_at(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

/* The WAV file @path: 44 bytes of header, then exactly @t's samples, its
 * RIFF size right, and after them chunks that run to its end.  Returns
 * the file, *@size its length, *@tail where the samples end. */
static unsigned char *check_wav(const char *path, const madrip_track *t,
                                long *size, long *tail)
{
    long audio = t->length * MADRIP_SECTOR_BYTES;
    unsigned char *d = read_file(path, size);
    CHECK(d && *size >= 44 + audio);
    if (!d || *size < 44 + audio)
        return d;
    CHECK(memcmp(d, "RIFF", 4) == 0 && le32_at(d + 4) == (uint32_t)(*size - 8));
    CHECK(memcmp(d + 36, "data", 4) == 0 && le32_at(d + 40) == (uint32_t)audio);
    CHECK(memcmp(d + 44, bin + (long)t->start * MADRIP_SECTOR_BYTES,
                 (size_t)audio) == 0);
    *tail = 44 + audio;
    long p = *tail;
    while (p + 8 <= *size)
        p += 8 + (long)le32_at(d + p + 4) + (long)(le32_at(d + p + 4) & 1);
    CHECK(p == *size);
    return d;
}

/* The chunk @id after the samples, or NULL; *@len its length. */
static const unsigned char *wav_chunk(const unsigned char *d, long size,
                                      long tail, const char *id, long *len)
{
    for (long p = tail; p + 8 <= size;) {
        long n = (long)le32_at(d + p + 4);
        if (memcmp(d + p, id, 4) == 0) {
            *len = n;
            return d + p + 8;
        }
        p += 8 + n + (n & 1);
    }
    return NULL;
}

/* WAV with tags=true: an INFO list and an ID3 chunk after the samples,
 * which stay as they were whatever the tags become. */
static void test_wav_tags(const madrip_track *t, madrip_tags *tags)
{
    madrip_error err;
    madrip_output *out = NULL;
    CHECK_NEW(out, madrip_output_new(NULL, "wav", &err), err);
    CHECK(madrip_output_set_option(out, "tags", "maybe", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_output_set_option(out, "tags", "true", &err), err);
    char path[1024];
    path_of(path, sizeof(path), "tagged.wav");
    const char *paths[] = {path};
    CHECK(madrip_tags_set(tags, "COMMENT", "short", NULL) == MADRIP_OK);
    CHECK(madrip_tags_set(tags, "ARTIST", "One", NULL) == MADRIP_OK);
    CHECK(madrip_tags_add(tags, "ARTIST", "Two", NULL) == MADRIP_OK);

    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    madrip_writer *w = NULL;
    CHECK_NEW(w, madrip_writer_open(1, &out, paths, tags, frames, &err), err);
    int16_t *samples = malloc((size_t)frames * 2 * sizeof(int16_t));
    long first = (long)t->start * MADRIP_FRAMES_PER_SECTOR * 2;
    for (long i = 0; samples && i < (long)frames * 2; i++)
        samples[i] = bin_sample(first + i);
    CHECK(samples && madrip_writer_feed(w, samples, (size_t)frames, NULL) == 0);
    free(samples);
    CHECK_OK(madrip_writer_finish(w, &err), err);

    long size = 0, tail = 0, len = 0;
    unsigned char *d = check_wav(path, t, &size, &tail);
    const unsigned char *c;
    c = d ? wav_chunk(d, size, tail, "LIST", &len) : NULL;
    CHECK(c != NULL); /* the INFO list */
    if (c) {
        CHECK(memcmp(c, "INFO", 4) == 0);
        CHECK(find_bytes(c, (size_t)len, "INAM\x06\0\0\0Caf\xc3\xa9\0", 14));
        CHECK(find_bytes(c, (size_t)len, "IART\x09\0\0\0One; Two\0", 17));
        CHECK(find_bytes(c, (size_t)len, "IPRT\x02\0\0\0\x32\0", 10));
    }
    c = d ? wav_chunk(d, size, tail, "id3 ", &len) : NULL;
    CHECK(c != NULL); /* the ID3 chunk */
    if (c) {
        CHECK(memcmp(c, "ID3\x04", 4) == 0 && id3_size(c) == (size_t)len);
        CHECK(find_bytes(c, (size_t)len, "short", 5));
    }
    free(d);

    /* Larger tags, with a chunk of someone else's after the samples: it
     * is kept, the tags replaced. */
    FILE *f = fopen(path, "r+b");
    CHECK(f && fseek(f, 0, SEEK_END) == 0);
    static const unsigned char other[] = "cue \x03\0\0\0abc\0";
    if (f) {
        CHECK(fwrite(other, 1, sizeof(other) - 1, f) == sizeof(other) - 1);
        fclose(f);
    }
    char *big = malloc(30001);
    memset(big, 'y', 30000);
    big[30000] = '\0';
    CHECK(madrip_tags_set(tags, "COMMENT", big, NULL) == MADRIP_OK);
    CHECK_OK(madrip_output_update_tags(out, path, tags, &err), err);
    long big_size = 0;
    d = check_wav(path, t, &big_size, &tail);
    CHECK(d && memcmp(d + tail, other, sizeof(other) - 1) == 0);
    CHECK(d && wav_chunk(d, big_size, tail, "id3 ", &len) &&
          find_bytes(d + tail, (size_t)(big_size - tail), big, 30000));
    free(d);
    free(big);

    /* Smaller again: the file shrinks to fit. */
    CHECK(madrip_tags_set(tags, "COMMENT", "short", NULL) == MADRIP_OK);
    CHECK_OK(madrip_output_update_tags(out, path, tags, &err), err);
    long small = 0;
    d = check_wav(path, t, &small, &tail);
    CHECK(small < big_size - 30000);
    CHECK(d && memcmp(d + tail, other, sizeof(other) - 1) == 0);
    CHECK(d && wav_chunk(d, small, tail, "LIST", &len) &&
          wav_chunk(d, small, tail, "id3 ", &len));
    free(d);

    /* Not a WAV file: refused, left alone. */
    path_of(path, sizeof(path), "not.wav");
    f = fopen(path, "wb");
    CHECK(f && fwrite("RIFF\0\0\0\0AVI ", 1, 12, f) == 12);
    if (f)
        fclose(f);
    CHECK(madrip_output_update_tags(out, path, tags, &err) == MADRIP_ERR_PARSE);
    madrip_tags_set(tags, "COMMENT", NULL, NULL);
    madrip_tags_set(tags, "ARTIST", NULL, NULL);
    madrip_output_free(out);
}

static void test_encoders(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;

    /* The registry. */
    CHECK(madrip_encoder_find(NULL, "flac") &&
          madrip_encoder_find(NULL, "flac")->tags);
    CHECK(madrip_encoder_find(NULL, "wav") &&
          madrip_encoder_find(NULL, "wav")->tags);
    CHECK(madrip_encoder_find(NULL, "pcm") != NULL);
    CHECK(madrip_encoder_find(NULL, "mp9") == NULL);
    size_t n = 0;
    for (; madrip_encoder_get(NULL, n); n++)
        CHECK(madrip_encoder_get(NULL, n)->size == sizeof(madrip_encoder_info));
    CHECK(n == 8); /* flac, opus, mp3, alac, wavpack, wav, aiff, pcm */
    const madrip_encoder_info *alac = madrip_encoder_find(NULL, "alac");
    CHECK(alac && alac->lossless && strcmp(alac->extension, "m4a") == 0);
    CHECK(alac && alac->available); /* madrip's own, on every system */
    CHECK(madrip_encoder_find(NULL, "opus") &&
          madrip_encoder_find(NULL, "opus")->tags);
    for (size_t i = 0; i < n; i++)
        if (!madrip_encoder_get(NULL, i)->available) {
            madrip_output *missing = NULL;
            CHECK(!(missing = madrip_output_new(
                        NULL, madrip_encoder_get(NULL, i)->name, &err)) &&
                  err.status == MADRIP_ERR_UNSUPPORTED);
            CHECK(missing == NULL);
        }

    madrip_output *out[3], *bad;
    CHECK_NEW(out[0], madrip_output_new(NULL, "flac", &err), err);
    CHECK_NEW(out[1], madrip_output_new(NULL, "wav", &err), err);
    CHECK_NEW(out[2], madrip_output_new(NULL, "pcm", &err), err);
    CHECK(!(bad = madrip_output_new(NULL, "mp9", &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_output_set_option(out[0], "compression-level", "9", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_output_set_option(out[0], "nope", "1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_output_set_option(out[1], "nope", "1", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_output_set_option(out[0], "compression-level", "5", &err),
             err);

    /* Track 2 to all three at once, with the analysers alongside. */
    const madrip_track *t = madrip_toc_track(toc, 2);
    char flac[1024], wav[1024], pcm[1024];
    path_of(flac, sizeof(flac), "t2.flac");
    path_of(wav, sizeof(wav), "t2.wav");
    path_of(pcm, sizeof(pcm), "t2.pcm");
    const char *paths[] = {flac, wav, pcm};

    madrip_tags *tags = madrip_tags_new(NULL);
    CHECK(madrip_tags_set(tags, "TITLE", "Caf\xc3\xa9", NULL) == MADRIP_OK);
    CHECK(madrip_tags_set(tags, "TRACKNUMBER", "2", NULL) == MADRIP_OK);

    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    madrip_writer *w = NULL;
    CHECK_NEW(w, madrip_writer_open(3, out, paths, tags, frames, &err), err);
    struct written both = {w, 0};
    madrip_read_options o;
    madrip_read_options_init(&o);
    o.sink = write_and_count;
    o.sink_data = &both;
    CHECK_OK(madrip_read_track(drive, toc, 2, &o, NULL, &err), err);
    CHECK_OK(madrip_writer_finish(w, &err), err);
    CHECK(both.counted == frames);

    check_flac_audio(flac, t->start, t->length);
    CHECK(tag_is(flac, "TITLE", "Caf\xc3\xa9"));
    CHECK(tag_is(flac, "TRACKNUMBER", "2"));

    long size;
    unsigned char *data = read_file(pcm, &size);
    CHECK(data && size == t->length * MADRIP_SECTOR_BYTES &&
          memcmp(data, bin + (long)t->start * MADRIP_SECTOR_BYTES,
                 (size_t)size) == 0);
    free(data);
    data = read_file(wav, &size);
    CHECK(data && size == 44 + t->length * MADRIP_SECTOR_BYTES &&
          memcmp(data, "RIFF", 4) == 0 &&
          memcmp(data + 44, bin + (long)t->start * MADRIP_SECTOR_BYTES,
                 (size_t)(size - 44)) == 0);
    free(data);

    /* Tags rewritten in the padding... */
    CHECK(madrip_tags_set(tags, "REPLAYGAIN_TRACK_GAIN", "-1.23 dB", NULL) ==
          MADRIP_OK);
    CHECK_OK(madrip_output_update_tags(out[0], flac, tags, &err), err);
    CHECK(tag_is(flac, "REPLAYGAIN_TRACK_GAIN", "-1.23 dB"));
    CHECK(tag_is(flac, "TITLE", "Caf\xc3\xa9"));
    /* ...and past it, which rewrites the file. */
    char *big = malloc(20001);
    memset(big, 'x', 20000);
    big[20000] = '\0';
    CHECK(madrip_tags_set(tags, "COMMENT", big, NULL) == MADRIP_OK);
    bystander(flac, true);
    CHECK_OK(madrip_output_update_tags(out[0], flac, tags, &err), err);
    bystander(flac, false);
    CHECK(tag_is(flac, "COMMENT", big));
    CHECK(tag_is(flac, "REPLAYGAIN_TRACK_GAIN", "-1.23 dB"));
    check_flac_audio(flac, t->start, t->length);
    free(big);
    /* WAV without tags=true leaves the file as it was. */
    CHECK_OK(madrip_output_update_tags(out[1], wav, tags, &err), err);
    data = read_file(wav, &size);
    CHECK(data && size == 44 + t->length * MADRIP_SECTOR_BYTES);
    free(data);

    test_wav_tags(t, tags);
    test_set_picture(tags);

    /* Aborting removes every file. */
    path_of(flac, sizeof(flac), "aborted.flac");
    path_of(wav, sizeof(wav), "aborted.wav");
    CHECK_NEW(w, madrip_writer_open(2, out, paths, NULL, 0, &err), err);
    int16_t silence[2 * MADRIP_FRAMES_PER_SECTOR] = {0};
    CHECK(madrip_writer_feed(w, silence, MADRIP_FRAMES_PER_SECTOR, NULL) == 0);
    madrip_writer_abort(w);
    CHECK(read_file(flac, &size) == NULL);
    CHECK(read_file(wav, &size) == NULL);

    /* Errors. */
    const char *two_stdout[] = {"-", "-"};
    CHECK(!(w = madrip_writer_open(2, out, two_stdout, NULL, 0, &err)) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);
    char missing[1024];
    path_of(missing, sizeof(missing), "no/such/dir/x.flac");
    const char *missing_path[] = {missing};
    CHECK(!(w = madrip_writer_open(1, out, missing_path, NULL, 0, &err)) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK(w == NULL);
#ifdef __linux__
    /* A disk that is full.  Not as root: a failed file is removed. */
    if (geteuid() != 0) {
        const char *full[] = {"/dev/full"};
        CHECK_NEW(w, madrip_writer_open(1, &out[1], full, NULL, 0, &err), err);
        int16_t sector[2 * MADRIP_FRAMES_PER_SECTOR] = {0};
        bool stopped = false;
        madrip_status st = MADRIP_OK;
        for (int i = 0; w && i < 100 && !stopped; i++)
            stopped =
                (st = madrip_writer_feed(w, sector, MADRIP_FRAMES_PER_SECTOR,
                                         &err)) != MADRIP_OK;
        if (!stopped)
            st = madrip_writer_finish(w, &err);
        CHECK(st == MADRIP_ERR_WRITE && err.status == MADRIP_ERR_WRITE);
        if (stopped)
            madrip_writer_abort(w);
        w = NULL;
    }
#endif

    madrip_tags_free(tags);
    for (int i = 0; i < 3; i++)
        madrip_output_free(out[i]);
}

/* --------------------------------------------------------------------- */

/* The checksums, worked out directly from the .bin. */
static void reference_checksums(const madrip_track *t, bool first, bool last,
                                madrip_checksums *out)
{
    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    uint64_t from = first ? 2940 : 1, to = last ? frames - 2940 : frames;
    uint32_t v1 = 0, high = 0;
    const unsigned char *p = bin + (long)t->start * MADRIP_SECTOR_BYTES;
    for (uint64_t i = 1; i <= frames; i++, p += 4) {
        uint32_t word = (uint32_t)p[0] | (uint32_t)p[1] << 8 |
                        (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        if (i >= from && i <= to) {
            uint64_t product = (uint64_t)word * i;
            v1 += (uint32_t)product;
            high += (uint32_t)(product >> 32);
        }
    }
    out->accuraterip_v1 = v1;
    out->accuraterip_v2 = v1 + high;

    uint32_t crc = 0xFFFFFFFFu;
    p = bin + (long)t->start * MADRIP_SECTOR_BYTES;
    for (uint64_t i = 0; i < frames * 4; i++) {
        crc ^= p[i];
        for (int k = 0; k < 8; k++)
            crc = crc & 1 ? 0xEDB88320u ^ (crc >> 1) : crc >> 1;
    }
    out->crc32 = crc ^ 0xFFFFFFFFu;
}

static void test_checksums(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    for (int n = 1; n <= 3; n++) {
        const madrip_track *t = madrip_toc_track(toc, n);
        madrip_checksum *c =
            new_checksum(NULL, (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR,
                         n == 1, n == 3);
        madrip_read_options o;
        madrip_read_options_init(&o);
        o.sink = madrip_checksum_sink;
        o.sink_data = c;
        CHECK_OK(madrip_read_track(drive, toc, n, &o, NULL, &err), err);
        madrip_checksums got, want;
        madrip_checksum_result(c, &got);
        madrip_checksum_free(c);
        reference_checksums(t, n == 1, n == 3, &want);
        CHECK(got.accuraterip_v1 == want.accuraterip_v1);
        CHECK(got.accuraterip_v2 == want.accuraterip_v2);
        CHECK(got.crc32 == want.crc32);
    }

    /* A closed form: every frame the word 3, for 10 sectors.  v1 is
     * 3 * (1 + ... + n) with no high part, and the first track leaves out
     * the frames before 2940. */
    enum { N = 10 * MADRIP_FRAMES_PER_SECTOR };
    static int16_t frames[2 * N];
    for (int i = 0; i < N; i++) {
        frames[2 * i] = 3;
        frames[2 * i + 1] = 0;
    }
    madrip_checksum *c = NULL;
    madrip_checksums s;
    c = new_checksum(c, N, false, false);
    madrip_checksum_feed(c, frames, 1000, NULL); /* in uneven pieces */
    madrip_checksum_feed(c, frames + 2000, N - 1000, NULL);
    madrip_checksum_result(c, &s);
    CHECK(s.accuraterip_v1 == (uint32_t)(3ull * N * (N + 1) / 2));
    CHECK(s.accuraterip_v2 == s.accuraterip_v1);
    c = new_checksum(c, N, true, false);
    madrip_checksum_feed(c, frames, N, NULL);
    madrip_checksum_result(c, &s);
    CHECK(s.accuraterip_v1 ==
          (uint32_t)(3ull * (N * (N + 1ull) / 2 - 2939ull * 2940 / 2)));

    /* The CRC32 of a known string, "12345678": 9AE0DAAF. */
    c = new_checksum(c, 0, false, false);
    static const unsigned char digits[] = "12345678";
    int16_t pair[4];
    for (int i = 0; i < 4; i++)
        pair[i] = (int16_t)(uint16_t)(digits[2 * i] | digits[2 * i + 1] << 8);
    madrip_checksum_feed(c, pair, 2, NULL);
    madrip_checksum_result(c, &s);
    CHECK(s.crc32 == 0x9AE0DAAFu);
    CHECK(!s.silent);

    /* Digital silence: every sample 0. */
    memset(frames, 0, sizeof(frames));
    c = new_checksum(c, N, false, false);
    madrip_checksum_feed(c, frames, N, NULL);
    madrip_checksum_result(c, &s);
    CHECK(s.silent);
    CHECK(s.accuraterip_v1 == 0 && s.accuraterip_v2 == 0);
    /* Sound only where AccurateRip does not look, at the start of the
     * first track: its checksums are 0, but it is not silence. */
    frames[2 * 100 + 1] = -1;
    c = new_checksum(c, N, true, false);
    madrip_checksum_feed(c, frames, N, NULL);
    madrip_checksum_result(c, &s);
    CHECK(s.accuraterip_v1 == 0 && s.accuraterip_v2 == 0);
    CHECK(!s.silent);
    /* One sample in the last frame. */
    frames[2 * 100 + 1] = 0;
    frames[2 * (N - 1)] = 1;
    c = new_checksum(c, N, false, false);
    madrip_checksum_feed(c, frames, N, NULL);
    madrip_checksum_result(c, &s);
    CHECK(!s.silent);
    /* No audio at all is not called silence. */
    c = new_checksum(c, 0, false, false);
    madrip_checksum_result(c, &s);
    CHECK(!s.silent);
    madrip_checksum_free(c);
}

/* --------------------------------------------------------------------- */

/* @seconds of a 997 Hz sine, @dbfs peak, in both channels. */
static void feed_sine(madrip_replaygain *rg, double dbfs, int seconds)
{
    const double amp = 32767.0 * pow(10.0, dbfs / 20.0);
    int16_t buf[2 * 4410];
    long n = 0;
    for (int block = 0; block < seconds * 10; block++) {
        for (int i = 0; i < 4410; i++, n++) {
            double v = amp * sin(2 * 3.14159265358979323846 * 997.0 *
                                 (double)n / 44100.0);
            buf[2 * i] = buf[2 * i + 1] = (int16_t)lround(v);
        }
        CHECK(madrip_replaygain_feed(rg, buf, 4410, NULL) == 0);
    }
}

static void test_replaygain(void)
{
    madrip_error err;
    madrip_replaygain *rg;
    CHECK_NEW(rg, madrip_replaygain_new(&err), err);
    madrip_gain a, b, silent, album;

    /* EBU Tech 3341, test cases 1 and 2: a stereo 1 kHz sine at -23 and
     * -33 dBFS measures -23.0 and -33.0 LUFS, within 0.1 LU. */
    CHECK_OK(madrip_replaygain_start_track(rg, &err), err);
    feed_sine(rg, -23.0, 20);
    CHECK_OK(madrip_replaygain_end_track(rg, &a, &err), err);
    CHECK(a.valid);
    CHECK(NEAR(a.loudness, -23.0, 0.1));
    CHECK(NEAR(a.gain, 5.0, 0.1));
    CHECK(NEAR(a.peak, pow(10.0, -23.0 / 20.0), 1e-3));
    CHECK(a.true_peak >= a.peak - 1e-6 && a.true_peak < a.peak * 1.01);

    CHECK_OK(madrip_replaygain_start_track(rg, &err), err);
    feed_sine(rg, -33.0, 20);
    CHECK_OK(madrip_replaygain_end_track(rg, &b, &err), err);
    CHECK(NEAR(b.loudness, -33.0, 0.1));

    /* Silence has no loudness. */
    CHECK_OK(madrip_replaygain_start_track(rg, &err), err);
    int16_t zero[2 * 4410] = {0};
    for (int i = 0; i < 50; i++)
        madrip_replaygain_feed(rg, zero, 4410, NULL);
    CHECK_OK(madrip_replaygain_end_track(rg, &silent, &err), err);
    CHECK(!silent.valid);

    /* The album: both tones, gated together.  Their mean energy is
     * -23 + 10 log10(1.1 / 2) = -25.60 LUFS; the relative gate, 10 LU below,
     * keeps both, and the silent blocks fall under the absolute gate. */
    CHECK_OK(madrip_replaygain_album(rg, &album, &err), err);
    CHECK(album.valid);
    CHECK(NEAR(album.loudness, -23.0 + 10 * log10(1.1 / 2), 0.1));
    CHECK(NEAR(album.peak, a.peak, 1e-12)); /* the same sample's */

    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_gain g = {true, -20.0, 2.0, 0.5, 0.75};
    CHECK_OK(madrip_gain_to_tags(&g, false, true, tags, &err), err);
    CHECK(strcmp(madrip_tags_get(tags, "REPLAYGAIN_TRACK_GAIN"), "2.00 dB") ==
          0);
    CHECK(strcmp(madrip_tags_get(tags, "REPLAYGAIN_TRACK_PEAK"), "0.750000") ==
          0);
    CHECK_OK(madrip_gain_to_tags(&g, true, false, tags, &err), err);
    CHECK(strcmp(madrip_tags_get(tags, "REPLAYGAIN_ALBUM_PEAK"), "0.500000") ==
          0);
    /* A '.' even where the program's locale writes numbers with ',', as
     * a Qt program's may: tags are read everywhere. */
    static const char *const commas[] = {"de_DE.UTF-8", "de_DE.utf8",
                                         "fr_FR.UTF-8", "el_GR.UTF-8",
                                         "German_Germany.1252"};
    const char *comma = NULL;
    for (size_t i = 0; !comma && i < sizeof(commas) / sizeof(*commas); i++)
        if (setlocale(LC_NUMERIC, commas[i])) {
            char probe[16];
            snprintf(probe, sizeof(probe), "%.1f", 0.5);
            comma = strchr(probe, ',') ? commas[i] : NULL;
        }
    if (comma) {
        madrip_gain h = {true, -20.0, -6.2, 0.98, 0.99};
        CHECK_OK(madrip_gain_to_tags(&h, false, true, tags, &err), err);
        CHECK(strcmp(madrip_tags_get(tags, "REPLAYGAIN_TRACK_GAIN"),
                     "-6.20 dB") == 0);
        CHECK(strcmp(madrip_tags_get(tags, "REPLAYGAIN_TRACK_PEAK"),
                     "0.990000") == 0);
        setlocale(LC_NUMERIC, "C");
    } else {
        printf("no locale with a decimal comma: that check skipped\n");
    }

    g.valid = false;
    CHECK_OK(madrip_gain_to_tags(&g, false, true, tags, &err), err);
    CHECK(madrip_tags_get(tags, "REPLAYGAIN_TRACK_GAIN") == NULL);
    madrip_tags_free(tags);

    madrip_replaygain_free(rg);
}

/* --------------------------------------------------------------------- */

/* @needle in @hay[0..n), or NULL. */
static const unsigned char *find_bytes(const unsigned char *hay, size_t n,
                                       const void *needle, size_t len)
{
    for (size_t i = 0; len <= n && i <= n - len; i++)
        if (memcmp(hay + i, needle, len) == 0)
            return hay + i;
    return NULL;
}

static size_t id3_size(const unsigned char *p)
{
    return 10 +
           ((size_t)p[6] << 21 | (size_t)p[7] << 14 | (size_t)p[8] << 7 | p[9]);
}

static void test_mp3(madrip_drive *drive, const madrip_toc *toc)
{
    madrip_error err;
    madrip_output *mp3 = NULL;
    const madrip_encoder_info *info = madrip_encoder_find(NULL, "mp3");
    CHECK(info != NULL);
    if (!info)
        return;
    if (!info->available) {
        /* Left out of this build: asking for it says so. */
        CHECK(!(mp3 = madrip_output_new(NULL, "mp3", &err)) &&
              err.status == MADRIP_ERR_UNSUPPORTED);
        CHECK(strstr(err.message, "built without LAME") != NULL);
        return;
    }
    CHECK_NEW(mp3, madrip_output_new(NULL, "mp3", &err), err);
    CHECK(madrip_output_set_option(mp3, "vbr-quality", "10", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_output_set_option(mp3, "bitrate", "100", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_output_set_option(mp3, "mode", "abr", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);

    /* VBR by default; CBR by a bitrate alone (as before there was a
     * mode); VBR by mode=vbr, the bitrate given notwithstanding; CBR by
     * mode=cbr. */
    for (int c = 0; c <= 3; c++) {
        static const char *const names[] = {
            "t2-vbr.mp3", "t2-cbr.mp3", "t2-mode-vbr.mp3", "t2-mode-cbr.mp3"};
        bool cbr = c == 1 || c == 3;
        if (c == 1)
            CHECK_OK(madrip_output_set_option(mp3, "bitrate", "320", &err),
                     err);
        if (c == 2)
            CHECK_OK(madrip_output_set_option(mp3, "mode", "vbr", &err), err);
        if (c == 3)
            CHECK_OK(madrip_output_set_option(mp3, "mode", "CBR", &err), err);
        char path[1024];
        path_of(path, sizeof(path), names[c]);
        const char *paths[] = {path};
        madrip_tags *tags = madrip_tags_new(NULL);
        CHECK(madrip_tags_set(tags, "TITLE", "Caf\xc3\xa9", NULL) == MADRIP_OK);
        CHECK(madrip_tags_set(tags, "TRACKNUMBER", "2", NULL) == MADRIP_OK);
        CHECK(madrip_tags_set(tags, "TRACKTOTAL", "3", NULL) == MADRIP_OK);
        CHECK(madrip_tags_add(tags, "ARTISTS", "A", NULL) == MADRIP_OK);
        CHECK(madrip_tags_add(tags, "ARTISTS", "B", NULL) == MADRIP_OK);

        const madrip_track *t = madrip_toc_track(toc, 2);
        madrip_writer *w = NULL;
        madrip_output *outs[] = {mp3};
        CHECK_NEW(w,
                  madrip_writer_open(1, outs, paths, tags,
                                     (uint64_t)t->length * 588, &err),
                  err);
        madrip_read_options o;
        madrip_read_options_init(&o);
        o.sink = madrip_writer_sink;
        o.sink_data = w;
        CHECK_OK(madrip_read_track(drive, toc, 2, &o, NULL, &err), err);
        CHECK_OK(madrip_writer_finish(w, &err), err);

        long size;
        unsigned char *data = read_file(path, &size);
        CHECK(data && size > 10000);
        if (!data)
            continue;
        CHECK(memcmp(data, "ID3\x04\x00", 5) == 0);
        size_t tag = id3_size(data);
        CHECK(tag > 4096 && tag < (size_t)size); /* the padding */
        /* The tag's frames: UTF-8 text, several values NUL-separated. */
        CHECK(find_bytes(data, tag, "TIT2", 4) && find_bytes(data, tag,
                                                             "\x03"
                                                             "Caf\xc3\xa9",
                                                             6));
        CHECK(find_bytes(data, tag,
                         "\x03"
                         "2/3",
                         4));
        CHECK(find_bytes(data, tag,
                         "\x03"
                         "ARTISTS\0A\0B",
                         12));
        /* Then MPEG frames, the first LAME's Info (CBR) or Xing (VBR). */
        CHECK(data[tag] == 0xFF && (data[tag + 1] & 0xE0) == 0xE0);
        CHECK(find_bytes(data + tag, 200, cbr ? "Info" : "Xing", 4) != NULL);
        CHECK(find_bytes(data + tag, 400, "LAME", 4) != NULL);
        unsigned char *audio = malloc((size_t)size - tag);
        memcpy(audio, data + tag, (size_t)size - tag);
        size_t audio_size = (size_t)size - tag;
        free(data);

        /* Tags added later go in the padding: the file keeps its size and
         * its audio. */
        CHECK(madrip_tags_set(tags, "REPLAYGAIN_TRACK_GAIN", "-1.23 dB",
                              NULL) == MADRIP_OK);
        CHECK_OK(madrip_output_update_tags(mp3, path, tags, &err), err);
        data = read_file(path, &size);
        CHECK(data && (size_t)size == tag + audio_size &&
              id3_size(data) == tag);
        CHECK(data && memcmp(data + tag, audio, audio_size) == 0);
        CHECK(data &&
              find_bytes(data, tag, "REPLAYGAIN_TRACK_GAIN\0-1.23 dB", 30));
        free(data);

        /* Past the padding, the file is rewritten, the audio the same. */
        char *big = malloc(20001);
        memset(big, 'x', 20000);
        big[20000] = '\0';
        CHECK(madrip_tags_set(tags, "COMMENT", big, NULL) == MADRIP_OK);
        bystander(path, true);
        CHECK_OK(madrip_output_update_tags(mp3, path, tags, &err), err);
        bystander(path, false);
        data = read_file(path, &size);
        size_t tag2 = data ? id3_size(data) : 0;
        CHECK(tag2 > tag + 20000);
        CHECK(data && (size_t)size == tag2 + audio_size &&
              memcmp(data + tag2, audio, audio_size) == 0);
        CHECK(data && find_bytes(data, tag2, "COMM", 4) &&
              find_bytes(data, tag2, "-1.23 dB", 8));
        free(data);
        free(big);
        free(audio);
        madrip_tags_free(tags);
    }
    madrip_output_free(mp3);
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "usage: test_encode DISC.cue DISC.bin WORKDIR\n");
        return 2;
    }
    work = argv[3];
    if (make_dir(work) != 0 && errno != EEXIST) {
        perror(work);
        return 1;
    }
    if (!(bin = read_file(argv[2], &bin_size))) {
        perror(argv[2]);
        return 1;
    }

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

    test_tags();
    test_picture_probe();
    test_deemphasis();
    test_encoders(drive, &toc);
    test_mp3(drive, &toc);
    test_checksums(drive, &toc);
    test_replaygain();

    madrip_drive_close(drive);
    free(bin);
    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
