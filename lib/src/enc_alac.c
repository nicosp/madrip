/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ALAC (Apple Lossless) in .m4a, madrip's own (alac.c), on every system.
 *
 * Written as ftyp, mdat (the frames, one after another) and moov after
 * them, its sample tables all one chunk; the tags are mp4tags.c's, put
 * into moov once it is written.  Read back from any M4A file of ALAC CD
 * audio, Apple's and FFmpeg's included: its sample tables, then each
 * frame decoded.
 */

#include <stdlib.h>
#include <string.h>

#include "bytes.h"
#include "alac.h"
#include "encoder.h"
#include "mp4tags.h"

/* --------------------------------------------------------------------- */
/* Writing                                                               */

static void zeros(madrip_bytes *o, size_t n)
{
    static const unsigned char z[64] = {0};
    while (n) {
        size_t k = n < sizeof(z) ? n : sizeof(z);
        madrip_bytes_put(o, z, k);
        n -= k;
    }
}

static size_t begin(madrip_bytes *o, const char *type)
{
    size_t at = o->len;
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put(o, type, 4);
    return at;
}

/* A full atom: its version and flags too. */
static size_t begin_full(madrip_bytes *o, const char *type, uint32_t flags)
{
    size_t at = begin(o, type);
    madrip_bytes_put_be32(o, flags);
    return at;
}

static void end(madrip_bytes *o, size_t at)
{
    if (o->failed)
        return;
    uint32_t n = (uint32_t)(o->len - at);
    o->data[at] = (unsigned char)(n >> 24);
    o->data[at + 1] = (unsigned char)(n >> 16);
    o->data[at + 2] = (unsigned char)(n >> 8);
    o->data[at + 3] = (unsigned char)n;
}

static void matrix(madrip_bytes *o)
{
    static const uint32_t m[9] = {0x10000, 0, 0, 0,         0x10000,
                                  0,       0, 0, 0x40000000};
    for (int i = 0; i < 9; i++)
        madrip_bytes_put_be32(o, m[i]);
}

/* The bytes before the audio: ftyp, and mdat's header. */
#define AUDIO_AT 40

typedef struct alac_stream {
    FILE *file;
    madrip_tags *tags;
    unsigned char *cover;
    madrip_picture picture;
    alac_encoder *enc;
    int16_t pending[ALAC_FRAME * 2];
    size_t n_pending;
    unsigned char frame[ALAC_MAX_FRAME_BYTES];
    uint32_t *sizes; /* each frame's */
    size_t n_sizes, cap_sizes;
    uint64_t frames, bytes;
    uint32_t largest;
} alac_stream;

static madrip_status write_frame(alac_stream *s, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    size_t len = alac_encode_frame(s->enc, samples, frames, s->frame);
    if (s->n_sizes == s->cap_sizes) {
        size_t cap = s->cap_sizes ? s->cap_sizes * 2 : 1024;
        uint32_t *p = realloc(s->sizes, cap * sizeof(*p));
        if (!p)
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        s->sizes = p;
        s->cap_sizes = cap;
    }
    if (fwrite(s->frame, 1, len, s->file) != len)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), "alac");
    s->sizes[s->n_sizes++] = (uint32_t)len;
    s->frames += frames;
    s->bytes += len;
    if (len > s->largest)
        s->largest = (uint32_t)len;
    if (AUDIO_AT + s->bytes > UINT32_MAX || s->frames > UINT32_MAX)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "alac: a track too long for an M4A file "
                                "of madrip's");
    return MADRIP_OK;
}

