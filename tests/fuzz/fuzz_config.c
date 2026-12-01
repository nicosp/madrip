/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Configuration files, parsed and saved back.
 */

#include "fuzz.h"

#include <madrip-app/madrip-app.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    madrip_config *c = NULL;
    madrip_error err;
    if (madrip_config_parse((const char *)data, size, "fuzz.conf", &c,
                            &err) == MADRIP_OK)
        madrip_config_free(c);
    return 0;
}
