/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * iTunes tags (https://developer.apple.com/documentation/quicktime-file-
 * format/metadata_item_list_atom): an MP4 file is a list of atoms, each a
 * 32-bit big-endian size (1: a 64-bit one follows the type; 0: to the
 * file's end), a 4-byte type, then its body.  The tags are
 * moov/udta/meta/ilst: meta is a "full" atom, 4 bytes of version and
 * flags before its children, a handler (hdlr, "mdir" "appl") then ilst.
 * Each of ilst's items is an atom named for its tag holding one data atom
 * a value: a 4-byte type (1 UTF-8, 0 binary, 13 JPEG, 14 PNG, 21 a
 * signed integer), 4 bytes of locale, the value.  Tags iTunes has no atom
 * for are "----" items: a mean atom ("com.apple.iTunes"), a name atom,
 * then the data.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "bytes.h"
#include "compat.h"
#include "mp4tags.h"

/* Picard's atoms for its tag names: text ones, and those iTunes has no
 * atom for, by their freeform names.  Other keys are freeform, named as
 * they are. */
static const struct {
    const char *key;
    const char atom[5];
} text_atoms[] = {
    {"TITLE", "\xa9nam"},
    {"ARTIST", "\xa9"
               "ART"},
    {"ALBUM", "\xa9"
              "alb"},
    {"ALBUMARTIST", "aART"},
    {"DATE", "\xa9"
             "day"},
    {"GENRE", "\xa9gen"},
    {"COMPOSER", "\xa9wrt"},
    {"COMMENT", "\xa9"
                "cmt"},
    {"COPYRIGHT", "cprt"},
    {"ENCODEDBY", "\xa9too"},
    {"GROUPING", "\xa9grp"},
    {"LYRICS", "\xa9lyr"},
    {"ALBUMSORT", "soal"},
    {"ALBUMARTISTSORT", "soaa"},
    {"ARTISTSORT", "soar"},
    {"TITLESORT", "sonm"},
    {"COMPOSERSORT", "soco"},
};

static const struct {
    const char *key;
    const char *name;
} freeform_names[] = {
    {"MUSICBRAINZ_TRACKID", "MusicBrainz Track Id"},
    {"MUSICBRAINZ_RELEASETRACKID", "MusicBrainz Release Track Id"},
    {"MUSICBRAINZ_ALBUMID", "MusicBrainz Album Id"},
    {"MUSICBRAINZ_ARTISTID", "MusicBrainz Artist Id"},
    {"MUSICBRAINZ_ALBUMARTISTID", "MusicBrainz Album Artist Id"},
    {"MUSICBRAINZ_RELEASEGROUPID", "MusicBrainz Release Group Id"},
    {"MUSICBRAINZ_DISCID", "MusicBrainz Disc Id"},
    {"MUSICBRAINZ_WORKID", "MusicBrainz Work Id"},
    {"RELEASECOUNTRY", "MusicBrainz Album Release Country"},
    {"RELEASESTATUS", "MusicBrainz Album Status"},
    {"RELEASETYPE", "MusicBrainz Album Type"},
    {"ORIGINALDATE", "originaldate"},
    {"ORIGINALYEAR", "originalyear"},
    {"REPLAYGAIN_TRACK_GAIN", "replaygain_track_gain"},
    {"REPLAYGAIN_TRACK_PEAK", "replaygain_track_peak"},
    {"REPLAYGAIN_ALBUM_GAIN", "replaygain_album_gain"},
    {"REPLAYGAIN_ALBUM_PEAK", "replaygain_album_peak"},
};

#define MAX_MOOV (256u << 20) /* covers included, far more than enough */

static uint32_t be32(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 |
           p[3];
}

static uint64_t be64(const unsigned char *p)
{
    return (uint64_t)be32(p) << 32 | be32(p + 4);
}

/* An atom begun: its size, filled in by end_atom. */
static size_t begin_atom(madrip_bytes *b, const char *type)
{
    size_t at = b->len;
    madrip_bytes_put_be32(b, 0);
    madrip_bytes_put(b, type, 4);
    return at;
}

static void end_atom(madrip_bytes *b, size_t at)
{
    if (b->failed)
        return;
    size_t n = b->len - at;
    if (n > UINT32_MAX) {
        b->failed = true;
        return;
    }
    unsigned char *p = b->data + at;
    p[0] = (unsigned char)(n >> 24);
    p[1] = (unsigned char)(n >> 16);
    p[2] = (unsigned char)(n >> 8);
    p[3] = (unsigned char)n;
}

static void data_atom(madrip_bytes *b, uint32_t type, const void *value,
                      size_t n)
{
    size_t at = begin_atom(b, "data");
    madrip_bytes_put_be32(b, type);
    madrip_bytes_put_be32(b, 0); /* locale */
    madrip_bytes_put(b, value, n);
    end_atom(b, at);
}

/* Every value of @key, a data atom each. */
static void text_values(madrip_bytes *b, const madrip_tags *tags,
                        const char *key)
{
    const char *k, *v;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++)
        if (strcmp(k, key) == 0)
            data_atom(b, 1, v, strlen(v));
}

