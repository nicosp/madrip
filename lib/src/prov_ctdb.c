/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The CUETools database's metadata: what it has of Discogs and of freedb
 * for the disc's TOC, the releases that MusicBrainz, which madrip asks
 * itself, does not have.  A lookup,
 *
 *   SERVER/lookup2.php?version=3&ctdb=0&fuzzy=0&metadata=extensive&toc=TOC
 *
 * (the fast and default searches give MusicBrainz's alone) answers 404,
 * or XML:
 *
 *   <ctdb xmlns="http://db.cuetools.net/ns/mmd-1.0#" ...>
 *    <metadata source="discogs" id="929815" relevance="60"
 *              artist="..." album="..." year="2007" genre="..."
 *              barcode="..." discnumber="1" disccount="1" discname="">
 *     <extra>notes</extra>
 *     <track name="Asha" artist="..."/>  (artist: where it is not the album's)
 *     <label name="Dial" catno="dial CD 09"/>
 *     <release country="DE" date="2007-01-29"/>
 *     <coverart uri="..." primary="1"/>  (MusicBrainz's releases alone)
 *    </metadata>
 *    ...
 *   </ctdb>
 *
 * as CUETools' CTDBResponseMeta has it (CUETools.CTDB.Types in
 * github.com/gchudov/cuetools.net).  Relevance, 0 to 100, is how well the
 * release fits the TOC; 100 is the disc itself (freedb's disc ID, the
 * track lengths).  MusicBrainz's releases have none.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ctdb_private.h"
#include "internal.h"
#include "http.h"
#include "provider.h"
#include <madrip/core.h>
#include <madrip/ctdb.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

typedef struct ctdb_settings {
    char *server; /* NULL: the rip's CTDB server, or the real one */
    bool sources[3];
} ctdb_settings;

/* The sources, in the order releases of the same relevance come in. */
enum { SOURCE_DISCOGS, SOURCE_FREEDB, SOURCE_MUSICBRAINZ, SOURCES };
static const char *const source_names[SOURCES] = {"discogs", "freedb",
                                                  "musicbrainz"};
static const char *const source_titles[SOURCES] = {"Discogs", "freedb",
                                                   "MusicBrainz"};

static void ctdb_init(void *settings)
{
    ctdb_settings *s = settings;
    s->server = NULL;
    s->sources[SOURCE_DISCOGS] = true;
    s->sources[SOURCE_FREEDB] = true;
    s->sources[SOURCE_MUSICBRAINZ] = false; /* the musicbrainz provider's */
}

static void ctdb_uninit(void *settings)
{
    ctdb_settings *s = settings;
    free(s->server);
}

static madrip_status ctdb_set_option(void *settings, const char *name,
                                     const char *value, madrip_error *err)
{
    ctdb_settings *s = settings;
    if (strcmp(name, "server") == 0) {
        if (strncmp(value, "http://", 7) != 0 &&
            strncmp(value, "https://", 8) != 0)
            return madrip_fail(
                err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_URL,
                N_("%s: %s is an http:// or https:// URL, not \"%s\""), "ctdb",
                "server", value);
        char *copy = madrip_strdup(value);
        if (!copy)
            return madrip_fail_memory(err);
        size_t n = strlen(copy);
        while (n > 0 && copy[n - 1] == '/')
            copy[--n] = '\0';
        free(s->server);
        s->server = copy;
        return MADRIP_OK;
    }
    for (int i = 0; i < SOURCES; i++) {
        if (strcmp(name, source_names[i]) != 0)
            continue;
        if (madrip_parse_bool(value, &s->sources[i]))
            return MADRIP_OK;
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_BOOL,
            N_("%s: %s is true or false, not \"%s\""), "ctdb", name, value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "ctdb", name);
}

/* --------------------------------------------------------------------- */

/* The end of the opening tag starting at @p: its '>', past quoted values
 * (where XML allows a '>'); NULL if there is none before @end. */
static const char *tag_end(const char *p, const char *end)
{
    char quote = 0;
    for (; p < end; p++) {
        if (quote) {
            if (*p == quote)
                quote = 0;
        } else if (*p == '"' || *p == '\'') {
            quote = *p;
        } else if (*p == '>') {
            return p;
        }
    }
    return NULL;
}

/* The next element @name ("<track") from @p to @end: the start of its
 * attributes in *attrs, its '>' returned; NULL if there is none. */
static const char *next_element(const char *p, const char *end,
                                const char *name, const char **attrs)
{
    size_t n = strlen(name);
    while (p < end) {
        const char *tag = ctdb_find(p, (size_t)(end - p), name);
        if (!tag)
            return NULL;
        p = tag + n;
        if (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' ||
                        *p == '/' || *p == '>')) {
            *attrs = p;
            return tag_end(p, end);
        }
    }
    return NULL;
}

static void add_utf8(madrip_strbuf *b, unsigned long c)
{
    char u[5] = {0};
    if (c < 0x80) {
        u[0] = (char)c;
    } else if (c < 0x800) {
        u[0] = (char)(0xC0 | c >> 6);
        u[1] = (char)(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
        u[0] = (char)(0xE0 | c >> 12);
        u[1] = (char)(0x80 | (c >> 6 & 0x3F));
        u[2] = (char)(0x80 | (c & 0x3F));
    } else {
        u[0] = (char)(0xF0 | c >> 18);
        u[1] = (char)(0x80 | (c >> 12 & 0x3F));
        u[2] = (char)(0x80 | (c >> 6 & 0x3F));
        u[3] = (char)(0x80 | (c & 0x3F));
    }
    madrip_strbuf_add(b, u);
}

/* Attribute @name's value, its entities replaced: a new string, NULL if
 * the element has none or it is empty; *failed if out of memory. */
static char *value(const char *attrs, const char *end, const char *name,
                   bool *failed)
{
    size_t len;
    const char *v = ctdb_attribute(attrs, end, name, &len);
    if (!v || !len)
        return NULL;
    static const struct {
        const char *name;
        char c;
    } named[] = {
        {"amp", '&'}, {"lt", '<'}, {"gt", '>'}, {"quot", '"'}, {"apos", '\''}};
    madrip_strbuf b = {0};
    madrip_strbuf_add(&b, "");
    for (size_t i = 0; i < len;) {
        const char *semi = v[i] == '&'
                               ? memchr(v + i, ';', len - i < 12 ? len - i : 12)
                               : NULL;
        bool done = false;
        if (semi && v[i + 1] == '#') {
            const char *d = v + i + 2;
            int base = 10;
            if (*d == 'x' || *d == 'X') {
                base = 16;
                d++;
            }
            unsigned long c = 0;
            bool digits = d < semi;
            for (const char *q = d; q < semi && digits; q++) {
                int x = *q >= '0' && *q <= '9'                 ? *q - '0'
                        : base == 16 && *q >= 'a' && *q <= 'f' ? *q - 'a' + 10
                        : base == 16 && *q >= 'A' && *q <= 'F' ? *q - 'A' + 10
                                                               : -1;
                digits = x >= 0;
                c = c * (unsigned long)base + (unsigned long)(x < 0 ? 0 : x);
            }
            if (digits && c > 0 && c <= 0x10FFFF &&
                !(c >= 0xD800 && c <= 0xDFFF)) {
                add_utf8(&b, c);
                done = true;
            }
        } else if (semi) {
            for (size_t k = 0; k < sizeof(named) / sizeof(named[0]); k++) {
                size_t nl = strlen(named[k].name);
                if ((size_t)(semi - (v + i)) == nl + 1 &&
                    memcmp(v + i + 1, named[k].name, nl) == 0) {
                    char one[2] = {named[k].c, 0};
                    madrip_strbuf_add(&b, one);
                    done = true;
                }
            }
        }
        if (done) {
            i = (size_t)(semi - v) + 1;
            continue;
        }
        size_t run = 1;
        while (i + run < len && v[i + run] != '&')
            run++;
        madrip_strbuf_addf(&b, "%.*s", (int)run, v + i);
        i += run;
    }
    if (b.failed) {
        *failed = true;
        madrip_strbuf_free(&b);
        return NULL;
    }
    if (!b.len) {
        madrip_strbuf_free(&b);
        return NULL;
    }
    return b.s;
}

/* Tag @key from attribute @name: set, or added (one of several). */
static bool tag(madrip_tags *t, const char *key, const char *attrs,
                const char *end, const char *name, bool several)
{
    bool failed = false;
    char *v = value(attrs, end, name, &failed);
    bool ok = !failed &&
              (!v || (several ? tags_add(t, key, v) : tags_set(t, key, v)));
    free(v);
    return ok;
}

/* A number from 0 to 999 in attribute @name, or -1. */
static int number(const char *attrs, const char *end, const char *name)
{
    size_t len;
    const char *v = ctdb_attribute(attrs, end, name, &len);
    if (!v || !len || len > 3)
        return -1;
    int n = 0;
    for (size_t i = 0; i < len; i++) {
        if (v[i] < '0' || v[i] > '9')
            return -1;
        n = n * 10 + (v[i] - '0');
    }
    return n;
}

typedef struct meta {
    const char *attrs, *tag_end; /* its opening tag's attributes, '>' */
    const char *body, *body_end; /* its content (empty if it has none) */
    int source;
    int relevance; /* 0 to 100; MusicBrainz's, which have none: 100 */
    size_t order;  /* in the answer */
} meta;

/* By relevance, the most first; then Discogs, freedb, MusicBrainz; then
 * as the answer has them. */
static int by_relevance(const void *a, const void *b)
{
    const meta *x = a, *y = b;
    if (x->relevance != y->relevance)
        return y->relevance - x->relevance;
    if (x->source != y->source)
        return x->source - y->source;
    return x->order < y->order ? -1 : x->order > y->order;
}

static bool describe(madrip_release *r, const madrip_tags *t, int source)
{
    madrip_strbuf d = {0};
    /* Discogs's releases of an album are often alike but for their ID. */
    const char *id = madrip_tags_get(t, "DISCOGS_RELEASE_ID");
    if (source == SOURCE_DISCOGS && id)
        madrip_strbuf_addf(&d, "%s %s: ", source_titles[source], id);
    else
        madrip_strbuf_addf(&d, "%s: ", source_titles[source]);
    const char *artist = madrip_tags_get(t, "ALBUMARTIST");
    if (artist) {
        madrip_strbuf_add(&d, artist);
        madrip_strbuf_add(&d, " \xe2\x80\x93 "); /* en dash */
    }
    const char *album = madrip_tags_get(t, "ALBUM");
    madrip_strbuf_add(&d, album ? album : "(untitled)");
    const char *parts[] = {
        madrip_tags_get(t, "DATE"),    madrip_tags_get(t, "RELEASECOUNTRY"),
        madrip_tags_get(t, "LABEL"),   madrip_tags_get(t, "CATALOGNUMBER"),
        madrip_tags_get(t, "BARCODE"), madrip_tags_get(t, "GENRE")};
    bool first = true;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (!parts[i])
            continue;
        madrip_strbuf_add(&d, first ? " (" : ", ");
        madrip_strbuf_add(&d, parts[i]);
        first = false;
    }
    const char *disc = madrip_tags_get(t, "DISCNUMBER");
    const char *discs = madrip_tags_get(t, "DISCTOTAL");
    if (discs && strcmp(discs, "1") != 0) {
        madrip_strbuf_add(&d, first ? " (" : ", ");
        madrip_strbuf_addf(&d, "CD %s/%s", disc ? disc : "?", discs);
        first = false;
    }
    if (!first)
        madrip_strbuf_add(&d, ")");
    bool ok = !d.failed && madrip_release_set_description(r, d.s);
    madrip_strbuf_free(&d);
    return ok;
}

/* The disc's tracks that the release's @count run over, in order: the
 * audio tracks if as many, or every track if as many (a data track's
 * title is not kept); otherwise the first audio tracks, and *fits false. */
static int map_tracks(const madrip_toc *toc, int count,
                      int numbers[MADRIP_MAX_TRACKS], bool *fits)
{
    int audio = 0;
    for (int i = 0; i < toc->track_count; i++)
        audio += toc->tracks[i].audio;
    *fits = count == audio || count == toc->track_count;
    int n = 0;
    for (int i = 0; i < toc->track_count && n < count; i++) {
        if (count == toc->track_count && count != audio)
            numbers[n++] = toc->tracks[i].audio ? toc->tracks[i].number : 0;
        else if (toc->tracks[i].audio)
            numbers[n++] = toc->tracks[i].number;
    }
    return n;
}

/* The most labels taken of a release. */
#define MAX_LABELS 32

static bool album_tags(madrip_tags *t, const meta *m, int tracks)
{
    const char *a = m->attrs, *e = m->tag_end;
    bool ok = tag(t, "ALBUM", a, e, "album", false) &&
              tag(t, "ALBUMARTIST", a, e, "artist", false) &&
              tag(t, "BARCODE", a, e, "barcode", false) &&
              tag(t, "GENRE", a, e, "genre", false) &&
              tag(t, "DISCSUBTITLE", a, e, "discname", false);
    char buf[16];
    int disc = number(a, e, "discnumber"), discs = number(a, e, "disccount");
    if (ok && disc > 0) {
        snprintf(buf, sizeof(buf), "%d", disc);
        ok = tags_set(t, "DISCNUMBER", buf);
    }
    if (ok && discs > 0) {
        snprintf(buf, sizeof(buf), "%d", discs);
        ok = tags_set(t, "DISCTOTAL", buf);
    }
    if (ok && tracks > 0) {
        snprintf(buf, sizeof(buf), "%d", tracks);
        ok = tags_set(t, "TRACKTOTAL", buf);
    }
    if (ok && m->source == SOURCE_DISCOGS)
        ok = tag(t, "DISCOGS_RELEASE_ID", a, e, "id", false);
    if (ok && m->source == SOURCE_MUSICBRAINZ)
        ok = tag(t, "MUSICBRAINZ_ALBUMID", a, e, "id", false);

    /* The release's date and country: its first <release>'s; the year
     * the album came out where that is all there is, or differs. */
    const char *attrs, *close;
    close = next_element(m->body, m->body_end, "<release", &attrs);
    if (ok && close) {
        ok = tag(t, "DATE", attrs, close, "date", false) &&
             tag(t, "RELEASECOUNTRY", attrs, close, "country", false);
    }
    bool failed = false;
    char *year = value(a, e, "year", &failed);
    const char *date = madrip_tags_get(t, "DATE");
    ok = ok && !failed;
    if (ok && year && !date)
        ok = tags_set(t, "DATE", year);
    else if (ok && year && strncmp(date, year, strlen(year)) != 0)
        ok = tags_set(t, "ORIGINALYEAR", year);
    free(year);

    int labels = 0;
    for (const char *p = m->body; ok && labels < MAX_LABELS; labels++) {
        close = next_element(p, m->body_end, "<label", &attrs);
        if (!close)
            break;
        ok = tag(t, "LABEL", attrs, close, "name", true) &&
             tag(t, "CATALOGNUMBER", attrs, close, "catno", true);
        p = close + 1;
    }
    return ok;
}

static bool same_tag(const madrip_tags *a, const madrip_tags *b,
                     const char *key)
{
    const char *x = a ? madrip_tags_get(a, key) : NULL;
    const char *y = b ? madrip_tags_get(b, key) : NULL;
    return x == y || (x && y && strcmp(x, y) == 0);
}

/* Whether releases @a and @b would tag the disc alike: freedb has the same
 * disc under several genres. */
static bool alike(const madrip_release *a, const madrip_release *b)
{
    if (strcmp(madrip_release_description(a), madrip_release_description(b)) !=
        0)
        return false;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
        const madrip_tags *x = madrip_release_track_tags(a, n);
        const madrip_tags *y = madrip_release_track_tags(b, n);
        if (!same_tag(x, y, "TITLE") || !same_tag(x, y, "ARTIST"))
            return false;
    }
    return true;
}

