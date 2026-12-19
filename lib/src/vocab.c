/* This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later */
#include "internal.h"

#include <madrip/vocab.h>

#include <stdint.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "vocab_data.h"
#include <madrip/core.h>

/* doc/Release#Status, as Picard writes them: lower case. */
static const char *const statuses[] = {
    "bootleg",   "cancelled",      "expunged",  "official",
    "promotion", "pseudo-release", "withdrawn",
};
/* doc/Release_Group/Type: primary, then secondary types. */
static const char *const types[] = {
    "album",           "audio drama", "audiobook", "broadcast",
    "compilation",     "demo",        "dj-mix",    "ep",
    "field recording", "interview",   "live",      "mixtape/street",
    "other",           "remix",       "single",    "soundtrack",
    "spokenword",
};

#define N(a) (sizeof(a) / sizeof((a)[0]))

enum spelling { LOWER, UPPER, TITLE };

struct vocabulary {
    const char *key;
    const char *const *values;
    size_t count;
    enum spelling spelling;
    madrip_code code;
    const char *what; /* its error, N_() marked: the tag's name, its value */
};

static const struct vocabulary vocabularies[] = {
    {"GENRE", mb_genres, MB_GENRES_COUNT, LOWER, MADRIP_E_TAG_GENRE,
     N_("%s: \"%s\" is not one of MusicBrainz's genres")},
    {"RELEASECOUNTRY", mb_countries, MB_COUNTRIES_COUNT, UPPER,
     MADRIP_E_TAG_COUNTRY,
     N_("%s: \"%s\" is not one of MusicBrainz's countries (ISO 3166-1, XW, "
        "XE)")},
    {"RELEASESTATUS", statuses, N(statuses), LOWER, MADRIP_E_TAG_STATUS,
     N_("%s: \"%s\" is not one of MusicBrainz's release statuses")},
    {"RELEASETYPE", types, N(types), LOWER, MADRIP_E_TAG_TYPE,
     N_("%s: \"%s\" is not one of MusicBrainz's release types")},
    {"LANGUAGE", iso_languages, ISO_LANGUAGES_COUNT, LOWER,
     MADRIP_E_TAG_LANGUAGE, N_("%s: \"%s\" is not an ISO 639-3 language")},
    {"SCRIPT", iso_scripts, ISO_SCRIPTS_COUNT, TITLE, MADRIP_E_TAG_SCRIPT,
     N_("%s: \"%s\" is not an ISO 15924 script")},
};

