/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Disc identifiers: MusicBrainz (as libdiscid computes it), freedb/CDDB
 * and AccurateRip.  Offsets in them count from the start of the lead-in,
 * so 150 sectors (two seconds) more than an LSN.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include <madrip/core.h>
#include <madrip/metadata.h>

#define LEADIN 150

/* SHA-1 (FIPS 180-4), only as much as the disc ID needs. */
typedef struct sha1 {
    uint32_t h[5];
    uint64_t length;
    unsigned char block[64];
    size_t used;
} sha1;

static uint32_t rol(uint32_t x, int n)
{
    return x << n | x >> (32 - n);
}

static void sha1_block(sha1 *s, const unsigned char *p)
{
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 |
               (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) {
            f = (b & c) | (~b & d);
            k = 0x5A827999;
        } else if (i < 40) {
            f = b ^ c ^ d;
            k = 0x6ED9EBA1;
        } else if (i < 60) {
            f = (b & c) | (b & d) | (c & d);
            k = 0x8F1BBCDC;
        } else {
            f = b ^ c ^ d;
            k = 0xCA62C1D6;
        }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d;
        d = c;
        c = rol(b, 30);
        b = a;
        a = t;
    }
    s->h[0] += a;
    s->h[1] += b;
    s->h[2] += c;
    s->h[3] += d;
    s->h[4] += e;
}

static void sha1_init(sha1 *s)
{
    static const uint32_t h[5] = {0x67452301, 0xEFCDAB89, 0x98BADCFE,
                                  0x10325476, 0xC3D2E1F0};
    memcpy(s->h, h, sizeof(h));
    s->length = 0;
    s->used = 0;
}

static void sha1_update(sha1 *s, const void *data, size_t n)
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
            sha1_block(s, s->block);
            s->used = 0;
        }
    }
}

static void sha1_final(sha1 *s, unsigned char digest[20])
{
    uint64_t bits = s->length * 8;
    unsigned char pad = 0x80;
    sha1_update(s, &pad, 1);
    pad = 0;
    while (s->used != 56)
        sha1_update(s, &pad, 1);
    unsigned char len[8];
    for (int i = 0; i < 8; i++)
        len[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_update(s, len, 8);
    for (int i = 0; i < 5; i++)
        for (int k = 0; k < 4; k++)
            digest[4 * i + k] = (unsigned char)(s->h[i] >> (24 - 8 * k));
}

/* Base64 with MusicBrainz's URL-safe alphabet: '.', '_' and '-' for
 * '+', '/' and '='. */
static void mb_base64(const unsigned char *in, size_t n, char *out)
{
    static const char alphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._";
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < n)
            v |= (uint32_t)in[i + 1] << 8;
        if (i + 2 < n)
            v |= in[i + 2];
        out[o++] = alphabet[v >> 18 & 63];
        out[o++] = alphabet[v >> 12 & 63];
        out[o++] = i + 1 < n ? alphabet[v >> 6 & 63] : '-';
        out[o++] = i + 2 < n ? alphabet[v & 63] : '-';
    }
    out[o] = '\0';
}

static int digit_sum(int n)
{
    int s = 0;
    for (; n > 0; n /= 10)
        s += n % 10;
    return s;
}

/* The CDDB ID of tracks [@first, @last], ending at @leadout. */
static uint32_t cddb_id(const madrip_toc *toc, int first, int last,
                        int32_t leadout)
{
    int sum = 0;
    for (int i = first; i <= last; i++)
        sum += digit_sum((madrip_toc_disc_start(toc, i) + LEADIN) / 75);
    int seconds = (leadout + LEADIN) / 75 -
                  (madrip_toc_disc_start(toc, first) + LEADIN) / 75;
    return (uint32_t)(sum % 0xFF) << 24 | (uint32_t)seconds << 8 |
           (uint32_t)(last - first + 1);
}

