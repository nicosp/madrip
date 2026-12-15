/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AccurateRip.  A disc's dBAR file is a list of pressings, each:
 *
 *   uint8  track count
 *   uint32 disc ID 1, disc ID 2, CDDB ID          (little-endian)
 *   per track:
 *     uint8  confidence: how many rips gave this checksum
 *     uint32 the track's checksum, v1 or v2
 *     uint32 the checksum of the track's sector 450 (as v1, multiplying
 *            by 1 to 588), to find a drive's offset
 *
 * DriveOffsets.bin is a list of 69-byte records: int16 offset, the drive's
 * name as "VENDOR   - MODEL" in 33 bytes, uint32 submissions, padding.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "http.h"
#include "internal.h"
#include <madrip/core.h>
#include <madrip/analysis.h>
#include <madrip/metadata.h>
#include <madrip/accuraterip.h>

typedef struct ar_entry {
    uint8_t confidence;
    uint32_t crc;
    uint32_t crc450;
} ar_entry;

typedef struct ar_pressing {
    int tracks;
    ar_entry *entries;
} ar_pressing;

struct madrip_accuraterip {
    ar_pressing *pressings;
    size_t count, capacity;
};

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

void madrip_accuraterip_free(madrip_accuraterip *db)
{
    if (!db)
        return;
    for (size_t i = 0; i < db->count; i++)
        free(db->pressings[i].entries);
    free(db->pressings);
    free(db);
}

size_t madrip_accuraterip_count(const madrip_accuraterip *db)
{
    return db ? db->count : 0;
}

uint32_t ar_crc450(const madrip_accuraterip *db, size_t pressing, int nth)
{
    if (!db || pressing >= db->count || nth < 1)
        return 0;
    const ar_pressing *p = &db->pressings[pressing];
    if (nth > p->tracks || !p->entries[nth - 1].confidence)
        return 0;
    return p->entries[nth - 1].crc450;
}

/* Add a dBAR file's pressings to @db. */
static madrip_status add_dbar(madrip_accuraterip *db, const unsigned char *p,
                              size_t size, madrip_error *err)
{
    size_t pos = 0;
    while (pos < size) {
        if (size - pos < 13)
            return madrip_set_error(err, MADRIP_ERR_PARSE,
                                    "AccurateRip: a truncated entry");
        int tracks = p[pos];
        size_t need = 13 + (size_t)tracks * 9;
        if (tracks == 0 || size - pos < need)
            return madrip_set_error(err, MADRIP_ERR_PARSE,
                                    "AccurateRip: a truncated entry");
        if (db->count == db->capacity) {
            size_t cap = db->capacity ? db->capacity * 2 : 8;
            ar_pressing *n = realloc(db->pressings, cap * sizeof(*n));
            if (!n)
                return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                        "out of memory");
            db->pressings = n;
            db->capacity = cap;
        }
        ar_entry *e = calloc((size_t)tracks, sizeof(*e));
        if (!e)
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                    "out of memory");
        const unsigned char *t = p + pos + 13;
        for (int i = 0; i < tracks; i++, t += 9) {
            e[i].confidence = t[0];
            e[i].crc = le32(t + 1);
            e[i].crc450 = le32(t + 5);
        }
        db->pressings[db->count].tracks = tracks;
        db->pressings[db->count].entries = e;
        db->count++;
        pos += need;
    }
    return MADRIP_OK;
}

madrip_accuraterip *madrip_accuraterip_parse(const void *data, size_t size,
                                             madrip_error *err)
{
    if (!data && size) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no data");
        return NULL;
    }
    madrip_accuraterip *d = calloc(1, sizeof(*d));
    if (!d) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    if (add_dbar(d, data, size, err) != MADRIP_OK) {
        madrip_accuraterip_free(d);
        return NULL;
    }
    madrip_clear_error(err);
    return d;
}

static madrip_status fetch_one(madrip_ctx *ctx, madrip_accuraterip *db,
                               const char *server,
                               int tracks, uint32_t id1, uint32_t id2,
                               uint32_t cddb, madrip_cancel_cb cancel,
                               void *opaque, madrip_error *err)
{
    char url[512];
    snprintf(url, sizeof(url),
             "%s/accuraterip/%x/%x/%x/dBAR-%03d-%08x-%08x-%08x.bin", server,
             (unsigned)(id1 & 0xF), (unsigned)(id1 >> 4 & 0xF),
             (unsigned)(id1 >> 8 & 0xF), tracks, (unsigned)id1, (unsigned)id2,
             (unsigned)cddb);
    madrip_http_response res;
    madrip_status st = madrip_http_get(ctx, url, NULL, cancel, opaque, &res,
                                       err);
    if (st != MADRIP_OK)
        return st;
    if (res.status == 200)
        st = add_dbar(db, (const unsigned char *)res.body, res.size, err);
    else if (res.status != 404)
        st = madrip_set_error(err, MADRIP_ERR_NETWORK,
                              "AccurateRip: %s answered %ld", server,
                              res.status);
    madrip_http_response_free(&res);
    return st;
}

