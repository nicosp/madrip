/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CUETools database.  A lookup,
 *
 *   SERVER/lookup2.php?version=3&ctdb=1&fuzzy=0&metadata=none&toc=TOC
 *
 * answers 404 for a disc it does not know, or XML:
 *
 *   <ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#" ...>
 *    <entry confidence="71" crc32="00895376" id="26838" stride="5880"
 *           toc="0:13530:...:-266726:327374"
 *           trackcrcs="8cea3d17 47d5f2c2 ..." .../>
 *    ...
 *   </ctdb>
 *
 * with an entry per set of CRCs: its confidence is how many rips gave
 * them, trackcrcs one hex CRC per audio track.  The layout is CUETools'
 * own (CUETools.CTDB, CUETools.CDImage and CUETools.AccurateRip in
 * github.com/gchudov/cuetools.net): the TOC is CDImageLayout.ToString();
 * a track's CRC is AccurateRipVerify.CTDBCRC(track, 0, stride / 2,
 * laststride / 2), with a stride of 10 sectors and
 * laststride = stride + audio samples * 2 % stride.
 */

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "internal.h"

#include <madrip/ctdb.h>

#include "ctdb_private.h"
#include <madrip/core.h>
#include <madrip/analysis.h>

#define CTDB_STRIDE_SECTORS 10

static int hex_value(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return c - 'a' + 10;
    if (c >= 'A' && c <= 'F')
        return c - 'A' + 10;
    return -1;
}

/* @p needle in the @p size bytes at @p hay (memmem is not standard C). */
const char *ctdb_find(const char *hay, size_t size, const char *needle)
{
    size_t n = strlen(needle);
    for (size_t i = 0; n <= size && i <= size - n; i++)
        if (memcmp(hay + i, needle, n) == 0)
            return hay + i;
    return NULL;
}

struct madrip_ctdb {
    size_t count;
    ctdb_entry *entries;
};

madrip_status madrip_ctdb_toc(const madrip_toc *toc, char *buf, size_t size,
                              madrip_error *err)
{
    if (!toc || !buf || !size || toc->track_count < 1 ||
        toc->track_count > MADRIP_MAX_TRACKS)
        return madrip_fail_arguments(err, __func__);
    size_t n = 0;
    for (int i = 0; i <= toc->track_count; i++) {
        int w;
        /* Where it is on the disc: a disc image's data session after
         * the gap its TOC lacks, as CUETools has it. */
        long at = (long)madrip_toc_disc_start(toc, i);
        if (i < toc->track_count)
            w = snprintf(buf + n, size - n,
                         "%s%ld:", toc->tracks[i].audio ? "" : "-", at);
        else
            w = snprintf(buf + n, size - n, "%ld", at);
        if (w < 0 || (size_t)w >= size - n)
            return madrip_fail_arguments(err, __func__);
        n += (size_t)w;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_ctdb_track_window(const madrip_toc *toc, int number,
                              uint64_t *skip_start, uint64_t *skip_end)
{
    *skip_start = *skip_end = 0;
    if (!toc || number < 1)
        return;
    int audio = 0, nth = -1, first = -1, last = -1;
    for (int i = 0; i < toc->track_count; i++) {
        if (!toc->tracks[i].audio)
            continue;
        if (++audio == number)
            nth = i;
        if (first < 0)
            first = i;
        last = i;
    }
    if (nth < 0)
        return;
    if (number == 1)
        *skip_start = CTDB_STRIDE_SECTORS * 588;
    if (nth == last) {
        /* The audio's length, from the first audio track's start:
         * CUETools' AudioLength - Pregap (CDImage.cs), which a
         * mixed-mode disc's data track 1 is not in. */
        int32_t length = toc->tracks[last].start + toc->tracks[last].length -
                         toc->tracks[first].start;
        int32_t extra = length > 0 ? length % CTDB_STRIDE_SECTORS : 0;
        *skip_end = (uint64_t)(CTDB_STRIDE_SECTORS + extra) * 588;
    }
}

/* The value of attribute @name in the element from @p to @end (its
 * opening tag), or NULL; its length in *len. */
const char *ctdb_attribute(const char *p, const char *end, const char *name,
                           size_t *len)
{
    size_t nl = strlen(name);
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
            p++;
        const char *key = p;
        while (p < end && *p != '=' && *p != ' ' && *p != '>' && *p != '/')
            p++;
        size_t kl = (size_t)(p - key);
        if (p >= end || *p != '=') {
            if (p < end)
                p++;
            continue;
        }
        p++;
        if (p >= end || (*p != '"' && *p != '\''))
            return NULL;
        char q = *p++;
        const char *value = p;
        while (p < end && *p != q)
            p++;
        if (p >= end)
            return NULL;
        if (kl == nl && memcmp(key, name, nl) == 0) {
            *len = (size_t)(p - value);
            return value;
        }
        p++;
    }
    return NULL;
}

/* Base64 to bytes, up to @size of them: how many, or -1 if it is not
 * base64. */
static long base64(const char *v, size_t len, unsigned char *out, size_t size)
{
    size_t n = 0;
    unsigned acc = 0;
    int bits = 0;
    for (size_t i = 0; i < len && v[i] != '='; i++) {
        char c = v[i];
        int d = c >= 'A' && c <= 'Z'   ? c - 'A'
                : c >= 'a' && c <= 'z' ? c - 'a' + 26
                : c >= '0' && c <= '9' ? c - '0' + 52
                : c == '+'             ? 62
                : c == '/'             ? 63
                                       : -1;
        if (d < 0)
            return -1;
        acc = (acc << 6 | (unsigned)d) & 0xFFFFFF;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n == size)
                return -1;
            out[n++] = (unsigned char)(acc >> bits);
        }
    }
    return (long)n;
}