static madrip_status alac_open(void *stream, const void *settings, FILE *file,
                               const madrip_tags *tags,
                               const madrip_picture *picture, uint64_t frames,
                               madrip_error *err)
{
    (void)settings;
    (void)frames;
    alac_stream *s = stream;
    s->file = file;
    /* moov goes after the audio, and mdat's size before it: a pipe
     * cannot be gone back in. */
    if (!madrip_file_seekable(file) || madrip_fseek64(file, 0, SEEK_SET) != 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "alac: an M4A file cannot be written to "
                                "standard output");
    if (!(s->tags =
              tags ? madrip_tags_copy(tags, NULL) : madrip_tags_new(NULL)) ||
        !(s->enc = malloc(sizeof(*s->enc))))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    alac_encoder_init(s->enc);
    if (picture && picture->size) {
        if (!(s->cover = malloc(picture->size)))
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        memcpy(s->cover, picture->data, picture->size);
        s->picture = *picture;
        s->picture.data = s->cover;
    }
    madrip_bytes o = {0};
    begin(&o, "ftyp");
    madrip_bytes_put(&o, "M4A ", 4);
    madrip_bytes_put_be32(&o, 0);
    madrip_bytes_put(&o, "M4A mp42isom\0\0\0\0", 16);
    end(&o, 0);
    begin(&o, "mdat"); /* its size once it is known */
    bool ok = !o.failed && o.len == AUDIO_AT &&
              fwrite(o.data, 1, o.len, file) == o.len;
    free(o.data);
    if (!ok)
        return madrip_set_error(err, MADRIP_ERR_WRITE, "alac: cannot write");
    return MADRIP_OK;
}

static madrip_status alac_write(void *stream, const int16_t *samples,
                                size_t frames, madrip_error *err)
{
    alac_stream *s = stream;
    while (frames) {
        size_t n = ALAC_FRAME - s->n_pending;
        if (n > frames)
            n = frames;
        if (!s->n_pending && n == ALAC_FRAME) {
            madrip_status st = write_frame(s, samples, n, err);
            if (st != MADRIP_OK)
                return st;
        } else {
            memcpy(s->pending + s->n_pending * 2, samples,
                   n * 2 * sizeof(*samples));
            s->n_pending += n;
            if (s->n_pending == ALAC_FRAME) {
                madrip_status st = write_frame(s, s->pending, ALAC_FRAME, err);
                s->n_pending = 0;
                if (st != MADRIP_OK)
                    return st;
            }
        }
        samples += n * 2;
        frames -= n;
    }
    return MADRIP_OK;
}