madrip_accuraterip *
madrip_accuraterip_fetch(madrip_ctx *ctx, const madrip_toc *toc,
                         const madrip_fetch_options *options, madrip_error *err)
{
    madrip_fetch_options fo;
    if (!madrip_fetch_options_in(options, &fo, err))
        return NULL;
    const char *server = fo.server;
    madrip_cancel_cb cancel = fo.cancel;
    void *cancel_data = fo.cancel_data;
    if (!ctx || !toc) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context or TOC");
        return NULL;
    }
    madrip_disc_ids ids;
    if (madrip_disc_ids_compute(toc, &ids, err) != MADRIP_OK)
        return NULL;
    if (!server)
        server = MADRIP_ACCURATERIP_SERVER;

    madrip_accuraterip *d = calloc(1, sizeof(*d));
    if (!d) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    madrip_status st = fetch_one(
        ctx, d, server, ids.audio_tracks, ids.accuraterip_id1,
        ids.accuraterip_id2, ids.accuraterip_cddb, cancel, cancel_data, err);
    if (st == MADRIP_OK &&
        (ids.accuraterip_session_id1 != ids.accuraterip_id1 ||
         ids.accuraterip_session_cddb != ids.accuraterip_cddb))
        st = fetch_one(ctx, d, server, ids.audio_tracks,
                       ids.accuraterip_session_id1, ids.accuraterip_session_id2,
                       ids.accuraterip_session_cddb, cancel, cancel_data, err);
    if (st != MADRIP_OK) {
        madrip_accuraterip_free(d);
        return NULL;
    }
    madrip_clear_error(err);
    return d;
}

void madrip_ar_verify_into(const madrip_accuraterip *db, int number,
                           const madrip_checksums *sums,
                           madrip_ar_result *result)
{
    memset(result, 0, sizeof(*result));
    result->size = sizeof(*result);
    if (!db || !sums || number < 1)
        return;
    result->silent = sums->accuraterip_v1 == 0 && sums->accuraterip_v2 == 0;
    int32_t v1 = 0, v2 = 0;
    for (size_t i = 0; i < db->count; i++) {
        const ar_pressing *p = &db->pressings[i];
        if (number > p->tracks)
            continue;
        const ar_entry *e = &p->entries[number - 1];
        if (!e->confidence)
            continue;
        result->in_database = true;
        result->total += e->confidence;
        if (e->crc == sums->accuraterip_v2)
            v2 += e->confidence;
        else if (e->crc == sums->accuraterip_v1)
            v1 += e->confidence;
    }
    if (v2 || v1) {
        result->accurate = true;
        result->version = v2 ? 2 : 1;
        result->confidence_v2 = v2;
        result->confidence_v1 = v1;
        result->confidence = v1 + v2;
    }
}

madrip_ar_result *madrip_accuraterip_verify(const madrip_accuraterip *db,
                                            int number,
                                            const madrip_checksums *sums,
                                            madrip_error *err)
{
    madrip_ar_result r;
    madrip_ar_verify_into(db, number, sums, &r);
    madrip_ar_result *copy = madrip_result_dup(&r, sizeof(r), err);
    if (copy)
        madrip_clear_error(err);
    return copy;
}

/* --------------------------------------------------------------------- */
/* Drive offsets                                                          */

#define OFFSET_RECORD 69

/* "Optiarc  - DVD RW  AD-7740H" to "optiarc - dvd rw ad-7740h". */
static void normalize(const char *in, size_t n, char *out, size_t size)
{
    size_t o = 0;
    bool space = true; /* drop leading spaces */
    for (size_t i = 0; i < n && in[i] && o + 1 < size; i++) {
        unsigned char c = (unsigned char)in[i];
        if (isspace(c)) {
            space = true;
            continue;
        }
        if (space && o > 0)
            out[o++] = ' ';
        if (o + 1 < size)
            out[o++] = (char)tolower(c);
        space = false;
    }
    out[o] = '\0';
}

