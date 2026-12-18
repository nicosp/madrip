/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Secure reads' rules (secure.h).
 */

#include "secure.h"

int secure_passes(madrip_secure_read algorithm, int passes)
{
    int least = algorithm == MADRIP_SECURE_REREAD ? 2 : 1;
    if (passes <= 0)
        return least;
    return passes < least               ? least
           : passes > MADRIP_PASSES_MAX ? MADRIP_PASSES_MAX
                                        : passes;
}

int secure_max_reads(int passes)
{
    return 2 * passes;
}

bool secure_counts(const madrip_rip_track_read *read)
{
    return read->paranoia || read->c2_sectors == 0;
}

int secure_agreeing(const madrip_rip_track_read *reads, int count,
                    uint32_t crc32)
{
    int n = 0;
    for (int i = 0; i < count; i++)
        n += secure_counts(&reads[i]) && reads[i].crc32 == crc32;
    return n;
}

secure_step secure_next(const madrip_rip_track_read *reads, int count,
                        madrip_secure_read algorithm, int passes)
{
    const madrip_rip_track_read *last = &reads[count - 1];
    bool reread = algorithm == MADRIP_SECURE_REREAD;
    /* Re-read: paranoia's read, when plain ones failed, is the last. */
    if (reread && last->paranoia)
        return SECURE_DONE;
    /* The drive says it erred: plain reads will not do. */
    if (reread && !secure_counts(last))
        return SECURE_FALLBACK;
    /* The read that may be kept is of the algorithm's kind: paranoia's
     * for paranoia (a plain first read only agrees with it). */
    if (reread || last->paranoia) {
        if (secure_agreeing(reads, count, last->crc32) >= passes)
            return SECURE_DONE;
    }
    if (count >= secure_max_reads(passes) || count >= MADRIP_RIP_MAX_READS - 1)
        return reread ? SECURE_FALLBACK : SECURE_GIVE_UP;
    return SECURE_AGAIN;
}

bool secure_spacer(const madrip_toc *toc, int n, int32_t since, int32_t *start,
                   int32_t *length)
{
    *start = *length = 0;
    if (since >= SECURE_SPACING)
        return false;
    int32_t want = SECURE_SPACING - since;
    /* The disc's audio: from its first audio track to the end of its
     * last, in the first session. */
    int32_t first = -1, end = -1, t_start = 0, t_end = 0;
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (!t->audio) {
            if (first >= 0)
                break;
            continue;
        }
        if (first < 0)
            first = t->start;
        end = t->start + t->length;
        if (t->number == n) {
            t_start = t->start;
            t_end = t->start + t->length;
        }
    }
    if (first < 0)
        return false;
    /* Before the track, or after it: the side with more, and on it the
     * stretch farthest from the track. */
    int32_t before = t_start - first, after = end - t_end;
    if (before <= 0 && after <= 0)
        return false;
    if (after >= before) {
        *length = after < want ? after : want;
        *start = end - *length;
    } else {
        *length = before < want ? before : want;
        *start = first;
    }
    return true;
}

/* Sector by sector ---------------------------------------------------- */

#include <stdlib.h>
#include <string.h>

#include <madrip/core.h>

/* checksum.c's (internal.h). */
uint32_t madrip_crc32(uint32_t crc, const void *data, size_t size);

/* A value a sector was read as: how many reads that count gave it,
 * whether the base did, and its audio (an index into the kept audio,
 * or -1). */
struct candidate {
    uint32_t crc;
    int32_t audio;
    int32_t next; /* another value of the sector, or -1 */
    uint8_t count;
    bool base;
};

struct sector {
    int32_t first;   /* its first value, or -1 */
    int32_t settled; /* the value it settled on, or -1 */
    uint8_t reads;   /* all, the flagged too */
    uint8_t state;   /* secure_sector_state */
    bool differed;
};

struct secure_sectors {
    int32_t count;
    int passes;
    struct sector *sectors;
    struct candidate *values;
    int32_t value_count, value_room;
    int16_t *audio; /* MADRIP_SECTOR_BYTES each */
    int32_t audio_count, audio_room;
    int32_t states[3];
    int32_t differed;
};

#define SECTOR_SAMPLES (MADRIP_SECTOR_BYTES / 2)

secure_sectors *secure_sectors_new(int32_t count, int passes)
{
    secure_sectors *s = calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->count = count;
    s->passes = passes;
    if (count > 0 &&
        !(s->sectors = malloc((size_t)count * sizeof(*s->sectors)))) {
        free(s);
        return NULL;
    }
    for (int32_t i = 0; i < count; i++)
        s->sectors[i] = (struct sector){-1, -1, 0, SECTOR_OPEN, false};
    s->states[SECTOR_OPEN] = count;
    return s;
}

void secure_sectors_free(secure_sectors *s)
{
    if (!s)
        return;
    free(s->sectors);
    free(s->values);
    free(s->audio);
    free(s);
}

static struct candidate *find_value(const secure_sectors *s,
                                    const struct sector *x, uint32_t crc)
{
    for (int32_t v = x->first; v >= 0; v = s->values[v].next)
        if (s->values[v].crc == crc)
            return &s->values[v];
    return NULL;
}

bool secure_sectors_wants(const secure_sectors *s, int32_t i, uint32_t crc)
{
    if (i < 0 || i >= s->count)
        return false;
    const struct candidate *c = find_value(s, &s->sectors[i], crc);
    return !c || (!c->base && c->audio < 0);
}

