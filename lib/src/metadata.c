/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "provider.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/metadata.h>

static const madrip_provider_class *const providers[] = {
    &madrip_provider_musicbrainz,
    &madrip_provider_cdtext,
    &madrip_provider_ctdb,
};

#define PROVIDER_COUNT (sizeof(providers) / sizeof(providers[0]))

const madrip_provider_info *madrip_provider_get(size_t index)
{
    return index < PROVIDER_COUNT ? &providers[index]->info : NULL;
}

static const madrip_provider_class *find(const char *name)
{
    for (size_t i = 0; name && i < PROVIDER_COUNT; i++)
        if (strcmp(providers[i]->info.name, name) == 0)
            return providers[i];
    return NULL;
}

const madrip_provider_info *madrip_provider_find(const char *name)
{
    const madrip_provider_class *c = find(name);
    return c ? &c->info : NULL;
}

/* --------------------------------------------------------------------- */

struct madrip_provider {
    madrip_ctx *ctx;
    const madrip_provider_class *cls;
    void *settings;
    madrip_cancel_cb cancel;
    void *cancel_data;
};

madrip_provider *madrip_provider_new(madrip_ctx *ctx, const char *name,
                                     madrip_error *err)
{
    if (!ctx) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    const madrip_provider_class *c = find(name);
    if (!c) {
        madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_UNKNOWN_PROVIDER,
                    N_("unknown metadata provider \"%s\""), name ? name : "");
        return NULL;
    }
    if (!c->info.available) {
        madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
                    N_("%s needs %s, and this madrip was built without it"),
                    c->info.name, "libcurl");
        return NULL;
    }
    madrip_provider *p = calloc(1, sizeof(*p));
    if (p && c->settings_size && !(p->settings = calloc(1, c->settings_size))) {
        free(p);
        p = NULL;
    }
    if (!p) {
        madrip_fail_memory(err);
        return NULL;
    }
    p->ctx = ctx;
    p->cls = c;
    if (c->init)
        c->init(p->settings);
    madrip_clear_error(err);
    return p;
}

void madrip_provider_free(madrip_provider *provider)
{
    if (!provider)
        return;
    if (provider->cls->uninit)
        provider->cls->uninit(provider->settings);
    free(provider->settings);
    free(provider);
}

const madrip_provider_info *
madrip_provider_get_info(const madrip_provider *provider)
{
    return provider ? &provider->cls->info : NULL;
}

madrip_status madrip_provider_set_option(madrip_provider *provider,
                                         const char *name, const char *value,
                                         madrip_error *err)
{
    if (!provider || !name || !value)
        return madrip_fail_arguments(err, __func__);
    if (!provider->cls->set_option)
        return madrip_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_UNKNOWN,
            N_("%s has no option \"%s\""), provider->cls->info.name, name);
    madrip_status st =
        provider->cls->set_option(provider->settings, name, value, err);
    if (st == MADRIP_OK)
        madrip_clear_error(err);
    return st;
}

void madrip_provider_set_cancel(madrip_provider *provider,
                                madrip_cancel_cb cancel, void *cancel_data)
{
    if (provider) {
        provider->cancel = cancel;
        provider->cancel_data = cancel_data;
    }
}

struct madrip_release {
    char *provider;
    char *description;
    bool exact;
    madrip_tags *album;
    madrip_tags *tracks[MADRIP_MAX_TRACKS + 1];
};

struct madrip_releases {
    madrip_release **items;
    size_t count, capacity;
};

/* What a server or a disc said, as text alone: invalid UTF-8, which some
 * formats refuse, and control characters, which a terminal obeys and a
 * log's lines break at, are not kept. */
static bool releases_clean(madrip_releases *list)
{
    for (size_t i = 0; i < list->count; i++) {
        madrip_release *r = list->items[i];
        char *d = r->description ? madrip_text(r->description, false) : NULL;
        if (r->description && !d)
            return false;
        free(r->description);
        r->description = d;
        if (!madrip_tags_clean(r->album))
            return false;
        for (int n = 0; n <= MADRIP_MAX_TRACKS; n++)
            if (!madrip_tags_clean(r->tracks[n]))
                return false;
    }
    return true;
}

static madrip_releases *provider_lookup_in(madrip_provider *provider,
                                           madrip_drive *drive,
                                           const madrip_toc *toc,
                                           madrip_error *err)
{
    if (!provider || !toc) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }

    madrip_disc_ids ids;
    if (madrip_disc_ids_compute_into(toc, &ids, err) != MADRIP_OK)
        return NULL;

    madrip_releases *list = madrip_releases_new();
    if (!list) {
        madrip_fail_memory(err);
        return NULL;
    }

    madrip_lookup lookup = {
        provider->ctx,        drive, toc, &ids, provider->cancel,
        provider->cancel_data};
    if (provider->cls->lookup(provider->settings, &lookup, list, err) !=
        MADRIP_OK) {
        madrip_releases_free(list);
        return NULL;
    }
    if (!releases_clean(list)) {
        madrip_releases_free(list);
        madrip_fail_memory(err);
        return NULL;
    }
    madrip_clear_error(err);
    return list;
}

madrip_releases *madrip_provider_lookup(madrip_provider *provider,
                                        madrip_drive *drive,
                                        const madrip_toc *toc,
                                        madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(provider ? provider->ctx : NULL);
    madrip_releases *ret = provider_lookup_in(provider, drive, toc, err);
    madrip_restore_ctx(saved);
    return ret;
}

