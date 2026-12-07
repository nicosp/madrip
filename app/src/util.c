/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* POSIX's strerror_r() */
#endif

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include <madrip/core.h>
#include <madrip-app/config.h>

madrip_status app_error(madrip_error *err, madrip_status status,
                        const char *fmt, ...)
{
    if (err) {
        va_list ap;
        err->status = status;
        va_start(ap, fmt);
        vsnprintf(err->message, sizeof(err->message), fmt, ap);
        va_end(ap);
    }
    return status;
}

void madrip_app_free(void *ptr)
{
    free(ptr);
}

void app_clear_error(madrip_error *err)
{
    if (err) {
        err->status = MADRIP_OK;
        err->message[0] = '\0';
    }
}

madrip_status app_error_forward(madrip_error *err, const madrip_error *from)
{
    if (err && err != from)
        *err = *from;
    return from->status;
}

madrip_status app_errno_status(int error, madrip_status otherwise)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return MADRIP_ERR_NOT_FOUND;
    case EACCES:
    case EPERM:
#ifdef EROFS
    case EROFS:
#endif
        return MADRIP_ERR_PERMISSION;
    default:
        return otherwise;
    }
}

char *app_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *c = malloc(n);
    if (c)
        memcpy(c, s, n);
    return c;
}

bool app_parse_bool(const char *value, bool *out)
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

bool app_parse_int(const char *value, long min, long max, long *out)
{
    char *end;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (!*value || *end || errno || n < min || n > max)
        return false;
    *out = n;
    return true;
}

#ifdef _WIN32
static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = malloc((size_t)n * sizeof(*w));
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w,
                                 n) <= 0) {
        free(w);
        w = NULL;
    }
    return w;
}

FILE *app_fopen(const char *path, const char *mode)
{
    wchar_t *wpath = widen(path), *wmode = widen(mode);
    errno = EINVAL; /* not UTF-8, unless _wfopen() says otherwise */
    FILE *f = wpath && wmode ? _wfopen(wpath, wmode) : NULL;
    int error = errno;
    free(wpath);
    free(wmode);
    errno = error;
    return f;
}

int app_remove(const char *path)
{
    wchar_t *w = widen(path);
    int ret = w ? _wremove(w) : -1;
    free(w);
    return ret;
}

int app_rename(const char *from, const char *to)
{
    wchar_t *wf = widen(from), *wt = widen(to);
    int ret = wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) ? 0
                                                                       : -1;
    free(wf);
    free(wt);
    return ret;
}
#else
FILE *app_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int app_remove(const char *path)
{
    return remove(path);
}

int app_rename(const char *from, const char *to)
{
    return rename(from, to);
}
#endif

const char *app_strerror(int error, char *buf, size_t size)
{
#ifdef _WIN32
    if (strerror_s(buf, size, error) != 0)
#else
    if (strerror_r(error, buf, size) != 0)
#endif
        snprintf(buf, size, "error %d", error);
    return buf;
}
