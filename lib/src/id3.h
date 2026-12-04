/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID3v2.4 tags, for MP3 and WAV: written from madrip_tags, in UTF-8, with the
 * frames MusicBrainz Picard writes for its tag names.
 */

#ifndef MADRIP_ID3_H
#define MADRIP_ID3_H

#include <stddef.h>

#include "internal.h"
#include <madrip/tags.h>
#include <madrip/encode.h>

/* A tag holding @tags, and @picture as the front cover if not NULL, at
 * least @min_size bytes long, its header included: the rest is padding,
 * so that it can be rewritten in place later.  NULL when out of memory;
 * *@size is its length. */
unsigned char *madrip_id3_build(const madrip_tags *tags,
                                const madrip_picture *picture,
                                size_t min_size, size_t *size);

/* The length of the ID3v2 tag whose first 10 bytes are @header, header
 * and footer included, or 0 if they are not an ID3v2 header. */
size_t madrip_id3_size(const unsigned char header[10]);

#endif
