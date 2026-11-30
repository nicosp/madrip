/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Drive caches.  A drive that keeps audio it read answers a repeated read
 * at once from memory: 32 sectors in some milliseconds, where the disc
 * gives them in tens.  Drives keep a few segments of recent reads, one
 * for each place they were reading; reads at more places than that evict
 * them, and the next read of them comes from the disc again, after a seek.
 * (An Optiarc AD-7740H keeps three segments of up to 64 sectors: a fourth
 * place evicts them; a far read alone does not.)
 */

#include <string.h>
#include <time.h>

#include "internal.h"

enum { PROBE = 32, LONG = 256, MAX_PLACES = 16 };

static double seconds(void)
{
    struct timespec t;
    if (!timespec_get(&t, TIME_UTC))
        return 0;
    return (double)t.tv_sec + (double)t.tv_nsec / 1e9;
}

static int discard(void *opaque, const int16_t *samples, size_t frames)
{
    (void)opaque;
    (void)samples;
    (void)frames;
    return 0;
}

/* Plain reads, timed: no paranoia, whose own reads would mix in. */
static madrip_status timed_read(madrip_drive *d, int32_t start, int32_t n,
                                double *took, madrip_error *err)
{
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.paranoia = MADRIP_PARANOIA_OFF;
    ro.sink = discard;
    double t = seconds();
    madrip_status st = madrip_read_audio(d, start, n, &ro, err);
    if (took)
        *took = seconds() - t;
    return st;
}

/* The audio's span: from the first audio track to the end of the last. */
static bool audio_span(const madrip_toc *toc, int32_t *lo, int32_t *hi)
{
    *lo = *hi = -1;
    for (int i = 0; i < toc->track_count; i++) {
        const madrip_track *t = &toc->tracks[i];
        if (!t->audio)
            continue;
        if (*lo < 0)
            *lo = t->start;
        *hi = t->start + t->length;
    }
    return *lo >= 0 && *hi - *lo > 4 * (PROBE + LONG) + 2 * MAX_PLACES;
}

madrip_status madrip_drive_flush_cache(madrip_drive *d, const madrip_toc *toc,
                                       int32_t away_from, int places,
                                       madrip_error *err)
{
    int32_t lo, hi;
    if (!d || !toc || places < 0 || places > MAX_PLACES)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive or TOC, or places out of range");
    if (!places || !audio_span(toc, &lo, &hi))
        return MADRIP_OK;
    /* Evenly over the audio, each moved a third of the way along if it
     * is near @away_from. */
    int32_t span = hi - lo - 1, step = span / (places + 1);
    for (int i = 1; i <= places; i++) {
        int32_t at = lo + i * step;
        int32_t near = at - away_from;
        if (near > -2 * PROBE - 200 && near < 2 * PROBE + 200)
            at = lo + (at - lo + span / 3) % span;
        madrip_status st = timed_read(d, at, 1, NULL, err);
        if (st != MADRIP_OK)
            return st;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_drive_probe_cache(madrip_drive *d, const madrip_toc *toc,
                                       madrip_cache_info *info,
                                       madrip_error *err)
{
    if (!d || !toc || !info)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no drive, TOC or place for what is found");
    memset(info, 0, sizeof(*info));
    int32_t lo, hi;
    if (d->is_image || !audio_span(toc, &lo, &hi)) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }
    /* Somewhere in the first quarter: read once (the seek), at once
     * again; then on, long enough that reading ahead, which drives do,
     * cannot have it all: how fast the disc itself gives sectors. */
    int32_t at = lo + (hi - lo) / 4;
    double again, run;
    madrip_status st = timed_read(d, at, PROBE, NULL, err);
    if (st == MADRIP_OK)
        st = timed_read(d, at, PROBE, &again, err);
    if (st == MADRIP_OK)
        st = timed_read(d, at + PROBE, LONG, &run, err);
    if (st != MADRIP_OK)
        return st;
    /* PROBE sectors from the disc */
    double fresh = run / (double)LONG * (double)PROBE;
    info->caches = again * 3 < fresh;
    /* How many other places evict it: a read of it then comes from the
     * disc, after a seek, as slow as the fresh read or slower. */
    for (int places = 1; info->caches && places <= MAX_PLACES; places++) {
        double after;
        if ((st = timed_read(d, at, PROBE, NULL, err)) != MADRIP_OK ||
            (st = madrip_drive_flush_cache(d, toc, at, places, err)) !=
                MADRIP_OK ||
            (st = timed_read(d, at, PROBE, &after, err)) != MADRIP_OK)
            return st;
        if (after * 3 >= fresh) {
            info->places = places;
            break;
        }
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}
