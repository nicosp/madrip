/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CTDB's metadata answers (XML), for a three-track disc.
 */

#include "fuzz.h"
#include "internal.h"
#include "provider.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static madrip_toc toc;
    static madrip_disc_ids ids;
    if (!toc.track_count) {
        toc.first_track = 1;
        toc.track_count = 3;
        toc.leadout = 2200;
        const int32_t starts[] = {0, 450, 1500, 2200};
        for (int i = 0; i < 3; i++) {
            toc.tracks[i].number = i + 1;
            toc.tracks[i].start = toc.tracks[i].pregap = starts[i];
            toc.tracks[i].length = starts[i + 1] - starts[i];
            toc.tracks[i].audio = true;
        }
        ids.audio_tracks = 3;
    }
    /* Every source: MusicBrainz's are parsed alike. */
    static const bool sources[3] = {true, true, true};
    madrip_releases *out = madrip_releases_new();
    if (out) {
        madrip_lookup l;
        memset(&l, 0, sizeof(l));
        l.toc = &toc;
        l.ids = &ids;
        madrip_error err;
        ctdb_meta_parse((const char *)data, size, sources, &l, out, &err);
    }
    madrip_releases_free(out);
    return 0;
}
