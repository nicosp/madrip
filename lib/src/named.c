/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "named.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"

/* A line of the text: NAME, KEY and VALUE, pointing into it. */
struct named_line {
    const char *name, *key, *value;
    size_t name_len, key_len, value_len;
    int number; /* counting from 1, for messages */
};

/* Whether @a, of @n bytes, is @b, ASCII letters in any case. */
static bool same_name(const char *a, size_t n, const char *b)
{
    for (size_t i = 0; i < n; i++, b++) {
        char x = a[i] >= 'A' && a[i] <= 'Z' ? (char)(a[i] - 'A' + 'a') : a[i];
        char y = *b >= 'A' && *b <= 'Z' ? (char)(*b - 'A' + 'a') : *b;
        if (!*b || x != y)
            return false;
    }
    return !*b;
}

/* The next line of *@p that is not empty, into @line, and *@p past it;
 * false at the end, and false with *@bad set for one that is not
 * NAME.KEY=VALUE. */
static bool next_line(const char **p, struct named_line *line, int *number,
                      bool *bad)
{
    *bad = false;
    while (**p) {
        const char *start = *p;
        size_t len = strcspn(start, "\n");
        *p = start + len + (start[len] == '\n');
        ++*number;
        if (len && start[len - 1] == '\r')
            len--;
        if (!len)
            continue;
        const char *dot = memchr(start, '.', len);
        const char *eq =
            dot ? memchr(dot, '=', len - (size_t)(dot - start)) : NULL;
        line->number = *number;
        line->name = start;
        line->name_len = dot ? (size_t)(dot - start) : len;
        if (!dot || !eq || dot == start || eq == dot + 1 ||
            memchr(start, '=', line->name_len)) {
            *bad = true;
            line->key = start;
            line->key_len = len; /* the whole line, for the message */
            return false;
        }
        line->key = dot + 1;
        line->key_len = (size_t)(eq - dot - 1);
        line->value = eq + 1;
        line->value_len = len - (size_t)(eq + 1 - start);
        return true;
    }
    return false;
}

static madrip_status bad_line(const struct named_line *line, const char *what,
                              madrip_error *err)
{
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_NAMED_LINE,
                       N_("%s: line %d, \"%.*s\", is not NAME.KEY=VALUE"), what,
                       line->number, (int)line->key_len, line->key);
}

madrip_status named_check(const char *text, const char *what, madrip_error *err)
{
    struct named_line line;
    int number = 0;
    bool bad;
    const char *p = text ? text : "";
    while (next_line(&p, &line, &number, &bad))
        ;
    if (bad)
        return bad_line(&line, what, err);
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status named_apply(const char *text, const char *name, named_set set,
                          void *opaque, const char *what, madrip_error *err)
{
    struct named_line line;
    int number = 0;
    bool bad;
    const char *p = text ? text : "";
    while (next_line(&p, &line, &number, &bad)) {
        if (!same_name(line.name, line.name_len, name))
            continue;
        /* The key and the value, each ending in a NUL. */
        char *key = malloc(line.key_len + line.value_len + 2);
        if (!key)
            return madrip_fail_memory(err);
        char *value = key + line.key_len + 1;
        memcpy(key, line.key, line.key_len);
        key[line.key_len] = '\0';
        memcpy(value, line.value, line.value_len);
        value[line.value_len] = '\0';
        madrip_error e;
        madrip_status st = set(opaque, key, value, &e);
        if (st != MADRIP_OK)
            madrip_wrap(err, &e, "%s %s.%s", what, name, key);
        free(key);
        if (st != MADRIP_OK)
            return st;
    }
    if (bad)
        return bad_line(&line, what, err);
    madrip_clear_error(err);
    return MADRIP_OK;
}

/* @value, a whole number from @lo to @hi, in *@out. */
static bool parse_int(const char *value, long lo, long hi, long *out)
{
    char *end;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (end == value || *end || errno || n < lo || n > hi)
        return false;
    *out = n;
    return true;
}

static madrip_status set_drive(void *opaque, const char *key, const char *value,
                               madrip_error *err)
{
    named_drive *d = opaque;
    long n;
    if (strcmp(key, "offset") == 0) {
        if (!parse_int(value, -MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, &n))
            return madrip_fail(
                err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_RANGE,
                N_("%s: %s is %d to %d, not \"%s\""), "drive", "offset",
                -MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, value);
        d->has_offset = true;
        d->offset = (int32_t)n;
    } else if (strcmp(key, "max-read") == 0) {
        if (!parse_int(value, 1, INT_MAX, &n))
            return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                               MADRIP_E_OPTION_RANGE,
                               N_("%s: %s is %d to %d, not \"%s\""), "drive",
                               "max-read", 1, INT_MAX, value);
        d->max_read = (int)n;
    } else {
        return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                           MADRIP_E_OPTION_UNKNOWN,
                           N_("%s has no option \"%s\""), "drive", key);
    }
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status named_drive_settings(const char *text, const char *name,
                                   named_drive *drive, madrip_error *err)
{
    memset(drive, 0, sizeof(*drive));
    return named_apply(text, name, set_drive, drive, "drive_options", err);
}
