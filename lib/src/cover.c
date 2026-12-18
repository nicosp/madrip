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
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no context, release or place for the cover");
    *data = NULL;
    *length = 0;
    if (size != 0 && size != 250 && size != 500 && size != 1200)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "cover art comes 250, 500 or 1200 pixels "
                                "wide, or as it is (0), not %d",
                                size);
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
    madrip_status st =
        madrip_http_get(ctx, url, "image/*", cancel, cancel_data, &r, err);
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
        return madrip_set_error(err, MADRIP_ERR_NETWORK,
                                "the Cover Art Archive answered %ld", status);
    }
    *data = (unsigned char *)r.body; /* ours now */
    *length = r.size;
    madrip_clear_error(err);
    return MADRIP_OK;
}