static bool parse_uint(const char *v, size_t len, uint32_t *out)
{
    uint64_t n = 0;
    if (!v || !len || len > 10)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9')
            return false;
        n = n * 10 + (uint64_t)(v[i] - '0');
    }
    if (n > UINT32_MAX)
        return false;
    *out = (uint32_t)n;
    return true;
}

/* The audio's length in a TOC string ("0:13530:...:-266726:327374"),
 * from its first audio track's start to the audio's end, as CUETools'
 * CDImageLayout has it (AudioLength - Pregap): an audio track before a
 * data track ends 11400 sectors before it (the gap between an Enhanced
 * CD's sessions).  0 if it cannot be read. */
static int32_t toc_audio_sectors(const char *s)
{
    long start[MADRIP_MAX_TRACKS + 1];
    bool data[MADRIP_MAX_TRACKS + 1];
    int n = 0;
    while (*s && n <= MADRIP_MAX_TRACKS) {
        data[n] = *s == '-';
        if (data[n])
            s++;
        char *end;
        start[n] = strtol(s, &end, 10);
        if (end == s || start[n] < 0 || (*end && *end != ':'))
            return 0;
        n++;
        s = *end ? end + 1 : end;
    }
    if (*s || n < 2)
        return 0;
    int tracks = n - 1, first = -1, last = -1; /* start[tracks]: lead-out */
    for (int i = 0; i < tracks; i++)
        if (!data[i]) {
            if (first < 0)
                first = i;
            last = i;
        }
    if (first < 0)
        return 0;
    long end = last + 1 < tracks && data[last + 1] ? start[last + 1] - 11400
                                                   : start[last + 1];
    return end > start[first] ? (int32_t)(end - start[first]) : 0;
}

/* What repair needs of an entry, where it has it: its id, CRC, stride,
 * syndromes and parity file. */
