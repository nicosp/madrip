/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Raw PCM, WAV and AIFF: the samples as on the disc, 16-bit stereo, raw
 * and WAV little-endian, WAV with a 44-byte RIFF header in front; AIFF
 * big-endian, with a 54-byte header, and always its tags after the
 * samples, an "ID3 " chunk, as iTunes, Picard and foobar2000 have them.  With
 * tags=true, a WAV has its tags after the samples, as dBpoweramp writes them: a
 * RIFF INFO list of the few fields it has, then an "id3 " chunk, a whole
 * ID3v2.4 tag (foobar2000, FFmpeg and Picard read it).  The samples stay where
 * they always are, 44 bytes in, and new tags rewrite only what follows
 * them.
 */

#include <stdlib.h>
#include <string.h>

#include "bytes.h"
#include "encoder.h"
#include "id3.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>

#define CHUNK_FRAMES MADRIP_FRAMES_PER_SECTOR
#define CHUNK_SAMPLES (CHUNK_FRAMES * MADRIP_CHANNELS)

typedef struct wav_settings {
    bool tags;
} wav_settings;

static void wav_init(void *settings)
{
    wav_settings *s = settings;
    s->tags = false;
}

static madrip_status wav_set_option(void *settings, const char *name,
                                    const char *value, madrip_error *err)
{
    wav_settings *s = settings;
    if (strcmp(name, "tags") == 0) {
        if (madrip_parse_bool(value, &s->tags))
            return MADRIP_OK;
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_BOOL,
            N_("%s: %s is true or false, not \"%s\""), "wav", "tags", value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "wav", name);
}

enum container { RAW, WAV, AIFF };

typedef struct pcm_stream {
    FILE *file;
    enum container kind;
    uint64_t frames_expected;
    uint64_t frames_written;
    unsigned char *tail; /* the tag chunks, after the samples */
    size_t tail_size;
    unsigned char buf[CHUNK_SAMPLES * 2];
} pcm_stream;

static void put_le16(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void put_le32(unsigned char *p, uint32_t v)
{
    put_le16(p, v);
    put_le16(p + 2, v >> 16);
}

static uint32_t get_le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

/* The largest data a 32-bit RIFF size can describe. */
#define WAV_MAX_BYTES (UINT32_MAX - 36)

/* The header of @frames of samples, with @tail bytes of chunks after
 * them. */
static bool write_wav_header(FILE *f, uint64_t frames, size_t tail)
{
    uint64_t bytes = frames * MADRIP_CHANNELS * 2;
    uint32_t data = bytes > WAV_MAX_BYTES ? WAV_MAX_BYTES : (uint32_t)bytes;
    uint64_t riff = 36 + (uint64_t)data + tail;
    const uint32_t block = MADRIP_CHANNELS * MADRIP_BITS_PER_SAMPLE / 8;
    unsigned char h[44];
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, riff > UINT32_MAX ? UINT32_MAX : (uint32_t)riff);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    put_le16(h + 20, 1); /* PCM */
    put_le16(h + 22, MADRIP_CHANNELS);
    put_le32(h + 24, MADRIP_SAMPLE_RATE);
    put_le32(h + 28, MADRIP_SAMPLE_RATE * block);
    put_le16(h + 32, block);
    put_le16(h + 34, MADRIP_BITS_PER_SAMPLE);
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data);
    return fwrite(h, sizeof(h), 1, f) == 1;
}

static void put_be16(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

static void put_be32(unsigned char *p, uint32_t v)
{
    put_be16(p, v >> 16);
    put_be16(p + 2, v);
}

static uint32_t get_be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           (uint32_t)p[3];
}

/* The bytes before an AIFF file's samples. */
#define AIFF_HEADER 54
/* The largest data a 32-bit FORM size can describe. */
#define AIFF_MAX_BYTES (UINT32_MAX - (AIFF_HEADER - 8))

/* An AIFF header (FORM, COMM, SSND's own) of @frames of samples, with
 * @tail bytes of chunks after them. */
