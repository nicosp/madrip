/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ReplayGain 2.0 with libebur128.  Each track keeps its own ebur128 state
 * until the album is done, so that the album's loudness is gated over all
 * of its blocks together (ebur128_loudness_global_multiple), as the
 * standard asks, rather than averaged from the tracks.
 */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

#include <ebur128.h>

#include "internal.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/analysis.h>

#define REFERENCE_LUFS (-18.0)

/* ebur128_destroy() does not take NULL. */
static void destroy(ebur128_state **st)
{
    if (*st)
        ebur128_destroy(st);
}

struct madrip_replaygain {
    ebur128_state *current;
    ebur128_state **tracks;
    size_t count, capacity;
    double peak, true_peak; /* the album's */
};

madrip_replaygain *madrip_replaygain_new(madrip_error *err)
{
    madrip_replaygain *rg = calloc(1, sizeof(*rg));
    if (!rg) {
        madrip_fail_memory(err);
        return NULL;
    }
    madrip_clear_error(err);
    return rg;
}

void madrip_replaygain_free(madrip_replaygain *rg)
{
    if (!rg)
        return;
    destroy(&rg->current);
    for (size_t i = 0; i < rg->count; i++)
        destroy(&rg->tracks[i]);
    free(rg->tracks);
    free(rg);
}

madrip_status madrip_replaygain_start_track(madrip_replaygain *rg,
                                            madrip_error *err)
{
    if (!rg)
        return madrip_fail_arguments(err, __func__);
    /* A track started and never ended does not count. */
    destroy(&rg->current);
    /* Not EBUR128_MODE_HISTOGRAM: it rounds block loudness to bins; the
     * exact mode keeps every 400 ms block, about 1 MB for 80 minutes. */
    rg->current = ebur128_init(MADRIP_CHANNELS, MADRIP_SAMPLE_RATE,
                               EBUR128_MODE_I | EBUR128_MODE_TRUE_PEAK);
    if (!rg->current)
        return madrip_fail_memory(err);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_replaygain_feed(madrip_replaygain *rg,
                                     const int16_t *samples, size_t frames,
                                     madrip_error *err)
{
    if (!rg->current)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__,
                           "madrip_replaygain_start_track");
    if (ebur128_add_frames_short(rg->current, samples, frames) !=
        EBUR128_SUCCESS)
        return madrip_fail_memory(err);
    return MADRIP_OK;
}

madrip_status madrip_replaygain_sink(void *callback_data,
                                     const int16_t *samples, size_t frames,
                                     madrip_error *err)
{
    return madrip_replaygain_feed(callback_data, samples, frames, err);
}

static bool peaks(ebur128_state *st, double *peak, double *true_peak)
{
    *peak = *true_peak = 0.0;
    for (unsigned ch = 0; ch < MADRIP_CHANNELS; ch++) {
        double p, tp;
        if (ebur128_sample_peak(st, ch, &p) != EBUR128_SUCCESS ||
            ebur128_true_peak(st, ch, &tp) != EBUR128_SUCCESS)
            return false;
        if (p > *peak)
            *peak = p;
        if (tp > *true_peak)
            *true_peak = tp;
    }
    return true;
}

static void set_gain(madrip_gain *g, double loudness, double peak,
                     double true_peak)
{
    /* Silence measures -inf: no gain can bring it to the reference. */
    g->valid = isfinite(loudness);
    g->loudness = loudness;
    g->gain = g->valid ? REFERENCE_LUFS - loudness : 0.0;
    g->peak = peak;
    g->true_peak = true_peak;
}

madrip_status madrip_replaygain_end_track(madrip_replaygain *rg,
                                          madrip_gain *track, madrip_error *err)
{
    if (!rg || !track)
        return madrip_fail_arguments(err, __func__);
    if (!rg->current)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__,
                           "madrip_replaygain_start_track");
    double loudness, peak, true_peak;
    if (ebur128_loudness_global(rg->current, &loudness) != EBUR128_SUCCESS ||
        !peaks(rg->current, &peak, &true_peak))
        return madrip_fail_memory(err);

    if (rg->count == rg->capacity) {
        size_t cap = rg->capacity ? rg->capacity * 2 : 32;
        ebur128_state **t = realloc(rg->tracks, cap * sizeof(*t));
        if (!t)
            return madrip_fail_memory(err);
        rg->tracks = t;
        rg->capacity = cap;
    }
    rg->tracks[rg->count++] = rg->current;
    rg->current = NULL;
    if (peak > rg->peak)
        rg->peak = peak;
    if (true_peak > rg->true_peak)
        rg->true_peak = true_peak;

    set_gain(track, loudness, peak, true_peak);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_replaygain_album(madrip_replaygain *rg, madrip_gain *album,
                                      madrip_error *err)
{
    if (!rg || !album)
        return madrip_fail_arguments(err, __func__);
    if (!rg->count)
        return madrip_fail(err, MADRIP_ERR_STATE, MADRIP_E_CALL_FIRST,
                           N_("%s(): %s() first"), __func__,
                           "madrip_replaygain_end_track");
    double loudness;
    if (ebur128_loudness_global_multiple(rg->tracks, rg->count, &loudness) !=
        EBUR128_SUCCESS)
        return madrip_fail_memory(err);
    set_gain(album, loudness, rg->peak, rg->true_peak);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_gain_to_tags(const madrip_gain *gain, bool album,
                                  bool true_peak, madrip_tags *tags,
                                  madrip_error *err)
{
    if (!gain || !tags)
        return madrip_fail_arguments(err, __func__);
    const char *gain_key =
        album ? "REPLAYGAIN_ALBUM_GAIN" : "REPLAYGAIN_TRACK_GAIN";
    const char *peak_key =
        album ? "REPLAYGAIN_ALBUM_PEAK" : "REPLAYGAIN_TRACK_PEAK";
    char number[32], g[40], p[32];
    /* Tags: '.' whatever the locale. */
    madrip_fixed(number, sizeof(number), gain->gain, 2, false);
    snprintf(g, sizeof(g), "%s dB", number);
    madrip_fixed(p, sizeof(p), true_peak ? gain->true_peak : gain->peak, 6,
                 false);
    if (!tags_set(tags, gain_key, gain->valid ? g : NULL) ||
        !tags_set(tags, peak_key, gain->valid ? p : NULL))
        return madrip_fail_memory(err);
    madrip_clear_error(err);
    return MADRIP_OK;
}
