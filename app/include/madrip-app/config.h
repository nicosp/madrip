/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file config.h
 * libmadrip-app: the configuration file that madrip's programs share,
 * what a user has chosen once so that it need not be given each time.
 *
 * It is an INI file, UTF-8:
 *
 * @code
 * # A comment, on a line of its own.
 * [output]
 * format = flac,mp3
 * naming = %album artist%/%album%/%tracknumber% - %title%
 *
 * [format.flac]
 * compression-level = 8
 * @endcode
 *
 * - Section and key names are ASCII letters, digits, '.', '-' and '_',
 *   compared without regard to case.  A section may appear more than
 *   once: its entries add up.
 * - Spaces around the '=' and the value are not part of it; a value in
 *   double quotes keeps them, with \" and \\ for a quote and a backslash
 *   inside.
 * - A key given twice has its last value, except where a section takes
 *   several (the tags).
 *
 * The keys that exist, their types and defaults are in the schema below
 * (madrip_config_schema_get()): one per setting of the command line, so that
 * programs read and write the same ones.  Besides those, sections of
 * their own hold each format's options ([format.NAME], as madrip
 * formats lists them), each metadata provider's ([metadata.NAME]) and
 * tags to give every rip ([tags]).
 *
 * Saving keeps the file as it was, comments and order included, but for
 * what was changed.  A madrip_config is not shared between threads.
 */

#ifndef MADRIP_APP_CONFIG_H
#define MADRIP_APP_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>
#include <madrip-app/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Free memory a libmadrip-app call gave the caller to own (a path, a
 * report: its documentation says so); NULL does nothing.  Not free(),
 * nor madrip_free(): each library may have its own C runtime, as a
 * Windows DLL may.
 */
MADRIP_APP_API void madrip_app_free(void *ptr);

/** A configuration, as read from its file and changed since. */
typedef struct madrip_config madrip_config;

/**
 * An empty configuration.
 * @return the configuration, which madrip_config_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_APP_API madrip_config *madrip_config_new(madrip_error *err);

/**
 * A copy of @p config, its lines, comments and line numbers as they are.
 * @return the copy, which madrip_config_free() frees, or NULL: why in
 *   @p err (MADRIP_ERR_INVALID_ARGUMENT for no @p config,
 *   MADRIP_ERR_NO_MEMORY).
 */
MADRIP_APP_API madrip_config *madrip_config_copy(const madrip_config *config,
                                                 madrip_error *err);

/**
 * Parse a configuration from @p size bytes of @p text.  @p name, as a
 * file name, starts the messages of errors ("madrip.conf:3: ...").
 * Errors: MADRIP_ERR_PARSE, with the line, for a line that is neither a
 * comment, a [section] nor key = value.
 * @return the configuration, which madrip_config_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_APP_API madrip_config *madrip_config_parse(const char *text, size_t size,
                                                  const char *name,
                                                  madrip_error *err);

/**
 * Read the file at @p path.  If there is none and @p missing_ok, give an
 * empty configuration, which madrip_config_save() then creates; else
 * MADRIP_ERR_NOT_FOUND.  MADRIP_ERR_PERMISSION if it cannot be read.
 * @return the configuration, which madrip_config_free() frees, or NULL:
 *   why in @p err.
 */
MADRIP_APP_API madrip_config *
madrip_config_load(const char *path, bool missing_ok, madrip_error *err);

/**
 * Write the configuration to @p path, making its directories: to a
 * temporary file beside it first, then put in its place, so that a
 * failure leaves the old file whole.
 */
MADRIP_APP_API madrip_status madrip_config_save(const madrip_config *config,
                                                const char *path,
                                                madrip_error *err);

/** Free @p config; NULL does nothing. */
MADRIP_APP_API void madrip_config_free(madrip_config *config);

/** The value of @p key in @p section, its last; NULL if it is not set. */
MADRIP_APP_API const char *madrip_config_get(const madrip_config *config,
                                             const char *section,
                                             const char *key);

/** @p key's value as true or false (yes/no, on/off and 1/0 too, in any
 * case); false, leaving @p value as it was, if it is not set or not
 * one. */
MADRIP_APP_API bool madrip_config_get_bool(const madrip_config *config,
                                           const char *section, const char *key,
                                           bool *value);

/** @p key's value as a whole number; false, leaving @p value as it was,
 * if it is not set or not one. */
MADRIP_APP_API bool madrip_config_get_int(const madrip_config *config,
                                          const char *section, const char *key,
                                          long *value);

