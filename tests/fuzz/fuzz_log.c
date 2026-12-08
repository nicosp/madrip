/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Rip logs, which madrip verify and madrip repair take the TOC from.
 */

#include "fuzz.h"

#include <madrip/madrip.h>
#include <madrip/verify.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    madrip_error err;
    madrip_free(madrip_log_parse(data, size, &err));
    return 0;
}
