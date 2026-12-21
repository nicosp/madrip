/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Tags written into a finished file by its container, whatever wrote
 * it: a command format's (command.c), as libmadrip's own encoders write
 * theirs.
 */

#ifndef MADRIP_APP_TAGFILE_H
#define MADRIP_APP_TAGFILE_H

#include <stdbool.h>

#include <madrip/madrip.h>

enum app_tag_kind {
    APP_TAGS_NONE,
    APP_TAGS_FLAC,  /* a VORBIS_COMMENT block, and PICTURE */
    APP_TAGS_MP4,   /* iTunes' ilst */
    APP_TAGS_ID3V2, /* at the start: MP3 */
    APP_TAGS_OGG,   /* Opus's or Vorbis's comment header */
    APP_TAGS_APEV2, /* at the end: Monkey's Audio, Musepack, TAK, ... */
};

/* @word, a definition's tags: none, flac, mp4, id3v2, ogg or apev2; or
 * auto, by the extension: APP_TAGS_NONE if it says nothing. */
bool app_tag_kind_parse(const char *word, const char *extension,
                        enum app_tag_kind *kind);

/* Whether this libmadrip can write them: FLAC and ID3v2 are its
 * encoders', which a build may lack. */
bool app_tag_kind_available(enum app_tag_kind kind);

/* The kind's name, as a definition gives it. */
const char *app_tag_kind_name(enum app_tag_kind kind);

/* Replace the tags of the file at @path with @tags, and its front cover
 * with @picture.  With none (NULL), Ogg and APEv2 keep the cover they
 * have, MP4 and ID3v2 are left without one.  FLAC's cover is never
 * changed, as libmadrip's FLAC rewriting leaves it: its encoder's (flac
 * --picture).  What the encoder wrote for players (MP4's gapless
 * playback, a vendor string) is kept. */
madrip_status app_tag_file(enum app_tag_kind kind, const char *path,
                           const madrip_tags *tags,
                           const madrip_picture *picture, madrip_error *err);

#endif
