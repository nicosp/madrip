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
    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_error err;
    if (text && tags && (t = madrip_template_parse(text, &err))) {
        madrip_tags_set(tags, "ARTIST", "Some Artist", NULL);
        madrip_tags_set(tags, "TITLE", "A Title: With / Slashes", NULL);
        madrip_tags_set(tags, "TRACKNUMBER", "7", NULL);
        madrip_tags_set(tags, "DATE", "1999-02-03", NULL);
        char *out = NULL;
        if (madrip_template_format(t, tags, &out, &err) == MADRIP_OK)
            madrip_free(out);
    }
    madrip_template_free(t);
    madrip_tags_free(tags);
    free(text);
    return 0;
}
