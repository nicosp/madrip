/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Cue sheets, as madrip verify and madrip repair read them.
 */

#include "fuzz.h"
#include "internal.h"
#include "ripfiles.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *text = ripfiles_from_utf16((const char *)data, size);
    if (!text)
        text = fuzz_text(data, size);
    struct cue *c = calloc(1, sizeof(*c));
    if (text && c) {
        madrip_error err;
        ripfiles_parse_cue("fuzz/disc.cue", text, c, &err);
        ripfiles_cue_free(c);
    }
    free(c);
    free(text);
    return 0;
}
