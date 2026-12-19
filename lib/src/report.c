/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Cue sheets, and the checksum that ends a log.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "internal.h" /* the cue sheet writers */
#include "provider.h" /* madrip_strbuf */
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>
#include <madrip/report.h>

/* --------------------------------------------------------------------- */
/* SHA-256 (FIPS 180-4)                                                   */

typedef struct sha256 {
    uint32_t h[8];
    uint64_t length;
    unsigned char block[64];
    size_t used;
} sha256;

static const uint32_t K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu,
    0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u,
    0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u,
    0xc19bf174u, 0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau, 0x983e5152u,
    0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
    0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu,
    0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u,
    0xd6990624u, 0xf40e3585u, 0x106aa070u, 0x19a4c116u, 0x1e376c08u,
    0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu,
    0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static uint32_t ror(uint32_t x, int n)
{
    return x >> n | x << (32 - n);
}

static void sha256_block(sha256 *s, const unsigned char *p)
{
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
               (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3;
        uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10;
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3];
    uint32_t e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) +
                      ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) +
                      ((a & b) ^ (a & c) ^ (b & c));
        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
    s->h[5] += f;
    s->h[6] += g;
    s->h[7] += h;
}

static void sha256_init(sha256 *s)
{
    static const uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u,
                                  0xa54ff53au, 0x510e527fu, 0x9b05688cu,
                                  0x1f83d9abu, 0x5be0cd19u};
    memcpy(s->h, h, sizeof(h));
    s->length = 0;
    s->used = 0;
}

static void sha256_update(sha256 *s, const void *data, size_t n)
{
    const unsigned char *p = data;
    s->length += n;
    while (n) {
        size_t take = 64 - s->used < n ? 64 - s->used : n;
        memcpy(s->block + s->used, p, take);
        s->used += take;
        p += take;
        n -= take;
        if (s->used == 64) {
            sha256_block(s, s->block);
            s->used = 0;
        }
    }
}