static void parse_repair(const char *p, const char *end, ctdb_entry *e)
{
    size_t len;
    const char *v = ctdb_attribute(p, end, "id", &len);
    uint32_t n;
    if (parse_uint(v, len, &n))
        e->id = n;
    v = ctdb_attribute(p, end, "crc32", &len);
    if (v && len && len <= 8) {
        uint32_t crc = 0;
        size_t i = 0;
        for (; i < len && hex_value(v[i]) >= 0; i++)
            crc = crc << 4 | (uint32_t)hex_value(v[i]);
        if (i == len) {
            e->crc32 = crc;
            e->has_crc32 = true;
        }
    }
    v = ctdb_attribute(p, end, "stride", &len);
    if (parse_uint(v, len, &n))
        e->stride = n;
    v = ctdb_attribute(p, end, "npar", &len);
    if (parse_uint(v, len, &n))
        e->npar = n;
    v = ctdb_attribute(p, end, "syndrome", &len);
    unsigned char b[2 * CTDB_MAX_NPAR];
    long got = v ? base64(v, len, b, sizeof(b)) : -1;
    if (got > 0 && got % 2 == 0) {
        e->syndromes = (int)(got / 2);
        for (int i = 0; i < e->syndromes; i++)
            e->syndrome[i] = (uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
    }
    v = ctdb_attribute(p, end, "hasparity", &len);
    if (v && len && len < sizeof(e->parity_url)) {
        memcpy(e->parity_url, v, len);
        e->parity_url[len] = 0;
    }
    v = ctdb_attribute(p, end, "toc", &len);
    if (v && len && len < sizeof(e->toc)) {
        memcpy(e->toc, v, len);
        e->toc[len] = 0;
        e->audio_sectors = toc_audio_sectors(e->toc);
    }
}

static bool parse_entry(const char *p, const char *end, ctdb_entry *e)
{
    size_t len;
    memset(e, 0, sizeof(*e));
    parse_repair(p, end, e);
    const char *v = ctdb_attribute(p, end, "confidence", &len);
    if (!v || !len || len > 9)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9')
            return false;
        e->confidence = e->confidence * 10 + (v[i] - '0');
    }
    /* So that no sum of CTDB_MAX_ENTRIES of them overflows. */
    if (e->confidence > CTDB_MAX_CONFIDENCE)
        e->confidence = CTDB_MAX_CONFIDENCE;
    v = ctdb_attribute(p, end, "trackcrcs", &len);
    if (!v)
        return false;
    const char *ve = v + len;
    while (v < ve) {
        while (v < ve && *v == ' ')
            v++;
        if (v >= ve)
            break;
        uint32_t crc = 0;
        int digits = 0;
        for (; v < ve && *v != ' '; v++, digits++) {
            int d = hex_value(*v);
            if (d < 0 || digits == 8)
                return false;
            crc = crc << 4 | (uint32_t)d;
        }
        if (e->tracks == MADRIP_MAX_TRACKS)
            return false;
        e->crcs[e->tracks++] = crc;
    }
    return e->tracks > 0;
}

madrip_ctdb *madrip_ctdb_parse(const char *xml, size_t size, madrip_error *err)
{
    if (!xml && size) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    const char *end = xml + size;
    const char *root = ctdb_find(xml, size, "<ctdb");
    if (!root) {
        madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_ANSWER_UNREADABLE,
                    N_("%s: the answer is not one madrip can read"), "CTDB");
        return NULL;
    }
    madrip_ctdb *d = calloc(1, sizeof(*d));
    if (!d) {
        madrip_fail_memory(err);
        return NULL;
    }
    const char *p = root;
    for (;;) {
        const char *tag = ctdb_find(p, (size_t)(end - p), "<entry");
        if (!tag)
            break;
        p = tag + 6;
        if (p >= end || (*p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' &&
                         *p != '/' && *p != '>'))
            continue;
        const char *close = memchr(p, '>', (size_t)(end - p));
        if (!close)
            break;
        ctdb_entry e;
        bool ok = parse_entry(p, close, &e);
        p = close + 1;
        if (!ok)
            continue; /* one we cannot read: as if it were not there */
        ctdb_entry *grown =
            realloc(d->entries, (d->count + 1) * sizeof(*grown));
        if (!grown) {
            madrip_ctdb_free(d);
            madrip_fail_memory(err);
            return NULL;
        }
        d->entries = grown;
        d->entries[d->count++] = e;
        if (d->count == CTDB_MAX_ENTRIES)
            break;
    }
    madrip_clear_error(err);
    return d;
}

/* @base without the slashes at its end. */
static int base_length(const char *base)
{
    size_t n = strlen(base);
    while (n > 0 && base[n - 1] == '/')
        n--;
    return n < INT_MAX ? (int)n : INT_MAX;
}

