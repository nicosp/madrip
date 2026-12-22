/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MusicBrainz, through its web service (https://musicbrainz.org/doc/
 * MusicBrainz_API), in JSON.  One request per lookup: the disc ID, with
 * the TOC so that a disc MusicBrainz does not know yet still finds the
 * releases whose TOC is close.
 *
 * Tags take the names MusicBrainz Picard writes, so files ripped by
 * madrip and tagged by Picard agree.
 */

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cjson/cJSON.h>

#include "http.h"
#include "provider.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

typedef struct mb_settings {
    char *server;
    long interval_ms;
    bool fuzzy;
} mb_settings;

static void mb_init(void *settings)
{
    mb_settings *s = settings;
    s->server = madrip_strdup("https://musicbrainz.org");
    s->interval_ms = 1000;
    s->fuzzy = true;
}

static void mb_uninit(void *settings)
{
    mb_settings *s = settings;
    free(s->server);
}

static madrip_status mb_set_option(void *settings, const char *name,
                                   const char *value, madrip_error *err)
{
    mb_settings *s = settings;
    if (strcmp(name, "server") == 0) {
        if (strncmp(value, "http://", 7) != 0 &&
            strncmp(value, "https://", 8) != 0)
            return madrip_fail(
                err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_URL,
                N_("%s: %s is an http:// or https:// URL, not \"%s\""),
                "musicbrainz", "server", value);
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
    if (strcmp(name, "interval") == 0) {
        if (madrip_parse_int(value, 0, 60000, &s->interval_ms))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_RANGE,
                           N_("%s: %s is %d to %d, not \"%s\""), "musicbrainz",
                           "interval", 0, 60000, value);
    }
    if (strcmp(name, "fuzzy") == 0) {
        if (madrip_parse_bool(value, &s->fuzzy))
            return MADRIP_OK;
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_BOOL,
                           N_("%s: %s is true or false, not \"%s\""),
                           "musicbrainz", "fuzzy", value);
    }
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_OPTION_UNKNOWN, N_("%s has no option \"%s\""),
                       "musicbrainz", name);
}

/* --------------------------------------------------------------------- */

/* MusicBrainz asks clients for at most one request a second: requests
 * from the context's providers wait their turn here. */
/* MusicBrainz busy (429 or 503): asked again after its Retry-After, or
 * this long without one; four times at most, and not if it asks for more
 * than a minute. */
#define BUSY_DEFAULT_MS 2000
#define BUSY_MAX_WAIT_MS 60000
#define ATTEMPTS 4
/* How long it is let be at most: one answer is not to end the lookups of
 * a context that lasts for days. */
#define BUSY_MAX_MS (10 * 60000)
/* How often a wait polls the cancel callback, in milliseconds. */
#define WAIT_POLL_MS 100

/* Waits until @l's context may ask MusicBrainz, polling @l's cancel
 * callback; the next request then not before @interval_ms from now.  Not
 * if it was busy, and is not to be asked for longer than is waited: that
 * fails at once.  The lock is not held as it waits, nor over the
 * callback, so that others can wait, and be cancelled, too. */
static madrip_status wait_turn(const madrip_lookup *l, long interval_ms,
                               madrip_error *err)
{
    madrip_ctx *ctx = l->ctx;
    for (;;) {
        madrip_mutex_lock(&ctx->musicbrainz_lock);
        int64_t now = madrip_monotonic_ms();
        int64_t left = ctx->musicbrainz_next_ms - now;
        if (left <= 0)
            ctx->musicbrainz_next_ms = now + interval_ms;
        madrip_mutex_unlock(&ctx->musicbrainz_lock);
        if (left <= 0)
            return MADRIP_OK;
        if (left > BUSY_MAX_WAIT_MS)
            return madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_BUSY,
                               N_("%s is busy: it is not to be asked again "
                                  "for %ld seconds"),
                               "MusicBrainz", (long)(left / 1000));
        if (l->cancel && l->cancel(l->cancel_data))
            return madrip_fail_cancelled(err);
        madrip_sleep_ms(left < WAIT_POLL_MS ? left : WAIT_POLL_MS);
    }
}

