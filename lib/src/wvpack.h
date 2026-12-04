/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * WavPack files read back (enc_wavpack.c): for madrip verify, a rip's
 * resume, and madrip repair, which also encodes one again as it was.
 */

#ifndef MADRIP_WVPACK_H
#define MADRIP_WVPACK_H

#include <stdint.h>
#include <stdio.h>

#include "internal.h"

/* Whether @path is lossless WavPack of CD audio: if so, *@frames its
 * length. */
madrip_status madrip_wavpack_probe(const char *path, uint64_t *frames,
                                   madrip_error *err);

/* All of @path's samples to @sink, as 16-bit stereo; a non-zero return
 * from it stops.  A block whose checksum is wrong is an error. */
madrip_status madrip_wavpack_read(const char *path,
                                  int (*sink)(void *, const int16_t *, size_t),
                                  void *opaque, madrip_error *err);

/* madrip_encoder_wavpack's settings (settings_size bytes, initialised)
 * set to encode as @path was: fast, high or very high, and extra. */
madrip_status madrip_wavpack_settings_of(const char *path, void *settings,
                                         madrip_error *err);

/* The APEv2 tag (and ID3v1 after it) at the end of @from_path, byte for
 * byte, put at the end of @to, a WavPack file written without tags:
 * every item, the cover too, as it was. */
madrip_status madrip_wavpack_copy_tags(const char *from_path, FILE *to,
                                       const char *to_path, madrip_error *err);

#endif
