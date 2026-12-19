/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file metadata.h
 * Disc identifiers, and metadata from providers.
 *
 * A *provider* is a source of metadata: "musicbrainz" asks MusicBrainz
 * over the network, "cdtext" reads the disc's own CD-Text.  Each returns
 * candidate *releases*: what a release is called, by whom, and so on, as
 * album tags plus tags per track, in the tag names MusicBrainz Picard uses
 * (see tags.h).  The caller picks one, or lets the user pick.
 *
 * Network providers share their context's HTTP connection pool, DNS cache
 * and TLS session cache, so consecutive requests to a server reuse the
 * same connection.
 */

#ifndef MADRIP_METADATA_H
#define MADRIP_METADATA_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <madrip/core.h>
#include <madrip/tags.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ */
/* Disc identifiers                                                    */
/* ------------------------------------------------------------------ */

/** Room for madrip_disc_ids.ctdb_toc, its NUL included. */
#define MADRIP_CTDB_TOC_SIZE 1024

/** A disc's identifiers, from madrip_disc_ids_compute().  libmadrip
 * makes it, and later versions add fields only at its end.  They are of
 * the disc: a later session that the TOC has right after the one before
 * it (a disc image's) is counted after the gap between them (11400
 * sectors), as a drive's TOC has it. */
typedef struct madrip_disc_ids {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    /** The MusicBrainz disc ID: 28 characters of SHA-1 in base64. */
    char musicbrainz[29];
    /** The TOC as MusicBrainz takes it for lookups by TOC: "first last
     * lead-out offsets...", in sectors from the start of the lead-in. */
    char musicbrainz_toc[1024];
    /** The freedb/CDDB disc ID, 8 hex digits. */
    char freedb[9];
    /* AccurateRip's two disc IDs, and the CDDB ID it files them under,
     * from the audio tracks and the disc's lead-out. */
    uint32_t accuraterip_id1;  /**< AccurateRip's first disc ID */
    uint32_t accuraterip_id2;  /**< its second */
    uint32_t accuraterip_cddb; /**< the CDDB ID it files them under */
    /* The same, as some rippers submit an Enhanced CD: from its audio
     * session alone, up to the session's end, the CDDB ID over the audio
     * tracks.  Most submissions use the IDs above; for other discs the two
     * are the same. */
    uint32_t accuraterip_session_id1;  /**< the first, of the audio session */
    uint32_t accuraterip_session_id2;  /**< the second, of it */
    uint32_t accuraterip_session_cddb; /**< the CDDB ID, of the audio tracks */
    /** The audio tracks counted, as MusicBrainz and AccurateRip do. */
    int audio_tracks;
    /** The TOC as the CTDB is asked for it: each track's start in
     * sectors, a data track's after a '-', then the lead-out, separated
     * by ':' ("0:450:1500:-2200:2550").  The CTDB has no ID of the disc
     * but this. */
    char ctdb_toc[MADRIP_CTDB_TOC_SIZE];
} madrip_disc_ids;

/**
 * Work out the identifiers of the disc @p toc describes.  MusicBrainz
 * counts only an Enhanced CD's audio session; freedb counts every track;
 * AccurateRip the audio tracks, ending at the disc's lead-out (but see
 * accuraterip_session_id1).
 * @return the identifiers, which madrip_free() frees, or NULL: why in
 *   @p err.
 */
MADRIP_API madrip_disc_ids *madrip_disc_ids_compute(const madrip_toc *toc,
                                                    madrip_error *err);

/** The size madrip_disc_ids_musicbrainz_url() needs at most. */
#define MADRIP_MUSICBRAINZ_URL_SIZE 1200

/**
 * The address of MusicBrainz's page that adds the disc ID of @p ids to a
 * release, or a new release with it: "https://musicbrainz.org/cdtoc/
 * attach?id=...&tracks=N&toc=...", as libdiscid gives it.  For a disc
 * MusicBrainz does not know, so the next lookup finds it.
 * @param ids the disc's, from madrip_disc_ids_compute().
 * @param server MusicBrainz's site, "https://musicbrainz.org" if NULL.
 * @param url where the address goes, NUL-terminated.
 * @param size @p url's size in bytes: MADRIP_MUSICBRAINZ_URL_SIZE holds
 *   any.
 * @return false if @p url cannot hold it, or @p ids has no disc ID.
 */
MADRIP_API bool madrip_disc_ids_musicbrainz_url(const madrip_disc_ids *ids,
                                                const char *server, char *url,
                                                size_t size);

/* ------------------------------------------------------------------ */
/* Releases                                                            */
/* ------------------------------------------------------------------ */

/** A release a provider found: its tags, and whether it matched exactly. */
typedef struct madrip_release madrip_release;
/** The releases a lookup or search found, which it owns. */
typedef struct madrip_releases madrip_releases;

