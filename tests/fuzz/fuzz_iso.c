/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ISO 9660 file systems, relocated as an Enhanced CD's data track's are:
 * the input is the image, written to a file of its own (as
 * madrip_iso_relocate() takes one) for each of a few track starts.
 */

#include <stdio.h>

#include "fuzz.h"

#include <madrip/madrip.h>

#ifdef _WIN32
#include <process.h>
#define getpid _getpid
#else
#include <unistd.h>
#endif

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    static const int32_t starts[] = {0, 1000, 266726};
    char path[64];
    snprintf(path, sizeof(path), "fuzz-iso-%d.iso", (int)getpid());
    for (size_t k = 0; k < sizeof(starts) / sizeof(starts[0]); k++) {
        FILE *f = fopen(path, "wb");
        if (!f)
            return 0;
        bool ok = fwrite(data, 1, size, f) == size;
        fclose(f);
        madrip_iso_relocation *r = NULL;
        madrip_error err;
        if (ok)
            madrip_iso_relocate(path, starts[k], &r, &err);
        madrip_free(r);
    }
    remove(path);
    return 0;
}