static bool write_aiff_header(FILE *f, uint64_t frames, size_t tail)
{
    uint64_t bytes = frames * MADRIP_CHANNELS * 2;
    uint32_t data = bytes > AIFF_MAX_BYTES ? AIFF_MAX_BYTES : (uint32_t)bytes;
    uint64_t form = AIFF_HEADER - 8 + (uint64_t)data + tail;
    unsigned char h[AIFF_HEADER];
    memcpy(h, "FORM", 4);
    put_be32(h + 4, form > UINT32_MAX ? UINT32_MAX : (uint32_t)form);
    memcpy(h + 8, "AIFFCOMM", 8);
    put_be32(h + 16, 18);
    put_be16(h + 20, MADRIP_CHANNELS);
    put_be32(h + 22, data / 4);
    put_be16(h + 26, MADRIP_BITS_PER_SAMPLE);
    /* 44100 as an 80-bit IEEE 754 extended number. */
    static const unsigned char rate[10] = {0x40, 0x0e, 0xac, 0x44, 0,
                                           0,    0,    0,    0,    0};
    memcpy(h + 28, rate, 10);
    memcpy(h + 38, "SSND", 4);
    put_be32(h + 42, 8 + data);
    put_be32(h + 46, 0); /* offset */
    put_be32(h + 50, 0); /* block size */
    return fwrite(h, sizeof(h), 1, f) == 1;
}

static bool write_header(const pcm_stream *s, uint64_t frames)
{
    return s->kind == AIFF ? write_aiff_header(s->file, frames, s->tail_size)
                           : write_wav_header(s->file, frames, s->tail_size);
}

/* --------------------------------------------------------------------- */
/* The tag chunks                                                        */

/* RIFF INFO's fields, the ones Picard writes for its tag names. */
static const struct {
    const char id[5];
    const char *key;
} info_fields[] = {
    {"INAM", "TITLE"},       {"IART", "ARTIST"},    {"IPRD", "ALBUM"},
    {"IPRT", "TRACKNUMBER"}, {"ICRD", "DATE"},      {"IGNR", "GENRE"},
    {"ICMT", "COMMENT"},     {"ICOP", "COPYRIGHT"}, {"IENG", "ENGINEER"},
};

/* A chunk's header: its ID and a size end_chunk fills in. */
static size_t begin_chunk(madrip_bytes *b, const char *id)
{
    size_t at = b->len;
    madrip_bytes_put(b, id, 4);
    madrip_bytes_put(b, "\0\0\0\0", 4);
    return at;
}

/* Fill in the size (AIFF's big-endian); pad the chunk to an even length,
 * as RIFF's and AIFF's are. */
static void end_chunk_in(madrip_bytes *b, size_t at, bool big)
{
    if (b->failed)
        return;
    size_t n = b->len - at - 8;
    if (n > UINT32_MAX) {
        b->failed = true;
        return;
    }
    if (big)
        put_be32(b->data + at + 4, (uint32_t)n);
    else
        put_le32(b->data + at + 4, (uint32_t)n);
    if (n & 1)
        madrip_bytes_put(b, "", 1);
}

static void end_chunk(madrip_bytes *b, size_t at)
{
    end_chunk_in(b, at, false);
}

/* Every value of @key, joined with "; ", ending in a NUL; false if it has
 * none. */
static bool put_info_value(madrip_bytes *b, const madrip_tags *tags,
                           const char *key)
{
    const char *k, *v;
    bool any = false;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++) {
        if (strcmp(k, key) != 0 || !*v)
            continue;
        if (any)
            madrip_bytes_put(b, "; ", 2);
        madrip_bytes_put(b, v, strlen(v));
        any = true;
    }
    if (any)
        madrip_bytes_put(b, "", 1);
    return any;
}

static void put_info(madrip_bytes *b, const madrip_tags *tags)
{
    size_t list = begin_chunk(b, "LIST");
    madrip_bytes_put(b, "INFO", 4);
    bool any = false;
    for (size_t i = 0; i < sizeof(info_fields) / sizeof(info_fields[0]); i++) {
        if (!madrip_tags_get(tags, info_fields[i].key))
            continue;
        size_t at = begin_chunk(b, info_fields[i].id);
        if (put_info_value(b, tags, info_fields[i].key)) {
            end_chunk(b, at);
            any = true;
        } else if (!b->failed) {
            b->len = at; /* only empty values */
        }
    }
    if (any)
        end_chunk(b, list);
    else if (!b->failed)
        b->len = list;
}