/** How many there are; 0 for NULL. */
MADRIP_API size_t madrip_releases_count(const madrip_releases *releases);
/** The @p index th, from 0, NULL past the last: it lasts as long as
 * @p releases. */
MADRIP_API const madrip_release *
madrip_releases_at(const madrip_releases *releases, size_t index);
/** Free @p releases and every release in it; NULL does nothing. */
MADRIP_API void madrip_releases_free(madrip_releases *releases);

/** The provider it came from: "musicbrainz". */
MADRIP_API const char *madrip_release_provider(const madrip_release *release);
/** One line to choose it by: "Artist – Title (2001, GB, CD 1/2)". */
MADRIP_API const char *
madrip_release_description(const madrip_release *release);
/** True if it matched the disc ID itself, false if only a similar TOC. */
MADRIP_API bool madrip_release_exact(const madrip_release *release);
/** ALBUM, ALBUMARTIST, DATE, MUSICBRAINZ_ALBUMID and the like. */
MADRIP_API const madrip_tags *
madrip_release_album_tags(const madrip_release *release);
/** TITLE, ARTIST and the like for the disc's track numbered @p number,
 * or NULL if the release says nothing of it. */
MADRIP_API const madrip_tags *
madrip_release_track_tags(const madrip_release *release, int number);

/* ------------------------------------------------------------------ */
/* Providers                                                           */
/* ------------------------------------------------------------------ */

/** A provider built in, as madrip_provider_get() lists them. */
typedef struct madrip_provider_info {
    /** The library's sizeof: a field newer than the libmadrip running is
     * there only if MADRIP_HAS_FIELD() says so. */
    size_t size;
    const char *name; /**< "musicbrainz" */
    const char *description; /**< one line: what it asks, and for what */
    bool network; /**< It asks a server. */
    /** Its options, one per line, as "name=default: description", or
     * with what it takes after the default: "name=default (MIN to MAX):
     * ..." for a number, "name=default (a|b|c): ..." for one of words
     * (see madrip_encoder_info's options). */
    const char *options;
    /** False if this build left it out (MusicBrainz without libcurl):
     * madrip_provider_new() then fails with MADRIP_ERR_UNSUPPORTED. */
    bool available;
    /** It can search by artist and title: madrip_provider_search(). */
    bool search;
} madrip_provider_info;

/** The providers built in, @p index from 0 until NULL. */
MADRIP_API const madrip_provider_info *madrip_provider_get(size_t index);
/** The provider built in named @p name, or NULL. */
MADRIP_API const madrip_provider_info *madrip_provider_find(const char *name);

/** A provider to ask, made by madrip_provider_new(). */
typedef struct madrip_provider madrip_provider;

/**
 * A provider using @p ctx, which must outlive it.
 * @return the provider, which madrip_provider_free() frees, or NULL: why
 *   in @p err.
 */
MADRIP_API madrip_provider *
madrip_provider_new(madrip_ctx *ctx, const char *name, madrip_error *err);
/** Free @p provider; NULL does nothing. */
MADRIP_API void madrip_provider_free(madrip_provider *provider);
/** What @p provider is; NULL for NULL. */
MADRIP_API const madrip_provider_info *
madrip_provider_get_info(const madrip_provider *provider);

/** Set an option, such as MusicBrainz's "server". */
MADRIP_API madrip_status madrip_provider_set_option(madrip_provider *provider,
                                                    const char *name,
                                                    const char *value,
                                                    madrip_error *err);

/** What its lookups and searches poll to be cancelled, with
 * @p cancel_data; NULL, the default, for never. */
MADRIP_API void madrip_provider_set_cancel(madrip_provider *provider,
                                           madrip_cancel_cb cancel,
                                           void *cancel_data);

/**
 * Search for releases of the disc by @p artist and @p title (either may be
 * NULL or "", not both): those with a medium of as many tracks as the
 * disc has audio tracks, none of them exact.  For when looking the disc
 * up finds nothing, or not the right release.  Finding nothing is not an
 * error: the list is then empty.  MADRIP_ERR_UNSUPPORTED for a provider
 * that cannot search (madrip_provider_info.search).
 * @return the releases found, which madrip_releases_free() frees, or
 *   NULL: why in @p err.
 */
MADRIP_API madrip_releases *madrip_provider_search(madrip_provider *provider,
                                                   const madrip_toc *toc,
                                                   const char *artist,
                                                   const char *title,
                                                   madrip_error *err);

/**
 * Look the disc up.  @p drive is needed by providers that read the disc
 * (CD-Text); network providers only use @p toc.  Finding nothing is not an
 * error: the list is then empty.
 * @return the releases found, which madrip_releases_free() frees, or
 *   NULL: why in @p err.
 */
MADRIP_API madrip_releases *madrip_provider_lookup(madrip_provider *provider,
                                                   madrip_drive *drive,
                                                   const madrip_toc *toc,
                                                   madrip_error *err);

