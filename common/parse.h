/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings' values from text, for both libraries: neither exports its
 * helpers, and one name in two static libraries would clash, so these
 * are inline.
 */

#ifndef MADRIP_COMMON_PARSE_H
#define MADRIP_COMMON_PARSE_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* "1", "true", "yes", "on" and their opposites, in lower case. */
static inline bool madrip_parse_bool(const char *value, bool *out)
{
    static const char *const yes[] = {"1", "true", "yes", "on"};
    static const char *const no[] = {"0", "false", "no", "off"};
    for (size_t i = 0; i < 4; i++) {
        if (strcmp(value, yes[i]) == 0) {
            *out = true;
            return true;
        }
        if (strcmp(value, no[i]) == 0) {
            *out = false;
            return true;
        }
    }
    return false;
}

/* A whole number from @min to @max, and nothing after it. */
static inline bool madrip_parse_int(const char *value, long min, long max,
                                    long *out)
{
    char *end;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (!*value || *end || errno || n < min || n > max)
        return false;
    *out = n;
    return true;
}

#endif