static void sha256_final(sha256 *s, unsigned char digest[32])
{
    uint64_t bits = s->length * 8;
    unsigned char pad = 0x80;
    sha256_update(s, &pad, 1);
    pad = 0;
    while (s->used != 56)
        sha256_update(s, &pad, 1);
    unsigned char len[8];
    for (int i = 0; i < 8; i++)
        len[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha256_update(s, len, 8);
    for (int i = 0; i < 8; i++)
        for (int k = 0; k < 4; k++)
            digest[4 * i + k] = (unsigned char)(s->h[i] >> (24 - 8 * k));
}

/* --------------------------------------------------------------------- */
/* Log checksums                                                          */

#define SIGN_PREFIX "==== madrip log checksum (SHA-256) "
#define SIGN_SUFFIX " ===="

madrip_status madrip_rip_log_checksum(const char *text, size_t size, char *line,
                                      size_t line_size, madrip_error *err)
{
    if ((!text && size) || !line || !line_size)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no text or no place for the line");
    sha256 s;
    unsigned char d[32];
    sha256_init(&s);
    sha256_update(&s, text, size);
    sha256_final(&s, d);
    char hex[65];
    for (int i = 0; i < 32; i++)
        snprintf(hex + 2 * i, 3, "%02x", d[i]);
    int n = snprintf(line, line_size, SIGN_PREFIX "%s" SIGN_SUFFIX, hex);
    if (n < 0 || (size_t)n >= line_size) {
        line[0] = '\0';
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no room for the checksum line");
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_rip_log_verify(const char *text, size_t size,
                                    madrip_rip_log_check *result,
                                    madrip_error *err)
{
    if ((!text && size) || !result)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no text or no place for the result");
    *result = MADRIP_RIP_LOG_CHECK_UNSIGNED;
    /* The last line, line breaks after it aside. */
    size_t end = size;
    while (end && (text[end - 1] == '\n' || text[end - 1] == '\r'))
        end--;
    size_t start = end;
    while (start && text[start - 1] != '\n')
        start--;
    const size_t prefix = sizeof(SIGN_PREFIX) - 1;
    if (end - start < prefix ||
        memcmp(text + start, SIGN_PREFIX, prefix) != 0) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }
    char want[MADRIP_RIP_LOG_CHECKSUM_SIZE];
    madrip_status st =
        madrip_rip_log_checksum(text, start, want, sizeof(want), err);
    if (st != MADRIP_OK)
        return st;
    *result = end - start == strlen(want) &&
                      memcmp(text + start, want, end - start) == 0
                  ? MADRIP_RIP_LOG_CHECK_OK
                  : MADRIP_RIP_LOG_CHECK_CHANGED;
    madrip_clear_error(err);
    return MADRIP_OK;
}

/* --------------------------------------------------------------------- */
/* Cue sheets                                                             */

static void msf(madrip_strbuf *b, int32_t sectors)
{
    if (sectors < 0)
        sectors = 0;
    madrip_strbuf_addf(b, "%02d:%02d:%02d", sectors / (60 * 75),
                       sectors / 75 % 60, sectors % 75);
}

/* A quoted string: a cue sheet cannot escape '"'. */
static void quoted(madrip_strbuf *b, const char *s)
{
    madrip_strbuf_add(b, "\"");
    char one[2] = {0, 0};
    for (; *s; s++) {
        one[0] = *s == '"' ? '\'' : *s == '\r' || *s == '\n' ? ' ' : *s;
        madrip_strbuf_add(b, one);
    }
    madrip_strbuf_add(b, "\"");
}

static void line(madrip_strbuf *b, const char *indent, const char *key,
                 const char *value)
{
    madrip_strbuf_addf(b, "%s%s ", indent, key);
    quoted(b, value);
    madrip_strbuf_add(b, "\r\n");
}

static const char *file_type(const char *path)
{
    const char *dot = strrchr(path, '.');
    if (dot) {
        char ext[8];
        size_t n = 0;
        for (const char *c = dot + 1; *c && n < sizeof(ext) - 1; c++)
            ext[n++] = (char)tolower((unsigned char)*c);
        ext[n] = '\0';
        if (strcmp(ext, "mp3") == 0)
            return "MP3";
        if (strcmp(ext, "pcm") == 0 || strcmp(ext, "bin") == 0 ||
            strcmp(ext, "raw") == 0)
            return "BINARY";
        if (strcmp(ext, "aiff") == 0 || strcmp(ext, "aif") == 0)
            return "AIFF";
    }
    return "WAVE"; /* .wav, and .flac as every player takes it */
}

/* The 13 digits of a CATALOG: the disc's MCN, else an EAN-13 or UPC-A
 * barcode (12 digits, made 13 with a 0 in front). */
static bool catalog(const madrip_toc *toc, const madrip_tags *album,
                    char out[14])
{
    if (strlen(toc->mcn) == 13) {
        memcpy(out, toc->mcn, 14);
        return true;
    }
    const char *bc = album ? madrip_tags_get(album, "BARCODE") : NULL;
    if (!bc)
        return false;
    size_t n = strlen(bc);
    for (size_t i = 0; i < n; i++)
        if (!isdigit((unsigned char)bc[i]))
            return false;
    if (n == 13) {
        memcpy(out, bc, 14);
        return true;
    }
    if (n == 12) {
        out[0] = '0';
        memcpy(out + 1, bc, 13);
        return true;
    }
    return false;
}

/* A cue sheet's first lines: REM GENRE, DATE, DISCID and COMMENT, then
 * CATALOG, PERFORMER and TITLE. */
static madrip_status cue_header(madrip_strbuf *bp, const madrip_toc *toc,
                                const madrip_tags *album, const char *comment,
                                madrip_error *err)
{
    madrip_disc_ids ids;
    madrip_status st = madrip_disc_ids_compute_into(toc, &ids, err);
    if (st != MADRIP_OK)
        return st;

    const char *v;
    if (album && (v = madrip_tags_get(album, "GENRE")))
        line(bp, "", "REM GENRE", v);
    if (album && (v = madrip_tags_get(album, "DATE")) && strlen(v) >= 4 &&
        isdigit((unsigned char)v[0]) && isdigit((unsigned char)v[1]) &&
        isdigit((unsigned char)v[2]) && isdigit((unsigned char)v[3]))
        madrip_strbuf_addf(bp, "REM DATE %.4s\r\n", v);
    madrip_strbuf_add(bp, "REM DISCID ");
    for (const char *c = ids.freedb; *c; c++) {
        char one[2] = {(char)toupper((unsigned char)*c), '\0'};
        madrip_strbuf_add(bp, one);
    }
    madrip_strbuf_add(bp, "\r\n");
    if (comment)
        line(bp, "", "REM COMMENT", comment);
    char cat[14];
    if (catalog(toc, album, cat))
        madrip_strbuf_addf(bp, "CATALOG %s\r\n", cat);
    const char *performer = NULL;
    if (album) {
        performer = madrip_tags_get(album, "ALBUMARTIST");
        if (!performer)
            performer = madrip_tags_get(album, "ARTIST");
        if (performer)
            line(bp, "", "PERFORMER", performer);
        if ((v = madrip_tags_get(album, "ALBUM")))
            line(bp, "", "TITLE", v);
    }

    return MADRIP_OK;
}

/* A track's lines but its indexes: TRACK, TITLE, PERFORMER, ISRC, FLAGS. */
/* @t's INDEX 02 on, where its file (which begins at sector @file_start)
 * has them. */
static void index_points(madrip_strbuf *b, const madrip_track *t,
                         int32_t file_start)
{
    for (int i = 0; i < t->index_count; i++) {
        madrip_strbuf_addf(b, "    INDEX %02d ", i + 2);
        msf(b, t->index_starts[i] - file_start);
        madrip_strbuf_add(b, "\r\n");
    }
}

static void cue_track(madrip_strbuf *bp, const madrip_track *t,
                      const madrip_tags *tags, bool deemphasized)
{
    bool pre = t->preemphasis && !deemphasized;
    const char *v;
    madrip_strbuf_addf(bp, "  TRACK %02d AUDIO\r\n", t->number);
    if (tags && (v = madrip_tags_get(tags, "TITLE")))
        line(bp, "    ", "TITLE", v);
    if (tags && (v = madrip_tags_get(tags, "ARTIST")))
        line(bp, "    ", "PERFORMER", v);
    /* The disc's own ISRC alone: a cue sheet describes the disc, and
     * the tags' (MusicBrainz's) may be another release's of the recording. */
    if (strlen(t->isrc) == 12)
        madrip_strbuf_addf(bp, "    ISRC %s\r\n", t->isrc);
    if (t->copy_permitted || pre || t->channels == 4)
        madrip_strbuf_addf(bp, "    FLAGS%s%s%s\r\n",
                           t->copy_permitted ? " DCP" : "",
                           t->channels == 4 ? " 4CH" : "", pre ? " PRE" : "");
}

/* A FILE line, for the audio file @path. */
static void cue_file(madrip_strbuf *b, const char *path)
{
    madrip_strbuf_add(b, "FILE ");
    quoted(b, path);
    madrip_strbuf_addf(b, " %s\r\n", file_type(path));
}

/* Write the cue sheet @b to @path, and free it. */
static madrip_status save_cue(const char *path, madrip_strbuf *b,
                              madrip_error *err)
{
    if (b->failed) {
        madrip_strbuf_free(b);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    FILE *out = madrip_fopen(path, "wb");
    madrip_status st = MADRIP_OK;
    if (!out)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                              N_("%s: cannot create"), path);
    if (st == MADRIP_OK && fwrite(b->s, 1, b->len, out) != b->len)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    if (out && fclose(out) != 0 && st == MADRIP_OK)
        st = madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                              N_("%s: cannot write"), path);
    madrip_strbuf_free(b);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

madrip_status madrip_cue_write(const char *path, const madrip_toc *toc,
                               const madrip_tags *album,
                               const madrip_cue_file *files, size_t count,
                               const char *comment, madrip_error *err)
{
    if (!path || !toc || (!files && count))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no path, TOC or files");

    /* The files must be the audio session's tracks, in order; before them
     * may come track 0's: the audio before track 1's INDEX 01, ripped.
     * Data tracks may have theirs, in their places. */
    bool htoa = count && files[0].number == 0;
    if (htoa && (!toc->track_count || !toc->tracks[0].audio ||
                 toc->tracks[0].start <= 0 || !files[0].path))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "a track 0 file, but no audio before the "
                                "first track's INDEX 01");
    size_t f = htoa ? 1 : 0;
    int last = -1;
    for (int i = 0; i < toc->track_count; i++) {
        if (toc->tracks[i].audio)
            last = i;
        else if (last >= 0)
            break;
    }
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        bool has = f < count && files[f].number == t->number && files[f].path;
        if (t->audio && i <= last && !has)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "a cue sheet needs the file of every "
                                    "audio track, in order: track %d's is "
                                    "missing",
                                    t->number);
        if (has &&
            (t->audio ? files[f].data_mode != 0
                      : files[f].data_mode != 1 && files[f].data_mode != 2))
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "track %d's file is %s", t->number,
                                    t->audio ? "data, for an audio track"
                                             : "not raw data (mode 1 or 2)");
        if (has && t->audio && i > last)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "track %d is audio after the data: not "
                                    "of the audio session",
                                    t->number);
        f += has;
    }
    if (f != count)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "more files than tracks, or out of order");

    madrip_strbuf b = {0};
    madrip_status st = cue_header(&b, toc, album, comment, err);
    if (st != MADRIP_OK)
        return st;

    f = htoa ? 1 : 0;
    if (htoa) {
        /* Track 1 begins in it: INDEX 00 at its start, as EAC writes it. */
        cue_file(&b, files[0].path);
    }
    /* The track whose file was the last written, if any. */
    const madrip_track *prev = NULL;
    for (int i = 0; i < toc->track_count && f < count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (files[f].number != t->number)
            continue; /* a data track not kept */
        const madrip_cue_file *file = &files[f];
        if (file->data_mode) {
            /* Its own BINARY file, from its INDEX 01; a pregap of its own,
             * after audio, is at the end of that audio's file, but for a
             * new session's, which is after the gap between them.  That
             * begins with REM SESSION, as IsoBuster writes it (a reader
             * that does not know it passes over it as a comment): the
             * first session's alone has none, so that one always means
             * the gap. */
            bool new_session = prev && t->session > prev->session;
            bool pregap = !new_session && prev && prev->audio &&
                          t->pregap >= prev->start && t->pregap < t->start;
            if (new_session)
                madrip_strbuf_addf(&b, "REM SESSION %02d\r\n", t->session);
            if (pregap) {
                madrip_strbuf_addf(&b,
                                   "  TRACK %02d MODE%d/2352\r\n"
                                   "    INDEX 00 ",
                                   t->number, file->data_mode);
                msf(&b, t->pregap - prev->start);
                madrip_strbuf_add(&b, "\r\n");
            }
            madrip_strbuf_add(&b, "FILE ");
            quoted(&b, file->path);
            madrip_strbuf_add(&b, " BINARY\r\n");
            if (!pregap)
                madrip_strbuf_addf(&b, "  TRACK %02d MODE%d/2352\r\n",
                                   t->number, file->data_mode);
            madrip_strbuf_add(&b, "    INDEX 01 00:00:00\r\n");
            prev = t;
            f++;
            continue;
        }

        /* A track's FILE comes before it, unless it has a pregap: that is
         * at the end of the previous FILE, and its own begins at INDEX 01
         * (EAC's "gaps appended" layout).  Track 1's, with a track 0, is
         * that file.  After a data track's file, which ends where the
         * pregap begins, the pregap is a PREGAP. */
        bool after_data = prev && !prev->audio;
        bool pregap = (prev && prev->audio && t->pregap >= prev->start &&
                       t->pregap < t->start) ||
                      (!prev && htoa);
        if (!pregap) {
            cue_file(&b, file->path);
        }
        cue_track(&b, t, file->tags, file->deemphasized);

        if (!prev && htoa) {
            madrip_strbuf_add(&b, "    INDEX 00 00:00:00\r\n");
            cue_file(&b, file->path);
        } else if (after_data) {
            if (t->pregap >= 0 && t->pregap < t->start) {
                madrip_strbuf_add(&b, "    PREGAP ");
                msf(&b, t->start - t->pregap);
                madrip_strbuf_add(&b, "\r\n");
            }
        } else if (!prev) {
            /* What is before the first track's INDEX 01 was not ripped:
             * silence, or the disc starting late. */
            if (t->start > 0) {
                madrip_strbuf_add(&b, "    PREGAP ");
                msf(&b, t->start);
                madrip_strbuf_add(&b, "\r\n");
            }
        } else if (pregap) {
            madrip_strbuf_add(&b, "    INDEX 00 ");
            msf(&b, t->pregap - prev->start);
            madrip_strbuf_add(&b, "\r\n");
            cue_file(&b, file->path);
        }
        madrip_strbuf_add(&b, "    INDEX 01 00:00:00\r\n");
        index_points(&b, t, t->start);
        prev = t;
        f++;
    }
    return save_cue(path, &b, err);
}

