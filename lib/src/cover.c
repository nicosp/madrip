/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Cover art from the Cover Art Archive, for MusicBrainz releases.
 */

#include <stdlib.h>
#include <string.h>

#include "http.h"
#include "internal.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

#define CAA "https://coverartarchive.org"

/* A connection that fails is tried again: the archive's servers have at
 * times each their own faults (one of several with another's certificate,
 * refused as it should be), and the next may answer.  Not after long: no
 * network at all, or a server that lets every request time out. */
#define TRIES 3
#define TRY_AGAIN_MS 500    /* between two */
#define TRIES_MAX_MS 10000  /* none begun after this */

static madrip_status get(madrip_ctx *ctx, const char *url,
                         madrip_cancel_cb cancel, void *opaque,
                         madrip_http_response *r, madrip_error *err)
{
    const int64_t start = madrip_monotonic_ms();
    for (int left = TRIES;; left--) {
        madrip_error e;
        madrip_status st =
            madrip_http_get(ctx, url, "image/*", cancel, opaque, r, &e);
        if (st == MADRIP_OK) {
            madrip_clear_error(err);
            return MADRIP_OK;
        }
        if (st != MADRIP_ERR_NETWORK || e.code != MADRIP_E_NETWORK ||
            left <= 1 || madrip_monotonic_ms() - start > TRIES_MAX_MS)
            return madrip_error_forward(err, &e);
        madrip_log(ctx, MADRIP_LOG_DEBUG, "%s: trying again", e.message);
        for (int ms = 0; ms < TRY_AGAIN_MS; ms += 100) {
            if (cancel && cancel(opaque))
                return madrip_fail_cancelled(err);
            madrip_sleep_ms(100);
        }
    }
}

madrip_status madrip_cover_art_fetch(madrip_ctx *ctx,
                                     const madrip_release *release, int size,
                                     const madrip_fetch_options *options,
                                     unsigned char **data, size_t *length,
                                     madrip_error *err)
{
    madrip_fetch_options fo;
    if (!madrip_fetch_options_in(options, &fo, err))
        return MADRIP_ERR_INVALID_ARGUMENT;
    const char *server = fo.server;
    madrip_cancel_cb cancel = fo.cancel;
    void *cancel_data = fo.cancel_data;
    if (!ctx || !release || !data || !length)
        return madrip_fail_arguments(err, __func__);
    *data = NULL;
    *length = 0;
    if (size != 0 && size != 250 && size != 500 && size != 1200)
        return madrip_fail_arguments(err, __func__);
    /* MusicBrainz's releases have one; others are not there. */
    const char *mbid = madrip_tags_get(madrip_release_album_tags(release),
                                       "MUSICBRAINZ_ALBUMID");
    if (!mbid || !*mbid || strspn(mbid, "0123456789abcdef-") != strlen(mbid)) {
        madrip_clear_error(err);
        return MADRIP_OK;
    }

    char url[512];
    char suffix[16] = "";
    if (size)
        snprintf(suffix, sizeof(suffix), "-%d", size);
    snprintf(url, sizeof(url), "%s/release/%s/front%s",
             server && *server ? server : CAA, mbid, suffix);
    madrip_http_response r;
    madrip_status st = get(ctx, url, cancel, cancel_data, &r, err);
    if (st != MADRIP_OK)
        return st;
    if (r.status == 404) { /* none for this release */
        madrip_http_response_free(&r);
        madrip_clear_error(err);
        return MADRIP_OK;
    }
    if (r.status != 200 || !r.size) {
        long status = r.status;
        madrip_http_response_free(&r);
        return madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                           N_("%s: %s answered %ld"), "Cover Art Archive",
                           "coverartarchive.org", status);
    }
    *data = (unsigned char *)r.body; /* ours now */
    *length = r.size;
    madrip_clear_error(err);
    return MADRIP_OK;
}
