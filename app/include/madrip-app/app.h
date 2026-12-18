/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file app.h
 * libmadrip-app: what every part of it shares: freeing what it gives,
 * and where the running program is.
 */

#ifndef MADRIP_APP_APP_H
#define MADRIP_APP_APP_H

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

/**
 * The directory of the running program's executable, links resolved
 * (madrip_app_free() frees it).  Errors: MADRIP_ERR_UNSUPPORTED where the
 * system does not say (OpenBSD, say).
 */
MADRIP_APP_API madrip_status madrip_app_program_dir(char **dir,
                                                    madrip_error *err);

#ifdef __cplusplus
}
#endif

#endif