/* moov, for the frames written: one track, one chunk. */
static void build_moov(const alac_stream *s, madrip_bytes *o)
{
    uint32_t duration = (uint32_t)s->frames;
    size_t moov = begin(o, "moov");

    size_t at = begin_full(o, "mvhd", 0);
    madrip_bytes_put_be32(o, 0); /* created */
    madrip_bytes_put_be32(o, 0); /* modified */
    madrip_bytes_put_be32(o, MADRIP_SAMPLE_RATE);
    madrip_bytes_put_be32(o, duration);
    madrip_bytes_put_be32(o, 0x10000); /* rate */
    madrip_bytes_put_be16(o, 0x100);   /* volume */
    zeros(o, 10);
    matrix(o);
    zeros(o, 24);
    madrip_bytes_put_be32(o, 2); /* the next track's ID */
    end(o, at);

    size_t trak = begin(o, "trak");
    at = begin_full(o, "tkhd", 1); /* enabled */
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put_be32(o, 1); /* its ID */
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put_be32(o, duration);
    zeros(o, 8);
    madrip_bytes_put_be16(o, 0); /* layer */
    madrip_bytes_put_be16(o, 0); /* alternate group */
    madrip_bytes_put_be16(o, 0x100);
    madrip_bytes_put_be16(o, 0);
    matrix(o);
    madrip_bytes_put_be32(o, 0); /* width */
    madrip_bytes_put_be32(o, 0); /* height */
    end(o, at);

    size_t mdia = begin(o, "mdia");
    at = begin_full(o, "mdhd", 0);
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put_be32(o, MADRIP_SAMPLE_RATE);
    madrip_bytes_put_be32(o, duration);
    madrip_bytes_put_be16(o, 0x55c4); /* und */
    madrip_bytes_put_be16(o, 0);
    end(o, at);
    at = begin_full(o, "hdlr", 0);
    madrip_bytes_put_be32(o, 0);
    madrip_bytes_put(o, "soun", 4);
    zeros(o, 12);
    madrip_bytes_put(o, "SoundHandler", 13);
    end(o, at);

    size_t minf = begin(o, "minf");
    at = begin_full(o, "smhd", 0);
    madrip_bytes_put_be32(o, 0); /* balance, reserved */
    end(o, at);
    size_t dinf = begin(o, "dinf");
    at = begin_full(o, "dref", 0);
    madrip_bytes_put_be32(o, 1);
    size_t url = begin_full(o, "url ", 1); /* in this file */
    end(o, url);
    end(o, at);
    end(o, dinf);

    size_t stbl = begin(o, "stbl");
    at = begin_full(o, "stsd", 0);
    madrip_bytes_put_be32(o, 1);
    size_t entry = begin(o, "alac");
    zeros(o, 6);
    madrip_bytes_put_be16(o, 1); /* data reference */
    zeros(o, 8); /* version, revision, vendor */
    madrip_bytes_put_be16(o, MADRIP_CHANNELS);
    madrip_bytes_put_be16(o, MADRIP_BITS_PER_SAMPLE);
    madrip_bytes_put_be32(o, 0); /* compression ID, packet size */
    madrip_bytes_put_be32(o, (uint32_t)MADRIP_SAMPLE_RATE << 16);
    size_t cookie = begin_full(o, "alac", 0);
    unsigned char c[ALAC_COOKIE_SIZE];
    uint64_t rate =
        s->frames ? s->bytes * 8 * MADRIP_SAMPLE_RATE / s->frames : 0;
    alac_cookie(c, s->largest, rate > UINT32_MAX ? UINT32_MAX : (uint32_t)rate);
    madrip_bytes_put(o, c, sizeof(c));
    end(o, cookie);
    end(o, entry);
    end(o, at);

    /* Every frame ALAC_FRAME samples long but the last. */
    uint64_t last =
        s->n_sizes ? s->frames - (uint64_t)(s->n_sizes - 1) * ALAC_FRAME : 0;
    at = begin_full(o, "stts", 0);
    if (!s->n_sizes) {
        madrip_bytes_put_be32(o, 0);
    } else if (last == ALAC_FRAME) {
        madrip_bytes_put_be32(o, 1);
        madrip_bytes_put_be32(o, (uint32_t)s->n_sizes);
        madrip_bytes_put_be32(o, ALAC_FRAME);
    } else {
        madrip_bytes_put_be32(o, s->n_sizes > 1 ? 2 : 1);
        if (s->n_sizes > 1) {
            madrip_bytes_put_be32(o, (uint32_t)s->n_sizes - 1);
            madrip_bytes_put_be32(o, ALAC_FRAME);
        }
        madrip_bytes_put_be32(o, 1);
        madrip_bytes_put_be32(o, (uint32_t)last);
    }
    end(o, at);
    at = begin_full(o, "stsc", 0);
    madrip_bytes_put_be32(o, s->n_sizes ? 1 : 0);
    if (s->n_sizes) {
        madrip_bytes_put_be32(o, 1); /* the first chunk */
        madrip_bytes_put_be32(o, (uint32_t)s->n_sizes);
        madrip_bytes_put_be32(o, 1);
    }
    end(o, at);
    /* The frames' sizes; one size, if they are all of it (as FFmpeg
     * writes it, and must have it where frames are one sample long). */
    bool same = s->n_sizes > 0;
    for (size_t i = 1; i < s->n_sizes && same; i++)
        same = s->sizes[i] == s->sizes[0];
    at = begin_full(o, "stsz", 0);
    madrip_bytes_put_be32(o, same ? s->sizes[0] : 0);
    madrip_bytes_put_be32(o, (uint32_t)s->n_sizes);
    for (size_t i = 0; i < s->n_sizes && !same; i++)
        madrip_bytes_put_be32(o, s->sizes[i]);
    end(o, at);
    at = begin_full(o, "stco", 0);
    madrip_bytes_put_be32(o, s->n_sizes ? 1 : 0);
    if (s->n_sizes)
        madrip_bytes_put_be32(o, AUDIO_AT);
    end(o, at);
    end(o, stbl);

    end(o, minf);
    end(o, mdia);
    end(o, trak);
    end(o, moov);
}

