/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file tags.h
 * Metadata for a track: an ordered list of KEY=value pairs, as in Vorbis
 * comments.  Keys are ASCII, compared without case and stored in upper
 * case; a key may have several values (ARTISTS, GENRE).  Values are UTF-8.
 *
 * The keys are the ones FLAC and Opus files use, with the names MusicBrainz
 * Picard writes (TITLE, ARTIST, ALBUM, ALBUMARTIST, TRACKNUMBER,
 * TRACKTOTAL, DISCNUMBER, DATE, ISRC, BARCODE, MUSICBRAINZ_*,
 * REPLAYGAIN_*).  Encoders for other formats map them to their own
 * fields.
 *
 * A madrip_tags takes any value for any key.  What is checked against
 * MusicBrainz's vocabulary (madrip/vocab.h) is the tags given to a rip
 * (madrip_rip_options.tags, madrip_rip_set_album_tags()), and a
 * configuration file's [tags].
 */

#ifndef MADRIP_TAGS_H
#define MADRIP_TAGS_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>
#include <madrip/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/** A list of tags: key and value pairs, in order, a key possibly more
 * than once. */
typedef struct madrip_tags madrip_tags;

/** A new, empty list; NULL, and @p err MADRIP_ERR_NO_MEMORY, when out of
 * memory. */
MADRIP_API madrip_tags *madrip_tags_new(madrip_error *err);
/** Free @p tags; NULL does nothing. */
MADRIP_API void madrip_tags_free(madrip_tags *tags);
/** A copy of @p tags (of NULL: an empty list); NULL, and @p err
 * MADRIP_ERR_NO_MEMORY, when out of memory. */
MADRIP_API madrip_tags *madrip_tags_copy(const madrip_tags *tags,
                                         madrip_error *err);

/**
 * Give @p key the single value @p value, replacing any it had; a NULL
 * value removes the key.  Keys are kept in upper case.  Errors:
 * MADRIP_ERR_INVALID_ARGUMENT for a key that is not a tag's name (empty,
 * or not printable ASCII without '='), MADRIP_ERR_NO_MEMORY.
 */
MADRIP_API madrip_status madrip_tags_set(madrip_tags *tags, const char *key,
                                         const char *value, madrip_error *err);
/** Add one more value for @p key, after the ones it has; errors as
 * madrip_tags_set()'s, and MADRIP_ERR_INVALID_ARGUMENT for a NULL
 * @p value. */
MADRIP_API madrip_status madrip_tags_add(madrip_tags *tags, const char *key,
                                         const char *value, madrip_error *err);
/** Set every key @p src has to its values there, keeping the others.
 * Errors: MADRIP_ERR_NO_MEMORY. */
MADRIP_API madrip_status madrip_tags_merge(madrip_tags *tags,
                                           const madrip_tags *src,
                                           madrip_error *err);

/** The first value of @p key, or NULL. */
MADRIP_API const char *madrip_tags_get(const madrip_tags *tags,
                                       const char *key);
/** The number of pairs (0 for NULL). */
MADRIP_API size_t madrip_tags_count(const madrip_tags *tags);
/** The @p index th pair, in order; false past the end. */
MADRIP_API bool madrip_tags_at(const madrip_tags *tags, size_t index,
                               const char **key, const char **value);

#ifdef __cplusplus
}
#endif

#endif
