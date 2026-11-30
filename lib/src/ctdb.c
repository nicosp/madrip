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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "internal.h"

#include <madrip/ctdb.h>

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
static const char *find(const char *hay, size_t size, const char *needle)
{
    size_t n = strlen(needle);
    for (size_t i = 0; n <= size && i <= size - n; i++)
        if (memcmp(hay + i, needle, n) == 0)
            return hay + i;
    return NULL;
}

typedef struct ctdb_entry {
    uint32_t confidence;
    size_t tracks;
    uint32_t crcs[MADRIP_MAX_TRACKS];
} ctdb_entry;

struct madrip_ctdb {
    size_t count;
    ctdb_entry *entries;
};

madrip_status madrip_ctdb_toc(const madrip_toc *toc, char *buf, size_t size,
                              madrip_error *err)
{
    if (!toc || !buf || !size || toc->track_count < 1 ||
        toc->track_count > MADRIP_MAX_TRACKS)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no TOC, or no room for its string");
    size_t n = 0;
    for (int i = 0; i <= toc->track_count; i++) {
        int w;
        if (i < toc->track_count)
            w = snprintf(buf + n, size - n, "%s%ld:",
                         toc->tracks[i].audio ? "" : "-",
                         (long)toc->tracks[i].start);
        else
            w = snprintf(buf + n, size - n, "%ld", (long)toc->leadout);
        if (w < 0 || (size_t)w >= size - n)
            return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                    "no room for the CTDB's TOC");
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
    int audio = 0, nth = -1, last = -1;
    for (int i = 0; i < toc->track_count; i++) {
        if (!toc->tracks[i].audio)
            continue;
        if (++audio == number)
            nth = i;
        last = i;
    }
    if (nth < 0)
        return;
    if (number == 1)
        *skip_start = CTDB_STRIDE_SECTORS * 588;
    if (nth == last) {
        /* The audio's length, from the first track's start: CUETools'
         * AudioLength - Pregap. */
        int32_t length = toc->tracks[last].start + toc->tracks[last].length -
                         toc->tracks[0].start;
        int32_t extra = length > 0 ? length % CTDB_STRIDE_SECTORS : 0;
        *skip_end = (uint64_t)(CTDB_STRIDE_SECTORS + extra) * 588;
    }
}

/* The value of attribute @name in the element from @p to @end (its
 * opening tag), or NULL; its length in *len. */
static const char *attribute(const char *p, const char *end,
                             const char *name, size_t *len)
{
    size_t nl = strlen(name);
    while (p < end) {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' ||
                           *p == '\n'))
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

static bool parse_entry(const char *p, const char *end, ctdb_entry *e)
{
    size_t len;
    memset(e, 0, sizeof(*e));
    const char *v = attribute(p, end, "confidence", &len);
    if (!v || !len || len > 9)
        return false;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9')
            return false;
        e->confidence = e->confidence * 10 + (uint32_t)(v[i] - '0');
    }
    v = attribute(p, end, "trackcrcs", &len);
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

madrip_status madrip_ctdb_parse(const char *xml, size_t size,
                                madrip_ctdb **db, madrip_error *err)
{
    if (!db || (!xml && size))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no answer or no place for the entries");
    *db = NULL;
    const char *end = xml + size;
    const char *root = find(xml, size, "<ctdb");
    if (!root)
        return madrip_set_error(err, MADRIP_ERR_PARSE,
                                "CTDB: the answer is not its XML");
    madrip_ctdb *d = calloc(1, sizeof(*d));
    if (!d)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    const char *p = root;
    for (;;) {
        const char *tag = find(p, (size_t)(end - p), "<entry");
        if (!tag)
            break;
        p = tag + 6;
        if (p >= end || (*p != ' ' && *p != '\t' && *p != '\r' &&
                         *p != '\n' && *p != '/' && *p != '>'))
            continue;
        const char *close = memchr(p, '>', (size_t)(end - p));
        if (!close)
            break;
        ctdb_entry e;
        bool ok = parse_entry(p, close, &e);
        p = close + 1;
        if (!ok)
            continue; /* one we cannot read: as if it were not there */
        ctdb_entry *grown = realloc(d->entries,
                                    (d->count + 1) * sizeof(*grown));
        if (!grown) {
            madrip_ctdb_free(d);
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                    "out of memory");
        }
        d->entries = grown;
        d->entries[d->count++] = e;
    }
    *db = d;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_ctdb_fetch(madrip_ctx *ctx, const madrip_toc *toc,
                                const char *server, madrip_cancel_cb cancel,
                                void *opaque, madrip_ctdb **db,
                                madrip_error *err)
{
    if (!ctx || !toc || !db)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no context, TOC or place for the entries");
    *db = NULL;
    char tocs[MADRIP_CTDB_TOC_SIZE];
    madrip_status st = madrip_ctdb_toc(toc, tocs, sizeof(tocs), err);
    if (st != MADRIP_OK)
        return st;
    if (!server)
        server = MADRIP_CTDB_SERVER;
    char url[MADRIP_CTDB_TOC_SIZE + 512];
    /* The TOC is digits, '-' and ':' alone: nothing to escape. */
    snprintf(url, sizeof(url),
             "%s/lookup2.php?version=3&ctdb=1&fuzzy=0&metadata=none&toc=%s",
             server, tocs);
    madrip_http_response res;
    st = madrip_http_get(ctx, url, "application/xml", cancel, opaque, &res,
                         err);
    if (st != MADRIP_OK)
        return st;
    if (res.status == 200)
        st = madrip_ctdb_parse(res.body, res.size, db, err);
    else if (res.status == 404)
        st = madrip_ctdb_parse("<ctdb/>", 7, db, err);
    else
        st = madrip_set_error(err, MADRIP_ERR_NETWORK, "CTDB: %s answered %ld",
                              server, res.status);
    madrip_http_response_free(&res);
    return st;
}

void madrip_ctdb_free(madrip_ctdb *db)
{
    if (!db)
        return;
    free(db->entries);
    free(db);
}

size_t madrip_ctdb_entries(const madrip_ctdb *db)
{
    return db ? db->count : 0;
}

void madrip_ctdb_verify(const madrip_ctdb *db, int number, uint32_t crc,
                        madrip_ctdb_result *result)
{
    memset(result, 0, sizeof(*result));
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
}
