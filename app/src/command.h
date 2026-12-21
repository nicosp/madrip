/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Command formats: an encoder that is a program run for each track, as
 * [command.NAME] in the configuration file defines it (docs/guide.md,
 * "Encoders of your own").  madrip_settings_new() adds the file's to its
 * context.
 */

#ifndef MADRIP_APP_COMMAND_H
#define MADRIP_APP_COMMAND_H

#include <madrip/core.h>
#include <madrip-app/config.h>

/* Check one [command.NAME] key's value, as madrip_config_check_value()
 * does a setting's: the keys there are, and what each takes. */
madrip_status app_command_check_value(const char *name, const char *key,
                                      const char *value, madrip_error *err);

/*
 * Add each [command.NAME] of @config to @ctx's encoders, in place of one
 * of that name; and take out of it the ones an earlier call added that
 * @config no longer has.  A definition that is not one fails, with its
 * file and line.
 */
madrip_status app_command_register(madrip_ctx *ctx,
                                   const madrip_config *config,
                                   madrip_error *err);

#endif
