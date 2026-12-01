/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File name templates, parsed and formatted with a few tags.
 */

#include "fuzz.h"

#include <madrip/madrip.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *text = fuzz_text(data, size);
    madrip_template *t = NULL;
    madrip_tags *tags = madrip_tags_new();
    madrip_error err;
    if (text && tags &&
        madrip_template_parse(text, &t, &err) == MADRIP_OK) {
        madrip_tags_set(tags, "ARTIST", "Some Artist");
        madrip_tags_set(tags, "TITLE", "A Title: With / Slashes");
        madrip_tags_set(tags, "TRACKNUMBER", "7");
        madrip_tags_set(tags, "DATE", "1999-02-03");
        char *out = NULL;
        if (madrip_template_format(t, tags, &out, &err) == MADRIP_OK)
            free(out);
    }
    madrip_template_free(t);
    madrip_tags_free(tags);
    free(text);
    return 0;
}