/* Add the INFO list (a WAV's) and the ID3 chunk of @tags and @picture to
 * @b; false when out of memory. */
static bool put_tags(madrip_bytes *b, enum container kind,
                     const madrip_tags *tags, const madrip_picture *picture)
{
    if (tags && kind == WAV)
        put_info(b, tags);
    madrip_tags *none = tags ? NULL : madrip_tags_new(NULL);
    if (!tags && !none)
        return false;
    size_t n;
    unsigned char *id3 = madrip_id3_build(tags ? tags : none, picture, 0, &n);
    madrip_tags_free(none);
    if (!id3)
        return false;
    size_t at = begin_chunk(b, kind == AIFF ? "ID3 " : "id3 ");
    madrip_bytes_put(b, id3, n);
    end_chunk_in(b, at, kind == AIFF);
    free(id3);
    return !b->failed;
}

/* --------------------------------------------------------------------- */

static madrip_status open_common(pcm_stream *s, FILE *file, uint64_t frames,
                                 enum container kind, madrip_error *err)
{
    s->file = file;
    s->kind = kind;
    s->frames_expected = frames;
    if (kind != RAW && !write_header(s, frames))
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"),
                           kind == AIFF ? "aiff" : "wav");
    return MADRIP_OK;
}

static madrip_status pcm_open(void *stream, const void *settings, FILE *file,
                              const madrip_tags *tags,
                              const madrip_picture *picture, uint64_t frames,
                              madrip_error *err)
{
    (void)settings;
    (void)tags;
    (void)picture;
    return open_common(stream, file, frames, RAW, err);
}

static madrip_status wav_open(void *stream, const void *settings, FILE *file,
                              const madrip_tags *tags,
                              const madrip_picture *picture, uint64_t frames,
                              madrip_error *err)
{
    pcm_stream *s = stream;
    const wav_settings *cfg = settings;
    if (cfg->tags) {
        madrip_bytes b = {0};
        if (!put_tags(&b, WAV, tags, picture)) {
            free(b.data);
            return madrip_fail_memory(err);
        }
        s->tail = b.data;
        s->tail_size = b.len;
    }
    return open_common(stream, file, frames, WAV, err);
}

static madrip_status aiff_open(void *stream, const void *settings, FILE *file,
                               const madrip_tags *tags,
                               const madrip_picture *picture, uint64_t frames,
                               madrip_error *err)
{
    (void)settings;
    pcm_stream *s = stream;
    madrip_bytes b = {0};
    if (!put_tags(&b, AIFF, tags, picture)) {
        free(b.data);
        return madrip_fail_memory(err);
    }
    s->tail = b.data;
    s->tail_size = b.len;
    return open_common(stream, file, frames, AIFF, err);
}