/* A whole number from 0 to @max, or -1. */
static long number(const char *s, long max)
{
    long n = 0;
    if (!s || !*s)
        return -1;
    for (; *s; s++) {
        if (*s < '0' || *s > '9' || (n = n * 10 + (*s - '0')) > max)
            return -1;
    }
    return n;
}

/* trkn and disk: two bytes of nothing, the number, the total, and for
 * trkn two more. */
static void count_item(madrip_bytes *b, const char *atom,
                       const madrip_tags *tags, const char *key,
                       const char *total_key, bool trkn)
{
    long n = number(madrip_tags_get(tags, key), 65535);
    if (n < 0)
        return;
    long total = number(madrip_tags_get(tags, total_key), 65535);
    madrip_bytes v = {0};
    madrip_bytes_put_be16(&v, 0);
    madrip_bytes_put_be16(&v, (unsigned)n);
    madrip_bytes_put_be16(&v, total < 0 ? 0 : (unsigned)total);
    if (trkn)
        madrip_bytes_put_be16(&v, 0);
    size_t at = begin_atom(b, atom);
    if (v.failed)
        b->failed = true;
    else
        data_atom(b, 0, v.data, v.len);
    end_atom(b, at);
    free(v.data);
}

static bool seen_before(const madrip_tags *tags, size_t index, const char *key)
{
    const char *k;
    for (size_t i = 0; i < index && madrip_tags_at(tags, i, &k, NULL); i++)
        if (strcmp(k, key) == 0)
            return true;
    return false;
}

static void put_ilst(madrip_bytes *b, const madrip_tags *tags,
                     const madrip_picture *picture)
{
    size_t ilst = begin_atom(b, "ilst");
    count_item(b, "trkn", tags, "TRACKNUMBER", "TRACKTOTAL", true);
    count_item(b, "disk", tags, "DISCNUMBER", "DISCTOTAL", false);
    const char *key, *value;
    for (size_t i = 0; madrip_tags_at(tags, i, &key, &value); i++) {
        if (seen_before(tags, i, key))
            continue; /* all its values went into one item */
        if (strcmp(key, "TRACKNUMBER") == 0 || strcmp(key, "TRACKTOTAL") == 0 ||
            strcmp(key, "DISCNUMBER") == 0 || strcmp(key, "DISCTOTAL") == 0)
            continue;
        if (strcmp(key, "COMPILATION") == 0) {
            unsigned char one = value[0] == '1';
            size_t at = begin_atom(b, "cpil");
            data_atom(b, 21, &one, 1);
            end_atom(b, at);
            continue;
        }
        if (strcmp(key, "BPM") == 0 && number(value, 32767) >= 0) {
            madrip_bytes v = {0};
            madrip_bytes_put_be16(&v, (unsigned)number(value, 32767));
            size_t at = begin_atom(b, "tmpo");
            if (!v.failed)
                data_atom(b, 21, v.data, v.len);
            b->failed |= v.failed;
            end_atom(b, at);
            free(v.data);
            continue;
        }
        const char *atom = NULL;
        for (size_t m = 0; m < sizeof(text_atoms) / sizeof(text_atoms[0]); m++)
            if (strcmp(text_atoms[m].key, key) == 0)
                atom = text_atoms[m].atom;
        if (atom) {
            size_t at = begin_atom(b, atom);
            text_values(b, tags, key);
            end_atom(b, at);
            continue;
        }
        const char *name = key;
        for (size_t m = 0;
             m < sizeof(freeform_names) / sizeof(freeform_names[0]); m++)
            if (strcmp(freeform_names[m].key, key) == 0)
                name = freeform_names[m].name;
        size_t at = begin_atom(b, "----");
        size_t mean = begin_atom(b, "mean");
        madrip_bytes_put_be32(b, 0);
        madrip_bytes_put(b, "com.apple.iTunes", 16);
        end_atom(b, mean);
        size_t nm = begin_atom(b, "name");
        madrip_bytes_put_be32(b, 0);
        madrip_bytes_put(b, name, strlen(name));
        end_atom(b, nm);
        text_values(b, tags, key);
        end_atom(b, at);
    }
    if (picture && picture->size) {
        size_t at = begin_atom(b, "covr");
        data_atom(b, strcmp(picture->mime, "image/png") == 0 ? 14 : 13,
                  picture->data, picture->size);
        end_atom(b, at);
    }
    end_atom(b, ilst);
}

