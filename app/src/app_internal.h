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
#include <madrip-app/config.h>
#include <madrip-app/settings.h>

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

/* Messages in the process's language (i18n.c).  N_() marks a message
 * for xgettext; app_tr() translates one so marked. */
#define N_(text) text
#define APP_GETTEXT_DOMAIN "libmadrip-app"
const char *app_tr(const char *msgid);

/* Each fills @err, if given, and returns its status.  @code is one of
 * madrip-app/codes.h's, or one of libmadrip's whose English the message
 * is (lib/src/make_codes.py --app checks it); @fmt is marked N_(), in
 * English, and translated. */
madrip_status app_fail(madrip_error *err, madrip_status status, int code,
                       const char *fmt, ...) APP_PRINTF(4, 5);
/* @text (marked N_()), translated, as it is: no format. */
madrip_status app_fail_text(madrip_error *err, madrip_status status, int code,
                            const char *text);
/* Out of memory: MADRIP_E_NO_MEMORY, as libmadrip's. */
madrip_status app_fail_memory(madrip_error *err);
/* A call without what it needs, named @function (__func__). */
madrip_status app_fail_arguments(madrip_error *err, const char *function);
/* @fmt with @path, then errno's reason if there is one; the status from
 * errno, else @otherwise. */
madrip_status app_fail_file(madrip_error *err, madrip_status otherwise,
                            int code, const char *fmt, const char *path);
/* @from, its status and code, after what it happened to: @fmt's. */
madrip_status app_wrap(madrip_error *err, const madrip_error *from,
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
/* The file @path is, a symbolic link's followed (its last one's, there or
 * not), malloc'd; NULL, errno saying why.  Windows': @path. */
char *app_link_target(const char *path);
/* A new file beside @path (not a link), to take its place whole: made for
 * this call alone, never one already there, and with the permissions of
 * the file it replaces.  *@tmp is its name (malloc'd, set even if this
 * fails, or NULL out of memory).  NULL, errno saying why. */
FILE *app_replace_begin(const char *path, char **tmp);
/* Close @f, app_replace_begin()'s, on the disk, and put it in @path's
 * place; false, with it removed, if it could not be, or is not @good (a
 * write failed). */
bool app_replace_end(FILE *f, bool good, const char *tmp, const char *path);

/* "1", "true", "yes", "on" and their opposites, in lower case. */
bool app_parse_bool(const char *value, bool *out);
/* A whole number from @min to @max, and nothing after it. */
bool app_parse_int(const char *value, long min, long max, long *out);

/* The command run after a rip, for Windows' cmd (after.c), built and
 * tested everywhere.  @text, a tag's, with what cmd takes for more than
 * text replaced, in place: it is text wherever the variable is used. */
void app_after_cmd_text(char *text);
/* @command with quotes around each path's variable (%MADRIP_DIR%...)
 * outside them whose value, in @environment, cmd would take for more
 * than text ("A & B"); malloc'd, NULL if out of memory. */
char *app_after_cmd_line(const char *command, char *const *environment);

/* A letter's case, A to Z alone, whatever LC_CTYPE says (in Turkish,
 * tolower('I') is not 'i'): keys and keywords are ASCII. */
static inline int app_ascii_tolower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* A copy (malloc'd), or NULL. */
char *app_strdup(const char *s);

/* strerror(), thread-safe: @error's text in @buf, which it returns. */
const char *app_strerror(int error, char *buf, size_t size);
/* app_strerror() into a buffer that lasts to the end of the enclosing
 * block: for an error's message, as strerror() was. */
#define APP_STRERROR(error) app_strerror((error), (char[128]){0}, 128)

/* What the API leaves out, which the library's tests reach through its
 * objects (tests/meson.build). */
/*
 * A copy of @p config, its lines, comments and line numbers as they are.
 * @return the copy, which madrip_config_free() frees, or NULL: why in
 *   @p err (MADRIP_ERR_INVALID_ARGUMENT for no @p config,
 *   MADRIP_ERR_NO_MEMORY).
 */
madrip_config *madrip_config_copy(const madrip_config *config,
                                  madrip_error *err);

/* The comma-separated @value without the spaces around its names, as
 * libmadrip takes it; malloc'd, NULL if out of memory. */
char *app_list(const char *value);

/* The line @p key's value is on, for messages; 0 if it is not set or
 * was set since the file was read. */
int madrip_config_line(const madrip_config *config, const char *section,
                       const char *key);

/* The name its errors start with: its file's path, or "configuration". */
const char *madrip_config_name(const madrip_config *config);

/* The configuration read, or NULL. */
const madrip_config *madrip_settings_file(const madrip_settings *settings);

/* Give @p output its format's options: the file's [format.NAME], then
 * the overrides. */
madrip_status madrip_settings_apply_output(const madrip_settings *settings,
                                           madrip_output *output,
                                           madrip_error *err);

/* Give @p provider its options: the file's [metadata.NAME], then the
 * overrides. */
madrip_status madrip_settings_apply_provider(const madrip_settings *settings,
                                             madrip_provider *provider,
                                             madrip_error *err);

/* The tags to give every track: the file's [tags], and the added ones
 * over them; NULL if there are none. */
const madrip_tags *madrip_settings_tags(const madrip_settings *settings);

#endif