/* One <metadata>, as a release of @out. */
static madrip_status parse_meta(const meta *m, const madrip_lookup *l,
                                madrip_releases *out, madrip_error *err)
{
    int count = 0;
    const char *attrs, *close;
    for (const char *p = m->body;
         (close = next_element(p, m->body_end, "<track", &attrs));
         p = close + 1)
        count++;
    int numbers[MADRIP_MAX_TRACKS];
    bool fits;
    int mapped = map_tracks(l->toc, count, numbers, &fits);

    madrip_release *r = madrip_releases_add(out, "ctdb");
    if (!r)
        return madrip_fail_memory(err);
    madrip_release_set_exact(r, m->relevance == 100 && fits && count > 0);
    madrip_tags *album = madrip_release_album(r);
    bool ok = album && album_tags(album, m, count);

    const char *album_artist = madrip_tags_get(album, "ALBUMARTIST");
    int i = 0;
    for (const char *p = m->body; ok && i < mapped; p = close + 1, i++) {
        close = next_element(p, m->body_end, "<track", &attrs);
        if (!close)
            break;
        if (!numbers[i])
            continue; /* a data track */
        madrip_tags *t = madrip_release_track(r, numbers[i]);
        char buf[16];
        snprintf(buf, sizeof(buf), "%d", i + 1);
        ok = t && tag(t, "TITLE", attrs, close, "name", false) &&
             tag(t, "ARTIST", attrs, close, "artist", false) &&
             tags_set(t, "TRACKNUMBER", buf);
        if (ok && !madrip_tags_get(t, "ARTIST") && album_artist)
            ok = tags_set(t, "ARTIST", album_artist);
    }
    if (ok && !madrip_tags_get(album, "ALBUM") &&
        !madrip_tags_get(album, "ALBUMARTIST")) {
        madrip_releases_free_last(out); /* nothing to tag with */
        return MADRIP_OK;
    }
    if (ok)
        ok = describe(r, album, m->source);
    return ok ? MADRIP_OK : madrip_fail_memory(err);
}

