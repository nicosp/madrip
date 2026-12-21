/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tags written into a finished file by its container.  FLAC, MP4 and
 * ID3v2 are libmadrip's encoders' own rewriting
 * (madrip_output_update_tags()), on a context of its built-in encoders
 * alone; Ogg and APEv2 are here.
 *
 * Ogg (RFC 3533): pages of a 27-byte header (the "OggS" capture pattern,
 * a version, flags, a granule position, the stream's serial number, the
 * page's sequence number, a CRC, a segment count), then the segment
 * table, then the body.  Each segment is up to 255 bytes; one under 255
 * ends a packet.  A stream starts with its header packets: Opus's
 * identification and comment headers (RFC 7845), Vorbis's
 * identification, comment and setup headers, the audio on a page of its
 * own after them.  The comment header is a vendor string and comments,
 * each a 32-bit little-endian length then KEY=value; Vorbis's ends with
 * a framing bit.  The cover is a comment, METADATA_BLOCK_PICTURE, a FLAC
 * PICTURE block in base64.
 *
 * APEv2 (https://wiki.hydrogenaud.io/index.php?title=APEv2_specification):
 * at a file's end, before an ID3v1 tag if there is one: a 32-byte header,
 * its items, a 32-byte footer.  Header and footer are "APETAGEX", the
 * version (2000), the size of the items and footer, the item count,
 * flags, 8 zero bytes; all little-endian.  An item is its value's size,
 * its flags (0 UTF-8 text, 2 binary), its key (ASCII, NUL-ended), its
 * value; several values are NUL-separated.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "app_internal.h"
#include "tagfile.h"

/* --------------------------------------------------------------------- */
/* Kinds                                                                 */

static const struct {
    const char *name;
    enum app_tag_kind kind;
} kind_names[] = {
    {"none", APP_TAGS_NONE}, {"flac", APP_TAGS_FLAC},
    {"mp4", APP_TAGS_MP4},   {"id3v2", APP_TAGS_ID3V2},
    {"ogg", APP_TAGS_OGG},   {"apev2", APP_TAGS_APEV2},
};

static const struct {
    const char *extension;
    enum app_tag_kind kind;
} by_extension[] = {
    {"flac", APP_TAGS_FLAC}, {"m4a", APP_TAGS_MP4},   {"m4b", APP_TAGS_MP4},
    {"mp4", APP_TAGS_MP4},   {"mp3", APP_TAGS_ID3V2}, {"opus", APP_TAGS_OGG},
    {"ogg", APP_TAGS_OGG},   {"oga", APP_TAGS_OGG},   {"ape", APP_TAGS_APEV2},
    {"mpc", APP_TAGS_APEV2}, {"tak", APP_TAGS_APEV2}, {"ofr", APP_TAGS_APEV2},
    {"tta", APP_TAGS_APEV2}, {"wv", APP_TAGS_APEV2},
};

static bool same_ascii(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (app_ascii_tolower((unsigned char)*a) !=
            app_ascii_tolower((unsigned char)*b))
            return false;
    return *a == *b;
}

bool app_tag_kind_parse(const char *word, const char *extension,
                        enum app_tag_kind *kind)
{
    if (same_ascii(word, "auto")) {
        *kind = APP_TAGS_NONE;
        for (size_t i = 0;
             extension && i < sizeof(by_extension) / sizeof(by_extension[0]);
             i++)
            if (same_ascii(extension, by_extension[i].extension))
                *kind = by_extension[i].kind;
        return true;
    }
    for (size_t i = 0; i < sizeof(kind_names) / sizeof(kind_names[0]); i++)
        if (same_ascii(word, kind_names[i].name)) {
            *kind = kind_names[i].kind;
            return true;
        }
    return false;
}

const char *app_tag_kind_name(enum app_tag_kind kind)
{
    for (size_t i = 0; i < sizeof(kind_names) / sizeof(kind_names[0]); i++)
        if (kind_names[i].kind == kind)
            return kind_names[i].name;
    return "none";
}

/* --------------------------------------------------------------------- */
/* libmadrip's own: FLAC, MP4, ID3v2                                     */

/* A context of the built-in encoders alone, made once and kept: what a
 * configuration gives a context (a command format named flac, say) is
 * not in it. */
static madrip_ctx *own_ctx;
#ifdef _WIN32
static INIT_ONCE own_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK make_own(PINIT_ONCE once, PVOID param, PVOID *context)
{
    (void)once;
    (void)param;
    (void)context;
    own_ctx = madrip_ctx_new(NULL);
    return TRUE;
}
static madrip_ctx *own(void)
{
    InitOnceExecuteOnce(&own_once, make_own, NULL, NULL);
    return own_ctx;
}
#else
static pthread_once_t own_once = PTHREAD_ONCE_INIT;
static void make_own(void)
{
    own_ctx = madrip_ctx_new(NULL);
}
static madrip_ctx *own(void)
{
    pthread_once(&own_once, make_own);
    return own_ctx;
}
#endif

/* The built-in encoder whose rewriting the kind's is. */
static const char *builtin_for(enum app_tag_kind kind)
{
    switch (kind) {
    case APP_TAGS_FLAC:
        return "flac";
    case APP_TAGS_MP4:
        return "alac";
    case APP_TAGS_ID3V2:
        return "mp3";
    default:
        return NULL;
    }
}

bool app_tag_kind_available(enum app_tag_kind kind)
{
    const char *name = builtin_for(kind);
    if (!name)
        return true;
    madrip_ctx *ctx = own();
    madrip_output *o = ctx ? madrip_output_new(ctx, name, NULL) : NULL;
    madrip_output_free(o);
    return o != NULL;
}

static madrip_status builtin_tags(const char *name, const char *path,
                                  const madrip_tags *tags,
                                  const madrip_picture *picture,
                                  madrip_error *err)
{
    madrip_ctx *ctx = own();
    if (!ctx)
        return app_fail_memory(err);
    madrip_error e;
    madrip_output *o = madrip_output_new(ctx, name, &e);
    if (!o)
        return app_error_forward(err, &e);
    madrip_status st = MADRIP_OK;
    if (picture && picture->data && picture->size)
        st = madrip_output_set_picture(o, picture, &e);
    if (st == MADRIP_OK)
        st = madrip_output_update_tags(o, path, tags, &e);
    madrip_output_free(o);
    return st == MADRIP_OK ? MADRIP_OK : app_error_forward(err, &e);
}

/* --------------------------------------------------------------------- */
/* Bytes                                                                 */

typedef struct bytes {
    unsigned char *data;
    size_t len, cap;
    bool failed;
} bytes;

static void put(bytes *b, const void *p, size_t n)
{
    if (b->failed || !n)
        return;
    if (b->len + n > b->cap) {
        size_t c = b->cap ? b->cap : 4096;
        while (c < b->len + n)
            c *= 2;
        unsigned char *d = realloc(b->data, c);
        if (!d) {
            b->failed = true;
            return;
        }
        b->data = d;
        b->cap = c;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void set_le32(unsigned char *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (unsigned char)(v >> (8 * i));
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static void put_le32(bytes *b, uint32_t v)
{
    unsigned char q[4];
    set_le32(q, v);
    put(b, q, 4);
}

static void put_be32(bytes *b, uint32_t v)
{
    unsigned char q[4] = {(unsigned char)(v >> 24), (unsigned char)(v >> 16),
                          (unsigned char)(v >> 8), (unsigned char)v};
    put(b, q, 4);
}

static madrip_status read_whole(const char *path, bytes *out, madrip_error *err)
{
    FILE *f = app_fopen(path, "rb");
    if (!f)
        return app_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                             N_("%s: cannot open"), path);
    unsigned char buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        put(out, buf, n);
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad)
        return app_fail_file(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                             N_("%s: cannot read"), path);
    return out->failed ? app_fail_memory(err) : MADRIP_OK;
}

/* @path replaced by the @n bytes at @data: written beside it, then
 * renamed over it. */
static madrip_status replace_file(const char *path, const unsigned char *data,
                                  size_t n, madrip_error *err)
{
    size_t pl = strlen(path);
    char *tmp = malloc(pl + 5);
    if (!tmp)
        return app_fail_memory(err);
    memcpy(tmp, path, pl);
    memcpy(tmp + pl, ".tmp", 5);
    madrip_status st = MADRIP_OK;
    FILE *f = app_fopen(tmp, "wb");
    if (!f)
        st = app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                           N_("%s: cannot create"), tmp);
    else if (fwrite(data, 1, n, f) != n)
        st = app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"), tmp);
    if (f && fclose(f) != 0 && st == MADRIP_OK)
        st = app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                           N_("%s: cannot write"), tmp);
    if (st == MADRIP_OK && app_rename(tmp, path) != 0)
        st = app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_REPLACE,
                           N_("%s: cannot replace it"), path);
    if (st != MADRIP_OK)
        app_remove(tmp);
    free(tmp);
    return st;
}

