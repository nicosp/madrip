/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file settings.h
 * libmadrip-app: the settings a madrip program rips with, from three
 * layers, the first that has one winning:
 *
 * 1. overrides, for this run only: the command line's options, say, or
 *    what a window changes without saving;
 * 2. the configuration file (config.h);
 * 3. the defaults of the schema (madrip_config_schema_get()).
 *
 * The keys are the schema's, and each format's and provider's options
 * ([format.NAME], [metadata.NAME]); every value is checked as the file's
 * are.
 *
 * Settings do not change once made: every string they give lasts as long
 * as they do, and they may be shared between threads.  Other settings
 * are made for other values: madrip_settings_new() again, or
 * madrip_settings_save(), which gives the settings with a value saved.
 */

#ifndef MADRIP_APP_SETTINGS_H
#define MADRIP_APP_SETTINGS_H

#include <stdbool.h>

#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/metadata.h>
#include <madrip/rip.h>
#include <madrip-app/config.h>
#include <madrip-app/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/** The settings in effect: the overrides, the file and the defaults. */
typedef struct madrip_settings madrip_settings;

/** Where a setting's value came from. */
typedef enum madrip_settings_source {
    MADRIP_SETTINGS_SOURCE_DEFAULT,  /**< the schema's (or there is none) */
    MADRIP_SETTINGS_SOURCE_FILE,     /**< the configuration file */
    MADRIP_SETTINGS_SOURCE_OVERRIDE, /**< madrip_settings_options.overrides */
} madrip_settings_source;

/** What settings are made of: madrip_settings_new()'s. */
typedef struct madrip_settings_options {
    /** sizeof the struct, as madrip_settings_options_init() sets: a
     * later libmadrip-app, with fields added, takes their defaults for
     * what it does not cover. */
    size_t size;
    /** Read no configuration file: the overrides and the defaults alone
     * (as madrip --no-config).  madrip_settings_save() then has nowhere
     * to write.  Default false. */
    bool no_file;
    /** The configuration file to read, which must be there; NULL (the
     * default) for the first there of madrip_config_find() (next to the
     * program, the user's, the system's), if any.  It is checked
     * (madrip_config_validate(), with @c warn): a bad value fails with
     * its file and line. */
    const char *path;
    /** Values for these settings alone, over the file's: the command
     * line's options, say.  A format's or provider's option goes in
     * "format.NAME" or "metadata.NAME".  Each is checked as the file's
     * are (madrip_config_check_value()).  Copied; NULL (the default) for
     * none. */
    const madrip_config *overrides;
    /** Tags over the file's [tags]: a key here stands for the file's
     * values of it.  Copied; NULL (the default) for none. */
    const madrip_tags *tags;
    /** What is unknown in the file, which is let be: NULL (the default)
     * to say nothing. */
    madrip_config_warning_cb warn;
    void *warn_data; /**< What @c warn is called with. */
} madrip_settings_options;

/** The defaults, for @p size bytes of @p options: what
 * madrip_settings_options_init() calls. */
MADRIP_APP_API void
madrip_settings_options_init_sized(madrip_settings_options *options,
                                   size_t size);
/** Set @p options to the defaults, and its size. */
#define madrip_settings_options_init(options)                                  \
    madrip_settings_options_init_sized((options), sizeof *(options))

/**
 * Settings from @p options (NULL: the defaults, which read the file
 * madrip_config_find() finds: the user's own madrip.conf, as madrip
 * would, so a program that is not madrip gives a path of its own, or
 * no_file); @p ctx checks the values (formats' and
 * providers' options), then and as madrip_settings_save() saves one: it
 * must outlive the settings, and those saved from them.
 *
 * It changes @p ctx: the file's own encoders ([command.NAME]) are added to
 * its encoders, and those an earlier call gave it that this file has not
 * are taken out (madrip_ctx_add_encoder()).  So not while another thread
 * uses the context, a rip say; and what madrip_encoder_find() and
 * madrip_encoder_get() gave before is no longer valid.
 * @return the settings, which madrip_settings_free() frees, or NULL: why
 *   in @p err (the file's errors with its file and line).
 */
MADRIP_APP_API madrip_settings *
madrip_settings_new(madrip_ctx *ctx, const madrip_settings_options *options,
                    madrip_error *err);
/** Free @p settings; NULL does nothing. */
MADRIP_APP_API void madrip_settings_free(madrip_settings *settings);

/** The file read, or NULL; @p place, if not NULL and there is one, says
 * where it was found (MADRIP_CONFIG_PLACE_GIVEN for one given by path). */
MADRIP_APP_API const char *madrip_settings_path(const madrip_settings *settings,
                                                madrip_config_place *place);

