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

madrip_tags *madrip_tags_new(madrip_error *err)
{
    madrip_tags *tags = calloc(1, sizeof(madrip_tags));
    if (!tags)
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    else
        madrip_clear_error(err);
    return tags;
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

madrip_tags *madrip_tags_copy(const madrip_tags *tags, madrip_error *err)
{
    madrip_tags *copy = madrip_tags_new(err);
    if (copy && tags && madrip_tags_merge(copy, tags, err) != MADRIP_OK) {
        madrip_tags_free(copy);
        return NULL;
    }
    return copy;
}

/* Vorbis comment field names: 0x20 to 0x7D, without '='. */
static bool valid_key(const char *key)
{
    if (!key || !*key)
        return false;
    for (const char *c = key; *c; c++)
        if (*c < 0x20 || *c > 0x7D || *c == '=')
            return false;
    return true;
}

/* @key, valid_key(), in upper case: malloc'd, or NULL out of memory. */
static char *normalize_key(const char *key)
{
    char *k = madrip_strdup(key);
    for (char *c = k; c && *c; c++)
        if (*c >= 'a' && *c <= 'z')
            *c = (char)(*c - 'a' + 'A');
    return k;
}

/* @key normalized in *@k, or why not. */
static madrip_status key_of(const madrip_tags *tags, const char *key, char **k,
                            madrip_error *err)
{
    if (!tags)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no tags");
    if (!valid_key(key))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "\"%s\" is not a tag's name: printable "
                                "ASCII, without '='",
                                key ? key : "(null)");
    if (!(*k = normalize_key(key)))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    return MADRIP_OK;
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

madrip_status madrip_tags_set(madrip_tags *tags, const char *key,
                              const char *value, madrip_error *err)
{
    char *k;
    madrip_status st = key_of(tags, key, &k, err);
    if (st != MADRIP_OK)
        return st;
    remove_key(tags, k);
    if (!value) {
        free(k);
    } else if (!append(tags, k, value)) {
        free(k);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_tags_add(madrip_tags *tags, const char *key,
                              const char *value, madrip_error *err)
{
    if (!value)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "no value to add");
    char *k;
    madrip_status st = key_of(tags, key, &k, err);
    if (st != MADRIP_OK)
        return st;
    if (!append(tags, k, value)) {
        free(k);
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_tags_merge(madrip_tags *tags, const madrip_tags *src,
                                madrip_error *err)
{
    if (!tags || !src)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no tags");
    /* Drop the keys src has first, so that its multiple values survive. */
    for (size_t i = 0; i < src->count; i++)
        remove_key(tags, src->entries[i].key);
    for (size_t i = 0; i < src->count; i++) {
        madrip_status st = madrip_tags_add(tags, src->entries[i].key,
                                           src->entries[i].value, err);
        if (st != MADRIP_OK)
            return st;
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

const char *madrip_tags_get(const madrip_tags *tags, const char *key)
{
    if (!tags || !key)
        return NULL;
    for (size_t i = 0; i < tags->count; i++) {
        const char *a = tags->entries[i].key, *b = key;
        while (*a &&
               (*a == *b || (*b >= 'a' && *b <= 'z' && *a == *b - 'a' + 'A'))) {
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