static madrip_status alac_finish(void *stream, madrip_error *err)
{
    alac_stream *s = stream;
    madrip_status st = MADRIP_OK;
    if (s->n_pending) {
        st = write_frame(s, s->pending, s->n_pending, err);
        s->n_pending = 0;
        if (st != MADRIP_OK)
            return st;
    }
    madrip_bytes o = {0};
    build_moov(s, &o);
    uint32_t mdat = (uint32_t)(s->bytes + 8);
    unsigned char size[4] = {(unsigned char)(mdat >> 24),
                             (unsigned char)(mdat >> 16),
                             (unsigned char)(mdat >> 8), (unsigned char)mdat};
    if (o.failed)
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    else if (madrip_fseek64(s->file, AUDIO_AT - 8, SEEK_SET) != 0 ||
             fwrite(size, 1, 4, s->file) != 4 ||
             madrip_fseek64(s->file, 0, SEEK_END) != 0 ||
             fwrite(o.data, 1, o.len, s->file) != o.len || fflush(s->file) != 0)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), "alac");
    free(o.data);
    if (st != MADRIP_OK)
        return st;
    return madrip_mp4_write_tags(s->file, "alac", s->tags,
                                 s->cover ? &s->picture : NULL, err);
}

static void alac_close(void *stream)
{
    alac_stream *s = stream;
    madrip_tags_free(s->tags);
    free(s->cover);
    free(s->enc);
    free(s->sizes);
}

static madrip_status alac_update_tags(const void *settings, const char *path,
                                      const madrip_tags *tags,
                                      const madrip_picture *picture,
                                      madrip_error *err)
{
    (void)settings;
    FILE *f = madrip_fopen(path, "r+b");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    madrip_status st = madrip_mp4_write_tags(f, path, tags, picture, err);
    if (fclose(f) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    return st;
}

const madrip_encoder madrip_encoder_alac = {
    .info = {MADRIP_INFO_ALAC, .available = true},
    .stream_size = sizeof(alac_stream),
    .open = alac_open,
    .write = alac_write,
    .finish = alac_finish,
    .close = alac_close,
    .update_tags = alac_update_tags,
};

/* --------------------------------------------------------------------- */
/* Reading                                                               */

static uint32_t rd32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           p[3];
}

static uint64_t rd64(const unsigned char *p)
{
    return (uint64_t)rd32(p) << 32 | rd32(p + 4);
}

/* The atom at @p, in @n bytes: where its body starts, its length, and
 * the atom's; false if it does not fit. */
static bool atom(const unsigned char *p, size_t n, const unsigned char **body,
                 size_t *body_len, size_t *size)
{
    if (n < 8)
        return false;
    uint64_t s = rd32(p);
    size_t head = 8;
    if (s == 1) {
        if (n < 16)
            return false;
        s = rd64(p + 8);
        head = 16;
    } else if (s == 0) {
        s = n;
    }
    if (s < head || s > n)
        return false;
    *body = p + head;
    *body_len = (size_t)s - head;
    *size = (size_t)s;
    return true;
}

/* The body of the first @type atom among the @n bytes of atoms at @p,
 * *@len its length; NULL if none (or if they do not fit). */
static const unsigned char *child(const unsigned char *p, size_t n,
                                  const char *type, size_t *len)
{
    while (n >= 8) {
        const unsigned char *body;
        size_t blen = 0, size = 0;
        if (!atom(p, n, &body, &blen, &size))
            return NULL;
        if (memcmp(p + 4, type, 4) == 0) {
            *len = blen;
            return body;
        }
        p += size;
        n -= size;
    }
    return NULL;
}

/* A path of atoms down from @p, "mdia/minf/stbl" say. */
static const unsigned char *descend(const unsigned char *p, size_t n,
                                    const char *path, size_t *len)
{
    while (p && *path) {
        p = child(p, n, path, &n);
        path += path[4] == '/' ? 5 : 4;
    }
    *len = n;
    return p;
}

/* A full atom's table, after @head bytes of its own: its entries, of
 * @entry bytes each (0: not checked), *@count of them. */
static const unsigned char *table(const unsigned char *stbl, size_t n,
                                  const char *type, size_t head, size_t entry,
                                  uint32_t *count)
{
    size_t len = 0;
    const unsigned char *p = child(stbl, n, type, &len);
    if (!p || len < 8 + head)
        return NULL;
    *count = rd32(p + 4 + head);
    if (entry && (len - 8 - head) / entry < *count)
        return NULL;
    return p + 8 + head;
}