static madrip_status pcm_write(void *stream, const int16_t *samples,
                               size_t frames, madrip_error *err)
{
    pcm_stream *s = stream;
    while (frames) {
        size_t n = frames < CHUNK_FRAMES ? frames : CHUNK_FRAMES;
        if (s->kind == AIFF) {
            for (size_t i = 0; i < n * MADRIP_CHANNELS; i++)
                put_be16(s->buf + 2 * i, (uint16_t)samples[i]);
        } else {
            madrip_samples_to_le(samples, n * MADRIP_CHANNELS, s->buf);
        }
        if (fwrite(s->buf, 4, n, s->file) != n)
            return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                               N_("%s: cannot write"),
                               s->kind == AIFF ? "aiff" : "wav");
        s->frames_written += n;
        samples += n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

static madrip_status pcm_finish(void *stream, madrip_error *err)
{
    (void)stream;
    (void)err;
    return MADRIP_OK;
}

/* The tags after the samples.  The header was written with the expected
 * length; correct it if the track came out otherwise and the file can be
 * rewound. */
static madrip_status wav_finish(void *stream, madrip_error *err)
{
    pcm_stream *s = stream;
    const char *name = s->kind == AIFF ? "AIFF" : "WAV";
    if (s->tail_size &&
        fwrite(s->tail, 1, s->tail_size, s->file) != s->tail_size)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"),
                           s->kind == AIFF ? "aiff" : "wav");
    if (s->frames_written == s->frames_expected)
        return MADRIP_OK;
    int64_t end = madrip_ftell64(s->file);
    if (end < 0 || madrip_fseek64(s->file, 0, SEEK_SET) != 0)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REWIND,
                           N_("%s: the header gives the wrong length, and the "
                              "output cannot be rewound to fix it"),
                           name);
    if (!write_header(s, s->frames_written) ||
        madrip_fseek64(s->file, end, SEEK_SET) != 0)
        return madrip_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"), name);
    return MADRIP_OK;
}

static void wav_close(void *stream)
{
    pcm_stream *s = stream;
    free(s->tail);
}

/* --------------------------------------------------------------------- */
/* New tags for a finished file                                          */

/* An error: @fmt is N_() marked. */
static madrip_status wav_error(madrip_error *err, madrip_status st,
                               madrip_code code, const char *fmt, ...)
    MADRIP_PRINTF(4, 5);
static madrip_status wav_error(madrip_error *err, madrip_status st,
                               madrip_code code, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    madrip_vfail(err, st, code, fmt, ap);
    va_end(ap);
    return st;
}

/* Replace the tag chunks after the samples of the WAV or AIFF file @path
 * with new ones; other chunks there are kept, before them.  The samples
 * are not touched, nor anything before them. */
