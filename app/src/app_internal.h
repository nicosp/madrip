/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What libmadrip-app's sources share.  libmadrip keeps its own helpers
 * to itself, so the few needed here are this library's own.
 */

#ifndef MADRIP_APP_INTERNAL_H
#define MADRIP_APP_INTERNAL_H

#include <stdbool.h>
#include <stdio.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <madrip/core.h>

/* printf's formats are C99's: GCC checks MinGW's printf against
 * Microsoft's instead (no %zu) unless told gnu_printf, which is what
 * __USE_MINGW_ANSI_STDIO (meson.build) gives at run time. */
#if defined(__MINGW32__) && !defined(__clang__)
#define APP_PRINTF(fmt, args) __attribute__((format(gnu_printf, fmt, args)))
#elif defined(__GNUC__)
#define APP_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define APP_PRINTF(fmt, args)
#endif

/* Fill @err, if given, and return @status. */
madrip_status app_error(madrip_error *err, madrip_status status,
                        const char *fmt, ...) APP_PRINTF(3, 4);
void app_clear_error(madrip_error *err);
/* Copy @from, where a call (a constructor, which returned NULL) said why
 * it failed, into @err (which may be NULL); returns its status. */
madrip_status app_error_forward(madrip_error *err, const madrip_error *from);
/* What errno's @error says of a file that could not be opened or made:
 * MADRIP_ERR_NOT_FOUND, MADRIP_ERR_PERMISSION, or else @otherwise (as
 * libmadrip's own). */
madrip_status app_errno_status(int error, madrip_status otherwise);

/* Files, with UTF-8 names on Windows too; what fails sets errno. */
FILE *app_fopen(const char *path, const char *mode);
int app_remove(const char *path);
/* Rename @from to @to, replacing @to. */
int app_rename(const char *from, const char *to);

/* "1", "true", "yes", "on" and their opposites, in lower case. */
bool app_parse_bool(const char *value, bool *out);
/* A whole number from @min to @max, and nothing after it. */
bool app_parse_int(const char *value, long min, long max, long *out);

/* A copy (malloc'd), or NULL. */
char *app_strdup(const char *s);

/* strerror(), thread-safe: @error's text in @buf, which it returns. */
const char *app_strerror(int error, char *buf, size_t size);
/* app_strerror() into a buffer that lasts to the end of the enclosing
 * block: for an error's message, as strerror() was. */
#define APP_STRERROR(error) app_strerror((error), (char[128]){0}, 128)

#endif
