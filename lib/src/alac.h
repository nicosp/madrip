/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ALAC files read back (enc_alac.c, macOS only): for madrip verify, and a
 * rip's resume.
 */

#ifndef MADRIP_ALAC_H
#define MADRIP_ALAC_H

#include <stddef.h>
#include <stdint.h>

#include "internal.h"

/* Whether @path is ALAC of CD audio, in an M4A file: if so, *@frames its
 * length. */
madrip_status madrip_alac_probe(const char *path, uint64_t *frames,
                                madrip_error *err);

/* All of @path's samples to @sink, as 16-bit stereo; a non-zero return
 * from it stops. */
madrip_status madrip_alac_read(const char *path,
                               int (*sink)(void *, const int16_t *, size_t),
                               void *opaque, madrip_error *err);

#endif