/** The line @p key's value is on, for messages; 0 if it is not set or
 * was set since the file was read. */
MADRIP_APP_API int madrip_config_line(const madrip_config *config,
                                      const char *section, const char *key);

/** How many entries @p section has, in every place it appears. */
MADRIP_APP_API size_t madrip_config_entry_count(const madrip_config *config,
                                                const char *section);

/** The @p index th entry of @p section, in the file's order; false past
 * the last.  @p line may be NULL. */
MADRIP_APP_API bool madrip_config_entry_at(const madrip_config *config,
                                           const char *section, size_t index,
                                           const char **key, const char **value,
                                           int *line);

/** How many sections there are, each counted once. */
MADRIP_APP_API size_t madrip_config_section_count(const madrip_config *config);

/** The names of the sections, each once, in the order they first
 * appear; NULL past the last.  As written in the file. */
MADRIP_APP_API const char *madrip_config_section_at(const madrip_config *config,
                                                    size_t index);

/**
 * Give @p key the one value @p value, in place of the ones it had (the
 * first stays where it was; a new key goes at the end of its section, a
 * new section at the end of the file).  NULL removes the key.
 * Errors: MADRIP_ERR_INVALID_ARGUMENT for a name with other characters
 * than those above, or a value of more than one line.  It does not check
 * the value against the schema: madrip_config_check_value() does.
 */
MADRIP_APP_API madrip_status madrip_config_set(madrip_config *config,
                                               const char *section,
                                               const char *key,
                                               const char *value,
                                               madrip_error *err);

/** Add a value to @p key, after the ones it has: for the tags, which may
 * have several. */
MADRIP_APP_API madrip_status madrip_config_add(madrip_config *config,
                                               const char *section,
                                               const char *key,
                                               const char *value,
                                               madrip_error *err);

/* ------------------------------------------------------------------ */
/* The schema                                                          */
/* ------------------------------------------------------------------ */

/** What a key's value is, and how it is checked. */
typedef enum madrip_config_type {
    MADRIP_CONFIG_TYPE_STRING,   /**< any text */
    /** A file or directory; "~/" at its start is the home directory
     * (madrip_config_expand_path()). */
    MADRIP_CONFIG_TYPE_PATH,
    /** true or false (yes/no, on/off and 1/0 are taken as well). */
    MADRIP_CONFIG_TYPE_BOOL,
    /** A whole number from min to max, or one of the words in values. */
    MADRIP_CONFIG_TYPE_INT,
    /** One of the words in values. */
    MADRIP_CONFIG_TYPE_CHOICE,
    /** A template, in foobar2000's title formatting (template.h). */
    MADRIP_CONFIG_TYPE_TEMPLATE,
    /** Output formats, comma-separated: flac,mp3. */
    MADRIP_CONFIG_TYPE_FORMATS,
    /** Metadata providers, comma-separated, or none. */
    MADRIP_CONFIG_TYPE_PROVIDERS,
    /** Some of the words in values, comma-separated, in an order that
     * matters, each once; or none. */
    MADRIP_CONFIG_TYPE_LIST,
} madrip_config_type;

/** A key of the schema. */
typedef struct madrip_config_key {
    const char *section;     /**< "drive" */
    const char *key;         /**< "paranoia" */
    madrip_config_type type; /**< what its value is */
    /** CHOICE: the words, '|' between them ("off|overlap|full"); INT:
     * words taken besides numbers ("auto"), or NULL. */
    const char *values;
    long min;                /**< INT: the smallest number taken */
    long max;                /**< INT: the largest */
    /** What applies when it is not set, as text; NULL where there is no
     * one value (the default drive, say): description says.  An empty
     * value is not set, but for a STRING or PATH, where it is empty. */
    const char *fallback;
    /** The command line's option for it: "--paranoia"; NULL for one it
     * has none for (the window's, [gui]). */
    const char *option;
    const char *description; /**< what it does, for help */
} madrip_config_key;

/** The @p index th key of the schema; NULL past the last. */
MADRIP_APP_API const madrip_config_key *madrip_config_schema_get(size_t index);

/** The key of the schema for @p section and @p key, or NULL. */
MADRIP_APP_API const madrip_config_key *
madrip_config_schema_find(const char *section, const char *key);

/** A message about something the configuration holds that is not used:
 * an unknown key, section, format or provider (from a newer madrip,
 * perhaps), or one this build lacks. */