typedef struct track {
    unsigned char *moov;
    alac_config config;
    const unsigned char *stts, *stsc, *stsz, *stco;
    uint32_t n_stts, n_stsc, n_samples, n_chunks, fixed_size;
    bool co64;
    uint64_t frames;
} track;

static madrip_status not_mp4(madrip_error *err, const char *path)
{
    return madrip_set_error(err, MADRIP_ERR_PARSE,
                            "%s: not an M4A file of ALAC madrip can read",
                            path);
}

/* @f's audio track: ALAC of CD audio, its sample tables. */
static madrip_status open_track(FILE *f, const char *path, track *t,
                                madrip_error *err)
{
    size_t n = 0;
    madrip_status st = madrip_mp4_read_moov(f, path, &t->moov, &n, err);
    if (st != MADRIP_OK)
        return st;
    const unsigned char *body;
    size_t blen = 0, size = 0;
    if (!atom(t->moov, n, &body, &blen, &size))
        return not_mp4(err, path);

    /* The first sound track. */
    const unsigned char *stbl = NULL, *entry = NULL;
    size_t stbl_len = 0, entry_len = 0;
    for (const unsigned char *p = body; blen >= 8; p += size, blen -= size) {
        const unsigned char *trak;
        size_t tlen = 0;
        if (!atom(p, blen, &trak, &tlen, &size))
            return not_mp4(err, path);
        if (memcmp(p + 4, "trak", 4) != 0)
            continue;
        size_t hlen = 0;
        const unsigned char *hdlr = descend(trak, tlen, "mdia/hdlr", &hlen);
        if (!hdlr || hlen < 12 || memcmp(hdlr + 8, "soun", 4) != 0)
            continue;
        stbl = descend(trak, tlen, "mdia/minf/stbl", &stbl_len);
        size_t slen = 0, esize = 0;
        const unsigned char *stsd =
            stbl ? child(stbl, stbl_len, "stsd", &slen) : NULL;
        if (!stsd || slen < 16 || rd32(stsd + 4) < 1 ||
            !atom(stsd + 8, slen - 8, &entry, &entry_len, &esize))
            return not_mp4(err, path);
        if (memcmp(stsd + 12, "alac", 4) != 0)
            return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                    "%s: not ALAC (a lossy file's audio is "
                                    "not the disc's, and cannot be "
                                    "verified)",
                                    path);
        break;
    }
    if (!entry)
        return not_mp4(err, path);

    /* The sample entry: 28 bytes, more in versions 1 and 2, then its
     * cookie in an alac atom. */
    if (entry_len < 28)
        return not_mp4(err, path);
    unsigned version = (unsigned)entry[8] << 8 | entry[9];
    size_t skip = version == 0 ? 28 : version == 1 ? 44 : version == 2 ? 64 : 0;
    size_t clen = 0;
    const unsigned char *cookie =
        skip && entry_len >= skip
            ? child(entry + skip, entry_len - skip, "alac", &clen)
            : NULL;
    if (!cookie || clen < 4 + ALAC_COOKIE_SIZE ||
        !alac_cookie_parse(cookie + 4, clen - 4, &t->config) ||
        rd32(cookie + 4 + 20) != MADRIP_SAMPLE_RATE)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "%s: not CD audio (16-bit stereo at "
                                "44100 Hz)",
                                path);

    uint32_t count = 0;
    if (!(t->stts = table(stbl, stbl_len, "stts", 0, 8, &t->n_stts)) ||
        !(t->stsc = table(stbl, stbl_len, "stsc", 0, 12, &t->n_stsc)) ||
        !(t->stsz = table(stbl, stbl_len, "stsz", 4, 0, &t->n_samples)))
        return not_mp4(err, path);
    t->fixed_size = rd32(t->stsz - 8);
    if (!t->fixed_size && !table(stbl, stbl_len, "stsz", 4, 4, &count))
        return not_mp4(err, path);
    t->stco = table(stbl, stbl_len, "stco", 0, 4, &t->n_chunks);
    if (!t->stco) {
        t->stco = table(stbl, stbl_len, "co64", 0, 8, &t->n_chunks);
        t->co64 = true;
    }
    if (!t->stco)
        return not_mp4(err, path);

    uint64_t samples = 0;
    t->frames = 0;
    for (uint32_t i = 0; i < t->n_stts; i++) {
        samples += rd32(t->stts + 8 * i);
        t->frames +=
            (uint64_t)rd32(t->stts + 8 * i) * rd32(t->stts + 8 * i + 4);
    }
    if (samples != t->n_samples)
        return not_mp4(err, path);
    return MADRIP_OK;
}

