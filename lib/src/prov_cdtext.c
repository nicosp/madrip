/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CD-Text: what the disc says about itself, read by libcdio from the
 * drive or from a disc image (a cue sheet's TITLE and PERFORMER lines,
 * cdrdao's CD_TEXT blocks), through madrip_cdtext_read(): its first
 * block.  No network.
 */

#include <stdlib.h>
#include <string.h>

#include <cdio/cdtext.h>

#include "provider.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

static const struct {
    madrip_cdtext_field field;
    const char *album_key; /* for track 0, the disc */
    const char *track_key;
} fields[] = {
    {MADRIP_CDTEXT_TITLE, "ALBUM", "TITLE"},
    {MADRIP_CDTEXT_PERFORMER, "ALBUMARTIST", "ARTIST"},
    /* Songwriters: Picard's "writer", for a song's writers whoever wrote
     * which, as CD-Text does not say. */
    {MADRIP_CDTEXT_SONGWRITER, "WRITER", "WRITER"},
    {MADRIP_CDTEXT_COMPOSER, "COMPOSER", "COMPOSER"},
    {MADRIP_CDTEXT_ARRANGER, "ARRANGER", "ARRANGER"},
    {MADRIP_CDTEXT_MESSAGE, "COMMENT", "COMMENT"},
    {MADRIP_CDTEXT_UPC_EAN, "BARCODE", NULL},
    {MADRIP_CDTEXT_ISRC, NULL, "ISRC"},
};

static bool add(madrip_tags *tags, const char *key, const char *value,
                bool *found)
{
    if (!key || !value || !*value)
        return true;
    *found = true;
    return tags_set(tags, key, value);
}

/* CD-Text's genre as one of MusicBrainz's, or NULL: none, or none of
 * MusicBrainz's is that (adult contemporary, erotic, soundtrack, which is a
 * release type there, and world music). */
static const char *mb_genre(cdtext_genre_t genre)
{
    switch (genre) {
    case CDTEXT_GENRE_ALT_ROCK:
        return "alternative rock";
    case CDTEXT_GENRE_CHILDRENS:
        return "children's music";
    case CDTEXT_GENRE_CLASSIC:
        return "classical";
    case CDTEXT_GENRE_CHRIST_CONTEMP:
        return "contemporary christian";
    case CDTEXT_GENRE_COUNTRY:
        return "country";
    case CDTEXT_GENRE_DANCE:
        return "dance";
    case CDTEXT_GENRE_EASY_LISTENING:
        return "easy listening";
    case CDTEXT_GENRE_FOLK:
        return "folk";
    case CDTEXT_GENRE_GOSPEL:
        return "gospel";
    case CDTEXT_GENRE_HIPHOP:
        return "hip hop";
    case CDTEXT_GENRE_JAZZ:
        return "jazz";
    case CDTEXT_GENRE_LATIN:
        return "latin";
    case CDTEXT_GENRE_MUSICAL:
        return "musical";
    case CDTEXT_GENRE_NEWAGE:
        return "new age";
    case CDTEXT_GENRE_OPERA:
        return "opera";
    case CDTEXT_GENRE_OPERETTA:
        return "operetta";
    case CDTEXT_GENRE_POP:
        return "pop";
    case CDTEXT_GENRE_RAP:
        return "hip hop";
    case CDTEXT_GENRE_REGGAE:
        return "reggae";
    case CDTEXT_GENRE_ROCK:
        return "rock";
    case CDTEXT_GENRE_RYTHMANDBLUES:
        return "r&b";
    case CDTEXT_GENRE_SOUNDEFFECTS:
        return "sound effects";
    case CDTEXT_GENRE_SPOKEN_WORD:
        return "spoken word";
    default:
        return NULL;
    }
}

static madrip_status cdtext_lookup(void *settings, const madrip_lookup *l,
                                   madrip_releases *out, madrip_error *err)
{
    (void)settings;
    if (!l->drive)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "cdtext: needs the drive, not only the TOC");
    madrip_error e;
    madrip_cdtext *text = madrip_cdtext_read(l->drive, &e);
    if (!text) {
        if (e.status == MADRIP_ERR_NOT_FOUND)
            return MADRIP_OK; /* the disc has none */
        return madrip_set_error(err, e.status, "cdtext: %s", e.message);
    }

    madrip_release *r = madrip_releases_add(out, "cdtext");
    if (!r) {
        madrip_cdtext_free(text);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_release_set_exact(r, true);

    /* The first block: the one players show. */
    bool found = false, ok = true;
    madrip_tags *album = madrip_release_album(r);
    for (size_t f = 0; ok && f < sizeof(fields) / sizeof(fields[0]); f++)
        ok = add(album, fields[f].album_key,
                 madrip_cdtext_get(text, 0, 0, fields[f].field), &found);
    if (ok) {
        const char *genre =
            mb_genre((cdtext_genre_t)madrip_cdtext_genre(text, 0, NULL));
        if (genre)
            ok = add(album, "GENRE", genre, &found);
    }

    const char *album_artist = madrip_tags_get(album, "ALBUMARTIST");
    for (int i = 0; ok && i < l->toc->track_count; i++) {
        const madrip_track *t = &l->toc->tracks[i];
        if (!t->audio)
            continue;
        bool track_found = false;
        madrip_tags *tags = madrip_release_track(r, t->number);
        if (!tags) {
            ok = false;
            break;
        }
        for (size_t f = 0; ok && f < sizeof(fields) / sizeof(fields[0]); f++)
            ok = add(tags, fields[f].track_key,
                     madrip_cdtext_get(text, 0, t->number, fields[f].field),
                     &track_found);
        /* A track without a performer is by the album's. */
        if (ok && track_found && !madrip_tags_get(tags, "ARTIST") &&
            album_artist && *album_artist)
            ok = tags_set(tags, "ARTIST", album_artist);
        found = found || track_found;
    }
    madrip_cdtext_free(text);
    if (!ok)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    if (!found) {
        /* CD-Text with nothing in it: no release.  It is the last added. */
        madrip_releases_free_last(out);
        return MADRIP_OK;
    }

    const char *title = madrip_tags_get(album, "ALBUM");
    madrip_strbuf d = {0};
    if (album_artist && *album_artist) {
        madrip_strbuf_add(&d, album_artist);
        madrip_strbuf_add(&d, " \xe2\x80\x93 "); /* en dash */
    }
    madrip_strbuf_add(&d, title ? title : "(untitled)");
    madrip_strbuf_add(&d, " (CD-Text)");
    ok = !d.failed && madrip_release_set_description(r, d.s);
    madrip_strbuf_free(&d);
    if (!ok)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    return MADRIP_OK;
}

const madrip_provider_class madrip_provider_cdtext = {
    .info =
        {
            .size = sizeof(madrip_provider_info),
            .name = "cdtext",
            .description =
                "CD-Text: the titles and names the disc itself holds",
            .network = false,
            .options = "",
            .available = true,
        },
    .lookup = cdtext_lookup,
};
