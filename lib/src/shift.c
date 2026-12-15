/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Other pressings.  A disc pressed again often has its audio a few
 * hundred samples later or earlier; the databases hold its rips too, and
 * a rip of this pressing matches them only with its samples shifted.
 * CUETools and EAC look within 5 sectors less a sample either way; so does
 * this, without reading again: from the samples at each end of the track
 * (and past them), kept while it was read.
 *
 * AccurateRip's v1 checksum, S(k) = sum over i in [a, b] of i * x[i + k]
 * (mod 2^32), and T(k), the plain sum, move by one sample as
 *   S(k+1) = S(k) - T(k) - (a-1) x[a+k] + b x[b+1+k]
 *   T(k+1) = T(k) - x[a+k] + x[b+1+k]
 * and back.  v2's high halves do not: the search matches by the v1 rips
 * alone.  v2 rips are matched at a few shifts: where AccurateRip's own
 * checksums of sector 450 say its pressings are, and where the CTDB's
 * rips matched: the track's samples taken again (shift_ar_pass).
 *
 * The CTDB's CRC-32 of x[c+k .. d+k] comes from CRC-32's algebra
 * (zlib's crc32_combine): CRC(AB) = CRC(A) x^(8|B|) + CRC(B), so a
 * prefix comes off as CRC(B) = CRC(AB) + CRC(A) x^(8|B|).  Kept while
 * reading: CRC(x[c..j]) for the last SHIFT_RANGE positions j before d.
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include <madrip/core.h>
#include <madrip/analysis.h>
#include <madrip/accuraterip.h>
#include <madrip/ctdb.h>

#include "ctdb_private.h"

#define POLY 0xEDB88320u

static uint32_t multmodp(uint32_t a, uint32_t b)
{
    uint32_t m = 1u << 31, p = 0;
    for (;;) {
        if (a & m) {
            p ^= b;
            if ((a & (m - 1)) == 0)
                break;
        }
        m >>= 1;
        b = b & 1 ? (b >> 1) ^ POLY : b >> 1;
    }
    return p;
}

struct shifter {
    uint32_t x2n[32]; /* x^(2^n) mod p(x) */
};

static void shifter_init(struct shifter *s)
{
    uint32_t p = 1u << 30; /* x^1 */
    s->x2n[0] = p;
    for (int n = 1; n < 32; n++)
        s->x2n[n] = p = multmodp(p, p);
}

/* @crc as if @bytes zero bytes followed: CRC(A) x^(8 bytes). */
static uint32_t shift_crc(const struct shifter *s, uint32_t crc,
                          uint64_t bytes)
{
    uint32_t p = 1u << 31; /* x^0 */
    unsigned k = 3;        /* bytes to bits */
    for (; bytes; bytes >>= 1, k++)
        if (bytes & 1)
            p = multmodp(s->x2n[k & 31], p);
    return multmodp(p, crc);
}

static uint32_t crc_word(uint32_t crc, uint32_t w)
{
    unsigned char b[4] = {(unsigned char)w, (unsigned char)(w >> 8),
                          (unsigned char)(w >> 16), (unsigned char)(w >> 24)};
    return madrip_crc32(crc, b, 4);
}

madrip_status shift_capture_init(shift_capture *c, uint64_t frames,
                                 bool first, bool last,
                                 uint64_t ctdb_skip_start,
                                 uint64_t ctdb_skip_end)
{
    memset(c, 0, sizeof(*c));
    c->frames = frames;
    c->edge = frames < SHIFT_EDGE ? frames : SHIFT_EDGE;
    uint64_t skip = 5 * MADRIP_FRAMES_PER_SECTOR;
    c->ar_from = first ? skip : 1;
    c->ar_to = last ? (frames > skip ? frames - skip : 0) : frames;
    c->ctdb_from = ctdb_skip_start + 1;
    c->ctdb_to = frames > ctdb_skip_end ? frames - ctdb_skip_end : 0;
    c->head = malloc((size_t)(c->edge ? c->edge : 1) * sizeof(uint32_t));
    c->tail = malloc((size_t)(c->edge ? c->edge : 1) * sizeof(uint32_t));
    c->q = calloc(SHIFT_RANGE + 1, sizeof(uint32_t));
    /* Sector 450 and the samples either side of it, for its checksum at
     * every shift: in tracks long enough to have them all. */
    bool has450 = frames >= SHIFT_450_FROM + SHIFT_450_FRAMES - 1;
    c->s450 = has450 ? malloc(SHIFT_450_FRAMES * sizeof(uint32_t)) : NULL;
    if (!c->head || !c->tail || !c->q || (has450 && !c->s450)) {
        shift_capture_free(c);
        return MADRIP_ERR_NO_MEMORY;
    }
    return MADRIP_OK;
}

void shift_capture_free(shift_capture *c)
{
    free(c->head);
    free(c->tail);
    free(c->q);
    free(c->s450);
    c->head = c->tail = c->q = c->s450 = NULL;
}

madrip_status shift_capture_sink(void *opaque, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    (void)err;
    shift_capture *c = opaque;
    uint64_t q_from = c->ctdb_to > SHIFT_RANGE ? c->ctdb_to - SHIFT_RANGE : 0;
    for (size_t i = 0; i < frames; i++) {
        uint32_t w = (uint32_t)(uint16_t)samples[2 * i] |
                     (uint32_t)(uint16_t)samples[2 * i + 1] << 16;
        uint64_t pos = ++c->pos;
        if (pos > c->frames)
            break;
        if (pos <= c->edge)
            c->head[pos - 1] = w;
        if (c->edge)
            c->tail[(pos - 1) % c->edge] = w;
        if (c->s450 && pos >= SHIFT_450_FROM &&
            pos < SHIFT_450_FROM + SHIFT_450_FRAMES)
            c->s450[pos - SHIFT_450_FROM] = w;
        if (pos >= c->ar_from && pos <= c->ar_to)
            c->ar_sum += w;
        if (pos >= c->ctdb_from && pos <= c->ctdb_to) {
            c->crc = crc_word(c->crc, w);
            if (pos >= q_from)
                c->q[pos - q_from] = c->crc;
        }
    }
    return MADRIP_OK;
}

/* The word at position @p (from 1) of the track, or past its ends from
 * the neighbours'; false if not kept. */
static bool word_at(const shift_capture *c, int64_t p, uint32_t *w)
{
    int64_t n = (int64_t)c->frames, e = (int64_t)c->edge;
    if (p <= 0) {
        if (!c->has_before || p < -SHIFT_RANGE)
            return false;
        *w = c->before[p + SHIFT_RANGE];
    } else if (p > n) {
        if (!c->has_after || p > n + SHIFT_RANGE + 1)
            return false;
        *w = c->after[p - n - 1];
    } else if (p <= e) {
        *w = c->head[p - 1];
    } else if (p > n - e) {
        *w = c->tail[(p - 1) % e];
    } else {
        return false;
    }
    return true;
}

/* Better: more confidence, or as much nearer 0. */
static void consider(shift_result *best, int32_t k, int32_t confidence,
                     int32_t total)
{
    if (!confidence)
        return;
    if (!best->found || confidence > best->confidence ||
        (confidence == best->confidence &&
         abs(k) < abs(best->shift))) {
        best->found = true;
        best->shift = k;
        best->confidence = confidence;
        best->total = total;
    }
}

static int32_t ar_confidence(const madrip_accuraterip *db, int nth, uint32_t v1,
                             int32_t *total)
{
    madrip_checksums sums;
    memset(&sums, 0, sizeof(sums));
    sums.accuraterip_v1 = sums.accuraterip_v2 = v1;
    madrip_ar_result r;
    madrip_ar_verify_into(db, nth, &sums, &r);
    *total = r.total;
    return r.accurate ? r.confidence : 0;
}

void shift_search_ar(const shift_capture *c, uint32_t v1,
                     const madrip_accuraterip *db, int nth,
                     shift_result *best)
{
    memset(best, 0, sizeof(*best));
    if (!db || c->ar_to <= c->ar_from)
        return;
    uint32_t a = (uint32_t)c->ar_from, b = (uint32_t)c->ar_to;
    int64_t pa = (int64_t)c->ar_from, pb = (int64_t)c->ar_to;
    int32_t total = 0;
    /* Up: k + 1 from k. */
    uint32_t S = v1, T = c->ar_sum;
    for (int32_t k = 0; k < SHIFT_RANGE; k++) {
        uint32_t xa, xb;
        if (!word_at(c, pa + k, &xa) || !word_at(c, pb + 1 + k, &xb))
            break;
        S = S - T - (a - 1) * xa + b * xb;
        T = T - xa + xb;
        consider(best, k + 1, ar_confidence(db, nth, S, &total), total);
    }
    /* Down: k - 1 from k. */
    S = v1;
    T = c->ar_sum;
    for (int32_t k = 0; k > -SHIFT_RANGE; k--) {
        uint32_t xa, xb;
        if (!word_at(c, pa + k - 1, &xa) || !word_at(c, pb + k, &xb))
            break;
        T = T + xa - xb;
        S = S + T + (a - 1) * xa - b * xb;
        consider(best, k - 1, ar_confidence(db, nth, S, &total), total);
    }
}

/* Each CRC of the track's window with its samples shifted by k, 0 < |k|
 * <= SHIFT_RANGE, as far as the samples are kept, given to @fn: false
 * from it stops. */
typedef bool (*ctdb_shift_fn)(void *opaque, int32_t k, uint32_t crc);

static void ctdb_shifts(const shift_capture *c, ctdb_shift_fn fn, void *opaque)
{
    uint64_t cf = c->ctdb_from, ct = c->ctdb_to;
    if (ct < cf || ct - cf + 1 <= SHIFT_RANGE + 1)
        return;
    struct shifter sh;
    shifter_init(&sh);
    const uint32_t whole = c->crc; /* CRC(x[c..d]) */
    const uint64_t len = ct - cf + 1;

    /* Later: x[c+k .. d] (the prefix x[c .. c+k-1] off), then
     * x[d+1 .. d+k] on. */
    uint32_t prefix = 0, suffix = 0;
    for (int32_t k = 1; k <= SHIFT_RANGE; k++) {
        uint32_t w_in, w_out;
        if (!word_at(c, (int64_t)cf + k - 1, &w_out) ||
            !word_at(c, (int64_t)ct + k, &w_in))
            break;
        prefix = crc_word(prefix, w_out);
        suffix = crc_word(suffix, w_in);
        uint32_t rest = whole ^ shift_crc(&sh, prefix, 4 * (len - (uint64_t)k));
        uint32_t crc = shift_crc(&sh, rest, 4 * (uint64_t)k) ^ suffix;
        if (!fn(opaque, k, crc))
            return;
    }

    /* Earlier: x[c-m .. c-1], then x[c .. d-m] (kept while reading). */
    uint32_t g[SHIFT_RANGE + 1];
    g[0] = 0;
    int got = 0;
    for (int i = 0; i < SHIFT_RANGE; i++) {
        uint32_t w;
        if (!word_at(c, (int64_t)cf - SHIFT_RANGE + i, &w))
            break;
        g[i + 1] = crc_word(g[i], w);
        got++;
    }
    if (got < SHIFT_RANGE)
        return; /* the samples before it are not all kept */
    uint32_t before = g[SHIFT_RANGE]; /* CRC(x[c-K .. c-1]) */
    for (int32_t m = 1; m <= SHIFT_RANGE; m++) {
        uint32_t head = before ^ shift_crc(&sh, g[SHIFT_RANGE - m],
                                           4 * (uint64_t)m);
        uint32_t body = c->q[SHIFT_RANGE - m]; /* CRC(x[c .. d-m]) */
        uint32_t crc = shift_crc(&sh, head, 4 * (len - (uint64_t)m)) ^ body;
        if (!fn(opaque, -m, crc))
            return;
    }
}

struct ctdb_count {
    const madrip_ctdb *db;
    int nth;
    bool *matched;  /* by entry */
    size_t left;    /* entries with the track not yet matched */
    madrip_ctdb_result *r;
};

static bool ctdb_count_shift(void *opaque, int32_t k, uint32_t crc)
{
    struct ctdb_count *n = opaque;
    int32_t here = 0;
    for (size_t i = 0; n->left && i < madrip_ctdb_count(n->db); i++) {
        const ctdb_entry *e = ctdb_entry_at(n->db, i);
        if (n->matched[i] || (size_t)n->nth > e->tracks ||
            e->crcs[n->nth - 1] != crc)
            continue;
        n->matched[i] = true;
        n->left--;
        here += e->confidence;
    }
    n->r->confidence += here;
    /* The shift most rips matched at; of as many, the nearer 0. */
    if (here > n->r->shift_confidence ||
        (here && here == n->r->shift_confidence && abs(k) < abs(n->r->shift))) {
        n->r->shift = k;
        n->r->shift_confidence = here;
    }
    return n->left > 0;
}

void shift_ctdb_verify(const shift_capture *c, const madrip_ctdb *db, int nth,
                       uint32_t crc, madrip_ctdb_result *r)
{
    madrip_ctdb_verify_into(db, nth, crc, r);
    size_t count = madrip_ctdb_count(db);
    if (!c || !r->in_database || nth < 1)
        return;
    bool *matched = calloc(count, sizeof(*matched));
    if (!matched)
        return; /* unshifted alone */
    struct ctdb_count n = {db, nth, matched, 0, r};
    for (size_t i = 0; i < count; i++) {
        const ctdb_entry *e = ctdb_entry_at(db, i);
        if ((size_t)nth > e->tracks)
            continue;
        matched[i] = e->crcs[nth - 1] == crc;
        n.left += !matched[i];
    }
    if (n.left)
        ctdb_shifts(c, ctdb_count_shift, &n);
    free(matched);
    r->accurate = r->confidence > 0;
}

/* AccurateRip's v2 at a few shifts: its high halves do not slide as
 * v1's sums do, so the track's samples are taken again, each at its
 * place in each shifted window, x[i + k] multiplied by i; what a window
 * takes past the track's ends comes from the neighbours' samples kept in
 * the capture.  The shifts: where each pressing's checksum of sector 450
 * (which AccurateRip keeps to find a drive's offset) matches the
 * track's, and where the CTDB's rips matched. */

/* @k to @p's shifts, once, while there is room. */
static void pass_add_shift(shift_ar_pass *p, int32_t k)
{
    for (int i = 0; i < p->count; i++)
        if (p->k[i] == k)
            return;
    if (p->count < SHIFT_AR_SHIFTS)
        p->k[p->count++] = k;
}

/* The shifts k (but 0) at which 1 to 588 times x[450 * 588 + m + k] sums
 * to a pressing's checksum of sector 450, to @p's shifts. */
static void shifts_450(shift_ar_pass *p, const madrip_accuraterip *db, int nth)
{
    const shift_capture *c = p->c;
    if (!c->s450 || c->pos < SHIFT_450_FROM + SHIFT_450_FRAMES - 1)
        return; /* not all kept */
    for (int32_t k = -SHIFT_RANGE; k <= SHIFT_RANGE; k++) {
        if (!k)
            continue;
        /* x[450 * 588 + 1 + k] is s450[k + SHIFT_RANGE]. */
        const uint32_t *x = c->s450 + k + SHIFT_RANGE;
        uint32_t sum = 0;
        for (uint32_t m = 0; m < MADRIP_FRAMES_PER_SECTOR; m++)
            sum += (m + 1) * x[m];
        for (size_t i = 0; i < madrip_accuraterip_count(db); i++) {
            uint32_t want = ar_crc450(db, i, nth);
            if (want && want == sum) {
                pass_add_shift(p, k);
                break;
            }
        }
    }
}

bool shift_ar_pass_init(shift_ar_pass *p, const shift_capture *c,
                        const madrip_accuraterip *ar, int nth,
                        const madrip_ctdb *ctdb, uint32_t ctdb_crc)
{
    memset(p, 0, sizeof(*p));
    p->c = c;
    if (!ar || nth < 1)
        return false;
    shifts_450(p, ar, nth);
    if (ctdb && madrip_ctdb_count(ctdb)) {
        madrip_ctdb_result r;
        shift_ctdb_verify(c, ctdb, nth, ctdb_crc, &r);
        if (r.shift)
            pass_add_shift(p, r.shift);
    }
    return p->count > 0;
}

static void ar_pass_add(shift_ar_pass *p, int s, uint64_t i, uint32_t w)
{
    uint64_t prod = i * (uint64_t)w;
    p->v1[s] += (uint32_t)prod;
    p->v2[s] += (uint32_t)prod + (uint32_t)(prod >> 32);
}

madrip_status shift_ar_pass_sink(void *opaque, const int16_t *samples,
                                 size_t frames, madrip_error *err)
{
    (void)err;
    shift_ar_pass *p = opaque;
    const shift_capture *c = p->c;
    const int64_t from = (int64_t)c->ar_from, to = (int64_t)c->ar_to;
    for (size_t f = 0; f < frames; f++) {
        int64_t j = (int64_t)++p->pos; /* the sample's place, from 1 */
        if (j > (int64_t)c->frames)
            break;
        uint32_t w = (uint32_t)(uint16_t)samples[2 * f] |
                     (uint32_t)(uint16_t)samples[2 * f + 1] << 16;
        for (int s = 0; s < p->count; s++) {
            int64_t i = j - p->k[s]; /* its multiplier in the window */
            if (i >= from && i <= to)
                ar_pass_add(p, s, (uint64_t)i, w);
        }
    }
    return MADRIP_OK;
}

/* Shift @s's window's samples past the track's ends, |k| of them at
 * most: before its start (i + k < 1) for k < 0, after its end
 * (i + k > n) for k > 0; false if they are not kept. */
static bool pass_ends(shift_ar_pass *p, int s)
{
    const shift_capture *c = p->c;
    int64_t n = (int64_t)c->frames, k = p->k[s];
    int64_t from = (int64_t)c->ar_from, to = (int64_t)c->ar_to;
    if (k < 0 && to > -k)
        to = -k;
    if (k > 0 && from < n - k + 1)
        from = n - k + 1;
    for (int64_t i = from; k && i <= to; i++) {
        uint32_t w;
        if (!word_at(c, i + k, &w))
            return false;
        ar_pass_add(p, s, (uint64_t)i, w);
    }
    return true;
}

bool shift_ar_pass_result(shift_ar_pass *p, const madrip_accuraterip *db,
                          int nth, shift_result *best)
{
    memset(best, 0, sizeof(*best));
    const shift_capture *c = p->c;
    if (!db || p->pos < c->frames || c->ar_to < c->ar_from)
        return false;
    for (int s = 0; s < p->count; s++) {
        if (!pass_ends(p, s))
            continue;
        int32_t total = 0, v2, v1;
        v2 = ar_confidence(db, nth, p->v2[s], &total);
        v1 =
            p->v1[s] != p->v2[s] ? ar_confidence(db, nth, p->v1[s], &total) : 0;
        consider(best, p->k[s], v2 + v1, total);
    }
    return true;
}
