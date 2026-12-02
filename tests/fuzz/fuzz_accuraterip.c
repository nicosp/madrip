/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * AccurateRip's dBAR files.
 */

#include "fuzz.h"

#include <madrip/madrip.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    madrip_accuraterip *db = NULL;
    madrip_error err;
    if ((db = madrip_accuraterip_parse(data, size, &err)))
        madrip_accuraterip_free(db);
    return 0;
}
