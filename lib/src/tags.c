/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include <madrip/tags.h>

struct entry {
    char *key; /* upper case */
    char *value;
};

struct madrip_tags {
    struct entry *entries;
    size_t count, capacity;
};

madrip_tags *madrip_tags_new(void)
{
    return calloc(1, sizeof(madrip_tags));
}

void madrip_tags_free(madrip_tags *tags)
{
    if (!tags)
        return;
    for (size_t i = 0; i < tags->count; i++) {
        free(tags->entries[i].key);
        free(tags->entries[i].value);
    }
    free(tags->entries);
    free(tags);
}

madrip_tags *madrip_tags_copy(const madrip_tags *tags)
{
    madrip_tags *copy = madrip_tags_new();
    if (copy && tags && !madrip_tags_merge(copy, tags)) {
        madrip_tags_free(copy);
        return NULL;
    }
    return copy;
}

/* Vorbis comment field names: 0x20 to 0x7D, without '='. */
static char *normalize_key(const char *key)
{
    if (!key || !*key)
        return NULL;
    size_t n = strlen(key);
    char *k = malloc(n + 1);
    if (!k)
        return NULL;
    for (size_t i = 0; i <= n; i++) {
        char c = key[i];
        if (i < n && (c < 0x20 || c > 0x7D || c == '=')) {
            free(k);
            return NULL;
        }
        k[i] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
    }
    return k;
}

static void remove_key(madrip_tags *tags, const char *key)
{
    size_t out = 0;
    for (size_t i = 0; i < tags->count; i++) {
        if (strcmp(tags->entries[i].key, key) == 0) {
            free(tags->entries[i].key);
            free(tags->entries[i].value);
        } else {
            tags->entries[out++] = tags->entries[i];
        }
    }
    tags->count = out;
}

static bool append(madrip_tags *tags, char *key, const char *value)
{
    if (tags->count == tags->capacity) {
        size_t cap = tags->capacity ? tags->capacity * 2 : 16;
        struct entry *e = realloc(tags->entries, cap * sizeof(*e));
        if (!e)
            return false;
        tags->entries = e;
        tags->capacity = cap;
    }
    char *v = madrip_strdup(value);
    if (!v)
        return false;
    tags->entries[tags->count].key = key;
    tags->entries[tags->count].value = v;
    tags->count++;
    return true;
}

bool madrip_tags_set(madrip_tags *tags, const char *key, const char *value)
{
    char *k = tags ? normalize_key(key) : NULL;
    if (!k)
        return false;
    remove_key(tags, k);
    if (!value) {
        free(k);
        return true;
    }
    if (!append(tags, k, value)) {
        free(k);
        return false;
    }
    return true;
}

bool madrip_tags_add(madrip_tags *tags, const char *key, const char *value)
{
    char *k = tags && value ? normalize_key(key) : NULL;
    if (!k)
        return false;
    if (!append(tags, k, value)) {
        free(k);
        return false;
    }
    return true;
}

bool madrip_tags_merge(madrip_tags *tags, const madrip_tags *src)
{
    if (!tags || !src)
        return false;
    /* Drop the keys src has first, so that its multiple values survive. */
    for (size_t i = 0; i < src->count; i++)
        remove_key(tags, src->entries[i].key);
    for (size_t i = 0; i < src->count; i++)
        if (!madrip_tags_add(tags, src->entries[i].key,
                             src->entries[i].value))
            return false;
    return true;
}

const char *madrip_tags_get(const madrip_tags *tags, const char *key)
{
    if (!tags || !key)
        return NULL;
    for (size_t i = 0; i < tags->count; i++) {
        const char *a = tags->entries[i].key, *b = key;
        while (*a && (*a == *b || (*b >= 'a' && *b <= 'z' &&
                                   *a == *b - 'a' + 'A'))) {
            a++;
            b++;
        }
        if (!*a && !*b)
            return tags->entries[i].value;
    }
    return NULL;
}

size_t madrip_tags_count(const madrip_tags *tags)
{
    return tags ? tags->count : 0;
}

bool madrip_tags_at(const madrip_tags *tags, size_t index, const char **key,
                    const char **value)
{
    if (!tags || index >= tags->count)
        return false;
    if (key)
        *key = tags->entries[index].key;
    if (value)
        *value = tags->entries[index].value;
    return true;
}