/* A busy answer: no request before @delay_ms from now, or BUSY_MAX_MS if
 * that is sooner. */
static void busy(madrip_ctx *ctx, int64_t delay_ms)
{
    if (delay_ms > BUSY_MAX_MS)
        delay_ms = BUSY_MAX_MS;
    madrip_mutex_lock(&ctx->musicbrainz_lock);
    int64_t next = madrip_monotonic_ms() + delay_ms;
    if (next > ctx->musicbrainz_next_ms)
        ctx->musicbrainz_next_ms = next;
    madrip_mutex_unlock(&ctx->musicbrainz_lock);
}

/* --------------------------------------------------------------------- */

static const char *str(const cJSON *object, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsString(v) && v->valuestring && *v->valuestring
               ? v->valuestring
               : NULL;
}

static const cJSON *obj(const cJSON *object, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsObject(v) ? v : NULL;
}

static const cJSON *arr(const cJSON *object, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(object, key);
    return cJSON_IsArray(v) ? v : NULL;
}

/* cJSON_ArrayForEach evaluates its array twice: here a lookup each time,
 * which the compiler cannot prove gives the same, non-NULL, result. */
static const cJSON *children(const cJSON *array)
{
    return array ? array->child : NULL;
}

#define FOR_EACH(element, array)                                               \
    for (element = children(array); element; element = element->next)

static bool set(madrip_tags *t, const char *key, const char *value)
{
    return !value || tags_set(t, key, value);
}

static bool add(madrip_tags *t, const char *key, const char *value)
{
    return !value || tags_add(t, key, value);
}

static char *lower(const char *s)
{
    char *l = s ? madrip_strdup(s) : NULL;
    for (char *p = l; p && *p; p++)
        *p = (char)madrip_ascii_tolower((unsigned char)*p);
    return l;
}

static bool set_lower(madrip_tags *t, const char *key, const char *value,
                      bool multi)
{
    if (!value)
        return true;
    char *l = lower(value);
    bool ok = l && (multi ? tags_add(t, key, l) : tags_set(t, key, l));
    free(l);
    return ok;
}

/* An artist credit: "A feat. B" as written, sort names the same way, and
 * each artist's name and MBID. */
static bool credit(madrip_tags *t, const cJSON *credits, const char *name_key,
                   const char *sort_key, const char *names_key,
                   const char *ids_key)
{
    if (!credits || !cJSON_GetArraySize(credits))
        return true;
    madrip_strbuf name = {0}, sort = {0};
    bool ok = true;
    const cJSON *c;
    FOR_EACH(c, credits)
    {
        const cJSON *artist = obj(c, "artist");
        const char *credited = str(c, "name");
        const char *artist_name = artist ? str(artist, "name") : NULL;
        const char *sort_name = artist ? str(artist, "sort-name") : NULL;
        const char *join = str(c, "joinphrase");
        if (!credited)
            credited = artist_name;
        madrip_strbuf_add(&name, credited ? credited : "");
        madrip_strbuf_add(&sort, sort_name  ? sort_name
                                 : credited ? credited
                                            : "");
        if (join) {
            madrip_strbuf_add(&name, join);
            madrip_strbuf_add(&sort, join);
        }
        if (names_key)
            ok = ok && add(t, names_key, artist_name ? artist_name : credited);
        if (ids_key && artist)
            ok = ok && add(t, ids_key, str(artist, "id"));
    }
    if (name.failed || sort.failed)
        ok = false;
    if (ok && name.len)
        ok = set(t, name_key, name.s);
    if (ok && sort.len && sort_key)
        ok = set(t, sort_key, sort.s);
    madrip_strbuf_free(&name);
    madrip_strbuf_free(&sort);
    return ok;
}