/* ------------------------------------------------------------------ */
/* Cover art                                                           */
/* ------------------------------------------------------------------ */

/**
 * The front cover of @p release from the Cover Art Archive, which has
 * MusicBrainz releases' (by their MUSICBRAINZ_ALBUMID).  @p size: 250,
 * 500 or 1200 pixels at most, or 0 as it was put there.  @p options:
 * the server (NULL for https://coverartarchive.org) and cancel callback,
 * or NULL for the defaults.  *@p data (madrip_free() frees it) and
 * *@p length are the image, a JPEG or PNG (madrip_picture_probe()); NULL
 * and MADRIP_OK when there is none: no cover there, or a release that is
 * not MusicBrainz's.  Errors: MADRIP_ERR_INVALID_ARGUMENT for a @p size
 * not one of those, MADRIP_ERR_NETWORK, MADRIP_ERR_UNSUPPORTED without
 * libcurl, MADRIP_ERR_CANCELLED.
 */
MADRIP_API madrip_status
madrip_cover_art_fetch(madrip_ctx *ctx, const madrip_release *release, int size,
                       const madrip_fetch_options *options,
                       unsigned char **data, size_t *length, madrip_error *err);

/* ------------------------------------------------------------------ */
/* CD-Text                                                             */
/* ------------------------------------------------------------------ */

/** A disc's CD-Text, as it holds it: madrip_cdtext_read().  The
 * "cdtext" provider gives the first block as tags, as Picard names them;
 * this is all of it. */
typedef struct madrip_cdtext madrip_cdtext;

/** CD-Text's fields, for the disc (track 0) or a track. */
typedef enum madrip_cdtext_field {
    MADRIP_CDTEXT_TITLE = 0, /**< the album's title, or the track's */
    MADRIP_CDTEXT_PERFORMER, /**< the performers */
    MADRIP_CDTEXT_SONGWRITER, /**< the songwriters (Picard's WRITER) */
    MADRIP_CDTEXT_COMPOSER, /**< the composers */
    MADRIP_CDTEXT_MESSAGE, /**< a message from the label or artist */
    MADRIP_CDTEXT_ARRANGER, /**< the arrangers */
    MADRIP_CDTEXT_ISRC, /**< a track's ISRC */
    MADRIP_CDTEXT_UPC_EAN, /**< the disc's barcode */
    /** The disc's genre, as text: madrip_cdtext_genre() has its code. */
    MADRIP_CDTEXT_GENRE,
    MADRIP_CDTEXT_DISC_ID, /**< the label's own disc identifier */
} madrip_cdtext_field;

/**
 * The CD-Text of the disc in @p drive, or of a disc image (a cue sheet's
 * TITLE, PERFORMER and SONGWRITER lines, a cdrdao image's CD_TEXT
 * blocks): every language block, each in UTF-8.  A disc image's cue
 * sheet in UTF-8, which libcdio takes for ISO-8859-1, is read as UTF-8.
 * MADRIP_ERR_NOT_FOUND when the disc has none.
 * @return it, which madrip_cdtext_free() frees, or NULL: why in @p err.
 */
MADRIP_API madrip_cdtext *madrip_cdtext_read(madrip_drive *drive,
                                             madrip_error *err);
/** Free @p text; NULL does nothing. */
MADRIP_API void madrip_cdtext_free(madrip_cdtext *text);

/** Its language blocks: 1 to 8, the first the one players show. */
MADRIP_API size_t madrip_cdtext_block_count(const madrip_cdtext *text);
/** Block @p block's language, in English: "English", "Japanese";
 * "Unknown" where the disc does not say.  NULL past the last block. */
MADRIP_API const char *madrip_cdtext_language(const madrip_cdtext *text,
                                              size_t block);
/** The first and last tracks it has text for, in any block, in *@p first
 * and *@p last; 0 and 0 if it has text for the disc only. */
MADRIP_API void madrip_cdtext_tracks(const madrip_cdtext *text, int *first,
                                     int *last);
/**
 * Block @p block's @p field, for the disc (@p track 0) or track @p track:
 * UTF-8, the text's own, until madrip_cdtext_free(); NULL if it has none.
 */
MADRIP_API const char *madrip_cdtext_get(const madrip_cdtext *text,
                                         size_t block, int track,
                                         madrip_cdtext_field field);
/**
 * Block @p block's genre code, as CD-Text numbers them (2 adult
 * contemporary, 3 alternative rock, ... 28 world music; 0 none), and in
 * *@p name, unless @p name is NULL, its name in English ("Alternative
 * Rock"), or NULL for none.
 */
MADRIP_API int madrip_cdtext_genre(const madrip_cdtext *text, size_t block,
                                   const char **name);

#ifdef __cplusplus
}
#endif

#endif
