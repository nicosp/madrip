/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The interface every metadata provider implements.  Adding a source of
 * metadata means writing one of these and listing it in metadata.c.
 */

#ifndef MADRIP_PROVIDER_H
#define MADRIP_PROVIDER_H

#include "compat.h"
#include "internal.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

/* What a lookup gets: the disc and its identifiers, worked out once for
 * every provider. */
typedef struct madrip_lookup {
    madrip_ctx *ctx;
    madrip_drive *drive; /* may be NULL */
    const madrip_toc *toc;
    const madrip_disc_ids *ids;
    madrip_cancel_cb cancel; /* may be NULL */
    void *cancel_data;
} madrip_lookup;

typedef struct madrip_provider_class {
    madrip_provider_info info;

    /* Settings: settings_size bytes, zeroed, set to the defaults by init
     * and released by uninit (which may be NULL). */
    size_t settings_size;
    void (*init)(void *settings);
    void (*uninit)(void *settings);
    madrip_status (*set_option)(void *settings, const char *name,
                                const char *value, madrip_error *err);

    /* Add what is found to @out; finding nothing is not an error. */
    madrip_status (*lookup)(void *settings, const madrip_lookup *lookup,
                            madrip_releases *out, madrip_error *err);
    /* The same by artist and title (either NULL): NULL if it cannot. */
    madrip_status (*search)(void *settings, const madrip_lookup *lookup,
                            const char *artist, const char *title,
                            madrip_releases *out, madrip_error *err);
} madrip_provider_class;

extern const madrip_provider_class madrip_provider_musicbrainz;
extern const madrip_provider_class madrip_provider_cdtext;
extern const madrip_provider_class madrip_provider_ctdb;

/* The most releases taken from one answer: more than any disc has, and
 * than anyone would look through. */
#define MAX_RELEASES 200

/* Building releases. */
madrip_releases *madrip_releases_new(void);
/* A new release, added to @list, from @provider; NULL when out of
 * memory. */
madrip_release *madrip_releases_add(madrip_releases *list,
                                    const char *provider);
/* Drop the release added last, which turned out to hold nothing. */
void madrip_releases_free_last(madrip_releases *list);
bool madrip_release_set_description(madrip_release *release,
                                    const char *description);
void madrip_release_set_exact(madrip_release *release, bool exact);
madrip_tags *madrip_release_album(madrip_release *release);
/* The tags of the disc's track @number, made on first use. */
madrip_tags *madrip_release_track(madrip_release *release, int number);

/* A growing string. */
typedef struct madrip_strbuf {
    char *s;
    size_t len, cap;
    bool failed;
} madrip_strbuf;

void madrip_strbuf_add(madrip_strbuf *b, const char *s);
void madrip_strbuf_addf(madrip_strbuf *b, const char *fmt, ...)
    MADRIP_PRINTF(2, 3);
void madrip_strbuf_free(madrip_strbuf *b);

/* A MusicBrainz web service answer (JSON, NUL-terminated), its releases
 * to @out, as a lookup does: for the fuzzer. */
madrip_status musicbrainz_parse(const char *body, const madrip_lookup *l,
                                madrip_releases *out, madrip_error *err);

/* The CTDB's metadata answer (XML, @size bytes), the releases of the
 * sources wanted (discogs, freedb, musicbrainz) to @out, as a lookup
 * does: for the fuzzer. */
madrip_status ctdb_meta_parse(const char *xml, size_t size,
                              const bool sources[3], const madrip_lookup *l,
                              madrip_releases *out, madrip_error *err);

#endif