/* The medium (disc) of @release that is this disc: the one carrying the
 * disc ID, or for a TOC match the first CD with as many tracks. */
static const cJSON *find_medium(const cJSON *release, const char *discid,
                                int tracks, int *position, int *count)
{
    const cJSON *media = arr(release, "media"), *m, *fallback = NULL;
    *count = cJSON_GetArraySize(media);
    int i = 0, fallback_i = 0;
    FOR_EACH(m, media)
    {
        i++;
        const cJSON *d;
        FOR_EACH(d, arr(m, "discs"))
        {
            const char *id = str(d, "id");
            if (id && strcmp(id, discid) == 0) {
                *position = i;
                return m;
            }
        }
        const cJSON *tc = cJSON_GetObjectItemCaseSensitive(m, "track-count");
        const char *format = str(m, "format");
        if (!fallback && cJSON_IsNumber(tc) && tc->valueint == tracks &&
            (!format || strstr(format, "CD"))) {
            fallback = m;
            fallback_i = i;
        }
    }
    *position = fallback_i;
    return fallback;
}

static bool album_tags(madrip_tags *t, const cJSON *rel, const cJSON *medium,
                       int disc, int discs, const char *discid)
{
    char buf[32];
    bool ok = set(t, "ALBUM", str(rel, "title")) &&
              set(t, "MUSICBRAINZ_ALBUMID", str(rel, "id")) &&
              set(t, "DATE", str(rel, "date")) &&
              set(t, "RELEASECOUNTRY", str(rel, "country")) &&
              set(t, "BARCODE", str(rel, "barcode")) &&
              set(t, "ASIN", str(rel, "asin")) &&
              /* Picard's name for the release's disambiguation. */
              set(t, "RELEASECOMMENT", str(rel, "disambiguation")) &&
              set_lower(t, "RELEASESTATUS", str(rel, "status"), false) &&
              credit(t, arr(rel, "artist-credit"), "ALBUMARTIST",
                     "ALBUMARTISTSORT", NULL, "MUSICBRAINZ_ALBUMARTISTID");

    const cJSON *rg = obj(rel, "release-group");
    if (ok && rg) {
        const char *first = str(rg, "first-release-date");
        ok = set(t, "MUSICBRAINZ_RELEASEGROUPID", str(rg, "id")) &&
             set(t, "ORIGINALDATE", first) &&
             set_lower(t, "RELEASETYPE", str(rg, "primary-type"), true);
        if (ok && first && strlen(first) >= 4) {
            snprintf(buf, sizeof(buf), "%.4s", first);
            ok = set(t, "ORIGINALYEAR", buf);
        }
        const cJSON *sec;
        FOR_EACH(sec, arr(rg, "secondary-types"))
        {
            if (ok && cJSON_IsString(sec))
                ok = set_lower(t, "RELEASETYPE", sec->valuestring, true);
        }
    }

    const cJSON *li;
    FOR_EACH(li, arr(rel, "label-info"))
    {
        const cJSON *label = obj(li, "label");
        if (ok && label)
            ok = add(t, "LABEL", str(label, "name"));
        if (ok)
            ok = add(t, "CATALOGNUMBER", str(li, "catalog-number"));
    }

    const cJSON *text = obj(rel, "text-representation");
    if (ok && text)
        ok = set(t, "SCRIPT", str(text, "script")) &&
             set(t, "LANGUAGE", str(text, "language"));

    if (ok) {
        ok = set(t, "MEDIA", str(medium, "format")) &&
             set(t, "DISCSUBTITLE", str(medium, "title"));
        snprintf(buf, sizeof(buf), "%d", disc);
        ok = ok && set(t, "DISCNUMBER", buf);
        snprintf(buf, sizeof(buf), "%d", discs);
        ok = ok && set(t, "DISCTOTAL", buf);
        snprintf(buf, sizeof(buf), "%d",
                 cJSON_GetArraySize(arr(medium, "tracks")));
        ok = ok && set(t, "TRACKTOTAL", buf);
    }
    if (ok && discid)
        ok = set(t, "MUSICBRAINZ_DISCID", discid);
    return ok;
}