/* The most <metadata> read, of which the best MAX_RELEASES are kept. */
#define MAX_METAS 2000

madrip_status ctdb_meta_parse(const char *xml, size_t size,
                              const bool sources[3], const madrip_lookup *l,
                              madrip_releases *out, madrip_error *err)
{
    const char *end = xml + size;
    if (!xml || !ctdb_find(xml, size, "<ctdb"))
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_ANSWER_UNREADABLE,
                           N_("%s: the answer is not one madrip can read"),
                           "CTDB");
    meta *metas = NULL;
    size_t n = 0, cap = 0;
    const char *attrs, *close;
    for (const char *p = xml;
         (close = next_element(p, end, "<metadata", &attrs));) {
        meta m = {attrs, close, close + 1, close + 1, -1, 100, n};
        if (close > attrs && close[-1] == '/') {
            m.tag_end = close - 1; /* <metadata .../>: no content */
            p = close + 1;
        } else {
            const char *stop =
                ctdb_find(close + 1, (size_t)(end - close - 1), "</metadata");
            m.body_end = stop ? stop : end;
            p = m.body_end;
        }
        size_t len;
        const char *src = ctdb_attribute(m.attrs, m.tag_end, "source", &len);
        for (int i = 0; src && i < SOURCES; i++)
            if (len == strlen(source_names[i]) &&
                memcmp(src, source_names[i], len) == 0)
                m.source = i;
        if (m.source < 0 || !sources[m.source])
            continue;
        int relevance = number(m.attrs, m.tag_end, "relevance");
        if (relevance >= 0)
            m.relevance = relevance > 100 ? 100 : relevance;
        if (n == cap) {
            size_t want = cap ? cap * 2 : 16;
            meta *grown = realloc(metas, want * sizeof(*grown));
            if (!grown) {
                free(metas);
                return madrip_fail_memory(err);
            }
            metas = grown;
            cap = want;
        }
        metas[n++] = m;
        if (n == MAX_METAS)
            break;
    }
    if (n)
        qsort(metas, n, sizeof(*metas), by_relevance);
    madrip_status st = MADRIP_OK;
    size_t first = madrip_releases_count(out);
    for (size_t i = 0; i < n && st == MADRIP_OK; i++) {
        size_t had = madrip_releases_count(out);
        if (had - first >= MAX_RELEASES)
            break;
        if (l->cancel && l->cancel(l->cancel_data)) {
            st = madrip_fail_cancelled(err);
            break;
        }
        st = parse_meta(&metas[i], l, out, err);
        if (st != MADRIP_OK || madrip_releases_count(out) == had)
            continue;
        /* One like an earlier, of more relevance, goes. */
        const madrip_release *added = madrip_releases_at(out, had);
        for (size_t k = first; k < had; k++) {
            if (alike(madrip_releases_at(out, k), added)) {
                madrip_releases_free_last(out);
                break;
            }
        }
    }
    free(metas);
    return st;
}