static madrip_status damaged(madrip_error *err, const char *path)
{
    return app_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                    N_("%s: cut short or damaged"), path);
}

/* --------------------------------------------------------------------- */
/* Ogg: Opus and Vorbis                                                  */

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

static void set_crc(unsigned char *page, size_t size)
{
    set_le32(page + 22, 0);
    set_le32(page + 22, ogg_crc(page, size));
}

typedef struct page {
    size_t at, header, body; /* header: 27 and the segment table */
    uint32_t serial;
} page;

static bool page_at(const unsigned char *d, size_t n, size_t at, page *p)
{
    if (at > n || n - at < 27 || memcmp(d + at, "OggS", 4) != 0 ||
        d[at + 4] != 0)
        return false;
    size_t segments = d[at + 26];
    if (n - at < 27 + segments)
        return false;
    size_t body = 0;
    for (size_t i = 0; i < segments; i++)
        body += d[at + 27 + i];
    p->at = at;
    p->header = 27 + segments;
    p->body = body;
    p->serial = le32(d + at + 14);
    return n - at - p->header >= body;
}

static const char base64_digits[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void put_base64(bytes *b, const unsigned char *p, size_t n)
{
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)p[i] << 16;
        if (i + 1 < n)
            v |= (uint32_t)p[i + 1] << 8;
        if (i + 2 < n)
            v |= p[i + 2];
        char q[4] = {base64_digits[v >> 18 & 63], base64_digits[v >> 12 & 63],
                     i + 1 < n ? base64_digits[v >> 6 & 63] : '=',
                     i + 2 < n ? base64_digits[v & 63] : '='};
        put(b, q, 4);
    }
}