static madrip_ctdb *fetch(madrip_ctx *ctx, const madrip_toc *toc,
                          const char *server, bool fuzzy,
                          madrip_cancel_cb cancel, void *opaque,
                          madrip_error *err)
{
    if (!ctx || !toc) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    char tocs[MADRIP_CTDB_TOC_SIZE];
    if (madrip_ctdb_toc(toc, tocs, sizeof(tocs), err) != MADRIP_OK)
        return NULL;
    if (!server || !*server)
        server = MADRIP_CTDB_SERVER;
    char url[MADRIP_CTDB_TOC_SIZE + 512];
    /* The TOC is digits, '-' and ':' alone: nothing to escape. */
    snprintf(url, sizeof(url),
             "%.*s/lookup2.php?version=3&ctdb=1&fuzzy=%d&metadata=none&toc=%s",
             base_length(server), server, fuzzy, tocs);
    madrip_http_response res;
    if (madrip_http_get(ctx, url, "application/xml", cancel, opaque, &res,
                        err) != MADRIP_OK)
        return NULL;
    madrip_ctdb *db = NULL;
    if (res.status == 200)
        db = madrip_ctdb_parse(res.body, res.size, err);
    else if (res.status == 404)
        db = madrip_ctdb_parse("<ctdb/>", 7, err);
    else
        madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                    N_("%s: %s answered %ld"), "CTDB", server, res.status);
    madrip_http_response_free(&res);
    return db;
}

const ctdb_entry *ctdb_entry_at(const madrip_ctdb *db, size_t i)
{
    return db && i < db->count ? &db->entries[i] : NULL;
}

/* What follows http:// or https:// in @url, or NULL if neither starts it. */
static const char *after_scheme(const char *url)
{
    static const char *const schemes[] = {"https://", "http://"};
    for (size_t i = 0; i < 2; i++) {
        size_t n = strlen(schemes[i]);
        if (starts_nocase(url, schemes[i]))
            return url + n;
    }
    return NULL;
}

static bool is_https(const char *url)
{
    return starts_nocase(url, "https://");
}

