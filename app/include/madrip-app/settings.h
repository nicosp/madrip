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
 * 3. the defaults of the schema (madrip_config_schema()).
 *
 * The keys are the schema's, and each format's and provider's options
 * ([format.NAME], [metadata.NAME]); every value is checked as the file's
 * are.  A madrip_settings is not shared between threads.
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
typedef enum madrip_setting_source {
    MADRIP_SETTING_DEFAULT,  /**< the schema's (or there is none) */
    MADRIP_SETTING_FILE,     /**< the configuration file */
    MADRIP_SETTING_OVERRIDE, /**< madrip_settings_override() */
} madrip_setting_source;

/**
 * Settings with the defaults alone.
 * @return the settings, which madrip_settings_free() frees, or NULL: why
 *   in @p err.
 */
MADRIP_APP_API madrip_settings *madrip_settings_new(madrip_error *err);
/** Free @p settings; NULL does nothing. */
MADRIP_APP_API void madrip_settings_free(madrip_settings *settings);

/**
 * Read the configuration file: @p path, which must be there, or if NULL
 * the first there of madrip_config_find() (next to the program, the
 * user's, the system's), if any.  It is checked
 * (madrip_config_validate(), with @p ctx, @p warn and @p opaque): a bad
 * value fails with its file and line, and nothing is taken from it.
 * A file read before is let go.
 */
MADRIP_APP_API madrip_status madrip_settings_load(madrip_settings *settings,
                                                  const char *path,
                                                  madrip_ctx *ctx,
                                                  madrip_config_warning_fn warn,
                                                  void *opaque,
                                                  madrip_error *err);

/** The file read, or NULL; @p place, if not NULL and there is one, says
 * where it was found (MADRIP_CONFIG_USER for one given by path). */
MADRIP_APP_API const char *madrip_settings_path(
    const madrip_settings *settings, madrip_config_place *place);

/**
 * The section of @p drive's own settings, in @p section: "drive." and its
 * vendor and model, what a section's name may not hold made one '_':
 * "drive.Optiarc_DVD_RW_AD-7740H".  [drive.MODEL] offset is the drive's
 * read offset, over AccurateRip's list (madrip_rip_callbacks.drive_offset,
 * which madrip_settings_rip_callbacks() sets).  [drive.MODEL] max-read is
 * the most sectors it is asked for in one read
 * (madrip_rip_callbacks.drive_max_read, likewise).  False if the drive
 * gives neither vendor nor model, or @p size is too small.
 */
MADRIP_APP_API bool
madrip_settings_drive_section(const madrip_drive_info *drive, char *section,
                              size_t size);

/**
 * Set @p drive up as its own section says, for reads outside a rip
 * (which madrip_settings_rip_callbacks() sets up): its max-read.  Nothing
 * for a disc image, or a drive without a section.
 */
MADRIP_APP_API void madrip_settings_drive_setup(const madrip_settings *settings,
                                                madrip_drive *drive);

/**
 * Save @p value (NULL: none) for [@p section] @p key, as madrip config
 * set does: checked (madrip_config_check_value(), with @p ctx), and
 * written to the file read, the rest of it kept as it is on disk now;
 * where that was the system's, or none was found, to the user's (made
 * from the system's), which the settings then stand for.  The settings
 * take it too: what madrip_settings_get() gave before for that key alone
 * changes, so not while a rip whose options came from them lasts.  The
 * file on disk may have changed since it was read: only this key of
 * it is the settings'.  MADRIP_ERR_UNSUPPORTED
 * if madrip_settings_load() was not called (no configuration file in use,
 * as with --no-config).
 */
MADRIP_APP_API madrip_status madrip_settings_save(
    madrip_settings *settings, madrip_ctx *ctx, const char *section,
    const char *key, const char *value, madrip_error *err);

/** The configuration read, or NULL. */
MADRIP_APP_API const madrip_config *madrip_settings_file(
    const madrip_settings *settings);