static bool keep_audio(secure_sectors *s, struct candidate *c,
                       const int16_t *audio)
{
    if (s->audio_count == s->audio_room) {
        int32_t room = s->audio_room ? s->audio_room * 2 : 16;
        int16_t *a = realloc(s->audio, (size_t)room * MADRIP_SECTOR_BYTES);
        if (!a)
            return false;
        s->audio = a;
        s->audio_room = room;
    }
    memcpy(s->audio + (size_t)s->audio_count * SECTOR_SAMPLES, audio,
           MADRIP_SECTOR_BYTES);
    c->audio = s->audio_count++;
    return true;
}

bool secure_sectors_add(secure_sectors *s, int32_t i, uint32_t crc,
                        bool flagged, const int16_t *audio, bool base)
{
    if (i < 0 || i >= s->count)
        return true;
    struct sector *x = &s->sectors[i];
    if (x->reads < UINT8_MAX)
        x->reads++;
    bool was = x->differed;
    struct candidate *c = NULL;
    if (flagged) {
        x->differed = true;
    } else {
        c = find_value(s, x, crc);
        if (!c) {
            if (s->value_count == s->value_room) {
                int32_t room = s->value_room ? s->value_room * 2 : 1024;
                struct candidate *v =
                    realloc(s->values, (size_t)room * sizeof(*v));
                if (!v)
                    return false;
                s->values = v;
                s->value_room = room;
            }
            int32_t at = s->value_count++;
            c = &s->values[at];
            *c = (struct candidate){crc, -1, x->first, 0, false};
            if (x->first >= 0)
                x->differed = true;
            x->first = at;
        }
        if (c->count < UINT8_MAX)
            c->count++;
        if (base)
            c->base = true;
        else if (audio && c->audio < 0 && !c->base && !keep_audio(s, c, audio))
            return false;
    }
    if (x->differed && !was)
        s->differed++;
    if (x->state != SECTOR_OPEN)
        return true;
    int next = SECTOR_OPEN;
    if (c && c->count >= s->passes && (c->base || c->audio >= 0)) {
        next = SECTOR_SETTLED;
        x->settled = (int32_t)(c - s->values);
    } else if (x->reads >= secure_max_reads(s->passes)) {
        next = SECTOR_EXHAUSTED;
    }
    if (next != SECTOR_OPEN) {
        s->states[SECTOR_OPEN]--;
        s->states[next]++;
        x->state = (uint8_t)next;
    }
    return true;
}

secure_sector_state secure_sectors_state(const secure_sectors *s, int32_t i)
{
    return i >= 0 && i < s->count ? (secure_sector_state)s->sectors[i].state
                                  : SECTOR_SETTLED;
}

bool secure_sectors_first(const secure_sectors *s, int32_t i, uint32_t *crc)
{
    if (i < 0 || i >= s->count || s->sectors[i].first < 0)
        return false;
    /* Each new value goes first: the first read's is the last. */
    int32_t v = s->sectors[i].first;
    while (s->values[v].next >= 0)
        v = s->values[v].next;
    *crc = s->values[v].crc;
    return true;
}

const int16_t *secure_sectors_audio(const secure_sectors *s, int32_t i)
{
    if (i < 0 || i >= s->count || s->sectors[i].settled < 0)
        return NULL;
    const struct candidate *c = &s->values[s->sectors[i].settled];
    return c->base || c->audio < 0
               ? NULL
               : s->audio + (size_t)c->audio * SECTOR_SAMPLES;
}

int32_t secure_sectors_count(const secure_sectors *s, secure_sector_state state)
{
    return s->states[state];
}

int32_t secure_sectors_differed(const secure_sectors *s)
{
    return s->differed;
}

size_t secure_sectors_ranges(const secure_sectors *s, secure_sector_state state,
                             int32_t gap, secure_range *out, size_t max)
{
    size_t n = 0;
    int32_t i = 0;
    while (i < s->count) {
        if (s->sectors[i].state != state) {
            i++;
            continue;
        }
        int32_t first = i, last = i;
        for (i++; i < s->count && i - last <= gap + 1; i++)
            if (s->sectors[i].state == state)
                last = i;
        i = last + 1;
        if (n < max)
            out[n] = (secure_range){first, last - first + 1};
        n++;
    }
    return n;
}

/* The shifts k (0 < |k| <= SECURE_SHIFT_RANGE) at which the kept audio
 * gives sector @i's first read, its CRC32 @crc: how many, the last in
 * *@k. */
static int shifts_matching(const secure_sectors *s, secure_kept_fn kept,
                           void *opaque, int32_t i, uint32_t crc, int32_t *k)
{
    enum { S = SECTOR_SAMPLES / 2, R = SECURE_SHIFT_RANGE, W = S + 2 * R };
    int64_t first = (int64_t)i * S - R;
    if (first < 0 || first + W > (int64_t)s->count * S)
        return 0;
    uint32_t *w = malloc(W * sizeof(*w));
    if (!w)
        return 0;
    int found = 0;
    if (kept(opaque, first, W, w))
        for (int32_t j = 0; j <= 2 * R; j++)
            if (j != R && madrip_crc32(0, w + j, MADRIP_SECTOR_BYTES) == crc) {
                *k = j - R;
                found++;
            }
    free(w);
    return found;
}

int32_t secure_first_read_shift(const secure_sectors *s, secure_kept_fn kept,
                                void *opaque)
{
    enum { PROBES = 5 };
    if (s->differed < s->count / 2)
        return 0;
    int32_t shift = 0;
    int agreed = 0;
    for (int p = 1; p <= PROBES; p++) {
        int32_t i = (int32_t)((int64_t)s->count * p / (PROBES + 1));
        uint32_t crc;
        int32_t k = 0;
        if (!s->sectors[i].differed || !secure_sectors_first(s, i, &crc) ||
            shifts_matching(s, kept, opaque, i, crc, &k) != 1)
            continue;
        if (agreed && k != shift)
            return 0;
        shift = k;
        agreed++;
    }
    return agreed >= 2 ? shift : 0;
}
