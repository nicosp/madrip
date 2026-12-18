/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file after.h
 * A command run after each rip ([output] after, --after): beets' import,
 * a copy to a server, a notification.  What the rip made is in its
 * environment, never in the command's text, so that no tag can change
 * what the command does:
 *
 * - MADRIP_EXIT: 0, every track read exactly, none contradicted by a
 *   database and every data track read without errors
 *   (madrip_rip_summary.ok); 3 otherwise (madrip rip's exit status);
 * - MADRIP_DIR: the directory of the rip's log (with several formats,
 *   the first's), MADRIP_LOG the log, MADRIP_CUE the cue sheet, if one
 *   was written;
 * - MADRIP_FILES: every file of the rip's tracks, one a line;
 * - MADRIP_TRACKS, MADRIP_VERIFIED, MADRIP_UNVERIFIED,
 *   MADRIP_CONTRADICTED: how many tracks were ripped, and verified or
 *   not by a database;
 * - MADRIP_DISCID: the disc's MusicBrainz disc ID; MADRIP_RELEASE: the
 *   MusicBrainz release ID tagged with, MADRIP_ARTIST and MADRIP_ALBUM
 *   its album artist and title, each empty if there are none;
 * - MADRIP_DEVICE: the drive or image read.
 */

#ifndef MADRIP_APP_AFTER_H
#define MADRIP_APP_AFTER_H

#include <madrip/rip.h>
#include <madrip-app/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The variables of @p rip, which has run, as "NAME=VALUE" strings, ending
 * in NULL; madrip_app_after_environment_free() frees them.
 * @return them, or NULL: why in @p err (no rip, or out of memory).
 */
MADRIP_APP_API char **madrip_app_after_environment(const madrip_rip *rip,
                                                   madrip_error *err);

/** Free what madrip_app_after_environment() gave; NULL does nothing. */
MADRIP_APP_API void madrip_app_after_environment_free(char **environment);

/**
 * Run @p command through the system's shell (sh -c, or cmd /c on
 * Windows), with this process's environment and @p environment's
 * variables over it, its standard input, output and error this
 * process's; wait for it to end.  Its exit status, if @p exit_status is
 * not NULL, in *@p exit_status: 128 and the signal's number if one ended
 * it; -1 if it could not be run.
 * @return MADRIP_OK if it ran, whatever its exit status; else why it
 *   could not, in @p err too.
 */
MADRIP_APP_API madrip_status madrip_app_after_run(const char *command,
                                                  char *const *environment,
                                                  int *exit_status,
                                                  madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
