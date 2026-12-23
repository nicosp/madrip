/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file export.h
 * MADRIP_APP_API marks libmadrip-app's functions, as MADRIP_API does
 * libmadrip's: each library marks its own, so that building one does not
 * export the other's.  The version macros, MADRIP_DEPRECATED and the
 * like, are madrip/export.h's.
 *
 * @def MADRIP_APP_API
 * Marks the functions libmadrip-app exports, those of 0.1: as MADRIP_API,
 * with MADRIP_APP_STATIC for a static libmadrip-app.
 * @def MADRIP_APP_AVAILABLE_IN_0_1
 * As MADRIP_AVAILABLE_IN_0_1, for libmadrip-app's.
 * @def MADRIP_APP_DEPRECATED_IN_0_1
 * As MADRIP_DEPRECATED_IN_0_1, for libmadrip-app's.
 * @def MADRIP_APP_DEPRECATED_IN_0_1_FOR
 * As MADRIP_DEPRECATED_IN_0_1_FOR, for libmadrip-app's.
 * @def MADRIP_APP_AVAILABLE_IN_0_2
 * As MADRIP_APP_AVAILABLE_IN_0_1, for 0.2.
 * @def MADRIP_APP_DEPRECATED_IN_0_2
 * As MADRIP_APP_DEPRECATED_IN_0_1, for 0.2.
 * @def MADRIP_APP_DEPRECATED_IN_0_2_FOR
 * As MADRIP_APP_DEPRECATED_IN_0_1_FOR, for 0.2.
 * @def MADRIP_APP_AVAILABLE_IN_0_3
 * As MADRIP_APP_AVAILABLE_IN_0_1, for 0.3.
 * @def MADRIP_APP_DEPRECATED_IN_0_3
 * As MADRIP_APP_DEPRECATED_IN_0_1, for 0.3.
 * @def MADRIP_APP_DEPRECATED_IN_0_3_FOR
 * As MADRIP_APP_DEPRECATED_IN_0_1_FOR, for 0.3.
 */

#ifndef MADRIP_APP_EXPORT_H
#define MADRIP_APP_EXPORT_H

#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(MADRIP_APP_STATIC)
#define MADRIP_APP_API
#elif defined(MADRIP_APP_BUILDING)
#define MADRIP_APP_API __declspec(dllexport)
#else
#define MADRIP_APP_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) && __GNUC__ >= 4
#define MADRIP_APP_API __attribute__((visibility("default")))
#else
#define MADRIP_APP_API
#endif

#include <madrip/export.h>

/* Each minor version's. */
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_1
#define MADRIP_APP_DEPRECATED_IN_0_1 MADRIP_DEPRECATED MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_1_FOR(f)                                    \
    MADRIP_DEPRECATED_FOR(f) MADRIP_APP_API
#else
#define MADRIP_APP_DEPRECATED_IN_0_1 MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_1_FOR(f) MADRIP_APP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_1
#define MADRIP_APP_AVAILABLE_IN_0_1 MADRIP_UNAVAILABLE(0, 1) MADRIP_APP_API
#else
#define MADRIP_APP_AVAILABLE_IN_0_1 MADRIP_APP_API
#endif
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_2
#define MADRIP_APP_DEPRECATED_IN_0_2 MADRIP_DEPRECATED MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_2_FOR(f)                                    \
    MADRIP_DEPRECATED_FOR(f) MADRIP_APP_API
#else
#define MADRIP_APP_DEPRECATED_IN_0_2 MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_2_FOR(f) MADRIP_APP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_2
#define MADRIP_APP_AVAILABLE_IN_0_2 MADRIP_UNAVAILABLE(0, 2) MADRIP_APP_API
#else
#define MADRIP_APP_AVAILABLE_IN_0_2 MADRIP_APP_API
#endif
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_3
#define MADRIP_APP_DEPRECATED_IN_0_3 MADRIP_DEPRECATED MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_3_FOR(f)                                    \
    MADRIP_DEPRECATED_FOR(f) MADRIP_APP_API
#else
#define MADRIP_APP_DEPRECATED_IN_0_3 MADRIP_APP_API
#define MADRIP_APP_DEPRECATED_IN_0_3_FOR(f) MADRIP_APP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_3
#define MADRIP_APP_AVAILABLE_IN_0_3 MADRIP_UNAVAILABLE(0, 3) MADRIP_APP_API
#else
#define MADRIP_APP_AVAILABLE_IN_0_3 MADRIP_APP_API
#endif

#endif