static void put_meta(madrip_bytes *b, const madrip_tags *tags,
                     const madrip_picture *picture)
{
    size_t meta = begin_atom(b, "meta");
    madrip_bytes_put_be32(b, 0); /* version and flags */
    size_t hdlr = begin_atom(b, "hdlr");
    madrip_bytes_put_be32(b, 0);
    madrip_bytes_put_be32(b, 0);
    madrip_bytes_put(b, "mdirappl", 8);
    madrip_bytes_put_be32(b, 0);
    madrip_bytes_put_be32(b, 0);
    madrip_bytes_put(b, "", 1);
    end_atom(b, hdlr);
    put_ilst(b, tags, picture);
    end_atom(b, meta);
}

/* The atom at @p of the @n bytes there: its type, header's and whole
 * length; false if it does not fit. */
static bool atom_at(const unsigned char *p, size_t n, char type[4],
                    size_t *header, size_t *size)
{
    if (n < 8)
        return false;
    uint64_t s = be32(p);
    *header = 8;
    if (s == 1) {
        if (n < 16)
            return false;
        s = be64(p + 8);
        *header = 16;
    } else if (s == 0) {
        s = n;
    }
    if (s < *header || s > n)
        return false;
    memcpy(type, p + 4, 4);
    *size = (size_t)s;
    return true;
}

/* @moov, its @n bytes, with udta's meta the @meta_len bytes at @meta (or
 * none, if NULL): the rest as it was, udta's other atoms kept. */
static bool new_moov(const unsigned char *moov, size_t n,
                     const unsigned char *meta, size_t meta_len,
                     madrip_bytes *out)
{
    char type[4];
    size_t header, size;
    if (!atom_at(moov, n, type, &header, &size) || size != n)
        return false;
    size_t at = begin_atom(out, "moov");
    madrip_bytes udta = {0};
    for (size_t p = header; p < n;) {
        size_t h, s;
        if (!atom_at(moov + p, n - p, type, &h, &s)) {
            free(udta.data);
            return false;
        }
        if (memcmp(type, "udta", 4) != 0) {
            madrip_bytes_put(out, moov + p, s);
        } else {
            /* Its atoms but meta. */
            for (size_t q = p + h; q < p + s;) {
                char t[4];
                size_t h2, s2;
                if (!atom_at(moov + q, p + s - q, t, &h2, &s2)) {
                    free(udta.data);
                    return false;
                }
                if (memcmp(t, "meta", 4) != 0)
                    madrip_bytes_put(&udta, moov + q, s2);
                q += s2;
            }
        }
        p += s;
    }
    if (udta.len || meta) {
        size_t u = begin_atom(out, "udta");
        madrip_bytes_put(out, udta.data, udta.len);
        madrip_bytes_put(out, meta, meta_len);
        end_atom(out, u);
    }
    out->failed |= udta.failed;
    free(udta.data);
    end_atom(out, at);
    return true;
}

/* moov's udta's meta atom, whole, in the @n bytes of @moov; NULL if it
 * has none.  *@len its length. */
