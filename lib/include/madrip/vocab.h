/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef MADRIP_VOCAB_H
#define MADRIP_VOCAB_H

/**
 * @file
 * The values MusicBrainz takes for the tags that have a vocabulary there,
 * as Picard writes them:
 *
 * - GENRE: one of MusicBrainz's genres, such as "hip hop";
 * - RELEASECOUNTRY: an ISO 3166-1 code, or MusicBrainz's XW ([Worldwide])
 *   and XE (Europe), or one of its historical countries;
 * - RELEASESTATUS: official, promotion, bootleg, pseudo-release,
 *   withdrawn, expunged or cancelled;
 * - RELEASETYPE: a primary type (album, single, ep, broadcast, other) or
 *   a secondary one (compilation, soundtrack, live, ...);
 * - LANGUAGE: an ISO 639-3 code; SCRIPT: an ISO 15924 code;
 * - DATE, ORIGINALDATE: YYYY, YYYY-MM or YYYY-MM-DD; ORIGINALYEAR: YYYY;
 * - ISRC: CC-XXX-YY-NNNNN, the hyphens optional;
 * - MUSICBRAINZ_*ID: an MBID (a UUID).
 *
 * Other tags take any value.
 */

#include <stddef.h>
#include <madrip/export.h>
#include <madrip/madrip.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The values @p key takes, sorted, in @p *values (for completion, say);
 * 0 if it has no list (free-form, or a format such as DATE's).
 */
MADRIP_API size_t madrip_tag_vocabulary(const char *key,
                                        const char *const **values);

/**
 * Check @p value for @p key.  When @p out is not NULL, it gets the value
 * as MusicBrainz spells it ("Hip Hop" is "hip hop", "gb" "GB", an ISRC
 * without its hyphens): never longer than @p value, so strlen(value) + 1
 * bytes do.  An empty value is fine (it takes a tag out).
 * MADRIP_ERR_INVALID_ARGUMENT, with why, for a value MusicBrainz would
 * not take.
 */
MADRIP_API madrip_status madrip_tag_check(const char *key, const char *value,
                                          char *out, size_t size,
                                          madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