/* A comment, KEY=value, with its length before it. */
static void put_comment(bytes *b, const char *key, const char *value,
                        uint32_t *count)
{
    size_t kl = strlen(key), vl = strlen(value);
    put_le32(b, (uint32_t)(kl + 1 + vl));
    put(b, key, kl);
    put(b, "=", 1);
    put(b, value, vl);
    (*count)++;
}

/* A decimal number of dB, as ReplayGain gives it, in any locale; false
 * if it is not one. */
static bool parse_gain(const char *s, double *out)
{
    while (*s == ' ')
        s++;
    double sign = 1, v = 0, scale = 1;
    if (*s == '+' || *s == '-')
        sign = *s++ == '-' ? -1 : 1;
    bool digits = false;
    for (; *s >= '0' && *s <= '9'; s++, digits = true)
        v = v * 10 + (*s - '0');
    if (*s == '.')
        for (s++; *s >= '0' && *s <= '9'; s++, digits = true)
            v += (*s - '0') * (scale /= 10);
    *out = sign * v;
    return digits;
}

static bool is_picture_comment(const unsigned char *c, size_t len)
{
    static const char name[] = "METADATA_BLOCK_PICTURE=";
    if (len < sizeof(name) - 1)
        return false;
    for (size_t k = 0; k < sizeof(name) - 1; k++)
        if (app_ascii_tolower(c[k]) !=
            app_ascii_tolower((unsigned char)name[k]))
            return false;
    return true;
}

/* The comment header @old (@old_size bytes, @magic_len of magic) made
 * again: its magic and vendor, @tags, and the cover: @picture, or else
 * the pictures it has.  Opus's ReplayGain are R128 gains; Vorbis's ends
 * with the framing bit.  False if @old is not one. */
