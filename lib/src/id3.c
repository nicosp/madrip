/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * ID3v2.4 (https://id3.org/id3v2.4.0-structure): a 10-byte header, then
 * frames of a 4-character ID, a size, two flag bytes and the content.
 * Sizes are "syncsafe", 7 bits to a byte.  Text frames start with an
 * encoding byte, 3 for UTF-8, and hold several values separated by NULs.
 */

#include <stdlib.h>
#include <string.h>

#include "id3.h"
#include <madrip/tags.h>
#include <madrip/encode.h>

/* Picard's ID3 frames for its tag names: a frame of its own, or a TXXX
 * with that description.  Other keys become a TXXX named after them. */
static const struct {
    const char *key;
    const char *frame;
    const char *txxx;
} map[] = {
    {"TITLE", "TIT2", NULL},
    {"ARTIST", "TPE1", NULL},
    {"ALBUM", "TALB", NULL},
    {"ALBUMARTIST", "TPE2", NULL},
    {"DATE", "TDRC", NULL},
    {"ORIGINALDATE", "TDOR", NULL},
    {"ISRC", "TSRC", NULL},
    {"LABEL", "TPUB", NULL},
    {"COMPOSER", "TCOM", NULL},
    {"LYRICIST", "TEXT", NULL},
    {"GENRE", "TCON", NULL},
    {"ALBUMARTISTSORT", "TSO2", NULL},
    {"ARTISTSORT", "TSOP", NULL},
    {"ALBUMSORT", "TSOA", NULL},
    {"TITLESORT", "TSOT", NULL},
    {"MEDIA", "TMED", NULL},
    {"DISCSUBTITLE", "TSST", NULL},
    {"LANGUAGE", "TLAN", NULL},
    {"ENCODEDBY", "TENC", NULL},
    {"COPYRIGHT", "TCOP", NULL},
    {"BPM", "TBPM", NULL},
    {"MUSICBRAINZ_ALBUMID", NULL, "MusicBrainz Album Id"},
    {"MUSICBRAINZ_ARTISTID", NULL, "MusicBrainz Artist Id"},
    {"MUSICBRAINZ_ALBUMARTISTID", NULL, "MusicBrainz Album Artist Id"},
    {"MUSICBRAINZ_RELEASEGROUPID", NULL, "MusicBrainz Release Group Id"},
    {"MUSICBRAINZ_RELEASETRACKID", NULL, "MusicBrainz Release Track Id"},
    {"MUSICBRAINZ_DISCID", NULL, "MusicBrainz Disc Id"},
    {"RELEASECOUNTRY", NULL, "MusicBrainz Album Release Country"},
    {"RELEASESTATUS", NULL, "MusicBrainz Album Status"},
    {"RELEASETYPE", NULL, "MusicBrainz Album Type"},
    {"ORIGINALYEAR", NULL, "originalyear"},
};

#define MUSICBRAINZ_OWNER "http://musicbrainz.org"

typedef struct bytes {
    unsigned char *data;
    size_t len, cap;
    bool failed;
} bytes;

static void put(bytes *b, const void *p, size_t n)
{
    if (b->failed)
        return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 1024;
        while (cap < b->len + n)
            cap *= 2;
        unsigned char *d = realloc(b->data, cap);
        if (!d) {
            b->failed = true;
            return;
        }
        b->data = d;
        b->cap = cap;
    }
    memcpy(b->data + b->len, p, n);
    b->len += n;
}

static void put_byte(bytes *b, unsigned char c)
{
    put(b, &c, 1);
}

static void put_str(bytes *b, const char *s)
{
    put(b, s, strlen(s));
}

static void syncsafe(unsigned char *p, size_t v)
{
    p[0] = (unsigned char)(v >> 21 & 0x7F);
    p[1] = (unsigned char)(v >> 14 & 0x7F);
    p[2] = (unsigned char)(v >> 7 & 0x7F);
    p[3] = (unsigned char)(v & 0x7F);
}

/* Start a frame; end_frame fills in its size. */
static size_t begin_frame(bytes *b, const char *id)
{
    size_t at = b->len;
    put(b, id, 4);
    put(b, "\0\0\0\0\0\0", 6); /* size, flags */
    return at;
}

static void end_frame(bytes *b, size_t at)
{
    if (!b->failed)
        syncsafe(b->data + at + 4, b->len - at - 10);
}

/* Every value of @key, NUL-separated. */
static void put_values(bytes *b, const madrip_tags *tags, const char *key)
{
    const char *k, *v;
    bool first = true;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++) {
        if (strcmp(k, key) != 0)
            continue;
        if (!first)
            put_byte(b, 0);
        put_str(b, v);
        first = false;
    }
}

