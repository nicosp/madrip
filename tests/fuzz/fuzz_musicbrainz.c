/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MusicBrainz's answers (JSON), for a three-track disc.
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
        snprintf(ids.musicbrainz, sizeof(ids.musicbrainz), "%s",
                 "KG.NY06lnFMeS7Ks1mw0UPzgJX4-");
    }
    char *body = fuzz_text(data, size);
    madrip_releases *out = madrip_releases_new();
    if (body && out) {
        madrip_lookup l;
        memset(&l, 0, sizeof(l));
        l.toc = &toc;
        l.ids = &ids;
        madrip_error err;
        musicbrainz_parse(body, &l, out, &err);
    }
    madrip_releases_free(out);
    free(body);
    return 0;
}
