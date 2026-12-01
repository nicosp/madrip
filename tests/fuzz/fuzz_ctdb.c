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
    if (madrip_ctdb_parse((const char *)data, size, &db, &err) != MADRIP_OK)
        return 0;
    madrip_ctdb_result r;
    for (int n = 1; n <= 3; n++)
        madrip_ctdb_verify(db, n, 0x12345678u, &r);
    for (size_t i = 0; i < madrip_ctdb_entries(db); i++)
        (void)ctdb_entry_at(db, i)->audio_sectors;
    madrip_ctdb_free(db);
    return 0;
}