static bool track_tags(madrip_tags *t, const cJSON *track, int number)
{
    const cJSON *rec = obj(track, "recording");
    char buf[16];
    snprintf(buf, sizeof(buf), "%d", number);
    const char *title = str(track, "title");
    if (!title && rec)
        title = str(rec, "title");
    const cJSON *credits = arr(track, "artist-credit");
    if (!credits && rec)
        credits = arr(rec, "artist-credit");

    bool ok = set(t, "TITLE", title) && set(t, "TRACKNUMBER", buf) &&
              set(t, "MUSICBRAINZ_RELEASETRACKID", str(track, "id")) &&
              credit(t, credits, "ARTIST", "ARTISTSORT", "ARTISTS",
                     "MUSICBRAINZ_ARTISTID");
    if (ok && rec) {
        ok = set(t, "MUSICBRAINZ_TRACKID", str(rec, "id"));
        const cJSON *isrc;
        FOR_EACH(isrc, arr(rec, "isrcs"))
        {
            if (ok && cJSON_IsString(isrc))
                ok = add(t, "ISRC", isrc->valuestring);
        }
    }
    return ok;
}

static bool describe(madrip_release *r, const madrip_tags *t)
{
    madrip_strbuf d = {0};
    const char *artist = madrip_tags_get(t, "ALBUMARTIST");
    const char *v;
    if (artist) {
        madrip_strbuf_add(&d, artist);
        madrip_strbuf_add(&d, " \xe2\x80\x93 "); /* en dash */
    }
    v = madrip_tags_get(t, "ALBUM");
    madrip_strbuf_add(&d, v ? v : "(untitled)");
    madrip_strbuf_add(&d, " (");
    const char *parts[] = {
        madrip_tags_get(t, "DATE"), madrip_tags_get(t, "RELEASECOUNTRY"),
        madrip_tags_get(t, "LABEL"), madrip_tags_get(t, "CATALOGNUMBER"),
        madrip_tags_get(t, "BARCODE")};
    bool first = true;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
        if (!parts[i])
            continue;
        if (!first)
            madrip_strbuf_add(&d, ", ");
        madrip_strbuf_add(&d, parts[i]);
        first = false;
    }
    const char *media = madrip_tags_get(t, "MEDIA");
    const char *disc = madrip_tags_get(t, "DISCNUMBER");
    const char *discs = madrip_tags_get(t, "DISCTOTAL");
    if (!first)
        madrip_strbuf_add(&d, ", ");
    madrip_strbuf_addf(&d, "%s %s/%s)", media ? media : "medium",
                       disc ? disc : "?", discs ? discs : "?");
    bool ok = !d.failed && madrip_release_set_description(r, d.s);
    madrip_strbuf_free(&d);
    return ok;
}

/* The TOC's tracks that MusicBrainz's tracklist runs over, in order: the
 * disc ID's (data track of a mixed-mode disc included) when the counts
 * agree, otherwise the audio tracks. */
static int map_tracks(const madrip_toc *toc, int medium_tracks,
                      int numbers[MADRIP_MAX_TRACKS])
{
    int session, last = -1;
    for (int i = 0; i < toc->track_count; i++) {
        if (toc->tracks[i].audio)
            last = i;
        else if (last >= 0)
            break;
    }
    session = last + 1;
    int n = 0;
    for (int i = 0; i < session; i++)
        if (medium_tracks == session || toc->tracks[i].audio)
            numbers[n++] = toc->tracks[i].number;
    return n;
}

