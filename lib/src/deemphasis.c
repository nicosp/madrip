/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CD de-emphasis.  The Red Book's pre-emphasis is a shelf with time
 * constants of 50 and 15 us (corners at 3.18 and 10.6 kHz, 10.5 dB of
 * lift at the top); undoing it is H(s) = (1 + 15us s) / (1 + 50us s).
 *
 * A first-order filter by the bilinear transform is up to 1 dB off near
 * 20 kHz, and no better with its corners prewarped (2.7 dB).  This biquad
 * was fitted to the analogue curve at 44.1 kHz, its worst error the least
 * from 20 Hz to 20 kHz: 0.007 dB.  Its gain at 0 Hz is 1, and its poles
 * (0.636, -0.357) and zeros (0.221, -0.377) are inside the unit circle:
 * stable, and minimum phase, as the analogue filter is.
 */

#include <math.h>
#include <stdlib.h>

#include "internal.h"
#include "pcm_private.h"
#include <madrip/core.h>
#include <madrip/analysis.h>

static const double b0 = 0.46032994, b1 = 0.07193056, b2 = -0.03821788;
static const double a1 = -0.27880073, a2 = -0.22715665;

void madrip_deemphasis_init(madrip_deemphasis *d, madrip_pcm_sink next,
                            void *next_data)
{
    for (int c = 0; c < 2; c++)
        d->x[c][0] = d->x[c][1] = d->y[c][0] = d->y[c][1] = 0.0;
    d->next = next;
    d->next_data = next_data;
}

madrip_deemphasis *madrip_deemphasis_new(madrip_pcm_sink next, void *next_data,
                                         madrip_error *err)
{
    if (!next) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_deemphasis *d = malloc(sizeof(*d));
    if (!d) {
        madrip_fail_memory(err);
        return NULL;
    }
    madrip_deemphasis_init(d, next, next_data);
    madrip_clear_error(err);
    return d;
}

void madrip_deemphasis_free(madrip_deemphasis *d)
{
    free(d);
}

static int16_t to_sample(double v)
{
    v = floor(v + 0.5);
    return (int16_t)(v > 32767.0 ? 32767.0 : v < -32768.0 ? -32768.0 : v);
}

madrip_status madrip_deemphasis_feed(madrip_deemphasis *d,
                                     const int16_t *samples, size_t frames,
                                     madrip_error *err)
{
    while (frames) {
        size_t n = frames < DEEMPHASIS_CHUNK ? frames : DEEMPHASIS_CHUNK;
        for (size_t i = 0; i < n; i++) {
            for (int c = 0; c < MADRIP_CHANNELS; c++) {
                double x = samples[i * MADRIP_CHANNELS + (size_t)c];
                double *xs = d->x[c], *ys = d->y[c];
                double y =
                    b0 * x + b1 * xs[0] + b2 * xs[1] - a1 * ys[0] - a2 * ys[1];
                xs[1] = xs[0];
                xs[0] = x;
                ys[1] = ys[0];
                ys[0] = y;
                d->out[i * MADRIP_CHANNELS + (size_t)c] = to_sample(y);
            }
        }
        madrip_status st =
            madrip_pcm_feed(d->next, d->next_data, d->out, n, err);
        if (st != MADRIP_OK)
            return st;
        samples += n * MADRIP_CHANNELS;
        frames -= n;
    }
    return MADRIP_OK;
}

madrip_status madrip_deemphasis_sink(void *callback_data,
                                     const int16_t *samples, size_t frames,
                                     madrip_error *err)
{
    return madrip_deemphasis_feed(callback_data, samples, frames, err);
}
