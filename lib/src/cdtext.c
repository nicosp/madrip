/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * CD-Text, every language block of it, copied out of libcdio's: read by
 * libcdio from the drive, or from a disc image (a cue sheet's TITLE and
 * PERFORMER lines, cdrdao's CD_TEXT blocks).  libcdio gives the text in
 * UTF-8.
 */

#include <stdlib.h>
#include <string.h>

#include <cdio/cdtext.h>

#include "internal.h"
#include <madrip/core.h>
#include <madrip/metadata.h>

#define BLOCKS 8
#define FIELDS 10
#define TRACKS 100 /* 0, the disc, to 99 */

struct madrip_cdtext {
    size_t blocks;
    const char *language[BLOCKS]; /* libcdio's names, static */
    int genre[BLOCKS];
    int first, last;
    char *text[BLOCKS][TRACKS][FIELDS];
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

void madrip_cdtext_free(madrip_cdtext *t)
{
    if (!t)
        return;
    for (size_t b = 0; b < BLOCKS; b++)
        for (int k = 0; k < TRACKS; k++)
            for (int f = 0; f < FIELDS; f++)
                free(t->text[b][k][f]);
    free(t);
}

/* The current block of @cd into block @b of @t: false if memory ran out.
 * *@any: whether it had text at all. */
static bool copy_block(madrip_cdtext *t, size_t b, const cdtext_t *cd,
                       bool image, bool *any)
{
    for (int k = 0; k < TRACKS; k++)
        for (int f = 0; f < FIELDS; f++) {
            const char *v = cdtext_get_const(cd, (cdtext_field_t)f, (track_t)k);
            if (!v || !*v)
                continue;
            char *fixed = image ? undo_latin1(v) : NULL;
            t->text[b][k][f] = fixed ? fixed : madrip_strdup(v);
            if (!t->text[b][k][f])
                return false;
            *any = true;
        }
    cdtext_genre_t g = cdtext_get_genre(cd);
    t->genre[b] = g >= 2 && g <= CDTEXT_GENRE_WORLD_MUSIC ? (int)g : 0;
    *any = *any || t->genre[b];
    return true;
}

static madrip_cdtext *read_in(madrip_drive *drive, madrip_error *err)
{
    if (!drive) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no drive");
        return NULL;
    }
    cdtext_t *cd = cdio_get_cdtext(drive->cdio);
    if (!cd) {
        madrip_set_error(err, MADRIP_ERR_NOT_FOUND, "%s: no CD-Text",
                         drive->device);
        return NULL;
    }
    madrip_cdtext *t = calloc(1, sizeof(*t));
    if (!t) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    /* Each block in turn; then the one selected before again, as the
     * drive's own CD-Text is libcdio's, which the "cdtext" provider and
     * others read too. */
    cdtext_lang_t before = cdtext_get_language(cd);
    const cdtext_lang_t *langs = cdtext_list_languages_v2(cd);
    bool any = false, ok = true;
    for (int i = 0; ok && langs && i < BLOCKS; i++) {
        if (langs[i] == CDTEXT_LANGUAGE_BLOCK_UNUSED ||
            !cdtext_set_language_index(cd, i))
            continue;
        const char *name = langs[i] == CDTEXT_LANGUAGE_INVALID
                               ? "Unknown"
                               : cdtext_lang2str(langs[i]);
        t->language[t->blocks] =
            name && strcmp(name, "INVALID") != 0 ? name : "Unknown";
        ok = copy_block(t, t->blocks, cd, drive->is_image, &any);
        t->blocks++;
    }
    if (!langs || !t->blocks) {
        /* No block list (a cue sheet's text): the one there is. */
        t->language[0] = "Unknown";
        ok = copy_block(t, 0, cd, drive->is_image, &any);
        t->blocks = 1;
    }
    cdtext_select_language(cd, before);
    /* The tracks with text, in any block: libcdio's own first and last
     * are a drive's CD-Text's only. */
    for (size_t b = 0; b < t->blocks; b++)
        for (int k = 1; k < TRACKS; k++)
            for (int f = 0; f < FIELDS; f++)
                if (t->text[b][k][f]) {
                    if (!t->first || k < t->first)
                        t->first = k;
                    if (k > t->last)
                        t->last = k;
                }
    if (!ok) {
        madrip_cdtext_free(t);
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    if (!any) {
        madrip_cdtext_free(t);
        madrip_set_error(err, MADRIP_ERR_NOT_FOUND, "%s: no CD-Text",
                         drive->device);
        return NULL;
    }
    madrip_clear_error(err);
    return t;
}

madrip_cdtext *madrip_cdtext_read(madrip_drive *drive, madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(drive ? drive->ctx : NULL);
    madrip_cdtext *t = read_in(drive, err);
    madrip_restore_ctx(saved);
    return t;
}

size_t madrip_cdtext_block_count(const madrip_cdtext *t)
{
    return t ? t->blocks : 0;
}

const char *madrip_cdtext_language(const madrip_cdtext *t, size_t block)
{
    return t && block < t->blocks ? t->language[block] : NULL;
}

void madrip_cdtext_tracks(const madrip_cdtext *t, int *first, int *last)
{
    if (first)
        *first = t ? t->first : 0;
    if (last)
        *last = t ? t->last : 0;
}

const char *madrip_cdtext_get(const madrip_cdtext *t, size_t block, int track,
                              madrip_cdtext_field field)
{
    if (!t || block >= t->blocks || track < 0 || track >= TRACKS ||
        (int)field < 0 || (int)field >= FIELDS)
        return NULL;
    return t->text[block][track][field];
}

int madrip_cdtext_genre(const madrip_cdtext *t, size_t block, const char **name)
{
    int g = t && block < t->blocks ? t->genre[block] : 0;
    if (name)
        *name = g ? cdtext_genre2str((cdtext_genre_t)g) : NULL;
    return g;
}