/* One release, @rel, as the medium of it that is this disc: exact if
 * @exact (a disc ID match) and the medium carries the disc ID. */
static madrip_status parse_release(const cJSON *rel, const madrip_lookup *l,
                                   bool exact, madrip_releases *out,
                                   madrip_error *err)
{
    int numbers[MADRIP_MAX_TRACKS];
    int position = 0, discs = 0;
    const cJSON *medium = find_medium(rel, l->ids->musicbrainz,
                                      l->ids->audio_tracks, &position, &discs);
    if (!medium)
        return MADRIP_OK;
    const cJSON *tracks = arr(medium, "tracks");
    int count = cJSON_GetArraySize(tracks);
    int mapped = map_tracks(l->toc, count, numbers);

    madrip_release *r = madrip_releases_add(out, "musicbrainz");
    if (!r)
        return madrip_fail_memory(err);
    bool medium_exact = false;
    if (exact) {
        /* Every medium carrying the ID is exact; one found by its track
         * count is not. */
        const cJSON *d;
        FOR_EACH(d, arr(medium, "discs"))
        {
            const char *did = str(d, "id");
            medium_exact =
                medium_exact || (did && strcmp(did, l->ids->musicbrainz) == 0);
        }
    }
    madrip_release_set_exact(r, medium_exact);

    madrip_tags *album = madrip_release_album(r);
    bool ok = album_tags(album, rel, medium, position, discs,
                         medium_exact ? l->ids->musicbrainz : NULL);
    int i = 0;
    const cJSON *track;
    FOR_EACH(track, tracks)
    {
        if (!ok || i >= mapped)
            break;
        const cJSON *pos = cJSON_GetObjectItemCaseSensitive(track, "position");
        int number = cJSON_IsNumber(pos) ? pos->valueint : i + 1;
        madrip_tags *t = madrip_release_track(r, numbers[i]);
        ok = t && track_tags(t, track, number);
        i++;
    }
    if (ok)
        ok = describe(r, album);
    return ok ? MADRIP_OK : madrip_fail_memory(err);
}

static madrip_status parse(const char *body, const madrip_lookup *l,
                           madrip_releases *out, madrip_error *err)
{
    cJSON *root = cJSON_Parse(body);
    if (!root || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_ANSWER_UNREADABLE,
                           N_("%s: the answer is not one madrip can read"),
                           "MusicBrainz");
    }
    /* A disc ID match is the disc itself, with its releases; a TOC match
     * is a list of releases. */
    const char *id = str(root, "id");
    bool exact = id && strcmp(id, l->ids->musicbrainz) == 0;
    madrip_status st = MADRIP_OK;
    const cJSON *rel;
    int left = MAX_RELEASES;
    FOR_EACH(rel, arr(root, "releases"))
    {
        if (left-- == 0 ||
            (st = parse_release(rel, l, exact, out, err)) != MADRIP_OK)
            break;
    }
    cJSON_Delete(root);
    return st;
}

madrip_status musicbrainz_parse(const char *body, const madrip_lookup *l,
                                madrip_releases *out, madrip_error *err)
{
    return parse(body, l, out, err);
}

/* GET @url, waiting our turn; 503 means slow down: try again, waiting
 * longer each time.  @res is the last answer. */
static madrip_status get(const mb_settings *s, const madrip_lookup *l,
                         const char *url, madrip_http_response *res,
                         madrip_error *err)
{
    memset(res, 0, sizeof(*res));
    madrip_status st = madrip_http_offline(l->ctx, err);
    for (int attempt = 0; attempt < ATTEMPTS && st == MADRIP_OK; attempt++) {
        st = wait_turn(l, s->interval_ms, err);
        if (st != MADRIP_OK)
            break;
        st = madrip_http_get(l->ctx, url, "application/json", l->cancel,
                             l->cancel_data, res, err);
        if (st != MADRIP_OK || (res->status != 429 && res->status != 503))
            break;
        int64_t delay =
            res->retry_after_ms >= 0 ? res->retry_after_ms : BUSY_DEFAULT_MS;
        busy(l->ctx, delay);
        if (attempt == ATTEMPTS - 1 || delay > BUSY_MAX_WAIT_MS)
            break; /* the caller says what it answered */
        madrip_log(l->ctx, MADRIP_LOG_DEBUG,
                   "MusicBrainz: %ld, again in %lld ms", res->status,
                   (long long)delay);
        madrip_http_response_free(res);
    }
    return st;
}