static void text_frame(bytes *b, const char *id, const madrip_tags *tags,
                       const char *key)
{
    size_t at = begin_frame(b, id);
    put_byte(b, 3);
    put_values(b, tags, key);
    end_frame(b, at);
}

/* TRCK and TPOS: "3/12". */
static void count_frame(bytes *b, const char *id, const char *n,
                        const char *total)
{
    size_t at = begin_frame(b, id);
    put_byte(b, 3);
    put_str(b, n);
    if (total) {
        put_byte(b, '/');
        put_str(b, total);
    }
    end_frame(b, at);
}

static bool seen_before(const madrip_tags *tags, size_t index, const char *key)
{
    const char *k;
    for (size_t i = 0; i < index && madrip_tags_at(tags, i, &k, NULL); i++)
        if (strcmp(k, key) == 0)
            return true;
    return false;
}

unsigned char *madrip_id3_build(const madrip_tags *tags,
                                const madrip_picture *picture, size_t min_size,
                                size_t *size)
{
    bytes b = {0};
    put(&b, "ID3\x04\x00\x00\0\0\0\0", 10); /* v2.4.0, no flags */

    const char *track = madrip_tags_get(tags, "TRACKNUMBER");
    const char *disc = madrip_tags_get(tags, "DISCNUMBER");
    if (track)
        count_frame(&b, "TRCK", track, madrip_tags_get(tags, "TRACKTOTAL"));
    if (disc)
        count_frame(&b, "TPOS", disc, madrip_tags_get(tags, "DISCTOTAL"));

    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        if (seen_before(tags, i, key))
            continue; /* all its values went into one frame */
        if (strcmp(key, "TRACKNUMBER") == 0 || strcmp(key, "DISCNUMBER") == 0 ||
            (strcmp(key, "TRACKTOTAL") == 0 && track) ||
            (strcmp(key, "DISCTOTAL") == 0 && disc))
            continue;
        if (strcmp(key, "COMMENT") == 0) {
            size_t at = begin_frame(&b, "COMM");
            put(&b,
                "\x03"
                "eng",
                4);
            put_byte(&b, 0); /* empty description */
            put_values(&b, tags, key);
            end_frame(&b, at);
            continue;
        }
        if (strcmp(key, "MUSICBRAINZ_TRACKID") == 0) {
            /* The recording's MBID, as Picard writes it: UFID, owned by
             * MusicBrainz, and not text (no encoding byte). */
            size_t at = begin_frame(&b, "UFID");
            put_str(&b, MUSICBRAINZ_OWNER);
            put_byte(&b, 0);
            size_t n = strlen(value);
            put(&b, value, n > 64 ? 64 : n);
            end_frame(&b, at);
            continue;
        }
        const char *frame = NULL, *txxx = key;
        for (size_t m = 0; m < sizeof(map) / sizeof(map[0]); m++) {
            if (strcmp(map[m].key, key) == 0) {
                frame = map[m].frame;
                txxx = map[m].txxx;
                break;
            }
        }
        if (frame) {
            text_frame(&b, frame, tags, key);
        } else {
            size_t at = begin_frame(&b, "TXXX");
            put_byte(&b, 3);
            put_str(&b, txxx);
            put_byte(&b, 0);
            put_values(&b, tags, key);
            end_frame(&b, at);
        }
    }

    if (picture && picture->size) {
        /* The front cover: APIC, its type, a picture type of 3 and no
         * description. */
        size_t at = begin_frame(&b, "APIC");
        put_byte(&b, 3); /* UTF-8, for the description */
        put_str(&b, picture->mime);
        put_byte(&b, 0);
        put_byte(&b, 3); /* front cover */
        put_byte(&b, 0); /* no description */
        put(&b, picture->data, picture->size);
        end_frame(&b, at);
    }

    /* Padding: zeros, which no frame ID starts with. */
    static const unsigned char zeros[256] = {0};
    while (!b.failed && b.len < min_size) {
        size_t n = min_size - b.len;
        put(&b, zeros, n < sizeof(zeros) ? n : sizeof(zeros));
    }
    if (b.failed) {
        free(b.data);
        return NULL;
    }
    syncsafe(b.data + 6, b.len - 10);
    *size = b.len;
    return b.data;
}

size_t madrip_id3_size(const unsigned char h[10])
{
    if (memcmp(h, "ID3", 3) != 0 || h[3] == 0xFF || h[4] == 0xFF ||
        (h[6] | h[7] | h[8] | h[9]) & 0x80)
        return 0;
    size_t body =
        (size_t)h[6] << 21 | (size_t)h[7] << 14 | (size_t)h[8] << 7 | h[9];
    /* A v2.4 footer, flagged in the header, is 10 bytes more. */
    return 10 + body + (h[3] == 4 && (h[5] & 0x10) ? 10 : 0);
}