madrip_status ctdb_parity_url(const ctdb_entry *e, const char *server,
                              const char *parity_server, char *url, size_t size,
                              madrip_error *err)
{
    static const char *const real[] = {"p.cuetools.net/", "p.cue.tools/"};
    if (!server || !*server)
        server = MADRIP_CTDB_SERVER;
    if (parity_server && !*parity_server)
        parity_server = NULL;
    if (parity_server && !after_scheme(parity_server))
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_URL,
            N_("%s: %s is an http:// or https:// URL, not \"%s\""), "ctdb",
            "parity-server", parity_server);
    const char *given = e->parity_url;
    const char *host = after_scheme(given);
    const char *path = *given == '/' ? given : host ? strchr(host, '/') : NULL;
    if (!path)
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CTDB_PARITY,
                           N_("CTDB: entry %lu's parity cannot be used"),
                           (unsigned long)e->id);
    const char *base = parity_server;
    for (size_t i = 0; !base && host && i < 2; i++)
        if (starts_nocase(host, real[i]))
            base = MADRIP_CTDB_PARITY_SERVER;
    if (!base && !host)
        base = server;
    int n;
    if (base)
        n = snprintf(url, size, "%.*s%s", base_length(base), base, path);
    else if (is_https(server) && !is_https(given))
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED,
                           MADRIP_E_CTDB_PARITY_HTTP,
                           N_("CTDB: entry %lu's parity is not at an https "
                              "address: %s"),
                           (unsigned long)e->id, given);
    else
        n = snprintf(url, size, "%s", given);
    if (n < 0 || (size_t)n >= size)
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CTDB_PARITY,
                           N_("CTDB: entry %lu's parity cannot be used"),
                           (unsigned long)e->id);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status ctdb_fetch_parity(madrip_ctx *ctx, const ctdb_entry *e,
                                const char *server, const char *parity_server,
                                madrip_cancel_cb cancel, void *opaque,
                                uint16_t **syndromes, madrip_error *err)
{
    *syndromes = NULL;
    if (!e->parity_url[0] || e->npar < 1 || e->npar > CTDB_MAX_NPAR ||
        e->stride != CTDB_STRIDE_SAMPLES)
        return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_CTDB_PARITY,
                           N_("CTDB: entry %lu's parity cannot be used"),
                           (unsigned long)e->id);
    char url[1024];
    madrip_status st =
        ctdb_parity_url(e, server, parity_server, url, sizeof(url), err);
    if (st != MADRIP_OK)
        return st;
    madrip_http_response res;
    st = madrip_http_get(ctx, url, "application/octet-stream", cancel, opaque,
                         &res, err);
    if (st != MADRIP_OK)
        return st;
    /* npar syndromes a column, syndrome-major, little-endian. */
    size_t words = (size_t)e->npar * CTDB_STRIDE_SAMPLES * 2;
    if (res.status != 200)
        st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                         N_("%s: %s answered %ld"), "CTDB", url, res.status);
    else if (res.size != words * 2)
        st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CTDB_PARITY,
                         N_("CTDB: entry %lu's parity cannot be used"),
                         (unsigned long)e->id);
    uint16_t *s = st == MADRIP_OK ? malloc(words * sizeof(*s)) : NULL;
    if (st == MADRIP_OK && !s)
        st = madrip_fail_memory(err);
    if (s) {
        const unsigned char *b = (const unsigned char *)res.body;
        for (size_t i = 0; i < words; i++)
            s[i] = (uint16_t)(b[2 * i] | b[2 * i + 1] << 8);
        /* Its column 0 is the entry's own. */
        for (int x = 0; x < e->syndromes && x < (int)e->npar; x++)
            if (s[(size_t)x * CTDB_STRIDE_SAMPLES * 2] != e->syndrome[x]) {
                st = madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_CTDB_PARITY,
                                 N_("CTDB: entry %lu's parity cannot be used"),
                                 (unsigned long)e->id);
                free(s);
                s = NULL;
                break;
            }
    }
    madrip_http_response_free(&res);
    *syndromes = s;
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

madrip_ctdb *madrip_ctdb_fetch(madrip_ctx *ctx, const madrip_toc *toc,
                               const madrip_fetch_options *options,
                               madrip_error *err)
{
    madrip_fetch_options fo;
    if (!madrip_fetch_options_in(options, &fo, err))
        return NULL;
    return fetch(ctx, toc, fo.server, false, fo.cancel, fo.cancel_data, err);
}

madrip_ctdb *ctdb_fetch_fuzzy(madrip_ctx *ctx, const madrip_toc *toc,
                              const char *server, madrip_cancel_cb cancel,
                              void *opaque, madrip_error *err)
{
    return fetch(ctx, toc, server, true, cancel, opaque, err);
}

void madrip_ctdb_free(madrip_ctdb *db)
{
    if (!db)
        return;
    free(db->entries);
    free(db);
}

size_t madrip_ctdb_count(const madrip_ctdb *db)
{
    return db ? db->count : 0;
}

void madrip_ctdb_verify_into(const madrip_ctdb *db, int number, uint32_t crc,
                             madrip_ctdb_result *result)
{
    memset(result, 0, sizeof(*result));
    result->size = sizeof(*result);
    if (!db || number < 1)
        return;
    for (size_t i = 0; i < db->count; i++) {
        const ctdb_entry *e = &db->entries[i];
        if ((size_t)number > e->tracks)
            continue;
        result->in_database = true;
        result->total += e->confidence;
        if (e->crcs[number - 1] == crc)
            result->confidence += e->confidence;
    }
    result->accurate = result->confidence > 0;
    result->confidence_unshifted = result->confidence;
}

madrip_ctdb_result *madrip_ctdb_verify(const madrip_ctdb *db, int number,
                                       const madrip_checksums *sums,
                                       madrip_error *err)
{
    if (!sums) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_ctdb_result r;
    madrip_ctdb_verify_into(db, number, sums->ctdb_crc32, &r);
    madrip_ctdb_result *copy = madrip_result_dup(&r, sizeof(r), err);
    if (copy)
        madrip_clear_error(err);
    return copy;
}
