/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Rip logs, which madrip verify and madrip repair take the TOC from.
 */

#include "fuzz.h"

#include <madrip/madrip.h>
#include "internal.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    madrip_error err;
    madrip_rip_log *log = madrip_log_parse(data, size, &err);
    /* Its TOC, as the databases are asked by it. */
    if (log && log->has_toc) {
        log->toc.size = sizeof(log->toc);
        madrip_toc_guess_sessions(&log->toc);
        madrip_free(madrip_disc_ids_compute(&log->toc, &err));
    }
    free(log);
    return 0;
}