madrip_status madrip_cue_write_image(const char *path, const madrip_toc *toc,
                                     const madrip_tags *album, const char *file,
                                     int32_t start,
                                     const madrip_cue_file *tracks,
                                     size_t count, const char *comment,
                                     madrip_error *err)
{
    if (!path || !toc || !file || (!tracks && count) || start < 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no path, TOC or file");
    madrip_strbuf b = {0};
    madrip_status st = cue_header(&b, toc, album, comment, err);
    if (st != MADRIP_OK)
        return st;
    cue_file(&b, file);

    size_t f = 0;
    bool first = true;
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (!t->audio) {
            if (!first)
                break; /* the audio session ends */
            continue;
        }
        if (t->start < start) {
            madrip_strbuf_free(&b);
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "track %d starts before the file",
                                    t->number);
        }
        const madrip_tags *tags = f < count ? tracks[f].tags : NULL;
        bool deemphasized = f < count && tracks[f].deemphasized;
        f++;
        cue_track(&b, t, tags, deemphasized);
        /* INDEX 00: the pregap, where it is in the file; the first
         * track's from the file's start when the file begins before it. */
        int32_t index0 = t->pregap >= start && t->pregap < t->start ? t->pregap
                         : first && start < t->start                ? start
                                                                    : -1;
        if (index0 >= 0) {
            madrip_strbuf_add(&b, "    INDEX 00 ");
            msf(&b, index0 - start);
            madrip_strbuf_add(&b, "\r\n");
        }
        madrip_strbuf_add(&b, "    INDEX 01 ");
        msf(&b, t->start - start);
        madrip_strbuf_add(&b, "\r\n");
        index_points(&b, t, start);
        first = false;
    }
    return save_cue(path, &b, err);
}