static bool comment_header(const unsigned char *old, size_t old_size,
                           size_t magic_len, bool opus, const madrip_tags *tags,
                           const madrip_picture *picture, bytes *out)
{
    if (old_size < magic_len + 8)
        return false;
    uint32_t vendor = le32(old + magic_len);
    if (vendor > old_size - magic_len - 8)
        return false;
    size_t at = magic_len + 4 + vendor;
    put(out, old, at);
    size_t count_at = out->len;
    put_le32(out, 0);
    uint32_t count = 0;

    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        bool track = strcmp(key, "REPLAYGAIN_TRACK_GAIN") == 0;
        bool album = strcmp(key, "REPLAYGAIN_ALBUM_GAIN") == 0;
        if (opus && (track || album)) {
            double gain;
            if (!parse_gain(value, &gain))
                continue;
            /* To -23 LUFS from ReplayGain 2.0's -18, in Q7.8. */
            double q = (gain - 5.0) * 256.0;
            q = q < 0 ? q - 0.5 : q + 0.5;
            q = q < -32768 ? -32768 : q > 32767 ? 32767 : q;
            char r128[16];
            snprintf(r128, sizeof(r128), "%d", (int)q);
            put_comment(out, track ? "R128_TRACK_GAIN" : "R128_ALBUM_GAIN",
                        r128, &count);
            continue;
        }
        if (opus && strncmp(key, "REPLAYGAIN_", 11) == 0)
            continue; /* peaks and the reference: not Opus's */
        put_comment(out, key, value, &count);
    }

    if (picture && picture->data && picture->size) {
        const char *mime = picture->mime ? picture->mime : "image/jpeg";
        bytes block = {0};
        put_be32(&block, 3); /* the front cover */
        put_be32(&block, (uint32_t)strlen(mime));
        put(&block, mime, strlen(mime));
        put_be32(&block, 0); /* no description */
        put_be32(&block, (uint32_t)(picture->width > 0 ? picture->width : 0));
        put_be32(&block, (uint32_t)(picture->height > 0 ? picture->height : 0));
        put_be32(&block, (uint32_t)(picture->depth > 0 ? picture->depth : 0));
        put_be32(&block, 0); /* not indexed */
        put_be32(&block, (uint32_t)picture->size);
        put(&block, picture->data, picture->size);
        bytes c = {0};
        put(&c, "METADATA_BLOCK_PICTURE=", 23);
        if (!block.failed)
            put_base64(&c, block.data, block.len);
        out->failed |= block.failed || c.failed;
        if (!out->failed) {
            put_le32(out, (uint32_t)c.len);
            put(out, c.data, c.len);
            count++;
        }
        free(block.data);
        free(c.data);
    } else {
        /* The pictures it has. */
        if (old_size - at < 4)
            return false;
        uint32_t n = le32(old + at);
        at += 4;
        for (uint32_t i = 0; i < n; i++) {
            if (old_size - at < 4)
                return false;
            uint32_t len = le32(old + at);
            if (len > old_size - at - 4)
                return false;
            if (is_picture_comment(old + at + 4, len)) {
                put(out, old + at, 4 + (size_t)len);
                count++;
            }
            at += 4 + (size_t)len;
        }
    }
    if (!opus)
        put(out, "\x01", 1); /* the framing bit */
    if (!out->failed)
        set_le32(out->data + count_at, count);
    return !out->failed;
}

/* Pages for a packet of @size bytes from @data, of stream @serial,
 * numbered from @seq; *@pages how many.  The granule is 0 where it ends,
 * as on every header page. */
static void paginate(const unsigned char *data, size_t size, uint32_t serial,
                     uint32_t seq, bytes *out, uint32_t *pages)
{
    size_t segments = size / 255 + 1, done = 0;
    bool first = true;
    *pages = 0;
    while (segments) {
        size_t here = segments > 255 ? 255 : segments;
        bool last = here == segments;
        unsigned char header[27 + 255];
        memcpy(header, "OggS", 4);
        header[4] = 0;
        header[5] = first ? 0 : 1; /* continued */
        memset(header + 6, last ? 0x00 : 0xFF, 8);
        set_le32(header + 14, serial);
        set_le32(header + 18, seq + *pages);
        set_le32(header + 22, 0);
        header[26] = (unsigned char)here;
        size_t body = 0;
        for (size_t i = 0; i < here; i++) {
            size_t left = size - done - body;
            unsigned char lace = left >= 255 ? 255 : (unsigned char)left;
            header[27 + i] = lace;
            body += lace;
        }
        size_t at = out->len;
        put(out, header, 27 + here);
        put(out, data + done, body);
        if (!out->failed)
            set_crc(out->data + at, 27 + here + body);
        done += body;
        segments -= here;
        first = false;
        (*pages)++;
    }
}