madrip_status madrip_alac_probe(const char *path, uint64_t *frames,
                                madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    track t = {0};
    madrip_status st = open_track(f, path, &t, err);
    if (st == MADRIP_OK)
        *frames = t.frames;
    free(t.moov);
    fclose(f);
    return st;
}

madrip_status madrip_alac_read(const char *path, madrip_pcm_sink sink,
                               void *opaque, madrip_error *err)
{
    FILE *f = madrip_fopen(path, "rb");
    if (!f)
        return madrip_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                                N_("%s: cannot open"), path);
    track t = {0};
    madrip_status st = open_track(f, path, &t, err);
    size_t fl = t.config.frame_length;
    alac_decoder d = {0};
    int16_t *pcm = NULL;
    unsigned char *buf = NULL;
    size_t buf_cap = 0;
    if (st == MADRIP_OK && (!(d.pc = malloc(fl * sizeof(int32_t))) ||
                            !(d.u = malloc(fl * sizeof(int32_t))) ||
                            !(d.v = malloc(fl * sizeof(int32_t))) ||
                            !(pcm = malloc(fl * 2 * sizeof(int16_t)))))
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    /* Chunk by chunk, each's samples one after another. */
    uint64_t got = 0;
    uint32_t sample = 0, entry = 0;
    for (uint32_t chunk = 1;
         st == MADRIP_OK && chunk <= t.n_chunks && sample < t.n_samples;
         chunk++) {
        while (entry + 1 < t.n_stsc && rd32(t.stsc + 12 * (entry + 1)) <= chunk)
            entry++;
        if (!t.n_stsc || rd32(t.stsc + 12 * entry) > chunk) {
            st = not_mp4(err, path);
            break;
        }
        uint32_t in_chunk = rd32(t.stsc + 12 * entry + 4);
        uint64_t at = t.co64 ? rd64(t.stco + 8 * (chunk - 1))
                             : rd32(t.stco + 4 * (chunk - 1));
        if (at > INT64_MAX || madrip_fseek64(f, (int64_t)at, SEEK_SET) != 0) {
            st = madrip_fail_file(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                                  N_("%s: cannot read"), path);
            break;
        }
        for (uint32_t i = 0; i < in_chunk && sample < t.n_samples;
             i++, sample++) {
            uint32_t size =
                t.fixed_size ? t.fixed_size : rd32(t.stsz + 4 * sample);
            if (size > ALAC_MAX_FRAME_LENGTH * 8 + 64) {
                st = not_mp4(err, path);
                break;
            }
            if (size > buf_cap) {
                unsigned char *b = realloc(buf, size);
                if (!b) {
                    st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                          "out of memory");
                    break;
                }
                buf = b;
                buf_cap = size;
            }
            size_t frames = 0;
            if (fread(buf, 1, size, f) != size) {
                st = madrip_set_error(err, MADRIP_ERR_PARSE, "%s: cut short",
                                      path);
                break;
            }
            if (!alac_decode_frame(&d, &t.config, buf, size, pcm, &frames)) {
                st = madrip_set_error(err, MADRIP_ERR_PARSE,
                                      "%s: damaged (frame %u)", path,
                                      (unsigned)sample + 1);
                break;
            }
            got += frames;
            if (frames && (st = madrip_pcm_feed(sink, opaque, pcm, frames,
                                                err)) != MADRIP_OK)
                break;
        }
    }
    if (st == MADRIP_OK && (sample != t.n_samples || got != t.frames))
        st = madrip_set_error(err, MADRIP_ERR_PARSE,
                              "%s: cut short, or damaged", path);
    free(buf);
    free(pcm);
    free(d.pc);
    free(d.u);
    free(d.v);
    free(t.moov);
    fclose(f);
    return st;
}