/* --------------------------------------------------------------------- */
/* Cue sheets, public                                                     */

struct cue_entry {
    bool set;
    char *path; /* NULL with the one file */
    madrip_cue_kind kind;
    madrip_tags *tags;
};

struct madrip_cue_sheet {
    madrip_toc toc;
    madrip_tags *album;
    char comment[MADRIP_APP_NAME_MAX + MADRIP_APP_VERSION_MAX + 2];
    /* [0]: the hidden track; [i]: toc.tracks[i - 1]'s */
    struct cue_entry tracks[MADRIP_MAX_TRACKS + 1];
    char *image; /* madrip_cue_sheet_set_image()'s, or NULL */
    int32_t image_start;
};

madrip_cue_sheet *madrip_cue_sheet_new(madrip_ctx *ctx, const madrip_toc *toc,
                                       madrip_error *err)
{
    if (!toc || toc->track_count <= 0 || toc->track_count > MADRIP_MAX_TRACKS) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no TOC, or one without tracks");
        return NULL;
    }
    madrip_cue_sheet *c = calloc(1, sizeof(*c));
    if (!c) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    /* The first version's fields, which are all there are: a smaller
     * TOC (one made by hand) has them all the same. */
    memcpy(&c->toc, toc, sizeof(c->toc));
    c->toc.size = sizeof(c->toc);
    madrip_ctx_application(ctx, false, c->comment, sizeof(c->comment));
    madrip_clear_error(err);
    return c;
}