typedef void (*madrip_config_warning_cb)(void *callback_data,
                                         const char *message);

/**
 * Check one value as madrip_config_validate() does, before setting it
 * (from a settings dialog, say).  An unknown key is
 * MADRIP_ERR_INVALID_ARGUMENT here.  @p ctx checks the options of
 * metadata providers; without it they are taken as they are.
 */
MADRIP_APP_API madrip_status madrip_config_check_value(madrip_ctx *ctx,
                                                       const char *section,
                                                       const char *key,
                                                       const char *value,
                                                       madrip_error *err);

/**
 * Check every value: the schema's keys against their types, formats'
 * and providers' options against what those take (@p ctx as above),
 * tags' names.  The first bad value fails, MADRIP_ERR_INVALID_ARGUMENT
 * with its line; what is unknown goes to @p warn, if given, with
 * @p warn_data, and is left as it is.
 */
MADRIP_APP_API madrip_status madrip_config_validate(
    const madrip_config *config, madrip_ctx *ctx, madrip_config_warning_cb warn,
    void *warn_data, madrip_error *err);

/* ------------------------------------------------------------------ */
/* Where it is                                                         */
/* ------------------------------------------------------------------ */

/** Where a configuration file is. */
typedef enum madrip_config_place {
    /** madrip.conf in the program's own directory: an install that keeps
     * everything together (portable). */
    MADRIP_CONFIG_PLACE_PROGRAM,
    MADRIP_CONFIG_PLACE_USER, /**< the user's own */
    MADRIP_CONFIG_PLACE_SYSTEM, /**< for every user of the system */
    /** Given by its path (madrip_settings_options.path): none of the
     * places it is looked for in. */
    MADRIP_CONFIG_PLACE_GIVEN,
} madrip_config_place;

/**
 * The @p index th place a configuration file is looked for, in order
 * (madrip_app_free() frees it): *path is NULL past the last.  The file need not
 * exist.
 * 1. @p program_dir/madrip.conf, if @p program_dir is not NULL
 *    (madrip_app_program_dir());
 * 2. the user's, madrip_config_user_path(), if there is a home directory;
 * 3. the system's:
 *    - Windows: `%PROGRAMDATA%\madrip\madrip.conf`
 *    - macOS: /Library/Application Support/madrip/madrip.conf
 *    - others: madrip/madrip.conf in each directory of $XDG_CONFIG_DIRS
 *      (/etc/xdg if it is not set; relative ones are ignored);
 *    and then, but on Windows, SYSCONFDIR/madrip/madrip.conf, SYSCONFDIR
 *    being where this build installs configuration (/etc or
 *    /usr/local/etc, say).
 * @p place, if not NULL, says which kind it is.
 */
MADRIP_APP_API madrip_status
madrip_config_search_path(const char *program_dir, size_t index, char **path,
                          madrip_config_place *place, madrip_error *err);

/**
 * The first file of madrip_config_search_path() that is there: the one
 * to read (madrip_app_free() frees it).  *path is NULL, and the status
 * MADRIP_OK, when there is none.  The files are not merged: the first one found
 * holds the whole configuration.
 */
MADRIP_APP_API madrip_status madrip_config_find(const char *program_dir,
                                                char **path,
                                                madrip_config_place *place,
                                                madrip_error *err);

/**
 * Where a user's own configuration file goes, which need not exist yet
 * (madrip_app_free() frees it).
 * - Windows: `%APPDATA%\madrip\madrip.conf`
 * - elsewhere, $XDG_CONFIG_HOME/madrip/madrip.conf if that is set (and an
 *   absolute path), else
 * - macOS: ~/Library/Application Support/madrip/madrip.conf
 * - others: ~/.config/madrip/madrip.conf
 * Errors: MADRIP_ERR_UNSUPPORTED when there is no home directory.
 */
MADRIP_APP_API madrip_status madrip_config_user_path(char **path,
                                                     madrip_error *err);

/**
 * The directory of the running program's executable, links resolved
 * (madrip_app_free() frees it).  Errors: MADRIP_ERR_UNSUPPORTED where the
 * system does not say (OpenBSD, say).
 */
MADRIP_APP_API madrip_status madrip_app_program_dir(char **dir,
                                                    madrip_error *err);

/** @p value with a "~/" at its start made the home directory
 * (madrip_app_free() frees it). */
MADRIP_APP_API madrip_status madrip_config_expand_path(const char *value,
                                                       char **out,
                                                       madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