static const unsigned char *find_meta(const unsigned char *moov, size_t n,
                                      size_t *len)
{
    char type[4];
    size_t h, s;
    if (!atom_at(moov, n, type, &h, &s))
        return NULL;
    for (size_t p = h; p < n;) {
        size_t h1, s1;
        if (!atom_at(moov + p, n - p, type, &h1, &s1))
            return NULL;
        if (memcmp(type, "udta", 4) == 0) {
            for (size_t q = p + h1; q < p + s1;) {
                size_t h2, s2;
                if (!atom_at(moov + q, p + s1 - q, type, &h2, &s2))
                    return NULL;
                if (memcmp(type, "meta", 4) == 0) {
                    *len = s2;
                    return moov + q;
                }
                q += s2;
            }
        }
        p += s1;
    }
    return NULL;
}

/* The child @type of the atom of @n bytes at @p, after @skip bytes of
 * its body (a full atom's version and flags); NULL if none.  *@len its
 * length, *@at its offset in @p. */
static const unsigned char *child(const unsigned char *p, size_t n, size_t skip,
                                  const char *type, size_t *at, size_t *len)
{
    char t[4];
    size_t h, s;
    if (!atom_at(p, n, t, &h, &s) || s < h + skip)
        return NULL;
    for (size_t q = h + skip; q < s;) {
        size_t h1, s1;
        if (!atom_at(p + q, s - q, t, &h1, &s1))
            return NULL;
        if (memcmp(t, type, 4) == 0) {
            *at = q;
            *len = s1;
            return p + q;
        }
        q += s1;
    }
    return NULL;
}

/* Whether the ilst item of @n bytes at @item is one an encoder wrote
 * for players, not a tag: kept when the tags are rewritten.  A "----"
 * item's name is its second child's, after a mean atom. */
static bool encoder_item(const unsigned char *item, size_t n,
                         const unsigned char *ilst, size_t ilst_len)
{
    char t[4];
    size_t h, s;
    if (!atom_at(item, n, t, &h, &s))
        return false;
    if (memcmp(t, "\xa9too", 4) == 0) {
        /* The encoder's name, unless the tags give one (ENCODEDBY). */
        size_t at, len;
        return !child(ilst, ilst_len, 0, "\xa9too", &at, &len);
    }
    if (memcmp(t, "----", 4) != 0)
        return false;
    size_t at, len;
    const unsigned char *name = child(item, s, 0, "name", &at, &len);
    if (!name || len < 12)
        return false;
    static const char *const kept[] = {"iTunSMPB", "Encoding Params"};
    for (size_t i = 0; i < sizeof(kept) / sizeof(kept[0]); i++)
        if (len - 12 == strlen(kept[i]) &&
            memcmp(name + 12, kept[i], len - 12) == 0)
            return true;
    return false;
}

/* @meta, the @meta_len bytes put_meta() built, with the encoder's items
 * of the meta atom in @old (gapless playback's iTunSMPB, the encoder's
 * name) at the start of its ilst, in @out.  False if @meta is not as
 * put_meta() builds it. */
static bool keep_encoder_items(const unsigned char *meta, size_t meta_len,
                               const unsigned char *old, size_t old_len,
                               madrip_bytes *out)
{
    size_t ilst_at, ilst_len;
    const unsigned char *ilst =
        child(meta, meta_len, 4, "ilst", &ilst_at, &ilst_len);
    if (!ilst || ilst_at + ilst_len != meta_len || meta_len > UINT32_MAX)
        return false;
    madrip_bytes extra = {0};
    size_t at = 0, len = 0;
    const unsigned char *was =
        old ? child(old, old_len, 4, "ilst", &at, &len) : NULL;
    if (was) {
        char t[4];
        size_t h, s;
        atom_at(was, len, t, &h, &s);
        for (size_t q = h; q < s;) {
            size_t h1, s1;
            if (!atom_at(was + q, s - q, t, &h1, &s1))
                break;
            if (encoder_item(was + q, s1, ilst, ilst_len))
                madrip_bytes_put(&extra, was + q, s1);
            q += s1;
        }
    }
    /* Both are 8-byte headers, as put_meta() writes them. */
    madrip_bytes_put_be32(out, (uint32_t)(meta_len + extra.len));
    madrip_bytes_put(out, meta + 4, ilst_at - 4);
    /* First, as encoders write them: FFmpeg gives iTunSMPB to the stream
     * it read last, and covr is a stream of its own to it. */
    madrip_bytes_put_be32(out, (uint32_t)(ilst_len + extra.len));
    madrip_bytes_put(out, ilst + 4, 4);
    madrip_bytes_put(out, extra.data, extra.len);
    madrip_bytes_put(out, ilst + 8, ilst_len - 8);
    out->failed |= extra.failed;
    free(extra.data);
    return true;
}