static madrip_status mb_lookup(void *settings, const madrip_lookup *l,
                               madrip_releases *out, madrip_error *err)
{
    const mb_settings *s = settings;
    if (!s->server)
        return madrip_fail_memory(err);
    char *toc = s->fuzzy ? madrip_url_escape(l->ids->musicbrainz_toc) : NULL;
    if (s->fuzzy && !toc)
        return madrip_fail_memory(err);

    madrip_strbuf url = {0};
    madrip_strbuf_addf(&url, "%s/ws/2/discid/%s?", s->server,
                       l->ids->musicbrainz);
    if (toc)
        madrip_strbuf_addf(&url, "toc=%s&", toc);
    madrip_strbuf_add(&url, "cdstubs=no&fmt=json&inc=artist-credits"
                            "%2Blabels%2Brecordings%2Brelease-groups"
                            "%2Bisrcs");
    free(toc);
    if (url.failed) {
        madrip_strbuf_free(&url);
        return madrip_fail_memory(err);
    }

    madrip_http_response res = {0};
    madrip_status st = get(s, l, url.s, &res, err);
    if (st == MADRIP_OK) {
        if (res.status == 404) {
            /* Unknown disc, and no TOC close to it. */
        } else if (res.status != 200) {
            st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                             N_("%s: %s answered %ld"), "MusicBrainz",
                             s->server, res.status);
        } else {
            st = parse(res.body, l, out, err);
        }
    }
    madrip_http_response_free(&res);
    madrip_strbuf_free(&url);
    return st;
}

#define SEARCH_LIMIT 25   /* releases a search asks for */
#define SEARCH_FETCH 5    /* of those that fit the disc, fetched whole */

/* @value as a Lucene phrase: in quotes, its quotes and backslashes
 * escaped. */
static void phrase(madrip_strbuf *b, const char *value)
{
    madrip_strbuf_add(b, "\"");
    for (const char *c = value; *c; c++) {
        char one[3] = {0};
        if (*c == '"' || *c == '\\')
            one[0] = '\\';
        one[one[0] ? 1 : 0] = *c;
        madrip_strbuf_add(b, one);
    }
    madrip_strbuf_add(b, "\"");
}

/* An MBID, as MusicBrainz gives them: put in a URL as it is. */
static bool mbid(const char *id)
{
    if (!id || strlen(id) != 36)
        return false;
    for (int i = 0; i < 36; i++) {
        char c = id[i];
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? c != '-'
                 : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f')))
            return false;
    }
    return true;
}

/* Whether a release found by a search has a CD (or a medium of no
 * format) of as many tracks as the disc. */
static bool fits(const cJSON *rel, int tracks)
{
    const cJSON *m;
    FOR_EACH(m, arr(rel, "media"))
    {
        const cJSON *tc = cJSON_GetObjectItemCaseSensitive(m, "track-count");
        const char *format = str(m, "format");
        if (cJSON_IsNumber(tc) && tc->valueint == tracks &&
            (!format || strstr(format, "CD")))
            return true;
    }
    return false;
}