/**
 * Set @p key for this run, over the file; checked as the file's values
 * are (madrip_config_check_value(), with @p ctx).  A format's or
 * provider's option goes to "format.NAME" or "metadata.NAME".
 */
MADRIP_APP_API madrip_status madrip_settings_override(
    madrip_settings *settings, madrip_ctx *ctx, const char *section,
    const char *key, const char *value, madrip_error *err);

/**
 * A tag for this run, over the file's [tags]: the first given for a key
 * stands for the file's values of it, more add to it.  @p key is any tag
 * name madrip_tags takes.  False if it does not, or without memory.
 */
MADRIP_APP_API bool madrip_settings_add_tag(madrip_settings *settings,
                                            const char *key,
                                            const char *value);

/**
 * The value in effect, and where it came from if @p source is not NULL;
 * NULL if none has one (the default drive, say).  output.format's
 * default is flac where this build has it, else wav.
 */
MADRIP_APP_API const char *madrip_settings_get(
    const madrip_settings *settings, const char *section, const char *key,
    madrip_setting_source *source);

/** The value as true or false; false where there is none. */
MADRIP_APP_API bool madrip_settings_get_bool(const madrip_settings *settings,
                                             const char *section,
                                             const char *key);

/** The value as a whole number, or @p fallback where there is none or it
 * is a word ("auto"). */
MADRIP_APP_API long madrip_settings_get_int(const madrip_settings *settings,
                                            const char *section,
                                            const char *key, long fallback);

/** A path's value, "~/" made the home directory (malloc'd; free it);
 * *path is NULL where there is none, an empty value ("device =")
 * included. */
MADRIP_APP_API madrip_status madrip_settings_get_path(
    const madrip_settings *settings, const char *section, const char *key,
    char **path, madrip_error *err);

/** Give @p output its format's options: the file's [format.NAME], then
 * the overrides. */
MADRIP_APP_API madrip_status madrip_settings_apply_output(
    const madrip_settings *settings, madrip_output *output,
    madrip_error *err);

/** Give @p provider its options: the file's [metadata.NAME], then the
 * overrides. */
MADRIP_APP_API madrip_status madrip_settings_apply_provider(
    const madrip_settings *settings, madrip_provider *provider,
    madrip_error *err);

/** The tags to give every track: the file's [tags], and the added ones
 * over them; NULL if there are none. */
MADRIP_APP_API const madrip_tags *madrip_settings_tags(
    const madrip_settings *settings);

/**
 * Fill the first @p size bytes of @p options from the settings, and its
 * size with @p size: what madrip_settings_rip_options() calls, with the
 * size the caller's header gives.  MADRIP_ERR_INVALID_ARGUMENT for a
 * size smaller than the first version's.
 */
MADRIP_APP_API madrip_status madrip_settings_rip_options_sized(
    madrip_settings *settings, madrip_rip_options *options, size_t size,
    madrip_error *err);
/**
 * The options of a rip (rip.h) from the settings, in @p options: the
 * drive, offset, paranoia and retries; the formats, their options
 * (madrip_settings_apply_output()) and how they were set, for the log;
 * the directory, names and tags; ReplayGain; the providers and their
 * options; AccurateRip.  What they point to is @p settings', which must
 * outlast the rip and not change while it lasts.  Fails as
 * madrip_settings_rip_options_sized().
 */
#define madrip_settings_rip_options(settings, options, err)                    \
    madrip_settings_rip_options_sized((settings), (options),                   \
                                      sizeof *(options), (err))

/**
 * Set @p callbacks' settings callbacks from the settings: each format's
 * and provider's options (madrip_settings_apply_output(),
 * madrip_settings_apply_provider()), and the drive's own offset and
 * max-read ([drive.MODEL]), with @p settings as their configure_opaque.
 * The caller's own callbacks (progress, messages...) are left as they
 * are.  @p settings must outlast the rip.
 */
MADRIP_APP_API void
madrip_settings_rip_callbacks(madrip_settings *settings,
                              madrip_rip_callbacks *callbacks);

#ifdef __cplusplus
}
#endif

#endif