/* An error: @fmt is N_() marked. */
static madrip_status fail(madrip_error *err, madrip_status st, madrip_code code,
                          const char *fmt, ...) MADRIP_PRINTF(4, 5);
static madrip_status fail(madrip_error *err, madrip_status st, madrip_code code,
                          const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    madrip_vfail(err, st, code, fmt, ap);
    va_end(ap);
    return st;
}

/* Where a file's atoms are, from read_moov(). */
struct layout {
    int64_t moov_at, moov_size;
    bool last;       /* moov is the file's last atom */
    int64_t end;     /* where the atoms end: the file's, or a few stray
                      * bytes before it */
    int64_t open_at; /* the last atom's, if it is to the file's end,
                      * whatever that is (its size 0); or -1 */
};

/* The MP4 file @f's moov: read into *@moov (to be freed), and where
 * it and the file's other atoms are. */
static madrip_status read_moov(FILE *f, const char *path, unsigned char **moov,
                               struct layout *l, madrip_error *err)
{
    int64_t size;
    if (madrip_fseek64(f, 0, SEEK_END) != 0 || (size = madrip_ftell64(f)) < 0)
        return fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                    N_("%s: cannot read"), path);

    /* The top-level atoms: where moov is, and whether it is the last. */
    int64_t at = -1, n_moov = 0, pos = 0;
    l->last = false;
    l->open_at = -1;
    while (pos + 8 <= size) {
        unsigned char h[16];
        if (madrip_fseek64(f, pos, SEEK_SET) != 0 || fread(h, 1, 8, f) != 8)
            return fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                        N_("%s: cannot read"), path);
        int64_t n = be32(h);
        if (n == 1) {
            if (fread(h + 8, 1, 8, f) != 8 || be64(h + 8) > INT64_MAX)
                return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                                   N_("%s: not a %s file madrip can read"),
                                   path, "MP4");
            n = (int64_t)be64(h + 8);
        } else if (n == 0) {
            n = size - pos;
            l->open_at = pos;
        }
        if (n < 8 || n > size - pos || (pos == 0 && memcmp(h + 4, "ftyp", 4)))
            return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_FORMAT,
                               N_("%s: not a %s file madrip can read"), path,
                               "MP4");
        if (memcmp(h + 4, "moov", 4) == 0) {
            if (at >= 0)
                return fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                            N_("%s: cut short or damaged"), path);
            at = pos;
            n_moov = n;
        }
        pos += n;
        l->last = at >= 0 && pos == size && at + n_moov == size;
    }
    l->end = pos;
    if (at < 0)
        return fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                    N_("%s: cut short or damaged"), path);
    if (n_moov > (int64_t)MAX_MOOV)
        return fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_FILE_TOO_LARGE,
                    N_("%s: too large a file with these tags"), path);
    unsigned char *old = malloc((size_t)n_moov);
    if (!old)
        return madrip_fail_memory(err);
    if (madrip_fseek64(f, at, SEEK_SET) != 0 ||
        fread(old, 1, (size_t)n_moov, f) != (size_t)n_moov) {
        free(old);
        return fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                    N_("%s: cannot read"), path);
    }
    *moov = old;
    l->moov_at = at;
    l->moov_size = n_moov;
    return MADRIP_OK;
}

/* Replace the file's tags with @meta (@meta_len bytes, udta's meta atom;
 * NULL: none), the audio not moved.  @keep: with the encoder's items of
 * those it had (keep_encoder_items()). */