static madrip_status mb_search(void *settings, const madrip_lookup *l,
                               const char *artist, const char *title,
                               madrip_releases *out, madrip_error *err)
{
    const mb_settings *s = settings;
    if (!s->server)
        return madrip_fail_memory(err);

    /* Releases by that artist and title, with a medium of as many tracks:
     * the search gives their media, not their tracks. */
    madrip_strbuf q = {0};
    if (title) {
        madrip_strbuf_add(&q, "release:");
        phrase(&q, title);
    }
    if (artist) {
        madrip_strbuf_add(&q, title ? " AND artist:" : "artist:");
        phrase(&q, artist);
    }
    madrip_strbuf_addf(&q, " AND tracksmedium:%d", l->ids->audio_tracks);
    char *query = q.failed ? NULL : madrip_url_escape(q.s);
    madrip_strbuf_free(&q);
    madrip_strbuf url = {0};
    if (query)
        madrip_strbuf_addf(&url, "%s/ws/2/release?query=%s&limit=%d&fmt=json",
                           s->server, query, SEARCH_LIMIT);
    free(query);
    if (!query || url.failed) {
        madrip_strbuf_free(&url);
        return madrip_fail_memory(err);
    }
    madrip_http_response res = {0};
    madrip_status st = get(s, l, url.s, &res, err);
    madrip_strbuf_free(&url);
    if (st == MADRIP_OK && res.status != 200)
        st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                         N_("%s: %s answered %ld"), "MusicBrainz", s->server,
                         res.status);
    cJSON *found = st == MADRIP_OK ? cJSON_Parse(res.body) : NULL;
    madrip_http_response_free(&res);
    if (st != MADRIP_OK)
        return st;
    if (!found || !cJSON_IsObject(found)) {
        cJSON_Delete(found);
        return madrip_fail(err, MADRIP_ERR_PARSE, MADRIP_E_ANSWER_UNREADABLE,
                           N_("%s: the answer is not one madrip can read"),
                           "MusicBrainz");
    }

    /* Each that fits, in the search's order, whole: its tracks too. */
    int fetched = 0;
    const cJSON *rel;
    FOR_EACH(rel, arr(found, "releases"))
    {
        const char *id = str(rel, "id");
        if (st != MADRIP_OK || fetched == SEARCH_FETCH)
            break;
        if (!mbid(id) || !fits(rel, l->ids->audio_tracks))
            continue;
        fetched++;
        madrip_strbuf_addf(&url,
                           "%s/ws/2/release/%s?fmt=json&inc="
                           "artist-credits%%2Blabels%%2Brecordings"
                           "%%2Brelease-groups%%2Bisrcs",
                           s->server, id);
        st = url.failed ? madrip_fail_memory(err) : get(s, l, url.s, &res, err);
        madrip_strbuf_free(&url);
        if (st == MADRIP_OK && res.status == 200) {
            cJSON *one = cJSON_Parse(res.body);
            if (one && cJSON_IsObject(one))
                st = parse_release(one, l, false, out, err);
            cJSON_Delete(one);
        } else if (st == MADRIP_OK && res.status != 404) {
            st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_SERVER_ANSWER,
                             N_("%s: %s answered %ld"), "MusicBrainz",
                             s->server, res.status);
        }
        madrip_http_response_free(&res);
    }
    cJSON_Delete(found);
    return st;
}

const madrip_provider_class madrip_provider_musicbrainz = {
    .info =
        {
            .size = sizeof(madrip_provider_info),
            .name = "musicbrainz",
            .description = "MusicBrainz (musicbrainz.org): by disc ID, or by a "
                           "close TOC; or a search by artist and title",
            .network = true,
            .options =
                "server=https://musicbrainz.org: the MusicBrainz server\n"
                "fuzzy=true: also find releases with a close TOC\n"
                "interval=1000 (0 to 60000): least milliseconds between "
                "requests\n",
#ifdef MADRIP_HAVE_CURL
            .available = true,
#endif
            .search = true,
        },
    .settings_size = sizeof(mb_settings),
    .init = mb_init,
    .uninit = mb_uninit,
    .set_option = mb_set_option,
    .lookup = mb_lookup,
    .search = mb_search,
};