bool madrip_offset_find(const void *data, size_t size,
                        const madrip_drive_info *info, int32_t *offset,
                        uint32_t *submissions)
{
    if (!data || !info || !info->vendor[0])
        return false;
    char want[96], name[96], joined[64];
    snprintf(joined, sizeof(joined), "%s - %s", info->vendor, info->model);
    normalize(joined, sizeof(joined), want, sizeof(want));
    const unsigned char *p = data;
    for (size_t pos = 0; pos + OFFSET_RECORD <= size; pos += OFFSET_RECORD) {
        normalize((const char *)p + pos + 2, 33, name, sizeof(name));
        if (strcmp(name, want) != 0)
            continue;
        int32_t o = (int16_t)(uint16_t)(p[pos] | p[pos + 1] << 8);
        if (offset)
            *offset = o;
        if (submissions)
            *submissions = le32(p + pos + 35);
        return true;
    }
    return false;
}

/* The list is fetched once per context and server. */
madrip_status madrip_offset_lookup(madrip_ctx *ctx,
                                   const madrip_drive_info *info,
                                   const madrip_fetch_options *options,
                                   bool *found, int32_t *offset,
                                   uint32_t *submissions, madrip_error *err)
{
    madrip_fetch_options fo;
    if (!madrip_fetch_options_in(options, &fo, err))
        return MADRIP_ERR_INVALID_ARGUMENT;
    const char *server = fo.server;
    madrip_cancel_cb cancel = fo.cancel;
    void *cancel_data = fo.cancel_data;
    if (!ctx || !info || !found)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no context or drive information");
    *found = false;
    if (!server)
        server = MADRIP_ACCURATERIP_SERVER;

    /* In the cache?  The lock is never held over a request, which takes
     * it too (for the User-Agent), and would hold up the context. */
    madrip_mutex_lock(&ctx->lock);
    bool cached = ctx->offsets_data && strcmp(ctx->offsets_server, server) == 0;
    if (cached)
        *found = madrip_offset_find(ctx->offsets_data, ctx->offsets_size, info,
                                    offset, submissions);
    madrip_mutex_unlock(&ctx->lock);
    if (cached) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }

    char url[512];
    snprintf(url, sizeof(url), "%s/accuraterip/DriveOffsets.bin", server);
    madrip_http_response res;
    madrip_status st =
        madrip_http_get(ctx, url, NULL, cancel, cancel_data, &res, err);
    if (st == MADRIP_OK && res.status != 200)
        st = madrip_set_error(err, MADRIP_ERR_NETWORK,
                              "AccurateRip: %s answered %ld for the drive "
                              "offsets", server, res.status);
    char *copy = st == MADRIP_OK ? madrip_strdup(server) : NULL;
    if (st == MADRIP_OK && !copy)
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    if (st != MADRIP_OK) {
        madrip_http_response_free(&res);
        return st;
    }

    *found = madrip_offset_find(res.body, res.size, info, offset, submissions);
    /* Keep it, unless another thread got there first. */
    madrip_mutex_lock(&ctx->lock);
    if (!ctx->offsets_data || strcmp(ctx->offsets_server, server) != 0) {
        free(ctx->offsets_data);
        free(ctx->offsets_server);
        ctx->offsets_data = res.body;
        ctx->offsets_size = res.size;
        ctx->offsets_server = copy;
        res.body = NULL;
        copy = NULL;
    }
    madrip_mutex_unlock(&ctx->lock);
    free(copy);
    madrip_http_response_free(&res);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

/* --------------------------------------------------------------------- */
/* Finding the offset                                                     */

#define MARGIN_SECTORS (MADRIP_MAX_OFFSET / MADRIP_FRAMES_PER_SECTOR)
#define SPAN_SECTORS (2 * MARGIN_SECTORS + 1)
#define DETECT_TRACKS 4

typedef struct collect {
    uint32_t *words;
    size_t frames;
} collect;

static madrip_status collect_sink(void *opaque, const int16_t *samples,
                                  size_t frames, madrip_error *err)
{
    (void)err;
    collect *c = opaque;
    for (size_t i = 0; i < frames; i++)
        c->words[c->frames++] = (uint32_t)(uint16_t)samples[2 * i] |
                                (uint32_t)(uint16_t)samples[2 * i + 1] << 16;
    return MADRIP_OK;
}

static madrip_status add_candidate(madrip_offset_candidate **list,
                                   size_t *count, size_t *cap, int32_t offset,
                                   int32_t confidence, const bool *counted,
                                   madrip_error *err)
{
    for (size_t i = 0; i < *count; i++) {
        if ((*list)[i].offset == offset) {
            if (!*counted)
                (*list)[i].tracks++;
            (*list)[i].confidence += confidence;
            return MADRIP_OK;
        }
    }
    if (*count == *cap) {
        size_t n = *cap ? *cap * 2 : 16;
        madrip_offset_candidate *l = realloc(*list, n * sizeof(*l));
        if (!l)
            return madrip_set_error(err, MADRIP_ERR_NO_MEMORY,
                                    "out of memory");
        *list = l;
        *cap = n;
    }
    (*list)[*count].offset = offset;
    (*list)[*count].tracks = 1;
    (*list)[*count].confidence = confidence;
    (*count)++;
    return MADRIP_OK;
}