static madrip_status replace_meta(FILE *f, const char *path,
                                  const unsigned char *meta, size_t meta_len,
                                  bool keep, madrip_error *err)
{
    unsigned char *old;
    struct layout l;
    madrip_status st = read_moov(f, path, &old, &l, err);
    if (st != MADRIP_OK)
        return st;
    int64_t moov_at = l.moov_at, moov_size = l.moov_size;
    madrip_bytes b = {0}, merged = {0};
    bool parsed = true;
    if (keep && meta) {
        size_t old_len = 0;
        const unsigned char *was = find_meta(old, (size_t)moov_size, &old_len);
        parsed = keep_encoder_items(meta, meta_len, was, old_len, &merged);
        meta = merged.data;
        meta_len = merged.len;
        b.failed = merged.failed;
    }
    parsed = parsed && new_moov(old, (size_t)moov_size, meta, meta_len, &b);
    free(merged.data);
    free(old);
    if (!parsed)
        st = fail(err, MADRIP_ERR_PARSE, MADRIP_E_FILE_DAMAGED,
                  N_("%s: cut short or damaged"), path);
    else if (b.failed)
        st = madrip_fail_memory(err);
    if (st != MADRIP_OK) {
        free(b.data);
        return st;
    }

    int64_t n = (int64_t)b.len;
    bool ok;
    if (l.last) {
        /* Rewritten where it is, the file cut or grown to fit. */
        ok = madrip_fseek64(f, moov_at, SEEK_SET) == 0 &&
             fwrite(b.data, 1, b.len, f) == b.len &&
             madrip_ftruncate64(f, moov_at + n) == 0;
    } else if (n == moov_size || n + 8 <= moov_size) {
        /* Where it was, a free atom after it for what is left over. */
        madrip_bytes gap = {0};
        if (n < moov_size) {
            madrip_bytes_put_be32(&gap, (uint32_t)(moov_size - n));
            madrip_bytes_put(&gap, "free", 4);
        }
        ok = !gap.failed && madrip_fseek64(f, moov_at, SEEK_SET) == 0 &&
             fwrite(b.data, 1, b.len, f) == b.len &&
             fwrite(gap.data, 1, gap.len, f) == gap.len;
        free(gap.data);
    } else {
        /* At the end; where it was, a free atom of its size (its own
         * size field, as it was, kept).  An atom that went on to the
         * file's end is given its size, or moov would be in it. */
        int64_t type_at = moov_at + 4;
        madrip_bytes size = {0};
        if (l.open_at >= 0) {
            if (l.end - l.open_at > (int64_t)UINT32_MAX) {
                free(b.data);
                return fail(err, MADRIP_ERR_UNSUPPORTED,
                            MADRIP_E_FILE_TOO_LARGE,
                            N_("%s: too large a file with these tags"), path);
            }
            madrip_bytes_put_be32(&size, (uint32_t)(l.end - l.open_at));
        }
        ok = !size.failed &&
             (!size.len || (madrip_fseek64(f, l.open_at, SEEK_SET) == 0 &&
                            fwrite(size.data, 1, size.len, f) == size.len));
        free(size.data);
        ok = ok && madrip_fseek64(f, l.end, SEEK_SET) == 0 &&
             fwrite(b.data, 1, b.len, f) == b.len &&
             madrip_fseek64(f, type_at, SEEK_SET) == 0 &&
             fwrite("free", 1, 4, f) == 4;
    }
    free(b.data);
    if (!ok || fflush(f) != 0)
        return madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                                N_("%s: cannot write"), path);
    return MADRIP_OK;
}

madrip_status madrip_mp4_write_tags(FILE *f, const char *path,
                                    const madrip_tags *tags,
                                    const madrip_picture *picture,
                                    madrip_error *err)
{
    madrip_bytes meta = {0};
    put_meta(&meta, tags, picture);
    madrip_status st =
        meta.failed ? madrip_fail_memory(err)
                    : replace_meta(f, path, meta.data, meta.len, true, err);
    free(meta.data);
    return st;
}

madrip_status madrip_mp4_copy_tags(FILE *from, const char *from_path, FILE *to,
                                   const char *to_path, madrip_error *err)
{
    unsigned char *moov;
    struct layout l;
    madrip_status st = read_moov(from, from_path, &moov, &l, err);
    if (st != MADRIP_OK)
        return st;
    size_t len = 0;
    const unsigned char *meta = find_meta(moov, (size_t)l.moov_size, &len);
    st = replace_meta(to, to_path, meta, len, false, err);
    free(moov);
    return st;
}

madrip_status madrip_mp4_read_moov(FILE *f, const char *path,
                                   unsigned char **moov, size_t *size,
                                   madrip_error *err)
{
    struct layout l;
    madrip_status st = read_moov(f, path, moov, &l, err);
    if (st == MADRIP_OK)
        *size = (size_t)l.moov_size;
    return st;
}