static madrip_status ogg_tags(const char *path, const madrip_tags *tags,
                              const madrip_picture *picture, madrip_error *err)
{
    bytes d = {0};
    madrip_status st = read_whole(path, &d, err);
    if (st != MADRIP_OK) {
        free(d.data);
        return st;
    }
    page first;
    bool opus = false;
    bool ok = page_at(d.data, d.len, 0, &first) && (d.data[5] & 2);
    if (ok) {
        const unsigned char *b = d.data + first.header;
        opus = first.body >= 8 && memcmp(b, "OpusHead", 8) == 0;
        ok = opus || (first.body >= 7 && memcmp(b, "\x01vorbis", 7) == 0);
    }
    if (!ok) {
        free(d.data);
        return app_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                        N_("%s: not a %s file madrip can read"), path,
                        "Ogg Opus or Vorbis");
    }
    uint32_t serial = first.serial;

    /* The header packets after the first: Opus's comment header,
     * Vorbis's comment and setup headers.  They end a page; the audio
     * starts on the next of the stream's. */
    size_t want = opus ? 1 : 2, got = 0;
    bytes packets[2] = {{0}, {0}};
    size_t at = first.header + first.body;
    uint32_t pages_were = 0;
    bool page_ends_packet = true;
    while (ok && got < want) {
        page p;
        if (!(ok = page_at(d.data, d.len, at, &p)))
            break;
        at += p.header + p.body;
        if (p.serial != serial) {
            ok = false; /* another stream's, interleaved: not here */
            break;
        }
        pages_were++;
        size_t o = p.at + p.header;
        for (size_t s = 0; s < p.header - 27 && ok; s++) {
            size_t lace = d.data[p.at + 27 + s];
            if (got >= want) {
                ok = false; /* audio on a header page */
                break;
            }
            put(&packets[got], d.data + o, lace);
            o += lace;
            page_ends_packet = lace < 255;
            if (lace < 255)
                got++;
        }
    }
    ok = ok && page_ends_packet && !packets[0].failed && !packets[1].failed;
    bytes comment = {0};
    if (ok) {
        size_t magic = opus ? 8 : 7;
        ok = packets[0].len >= magic &&
             memcmp(packets[0].data, opus ? "OpusTags" : "\x03vorbis", magic) ==
                 0 &&
             comment_header(packets[0].data, packets[0].len, magic, opus, tags,
                            picture, &comment);
    }

    /* The first page, the new headers on pages of their own, and every
     * page of the stream after them numbered on from those. */
    bytes file = {0};
    uint32_t made = 0;
    if (ok) {
        put(&file, d.data, first.header + first.body);
        uint32_t n;
        paginate(comment.data, comment.len, serial, 1, &file, &n);
        made += n;
        if (!opus) {
            paginate(packets[1].data, packets[1].len, serial, 1 + made, &file,
                     &n);
            made += n;
        }
        uint32_t shift = made - pages_were;
        page p;
        for (; !file.failed && at < d.len && page_at(d.data, d.len, at, &p);
             at += p.header + p.body) {
            size_t q = file.len;
            put(&file, d.data + at, p.header + p.body);
            if (file.failed || p.serial != serial)
                continue;
            unsigned char *pg = file.data + q;
            set_le32(pg + 18, le32(pg + 18) + shift);
            set_crc(pg, p.header + p.body);
        }
        ok = at == d.len;
    }
    free(packets[0].data);
    free(packets[1].data);
    bool oom = comment.failed || file.failed;
    free(comment.data);
    free(d.data);
    if (oom) {
        free(file.data);
        return app_fail_memory(err);
    }
    if (!ok) {
        free(file.data);
        return damaged(err, path);
    }
    st = replace_file(path, file.data, file.len, err);
    free(file.data);
    return st;
}

/* --------------------------------------------------------------------- */
/* APEv2                                                                 */

