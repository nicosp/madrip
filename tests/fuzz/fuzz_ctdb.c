/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CTDB's answers: its entries, their TOCs and syndromes.
 */

#include "fuzz.h"
#include "internal.h"

#include <madrip/ctdb.h>

#include "ctdb_private.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    madrip_ctdb *db = NULL;
    madrip_error err;
    if (!(db = madrip_ctdb_parse((const char *)data, size, &err)))
        return 0;
    madrip_checksums sums = {0};
    sums.ctdb_crc32 = 0x12345678u;
    for (int n = 1; n <= 3; n++)
        madrip_free(madrip_ctdb_verify(db, n, &sums, &err));
    for (size_t i = 0; i < madrip_ctdb_count(db); i++)
        (void)ctdb_entry_at(db, i)->audio_sectors;
    madrip_ctdb_free(db);
    return 0;
}