static madrip_releases *provider_search_in(madrip_provider *provider,
                                           const madrip_toc *toc,
                                           const char *artist,
                                           const char *title, madrip_error *err)
{
    if (!provider || !toc) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    if (artist && !*artist)
        artist = NULL;
    if (title && !*title)
        title = NULL;
    if (!artist && !title) {
        madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_SEARCH_EMPTY,
                    N_("a search needs an artist or a title"));
        return NULL;
    }
    if (!provider->cls->search) {
        madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_CANNOT_SEARCH,
                    N_("%s cannot search; musicbrainz can"),
                    provider->cls->info.name);
        return NULL;
    }

    madrip_disc_ids ids;
    if (madrip_disc_ids_compute_into(toc, &ids, err) != MADRIP_OK)
        return NULL;
    madrip_releases *list = madrip_releases_new();
    if (!list) {
        madrip_fail_memory(err);
        return NULL;
    }
    madrip_lookup lookup = {
        provider->ctx,        NULL, toc, &ids, provider->cancel,
        provider->cancel_data};
    if (provider->cls->search(provider->settings, &lookup, artist, title, list,
                              err) != MADRIP_OK) {
        madrip_releases_free(list);
        return NULL;
    }
    if (!releases_clean(list)) {
        madrip_releases_free(list);
        madrip_fail_memory(err);
        return NULL;
    }
    madrip_clear_error(err);
    return list;
}

madrip_releases *madrip_provider_search(madrip_provider *provider,
                                        const madrip_toc *toc,
                                        const char *artist, const char *title,
                                        madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(provider ? provider->ctx : NULL);
    madrip_releases *ret =
        provider_search_in(provider, toc, artist, title, err);
    madrip_restore_ctx(saved);
    return ret;
}

/* --------------------------------------------------------------------- */

madrip_releases *madrip_releases_new(void)
{
    return calloc(1, sizeof(madrip_releases));
}

static void release_free(madrip_release *r)
{
    if (!r)
        return;
    free(r->provider);
    free(r->description);
    madrip_tags_free(r->album);
    for (int i = 0; i <= MADRIP_MAX_TRACKS; i++)
        madrip_tags_free(r->tracks[i]);
    free(r);
}

void madrip_releases_free(madrip_releases *releases)
{
    if (!releases)
        return;
    for (size_t i = 0; i < releases->count; i++)
        release_free(releases->items[i]);
    free(releases->items);
    free(releases);
}

madrip_release *madrip_releases_add(madrip_releases *list, const char *provider)
{
    if (list->count == list->capacity) {
        size_t cap = list->capacity ? list->capacity * 2 : 8;
        madrip_release **items = realloc(list->items, cap * sizeof(*items));
        if (!items)
            return NULL;
        list->items = items;
        list->capacity = cap;
    }
    madrip_release *r = calloc(1, sizeof(*r));
    if (r && (!(r->provider = madrip_strdup(provider)) ||
              !(r->album = madrip_tags_new(NULL)))) {
        release_free(r);
        r = NULL;
    }
    if (!r)
        return NULL;
    list->items[list->count++] = r;
    return r;
}

void madrip_releases_free_last(madrip_releases *list)
{
    if (list && list->count)
        release_free(list->items[--list->count]);
}

bool madrip_release_set_description(madrip_release *release,
                                    const char *description)
{
    char *d = madrip_strdup(description);
    if (!d)
        return false;
    free(release->description);
    release->description = d;
    return true;
}

void madrip_release_set_exact(madrip_release *release, bool exact)
{
    release->exact = exact;
}

madrip_tags *madrip_release_album(madrip_release *release)
{
    return release->album;
}

madrip_tags *madrip_release_track(madrip_release *release, int number)
{
    if (number < 1 || number > MADRIP_MAX_TRACKS)
        return NULL;
    if (!release->tracks[number])
        release->tracks[number] = madrip_tags_new(NULL);
    return release->tracks[number];
}

size_t madrip_releases_count(const madrip_releases *releases)
{
    return releases ? releases->count : 0;
}

const madrip_release *madrip_releases_at(const madrip_releases *releases,
                                         size_t index)
{
    return releases && index < releases->count ? releases->items[index] : NULL;
}

const char *madrip_release_provider(const madrip_release *release)
{
    return release ? release->provider : NULL;
}

const char *madrip_release_description(const madrip_release *release)
{
    return release && release->description ? release->description : "";
}

bool madrip_release_exact(const madrip_release *release)
{
    return release && release->exact;
}

const madrip_tags *madrip_release_album_tags(const madrip_release *release)
{
    return release ? release->album : NULL;
}

const madrip_tags *madrip_release_track_tags(const madrip_release *release,
                                             int number)
{
    if (!release || number < 1 || number > MADRIP_MAX_TRACKS)
        return NULL;
    return release->tracks[number];
}

/* --------------------------------------------------------------------- */

static void reserve(madrip_strbuf *b, size_t more)
{
    if (b->failed || b->len + more + 1 <= b->cap)
        return;
    size_t cap = b->cap ? b->cap : 64;
    while (cap < b->len + more + 1)
        cap *= 2;
    char *s = realloc(b->s, cap);
    if (!s) {
        b->failed = true;
        return;
    }
    b->s = s;
    b->cap = cap;
}

void madrip_strbuf_add(madrip_strbuf *b, const char *s)
{
    size_t n = strlen(s);
    reserve(b, n);
    if (b->failed)
        return;
    memcpy(b->s + b->len, s, n + 1);
    b->len += n;
}

void madrip_strbuf_addf(madrip_strbuf *b, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n < 0) {
        b->failed = true;
        return;
    }
    reserve(b, (size_t)n);
    if (b->failed)
        return;
    va_start(ap, fmt);
    vsnprintf(b->s + b->len, (size_t)n + 1, fmt, ap);
    va_end(ap);
    b->len += (size_t)n;
}

void madrip_strbuf_free(madrip_strbuf *b)
{
    free(b->s);
    memset(b, 0, sizeof(*b));
}