/* Picard's names, as libmadrip's WavPack has them. */
static const struct {
    const char *key;
    const char *item;
} ape_names[] = {
    {"TITLE", "Title"},
    {"ARTIST", "Artist"},
    {"ALBUM", "Album"},
    {"ALBUMARTIST", "Album Artist"},
    {"DATE", "Year"},
    {"GENRE", "Genre"},
    {"COMPOSER", "Composer"},
    {"COMMENT", "Comment"},
    {"COPYRIGHT", "Copyright"},
    {"ENCODEDBY", "EncodedBy"},
    {"LANGUAGE", "Language"},
    {"ISRC", "ISRC"},
    {"BARCODE", "Barcode"},
    {"CATALOGNUMBER", "CatalogNumber"},
    {"DISCSUBTITLE", "DiscSubtitle"},
    {"REMIXER", "MixArtist"},
    {"WEBSITE", "Weblink"},
    {"BPM", "BPM"},
    {"RELEASESTATUS", "MUSICBRAINZ_ALBUMSTATUS"},
    {"RELEASETYPE", "MUSICBRAINZ_ALBUMTYPE"},
};

static const char cover_item[] = "Cover Art (Front)";

/* Its item's name: Picard's, or the key itself; NULL if APEv2 cannot
 * have it (keys are 2 to 255 printable ASCII characters). */
static const char *ape_item(const char *key)
{
    for (size_t i = 0; i < sizeof(ape_names) / sizeof(ape_names[0]); i++)
        if (strcmp(key, ape_names[i].key) == 0)
            return ape_names[i].item;
    size_t n = strlen(key);
    if (n < 2 || n > 255)
        return NULL;
    for (const char *c = key; *c; c++)
        if (*c < 0x20 || *c > 0x7e)
            return NULL;
    if (strcmp(key, "ID3") == 0 || strcmp(key, "TAG") == 0 ||
        strcmp(key, "OggS") == 0 || strcmp(key, "MP+") == 0)
        return NULL;
    return key;
}

static void put_item(bytes *b, const char *key, uint32_t flags,
                     const void *value, size_t len, uint32_t *count)
{
    put_le32(b, (uint32_t)len);
    put_le32(b, flags);
    put(b, key, strlen(key) + 1);
    put(b, value, len);
    (*count)++;
}

static bool seen_before(const madrip_tags *tags, size_t index, const char *key)
{
    const char *k, *v;
    for (size_t i = 0; i < index && madrip_tags_at(tags, i, &k, &v); i++)
        if (strcmp(k, key) == 0)
            return true;
    return false;
}

/* "Track" or "Disc": "n/total", or "n". */
static void put_count(bytes *b, const madrip_tags *tags, const char *item,
                      const char *number, const char *total, uint32_t *count)
{
    const char *n = madrip_tags_get(tags, number);
    const char *t = madrip_tags_get(tags, total);
    if (!n || !*n)
        return;
    char v[64];
    if (t && *t)
        snprintf(v, sizeof(v), "%s/%s", n, t);
    else
        snprintf(v, sizeof(v), "%s", n);
    put_item(b, item, 0, v, strlen(v), count);
}

static void ape_frame(bytes *b, uint32_t size, uint32_t count, bool header)
{
    put(b, "APETAGEX", 8);
    put_le32(b, 2000);
    put_le32(b, size);
    put_le32(b, count);
    put_le32(b, header ? 0xA0000000u : 0x80000000u); /* has a header */
    put(b, "\0\0\0\0\0\0\0\0", 8);
}

/* The APEv2 tag at the end of the @n bytes at @d, before @tail bytes (an
 * ID3v1 tag): its start, and its items' (*@items, *@items_len,
 * *@count); false if there is none. */
static bool find_ape(const unsigned char *d, size_t n, size_t tail,
                     size_t *start, const unsigned char **items,
                     size_t *items_len, uint32_t *count)
{
    if (n < tail + 32)
        return false;
    const unsigned char *f = d + n - tail - 32;
    if (memcmp(f, "APETAGEX", 8) != 0)
        return false;
    uint32_t size = le32(f + 12), flags = le32(f + 20);
    size_t header = flags & 0x80000000u ? 32 : 0;
    if (size < 32 || size > n - tail || header > n - tail - size)
        return false;
    *start = n - tail - size - header;
    *items = d + n - tail - size;
    *items_len = size - 32;
    *count = le32(f + 16);
    return true;
}