static madrip_status ctdb_lookup(void *settings, const madrip_lookup *l,
                                 madrip_releases *out, madrip_error *err)
{
    const ctdb_settings *s = settings;
    char toc[MADRIP_CTDB_TOC_SIZE];
    madrip_status st = madrip_ctdb_toc(l->toc, toc, sizeof(toc), err);
    if (st != MADRIP_OK)
        return st;
    const char *server = s->server ? s->server : MADRIP_CTDB_SERVER;
    madrip_strbuf url = {0};
    /* The TOC is digits, '-' and ':' alone: nothing to escape. */
    madrip_strbuf_addf(&url,
                       "%s/lookup2.php?version=3&ctdb=0&fuzzy=0"
                       "&metadata=extensive&toc=%s",
                       server, toc);
    if (url.failed) {
        madrip_strbuf_free(&url);
        return madrip_fail_memory(err);
    }
    madrip_http_response res = {0};
    st = madrip_http_get(l->ctx, url.s, "application/xml", l->cancel,
                         l->cancel_data, &res, err);
    madrip_strbuf_free(&url);
    if (st == MADRIP_OK) {
        if (res.status == 404) {
            /* A disc it knows nothing of. */
        } else if (res.status != 200) {
            st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                             N_("%s: %s answered %ld"), "CTDB", server,
                             res.status);
        } else {
            st = ctdb_meta_parse(res.body, res.size, s->sources, l, out, err);
        }
    }
    madrip_http_response_free(&res);
    return st;
}

const madrip_provider_class madrip_provider_ctdb = {
    .info =
        {
            .size = sizeof(madrip_provider_info),
            .name = "ctdb",
            .description = "The CUETools database (db.cuetools.net): the "
                           "Discogs and freedb releases it has for the TOC",
            .network = true,
            .options =
                "server=http://db.cuetools.net: the CTDB server (by default "
                "the one the rip verifies with)\n"
                "discogs=true: Discogs's releases\n"
                "freedb=true: freedb's\n"
                "musicbrainz=false: MusicBrainz's too, which the musicbrainz "
                "provider has\n",
#ifdef MADRIP_HAVE_CURL
            .available = true,
#endif
        },
    .settings_size = sizeof(ctdb_settings),
    .init = ctdb_init,
    .uninit = ctdb_uninit,
    .set_option = ctdb_set_option,
    .lookup = ctdb_lookup,
};