static int by_strength(const void *a, const void *b)
{
    const madrip_offset_candidate *x = a, *y = b;
    if (x->tracks != y->tracks)
        return y->tracks - x->tracks;
    if (x->confidence != y->confidence)
        return y->confidence > x->confidence ? 1 : -1;
    return (x->offset > 0 ? x->offset : -x->offset) -
           (y->offset > 0 ? y->offset : -y->offset);
}

madrip_status madrip_offset_detect(madrip_drive *drive,
                                   const madrip_toc *toc,
                                   const madrip_accuraterip *db,
                                   const madrip_read_options *options,
                                   madrip_offset_candidate *candidates,
                                   size_t max, size_t *count,
                                   madrip_error *err)
{
    if (!drive || !toc || !db || !count || (max && !candidates))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, TOC, entries or place for the "
                                "result");
    *count = 0;

    collect c;
    c.words = malloc((size_t)SPAN_SECTORS * MADRIP_FRAMES_PER_SECTOR *
                     sizeof(uint32_t));
    if (!c.words)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    madrip_offset_candidate *found = NULL;
    size_t found_count = 0, found_cap = 0;
    madrip_status st = MADRIP_OK;
    int ar_number = 0, used = 0;

    for (int i = 0; i < toc->track_count && used < DETECT_TRACKS &&
                    st == MADRIP_OK; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (!t->audio)
            continue;
        ar_number++;
        /* Sector 450 with room either side, all within the track. */
        if (t->length < 451 + MARGIN_SECTORS)
            continue;
        bool any = false;
        for (size_t p = 0; p < db->count; p++)
            any = any || (ar_number <= db->pressings[p].tracks &&
                          db->pressings[p].entries[ar_number - 1].crc450);
        if (!any)
            continue;
        used++;

        madrip_read_options o;
        if (!options)
            madrip_read_options_init(&o);
        else if (!madrip_read_options_in(options, &o)) {
            st = madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                  "options of a size madrip does not know");
            break;
        }
        o.offset = 0;
        o.stats = NULL;
        o.sink = collect_sink;
        o.sink_data = &c;
        c.frames = 0;
        st = madrip_read_audio(drive, t->start + 450 - MARGIN_SECTORS,
                               SPAN_SECTORS, &o, err);
        if (st != MADRIP_OK)
            break;

        /* The checksum of the 588 frames at each offset, sliding: moving
         * the window one frame on takes away each frame once (the sum)
         * and adds the new one 588 times. */
        const uint32_t *w = c.words;
        uint32_t crc = 0, sum = 0;
        for (uint32_t k = 0; k < MADRIP_FRAMES_PER_SECTOR; k++) {
            crc += (k + 1) * w[k];
            sum += w[k];
        }
        bool counted_at[2 * MADRIP_MAX_OFFSET + 1] = {false};
        for (int32_t off = -MADRIP_MAX_OFFSET; off <= MADRIP_MAX_OFFSET &&
                                               st == MADRIP_OK; off++) {
            size_t at = (size_t)(off + MADRIP_MAX_OFFSET);
            for (size_t p = 0; p < db->count && st == MADRIP_OK; p++) {
                const ar_pressing *pr = &db->pressings[p];
                if (ar_number > pr->tracks)
                    continue;
                const ar_entry *e = &pr->entries[ar_number - 1];
                if (e->crc450 && e->crc450 == crc) {
                    st = add_candidate(&found, &found_count, &found_cap, off,
                                       e->confidence, &counted_at[at], err);
                    counted_at[at] = true;
                }
            }
            if (off < MADRIP_MAX_OFFSET) {
                uint32_t next = w[at + MADRIP_FRAMES_PER_SECTOR];
                crc = crc - sum + MADRIP_FRAMES_PER_SECTOR * next;
                sum = sum - w[at] + next;
            }
        }
    }
    free(c.words);

    if (st == MADRIP_OK) {
        if (found_count)
            qsort(found, found_count, sizeof(*found), by_strength);
        *count = found_count < max ? found_count : max;
        if (*count)
            memcpy(candidates, found, *count * sizeof(*found));
        madrip_clear_error(err);
    }
    free(found);
    return st;
}
