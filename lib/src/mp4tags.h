/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * iTunes tags in an MP4 file (.m4a): moov/udta/meta/ilst, with the atoms
 * MusicBrainz Picard writes for its tag names.
 */

#ifndef MADRIP_MP4TAGS_H
#define MADRIP_MP4TAGS_H

#include <stdio.h>

#include "internal.h"
#include <madrip/tags.h>
#include <madrip/encode.h>

/*
 * Replace the tags of the MP4 file open in @f, for reading and writing
 * (@path names it in errors): its moov atom's udta gets a new meta atom of
 * @tags, and @picture as its cover if not NULL; the rest of moov is kept.
 * The audio is not moved: where moov is the file's last atom it is
 * rewritten there, the file cut or grown to fit; where it is not (moov
 * before mdat) a moov that fits takes its place, a free atom after it,
 * and one that does not goes to the end, a free atom where it was.
 */
madrip_status madrip_mp4_write_tags(FILE *f, const char *path,
                                    const madrip_tags *tags,
                                    const madrip_picture *picture,
                                    madrip_error *err);

/*
 * Give the MP4 file open in @to, for reading and writing, the tags of the
 * one open in @from (its moov's udta's meta atom, as it is: whatever
 * madrip writes or not, and the cover), or none if it has none; the
 * audio moved no more than madrip_mp4_write_tags() moves it.  madrip
 * repair's, for an ALAC file encoded again.
 */
madrip_status madrip_mp4_copy_tags(FILE *from, const char *from_path, FILE *to,
                                   const char *to_path, madrip_error *err);

/* The MP4 file @f's moov atom, whole, into *@moov (*@size bytes), to be
 * freed: for reading its audio's sample tables. */
madrip_status madrip_mp4_read_moov(FILE *f, const char *path,
                                   unsigned char **moov, size_t *size,
                                   madrip_error *err);

#endif
