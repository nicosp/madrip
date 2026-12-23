/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Finished files whose tags are replaced, whatever wrote them: by a
 * command format's kinds of tags (app/src/tagfile.c: FLAC, MP4, ID3v2,
 * Ogg, APEv2), and WavPack's by libmadrip's encoder.  Each on a file of
 * its own, twice: the second time over the tags of the first.
 */

#include <stdbool.h>
#include <stdio.h>

#include "fuzz.h"

#include "app_internal.h"
#include "tagfile.h"

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

static bool write_input(const char *path, const uint8_t *data, size_t size)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return false;
    bool ok = fwrite(data, 1, size, f) == size;
    return fclose(f) == 0 && ok;
}

static madrip_status wavpack_tags(madrip_ctx *ctx, const char *path,
                                  const madrip_tags *tags, madrip_error *err)
{
    madrip_output *o = madrip_output_new(ctx, "wavpack", err);
    madrip_status st = o ? madrip_output_update_tags(o, path, tags, err)
                         : MADRIP_ERR_UNSUPPORTED;
    madrip_output_free(o);
    return st;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const enum app_tag_kind kinds[] = {
        APP_TAGS_FLAC, APP_TAGS_MP4,   APP_TAGS_ID3V2,
        APP_TAGS_OGG,  APP_TAGS_APEV2, APP_TAGS_NONE /* WavPack's */
    };
    static madrip_ctx *ctx;
    static madrip_tags *tags;
    if (!ctx && !(ctx = madrip_ctx_new(NULL)))
        return 0;
    if (!tags) {
        if (!(tags = madrip_tags_new(NULL)))
            return 0;
        madrip_tags_set(tags, "TITLE", "A title", NULL);
        madrip_tags_set(tags, "TRACKNUMBER", "3", NULL);
        madrip_tags_set(tags, "REPLAYGAIN_TRACK_GAIN", "-7.25 dB", NULL);
    }
    char path[64];
    snprintf(path, sizeof(path), "fuzz-tagfile-%d.in", (int)getpid());
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); k++) {
        if (!write_input(path, data, size))
            break;
        madrip_status st = MADRIP_OK;
        for (int again = 0; again < 2; again++) {
            madrip_error err;
            madrip_status was = st;
            st = kinds[k] == APP_TAGS_NONE
                     ? wavpack_tags(ctx, path, tags, &err)
                     : app_tag_file(kinds[k], path, tags, NULL, &err);
            if (again && was == MADRIP_OK && st != MADRIP_OK) {
                fprintf(stderr, "%s, tagged, cannot be tagged again: %s\n",
                        app_tag_kind_name(kinds[k]), err.message);
                abort();
            }
            if (st != MADRIP_OK)
                break;
        }
    }
    remove(path);
    return 0;
}