static madrip_status ape_tags(const char *path, const madrip_tags *tags,
                              const madrip_picture *picture, madrip_error *err)
{
    bytes d = {0};
    madrip_status st = read_whole(path, &d, err);
    if (st != MADRIP_OK) {
        free(d.data);
        return st;
    }
    size_t tail =
        d.len >= 128 && memcmp(d.data + d.len - 128, "TAG", 3) == 0 ? 128 : 0;
    size_t start = d.len - tail, old_len = 0;
    const unsigned char *old = NULL;
    uint32_t old_count = 0;
    bool had =
        find_ape(d.data, d.len, tail, &start, &old, &old_len, &old_count);

    bytes items = {0};
    uint32_t count = 0;
    put_count(&items, tags, "Track", "TRACKNUMBER", "TRACKTOTAL", &count);
    put_count(&items, tags, "Disc", "DISCNUMBER", "DISCTOTAL", &count);
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        if (seen_before(tags, i, key) || strcmp(key, "TRACKNUMBER") == 0 ||
            strcmp(key, "TRACKTOTAL") == 0 || strcmp(key, "DISCNUMBER") == 0 ||
            strcmp(key, "DISCTOTAL") == 0)
            continue;
        const char *item = ape_item(key);
        if (!item)
            continue;
        /* Every value of the key, NUL-separated. */
        bytes v = {0};
        const char *k2, *v2;
        bool any = false;
        for (size_t j = i; madrip_tags_at(tags, j, &k2, &v2); j++)
            if (strcmp(k2, key) == 0 && *v2) {
                if (any)
                    put(&v, "", 1);
                put(&v, v2, strlen(v2));
                any = true;
            }
        if (any && !v.failed)
            put_item(&items, item, 0, v.data, v.len, &count);
        items.failed |= v.failed;
        free(v.data);
    }
    if (picture && picture->data && picture->size) {
        bool png = picture->mime && strcmp(picture->mime, "image/png") == 0;
        const char *name = png ? "cover.png" : "cover.jpg";
        bytes v = {0};
        put(&v, name, strlen(name) + 1);
        put(&v, picture->data, picture->size);
        if (!v.failed)
            put_item(&items, cover_item, 2, v.data, v.len, &count);
        items.failed |= v.failed;
        free(v.data);
    } else if (had) {
        /* The cover it has. */
        size_t at = 0;
        for (uint32_t i = 0; i < old_count && old_len - at >= 9; i++) {
            uint32_t len = le32(old + at);
            const unsigned char *k = old + at + 8;
            const unsigned char *nul = memchr(k, 0, old_len - at - 8);
            if (!nul || len > old_len - (size_t)(nul + 1 - old))
                break;
            size_t whole = (size_t)(nul + 1 - (old + at)) + len;
            if (same_ascii((const char *)k, cover_item)) {
                put(&items, old + at, whole);
                count++;
            }
            at += whole;
        }
    }

    bytes file = {0};
    if (!items.failed && items.len <= UINT32_MAX - 32) {
        put(&file, d.data, start);
        ape_frame(&file, (uint32_t)(items.len + 32), count, true);
        put(&file, items.data, items.len);
        ape_frame(&file, (uint32_t)(items.len + 32), count, false);
        put(&file, d.data + d.len - tail, tail);
    } else {
        file.failed = true;
    }
    free(items.data);
    free(d.data);
    if (file.failed) {
        free(file.data);
        return app_fail_memory(err);
    }
    st = replace_file(path, file.data, file.len, err);
    free(file.data);
    return st;
}

/* --------------------------------------------------------------------- */

madrip_status app_tag_file(enum app_tag_kind kind, const char *path,
                           const madrip_tags *tags,
                           const madrip_picture *picture, madrip_error *err)
{
    if (!path || !tags)
        return app_fail_arguments(err, __func__);
    switch (kind) {
    case APP_TAGS_NONE:
        return MADRIP_OK;
    case APP_TAGS_FLAC:
    case APP_TAGS_MP4:
    case APP_TAGS_ID3V2:
        return builtin_tags(builtin_for(kind), path, tags, picture, err);
    case APP_TAGS_OGG:
        return ogg_tags(path, tags, picture, err);
    case APP_TAGS_APEV2:
        return ape_tags(path, tags, picture, err);
    }
    return app_fail_arguments(err, __func__);
}