static madrip_status update_tags(enum container kind, const char *path,
                                 const madrip_tags *tags,
                                 const madrip_picture *picture,
                                 madrip_error *err)
{
    const bool aiff = kind == AIFF;
    const char *data_id = aiff ? "SSND" : "data";
    uint32_t (*get32)(const unsigned char *) = aiff ? get_be32 : get_le32;
    FILE *f = madrip_fopen(path, "r+b");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);

    madrip_status st = MADRIP_OK;
    madrip_bytes keep = {0};
    int64_t size = -1;
    if (madrip_fseek64(f, 0, SEEK_END) != 0 || (size = madrip_ftell64(f)) < 0 ||
        madrip_fseek64(f, 0, SEEK_SET) != 0)
        st = wav_error(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                       N_("%s: cannot read"), path);
    unsigned char h[12];
    if (st == MADRIP_OK &&
        (fread(h, 1, 12, f) != 12 ||
         (aiff ? memcmp(h, "FORM", 4) != 0 || (memcmp(h + 8, "AIFF", 4) != 0 &&
                                               memcmp(h + 8, "AIFC", 4) != 0)
               : memcmp(h, "RIFF", 4) != 0 || memcmp(h + 8, "WAVE", 4) != 0)))
        st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                         N_("%s: not a %s file madrip can read"), path,
                         aiff ? "AIFF" : "WAV");

    /* The chunks up to the samples' end, as they are. */
    int64_t pos = 12, data_end = -1;
    while (st == MADRIP_OK && data_end < 0) {
        unsigned char c[8];
        if (fread(c, 1, 8, f) != 8) {
            st = wav_error(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                           N_("%s: cut short or damaged"), path);
            break;
        }
        int64_t len = get32(c + 4);
        pos += 8;
        if (memcmp(c, data_id, 4) == 0 && len > size - pos)
            len = size - pos; /* streamed: a size not filled in */
        int64_t next = pos + len + (len & 1);
        if (memcmp(c, data_id, 4) == 0)
            data_end = next > size ? size : next;
        else if (next > size || madrip_fseek64(f, next, SEEK_SET) != 0)
            st = wav_error(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                           N_("%s: cut short or damaged"), path);
        pos = next;
    }

    /* The chunks after them: the tags dropped, the rest kept. */
    pos = data_end;
    while (st == MADRIP_OK && pos + 8 <= size) {
        unsigned char c[12];
        if (madrip_fseek64(f, pos, SEEK_SET) != 0 || fread(c, 1, 8, f) != 8) {
            st = wav_error(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                           N_("%s: cannot read"), path);
            break;
        }
        int64_t len = get32(c + 4);
        int64_t next = pos + 8 + len + (len & 1);
        if (next > size) {
            st = wav_error(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                           N_("%s: cut short or damaged"), path);
            break;
        }
        bool tag = memcmp(c, "id3 ", 4) == 0 || memcmp(c, "ID3 ", 4) == 0;
        if (!tag && !aiff && memcmp(c, "LIST", 4) == 0 && len >= 4)
            tag = fread(c + 8, 1, 4, f) == 4 && memcmp(c + 8, "INFO", 4) == 0;
        if (!tag) {
            size_t n = (size_t)(next - pos);
            unsigned char *chunk = malloc(n);
            if (!chunk) {
                st = madrip_fail_memory(err);
                break;
            }
            if (madrip_fseek64(f, pos, SEEK_SET) != 0 ||
                fread(chunk, 1, n, f) != n)
                st = wav_error(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                               N_("%s: cannot read"), path);
            else
                madrip_bytes_put(&keep, chunk, n);
            free(chunk);
        }
        pos = next;
    }

    if (st == MADRIP_OK &&
        (keep.failed || !put_tags(&keep, kind, tags, picture)))
        st = madrip_fail_memory(err);
    int64_t end = data_end + (int64_t)keep.len;
    if (st == MADRIP_OK && end - 8 > (int64_t)UINT32_MAX)
        st = wav_error(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_TOO_LARGE,
                       N_("%s: too large a file with these tags"), path);
    unsigned char riff[4];
    if (st == MADRIP_OK) {
        if (aiff)
            put_be32(riff, (uint32_t)(end - 8));
        else
            put_le32(riff, (uint32_t)(end - 8));
        if (madrip_fseek64(f, data_end, SEEK_SET) != 0 ||
            fwrite(keep.data, 1, keep.len, f) != keep.len ||
            madrip_ftruncate64(f, end) != 0 ||
            madrip_fseek64(f, 4, SEEK_SET) != 0 || fwrite(riff, 1, 4, f) != 4)
            st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                  N_("%s: cannot write"), path);
    }
    free(keep.data);
    if (fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    return st;
}

static madrip_status wav_update_tags(const void *settings, const char *path,
                                     const madrip_tags *tags,
                                     const madrip_picture *picture,
                                     madrip_error *err)
{
    const wav_settings *cfg = settings;
    if (!cfg->tags)
        return MADRIP_OK; /* the file is left as it is */
    return update_tags(WAV, path, tags, picture, err);
}

static madrip_status aiff_update_tags(const void *settings, const char *path,
                                      const madrip_tags *tags,
                                      const madrip_picture *picture,
                                      madrip_error *err)
{
    (void)settings;
    return update_tags(AIFF, path, tags, picture, err);
}

const madrip_encoder madrip_encoder_pcm = {
    .info = {MADRIP_INFO_PCM, .available = true},
    .stream_size = sizeof(pcm_stream),
    .open = pcm_open,
    .write = pcm_write,
    .finish = pcm_finish,
};

const madrip_encoder madrip_encoder_wav = {
    .info = {MADRIP_INFO_WAV, .available = true},
    .settings_size = sizeof(wav_settings),
    .init = wav_init,
    .set_option = wav_set_option,
    .stream_size = sizeof(pcm_stream),
    .open = wav_open,
    .write = pcm_write,
    .finish = wav_finish,
    .close = wav_close,
    .update_tags = wav_update_tags,
};

const madrip_encoder madrip_encoder_aiff = {
    .info = {MADRIP_INFO_AIFF, .available = true},
    .stream_size = sizeof(pcm_stream),
    .open = aiff_open,
    .write = pcm_write,
    .finish = wav_finish,
    .close = wav_close,
    .update_tags = aiff_update_tags,
};
