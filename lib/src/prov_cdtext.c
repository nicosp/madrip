/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CD-Text: what the disc says about itself, read by libcdio from the
 * drive or from a disc image (a cue sheet's TITLE and PERFORMER lines,
 * cdrdao's CD_TEXT blocks).  No network.  libcdio gives the text in UTF-8.
 */

#include <stdlib.h>
#include <string.h>

#include <cdio/cdtext.h>

#include "provider.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

static const struct {
    cdtext_field_t field;
    const char *album_key; /* for track 0, the disc */
    const char *track_key;
} fields[] = {
    {CDTEXT_FIELD_TITLE, "ALBUM", "TITLE"},
    {CDTEXT_FIELD_PERFORMER, "ALBUMARTIST", "ARTIST"},
    {CDTEXT_FIELD_SONGWRITER, "LYRICIST", "LYRICIST"},
    {CDTEXT_FIELD_COMPOSER, "COMPOSER", "COMPOSER"},
    {CDTEXT_FIELD_ARRANGER, "ARRANGER", "ARRANGER"},
    {CDTEXT_FIELD_MESSAGE, "COMMENT", "COMMENT"},
    {CDTEXT_FIELD_UPC_EAN, "BARCODE", NULL},
    {CDTEXT_FIELD_ISRC, NULL, "ISRC"},
};

/* libcdio reads a cue sheet's text as ISO-8859-1 and converts it to
 * UTF-8, but most cue sheets now are UTF-8 already (EAC's, XLD's,
 * CUETools'), which comes out encoded twice: "CafÃ©".  If undoing the
 * conversion gives valid UTF-8 with a character beyond ASCII in it, it was
 * UTF-8; a Latin-1 cue sheet's é, alone, is not valid UTF-8.  Returns a
 * new string, or NULL to keep @s. */
static char *undo_latin1(const char *s)
{
    size_t n = strlen(s), out = 0;
    unsigned char *b = malloc(n + 1);
    if (!b)
        return NULL;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 0x80) {
            b[out++] = c;
        } else if ((c == 0xC2 || c == 0xC3) && i + 1 < n &&
                   ((unsigned char)s[i + 1] & 0xC0) == 0x80) {
            /* U+0080 to U+00FF: one Latin-1 byte. */
            b[out++] = (unsigned char)((c & 0x03) << 6 |
                                       ((unsigned char)s[++i] & 0x3F));
        } else {
            free(b); /* beyond Latin-1: not libcdio's conversion */
            return NULL;
        }
    }
    b[out] = '\0';

    /* Valid UTF-8, with at least one sequence? */
    bool multibyte = false;
    for (size_t i = 0; i < out;) {
        unsigned char c = b[i];
        size_t len = c < 0x80             ? 1
                     : (c & 0xE0) == 0xC0 ? 2
                     : (c & 0xF0) == 0xE0 ? 3
                     : (c & 0xF8) == 0xF0 ? 4
                                          : 0;
        if (!len || i + len > out || (len == 2 && c < 0xC2)) {
            free(b);
            return NULL;
        }
        for (size_t k = 1; k < len; k++) {
            if ((b[i + k] & 0xC0) != 0x80) {
                free(b);
                return NULL;
            }
        }
        multibyte = multibyte || len > 1;
        i += len;
    }
    if (!multibyte) {
        free(b);
        return NULL;
    }
    return (char *)b;
}

static bool add(madrip_tags *tags, const char *key, const char *value,
                bool image, bool *found)
{
    if (!key || !value || !*value)
        return true;
    *found = true;
    char *fixed = image ? undo_latin1(value) : NULL;
    bool ok = tags_set(tags, key, fixed ? fixed : value);
    free(fixed);
    return ok;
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
    cdtext_t *text = cdio_get_cdtext(l->drive->cdio);
    if (!text)
        return MADRIP_OK; /* the disc has none */

    madrip_release *r = madrip_releases_add(out, "cdtext");
    if (!r)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    madrip_release_set_exact(r, true);

    bool found = false, ok = true, image = l->drive->is_image;
    madrip_tags *album = madrip_release_album(r);
    for (size_t f = 0; ok && f < sizeof(fields) / sizeof(fields[0]); f++)
        ok = add(album, fields[f].album_key,
                 cdtext_get_const(text, fields[f].field, 0), image, &found);
    if (ok) {
        const char *genre = mb_genre(cdtext_get_genre(text));
        if (genre)
            ok = add(album, "GENRE", genre, false, &found);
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
            ok =
                add(tags, fields[f].track_key,
                    cdtext_get_const(text, fields[f].field, (track_t)t->number),
                    image, &track_found);
        /* A track without a performer is by the album's. */
        if (ok && track_found && !madrip_tags_get(tags, "ARTIST") &&
            album_artist && *album_artist)
            ok = tags_set(tags, "ARTIST", album_artist);
        found = found || track_found;
    }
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