/**
 * The section of @p drive's own settings, in @p section: "drive." and its
 * vendor and model, what is not a letter, digit or '-' made one '_'
 * between words:
 * "drive.Optiarc_DVD_RW_AD-7740H".  [drive.MODEL] offset is the drive's
 * read offset, over AccurateRip's list; [drive.MODEL] max-read is the
 * most sectors it is asked for in one read.  madrip_settings_rip_options()
 * gives both in madrip_rip_options.drive_options, MODEL being
 * madrip_drive_info_name()'s.  False if the drive gives neither vendor
 * nor model, or @p size is too small.
 */
MADRIP_APP_API bool
madrip_settings_drive_section(const madrip_drive_info *drive, char *section,
                              size_t size);

/**
 * Set @p drive up as its own section says, for reads outside a rip
 * (madrip_settings_rip_options() gives a rip's): its max-read.  Nothing
 * for a disc image, or a drive without a section.
 */
MADRIP_APP_API void madrip_settings_drive_setup(const madrip_settings *settings,
                                                madrip_drive *drive);

/**
 * Set @p ctx's network up as [network] says: offline, and its timeout
 * (madrip_ctx_set_offline(), madrip_ctx_set_network_timeout()).  For
 * everything made with the context afterwards, a rip or not; call it
 * again with new settings.
 */
MADRIP_APP_API void
madrip_settings_network_setup(const madrip_settings *settings, madrip_ctx *ctx);

/**
 * Save @p value (NULL: none) for [@p section] @p key, as madrip config
 * set does: checked (madrip_config_check_value(), with the settings'
 * context), and
 * written to the file read, the rest of it kept as it is on disk now;
 * where that was the system's, or none was found, to the user's (made
 * from the system's).  @p settings stay as they are.
 * @return the settings with the value saved: those of @p settings, that
 *   key alone changed (the file on disk may have changed since it was
 *   read: only this key of it is taken), and the file the one written.
 *   madrip_settings_free() frees them.  NULL, why in @p err:
 *   MADRIP_ERR_UNSUPPORTED for settings that read no file
 *   (madrip_settings_options.no_file), or what checking and writing
 *   fail with.
 */
MADRIP_APP_API madrip_settings *
madrip_settings_save(const madrip_settings *settings, const char *section,
                     const char *key, const char *value, madrip_error *err);

/**
 * The value in effect, and where it came from if @p source is not NULL;
 * NULL if none has one (the default drive, say).  output.format's
 * default is flac where this build has it, else wav.
 */
MADRIP_APP_API const char *madrip_settings_get(const madrip_settings *settings,
                                               const char *section,
                                               const char *key,
                                               madrip_settings_source *source);

/** The value as true or false in *@p value, as madrip_config_get_bool()
 * gives it: false, *@p value as it was, where there is none or it is not
 * one. */
MADRIP_APP_API bool madrip_settings_get_bool(const madrip_settings *settings,
                                             const char *section,
                                             const char *key, bool *value);

/** The value as a whole number in *@p value, as madrip_config_get_int()
 * gives it: false, *@p value as it was, where there is none or it is a
 * word ("auto", which the drive's offset may be). */
MADRIP_APP_API bool madrip_settings_get_int(const madrip_settings *settings,
                                            const char *section,
                                            const char *key, long *value);

/** A path's value, "~/" made the home directory, in *@p path; NULL
 * where there is none, an empty value ("device =") included.  Errors:
 * MADRIP_ERR_INVALID_ARGUMENT for a key that is not a path's in the
 * schema (MADRIP_CONFIG_TYPE_PATH), MADRIP_ERR_UNSUPPORTED for "~/" without
 * a home directory. */
MADRIP_APP_API madrip_status
madrip_settings_get_path(const madrip_settings *settings, const char *section,
                         const char *key, const char **path, madrip_error *err);

/**
 * Fill @p options, @p size bytes of it, from the settings, and its size
 * with @p size: what madrip_settings_rip_options() calls, with the size
 * the caller's header gives.  Fields newer than this libmadrip-app take
 * libmadrip's defaults (madrip_rip_options_init_sized()).
 * MADRIP_ERR_INVALID_ARGUMENT for a size smaller than the first version's.
 */
MADRIP_APP_API madrip_status madrip_settings_rip_options_sized(
    const madrip_settings *settings, madrip_rip_options *options, size_t size,
    madrip_error *err);
/**
 * The options of a rip (rip.h) from the settings, in @p options: the
 * drive, offset, paranoia and retries, and each drive's own offset and
 * max-read ([drive.MODEL]); the formats and their options ([format.NAME],
 * checked here, so that an error names its line); the directory, names
 * and tags; ReplayGain; the providers and their options
 * ([metadata.NAME]); AccurateRip.  What they point to is @p settings',
 * as long as they last.  Not a rip's, so not here: [output] after, which
 * the program runs as the rip ends (madrip_app_after_run()), and the
 * network's settings (madrip_settings_network_setup()).  Fails as
 * madrip_settings_rip_options_sized().
 */
#define madrip_settings_rip_options(settings, options, err)                    \
    madrip_settings_rip_options_sized((settings), (options),                   \
                                      sizeof *(options), (err))

#ifdef __cplusplus
}
#endif

#endif