/* @fmt, one of the messages above, with the tag's name and value. */
static madrip_status invalid(madrip_error *err, madrip_code code,
                             const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    madrip_vfail(err, MADRIP_ERR_INVALID_ARGUMENT, code, fmt, ap);
    va_end(ap);
    return MADRIP_ERR_INVALID_ARGUMENT;
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* ASCII only, as tag names are; @n bytes at most. */
static int casecmp(const char *a, const char *b, size_t n)
{
    for (size_t i = 0; i < n; i++) {
        int d = lower(a[i]) - lower(b[i]);
        if (d || !a[i])
            return d;
    }
    return 0;
}

static const struct vocabulary *find(const char *key)
{
    for (size_t i = 0; key && i < N(vocabularies); i++)
        if (casecmp(key, vocabularies[i].key, SIZE_MAX) == 0)
            return &vocabularies[i];
    return NULL;
}

size_t madrip_vocab_get(const char *key, const char *const **values)
{
    const struct vocabulary *v = find(key);
    if (values)
        *values = v ? v->values : NULL;
    return v ? v->count : 0;
}

static char upper(char c)
{
    return c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : c;
}

static bool digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool alnum(char c)
{
    c = upper(c);
    return digit(c) || (c >= 'A' && c <= 'Z');
}

static int compare(const void *a, const void *b)
{
    return strcmp(*(const char *const *)a, *(const char *const *)b);
}

/* @value in @v's spelling into @buf; then whether the list has it. */
static bool in_vocabulary(const struct vocabulary *v, const char *value,
                          char *buf)
{
    size_t n = strlen(value);
    for (size_t i = 0; i < n; i++)
        buf[i] = v->spelling == UPPER || (v->spelling == TITLE && i == 0)
                     ? upper(value[i])
                     : lower(value[i]);
    buf[n] = '\0';
    const char *key = buf;
    if (v->values == statuses || v->values == types) {
        for (size_t i = 0; i < v->count; i++)
            if (strcmp(v->values[i], buf) == 0)
                return true;
        return false;
    }
    return bsearch(&key, v->values, v->count, sizeof(*v->values), compare) !=
           NULL;
}

static bool leap(int y)
{
    return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
}

static int number(const char *s, size_t n)
{
    int v = 0;
    for (size_t i = 0; i < n; i++)
        v = v * 10 + (s[i] - '0');
    return v;
}

/* YYYY, YYYY-MM or YYYY-MM-DD, a date that was. */
static bool date(const char *s, bool year_only)
{
    size_t n = strlen(s);
    for (size_t i = 0; i < n; i++)
        if (!(digit(s[i]) || ((i == 4 || i == 7) && s[i] == '-')))
            return false;
    if (n != 4 && (year_only || (n != 7 && n != 10)))
        return false;
    if (n == 4)
        return true;
    if (s[4] != '-')
        return false;
    int y = number(s, 4), m = number(s + 5, 2);
    if (m < 1 || m > 12)
        return false;
    if (n == 7)
        return true;
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    int d = number(s + 8, 2);
    return s[7] == '-' && d >= 1 &&
           d <= days[m - 1] + (m == 2 && leap(y) ? 1 : 0);
}

/* CC XXX YY NNNNN, the hyphens between optional, into @buf. */
static bool isrc(const char *s, char *buf)
{
    size_t k = 0;
    static const size_t ends[] = {2, 5, 7};
    for (size_t i = 0; s[i]; i++) {
        if (s[i] == '-' && k && (k == ends[0] || k == ends[1] || k == ends[2]))
            continue;
        if (k == 12)
            return false;
        bool ok = k < 2   ? alnum(s[i]) && !digit(s[i])
                  : k < 5 ? alnum(s[i])
                          : digit(s[i]);
        if (!ok)
            return false;
        buf[k++] = upper(s[i]);
    }
    buf[k] = '\0';
    return k == 12;
}

/* 8-4-4-4-12 hexadecimal digits, into @buf in lower case. */
static bool mbid(const char *s, char *buf)
{
    size_t i = 0;
    for (; s[i]; i++) {
        char c = lower(s[i]);
        bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (i == 36 ||
            (dash ? c != '-' : !(digit(c) || (c >= 'a' && c <= 'f'))))
            return false;
        buf[i] = c;
    }
    buf[i] = '\0';
    return i == 36;
}

madrip_status madrip_vocab_check(const char *key, const char *value, char *out,
                                 size_t size, madrip_error *err)
{
    if (!key || !value)
        return madrip_fail_arguments(err, __func__);
    size_t n = strlen(value);
    if (out && size <= n)
        return madrip_fail_arguments(err, __func__);
    char *buf = malloc(n + 1);
    if (!buf)
        return madrip_fail_memory(err);
    memcpy(buf, value, n + 1);

    const struct vocabulary *v = find(key);
    madrip_code code = MADRIP_CODE_NONE;
    const char *why = NULL; /* code's message */
    if (!*value) {
        /* nothing: a tag taken out */
    } else if (v) {
        if (!in_vocabulary(v, value, buf)) {
            code = v->code;
            why = v->what;
        }
    } else if (casecmp(key, "DATE", SIZE_MAX) == 0 ||
               casecmp(key, "ORIGINALDATE", SIZE_MAX) == 0) {
        if (!date(value, false)) {
            code = MADRIP_E_TAG_DATE;
            why = N_("%s: \"%s\" is not a date: YYYY, YYYY-MM or YYYY-MM-DD");
        }
    } else if (casecmp(key, "ORIGINALYEAR", SIZE_MAX) == 0) {
        if (!date(value, true)) {
            code = MADRIP_E_TAG_YEAR;
            why = N_("%s: \"%s\" is not a year: YYYY");
        }
    } else if (casecmp(key, "ISRC", SIZE_MAX) == 0) {
        if (!isrc(value, buf)) {
            code = MADRIP_E_TAG_ISRC;
            why = N_("%s: \"%s\" is not an ISRC: CC-XXX-YY-NNNNN");
        }
    } else if (casecmp(key, "MUSICBRAINZ_", 12) == 0 && n && strlen(key) > 14 &&
               casecmp(key + strlen(key) - 2, "ID", SIZE_MAX) == 0) {
        if (!mbid(value, buf)) {
            code = MADRIP_E_TAG_MBID;
            why = N_("%s: \"%s\" is not a MusicBrainz ID (a UUID)");
        }
    }
    if (why) {
        free(buf);
        return invalid(err, code, why, key, value);
    }
    if (out)
        memcpy(out, buf, strlen(buf) + 1);
    free(buf);
    madrip_clear_error(err);
    return MADRIP_OK;
}