static void entry_clear(struct cue_entry *e)
{
    free(e->path);
    madrip_tags_free(e->tags);
    memset(e, 0, sizeof(*e));
}

void madrip_cue_sheet_free(madrip_cue_sheet *c)
{
    if (!c)
        return;
    madrip_tags_free(c->album);
    for (int i = 0; i <= MADRIP_MAX_TRACKS; i++)
        entry_clear(&c->tracks[i]);
    free(c->image);
    free(c);
}

madrip_status madrip_cue_sheet_set_album(madrip_cue_sheet *c,
                                         const madrip_tags *album,
                                         madrip_error *err)
{
    if (!c)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no cue sheet");
    madrip_tags *copy = NULL;
    if (album && !(copy = madrip_tags_copy(album, err)))
        return err ? err->status : MADRIP_ERR_NO_MEMORY;
    madrip_tags_free(c->album);
    c->album = copy;
    madrip_clear_error(err);
    return MADRIP_OK;
}

static bool session_one(const madrip_track *t)
{
    return t->session <= 1;
}

madrip_status madrip_cue_sheet_add_track(madrip_cue_sheet *c, int number,
                                         const char *path, madrip_cue_kind kind,
                                         const madrip_tags *tags,
                                         madrip_error *err)
{
    if (!c)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no cue sheet");
    if (kind < MADRIP_CUE_AUDIO || kind > MADRIP_CUE_DATA_MODE2)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no such kind of file: %d", (int)kind);
    bool data = kind >= MADRIP_CUE_DATA_MODE1;
    int slot;
    if (number == 0) {
        const madrip_track *first = &c->toc.tracks[0];
        if (!first->audio || first->start <= 0 || data)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "track 0, but no audio before the first "
                                    "track's INDEX 01");
        slot = 0;
    } else {
        const madrip_track *t = madrip_toc_track(&c->toc, number);
        if (!t)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "the disc has no track %d", number);
        if (t->audio == data)
            return madrip_set_error(
                err, MADRIP_ERR_INVALID_ARGUMENT, "track %d is %s", number,
                t->audio ? "audio, not data" : "data, not audio");
        slot = number - c->toc.first_track + 1;
    }
    struct cue_entry e = {true, NULL, kind, NULL};
    if ((path && !(e.path = madrip_strdup(path))) ||
        (tags && !(e.tags = madrip_tags_copy(tags, NULL)))) {
        entry_clear(&e);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    entry_clear(&c->tracks[slot]);
    c->tracks[slot] = e;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_cue_sheet_set_image(madrip_cue_sheet *c, const char *path,
                                         int32_t start, madrip_error *err)
{
    if (!c || !path || start < 0)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no cue sheet, no file, or a start before "
                                "the disc");
    char *copy = madrip_strdup(path);
    if (!copy)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    free(c->image);
    c->image = copy;
    c->image_start = start;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_cue_sheet_write(const madrip_cue_sheet *c,
                                     const char *path, madrip_error *err)
{
    if (!c || !path)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no cue sheet or no path");
    madrip_cue_file files[MADRIP_MAX_TRACKS + 1];
    size_t count = 0;
    if (!c->image && c->tracks[0].set && c->tracks[0].path)
        files[count++] = (madrip_cue_file){0, c->tracks[0].path,
                                           c->tracks[0].tags, false, 0};
    /* The audio tracks, with the data tracks that have files: a later
     * session's too, but not in a disc image's one file of audio. */
    for (int i = 0; i < c->toc.track_count; i++) {
        const madrip_track *t = &c->toc.tracks[i];
        const struct cue_entry *e = &c->tracks[i + 1];
        if (c->image && !session_one(t))
            break;
        if (!t->audio && (c->image || !e->set || !e->path))
            continue;
        if (c->image) {
            files[count++] = (madrip_cue_file){
                t->number, NULL, e->set ? e->tags : NULL,
                e->set && e->kind == MADRIP_CUE_AUDIO_DEEMPHASIZED, 0};
            continue;
        }
        if (!e->set || !e->path)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "a cue sheet needs the file of every "
                                    "audio track: track %d's is missing",
                                    t->number);
        files[count++] =
            (madrip_cue_file){t->number, e->path, e->tags,
                              e->kind == MADRIP_CUE_AUDIO_DEEMPHASIZED,
                              e->kind == MADRIP_CUE_DATA_MODE1   ? 1
                              : e->kind == MADRIP_CUE_DATA_MODE2 ? 2
                                                                 : 0};
    }
    return c->image ? madrip_cue_write_image(path, &c->toc, c->album, c->image,
                                             c->image_start, files, count,
                                             c->comment, err)
                    : madrip_cue_write(path, &c->toc, c->album, files, count,
                                       c->comment, err);
}