madrip_status madrip_disc_ids_compute_into(const madrip_toc *toc,
                                           madrip_disc_ids *ids,
                                           madrip_error *err)
{
    if (!toc || !ids || toc->track_count < 1 ||
        toc->track_count > MADRIP_MAX_TRACKS || toc->leadout < 0 ||
        toc->leadout > MADRIP_MAX_SECTORS)
        return madrip_fail_arguments(err, __func__);
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (t->start < -MADRIP_LEAD_IN_SECTORS ||
            t->start > MADRIP_MAX_SECTORS || t->length < 0 ||
            t->length > MADRIP_MAX_SECTORS - (t->start > 0 ? t->start : 0))
            return madrip_fail_arguments(err, __func__);
    }
    memset(ids, 0, sizeof(*ids));
    ids->size = sizeof(*ids);

    /* The audio session: the audio tracks from the first, up to the first
     * data track after them (an Enhanced CD's second session).  A data
     * track first (mixed mode) is part of the disc ID, as libdiscid has
     * it. */
    int first = 0, last = -1;
    for (int i = 0; i < toc->track_count; i++) {
        if (toc->tracks[i].audio)
            last = i;
        else if (last >= 0)
            break;
    }
    if (last < 0)
        return madrip_fail(err, MADRIP_ERR_NO_DISC, MADRIP_E_NO_AUDIO,
                           N_("no audio tracks"));
    const madrip_track *end = &toc->tracks[last];
    /* The audio session's end: before the gap of an Enhanced CD (which
     * the track's length already leaves out), or the lead-out. */
    int32_t leadout = end->start + end->length;

    /* MusicBrainz. */
    sha1 s;
    char buf[16];
    sha1_init(&s);
    snprintf(buf, sizeof(buf), "%02X", toc->tracks[first].number);
    sha1_update(&s, buf, 2);
    snprintf(buf, sizeof(buf), "%02X", end->number);
    sha1_update(&s, buf, 2);
    for (int n = 0; n < 100; n++) {
        uint32_t offset = 0;
        if (n == 0)
            offset = (uint32_t)(leadout + LEADIN);
        else if (n >= toc->tracks[first].number && n <= end->number)
            offset =
                (uint32_t)(toc->tracks[n - toc->first_track].start + LEADIN);
        snprintf(buf, sizeof(buf), "%08X", offset);
        sha1_update(&s, buf, 8);
    }
    unsigned char digest[20];
    sha1_final(&s, digest);
    mb_base64(digest, sizeof(digest), ids->musicbrainz);

    int len =
        snprintf(ids->musicbrainz_toc, sizeof(ids->musicbrainz_toc), "%d %d %d",
                 toc->tracks[first].number, end->number, leadout + LEADIN);
    for (int i = first; i <= last; i++) {
        size_t left = sizeof(ids->musicbrainz_toc) - (size_t)len;
        int n = snprintf(ids->musicbrainz_toc + len, left, " %d",
                         toc->tracks[i].start + LEADIN);
        if (n < 0 || (size_t)n >= left)
            return madrip_fail_arguments(err, __func__);
        len += n;
    }

    /* AccurateRip: the audio tracks, numbered from 1, and a lead-out.
     * Most submissions of an Enhanced CD (EAC's) end it at the disc's
     * lead-out; some at the audio session's end. */
    uint32_t sum_offsets = 0, sum_weighted = 0;
    int count = 0;
    for (int i = first; i <= last; i++) {
        if (!toc->tracks[i].audio)
            continue;
        uint32_t offset = (uint32_t)toc->tracks[i].start;
        count++;
        sum_offsets += offset;
        sum_weighted += (offset ? offset : 1) * (uint32_t)count;
    }
    ids->audio_tracks = count;
    /* The disc's lead-out: after the gap before a data session, which a
     * disc image's TOC lacks. */
    int32_t disc_leadout = madrip_toc_disc_start(toc, toc->track_count);
    ids->accuraterip_id1 = sum_offsets + (uint32_t)disc_leadout;
    ids->accuraterip_id2 =
        sum_weighted + (uint32_t)disc_leadout * (uint32_t)(count + 1);
    ids->accuraterip_session_id1 = sum_offsets + (uint32_t)leadout;
    ids->accuraterip_session_id2 =
        sum_weighted + (uint32_t)leadout * (uint32_t)(count + 1);

    /* freedb: every track, and the disc's own lead-out. */
    uint32_t cddb = cddb_id(toc, 0, toc->track_count - 1, disc_leadout);
    snprintf(ids->freedb, sizeof(ids->freedb), "%08x", cddb);
    ids->accuraterip_cddb = cddb;
    ids->accuraterip_session_cddb = cddb_id(toc, first, last, leadout);

    madrip_status st =
        madrip_ctdb_toc(toc, ids->ctdb_toc, sizeof(ids->ctdb_toc), err);
    if (st != MADRIP_OK)
        return st;
    madrip_clear_error(err);
    return MADRIP_OK;
}

bool madrip_disc_ids_musicbrainz_url(const madrip_disc_ids *ids,
                                     const char *server, char *url, size_t size)
{
    if (!ids || !url || !size || !ids->musicbrainz[0])
        return false;
    int n = snprintf(url, size, "%s/cdtoc/attach?id=%s&tracks=%d&toc=",
                     server ? server : "https://musicbrainz.org",
                     ids->musicbrainz, ids->audio_tracks);
    if (n < 0 || (size_t)n >= size)
        return false;
    /* The TOC's numbers, joined by + as a query's spaces are. */
    size_t at = (size_t)n;
    for (const char *p = ids->musicbrainz_toc; *p; p++) {
        if (at + 1 >= size) {
            url[0] = '\0';
            return false;
        }
        url[at++] = *p == ' ' ? '+' : *p;
    }
    url[at] = '\0';
    return true;
}

madrip_disc_ids *madrip_disc_ids_compute(const madrip_toc *toc,
                                         madrip_error *err)
{
    madrip_disc_ids *ids = malloc(sizeof(*ids));
    if (!ids) {
        madrip_fail_memory(err);
        return NULL;
    }
    if (madrip_disc_ids_compute_into(toc, ids, err) != MADRIP_OK) {
        free(ids);
        return NULL;
    }
    return ids;
}
