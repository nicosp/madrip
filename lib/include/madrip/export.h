/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file export.h
 * What marks libmadrip's functions: exported, and the version that added
 * or deprecated each (the rules are madrip's CONTRIBUTING.md, in its
 * sources: https://github.com/nicosp/madrip/blob/main/CONTRIBUTING.md).
 *
 * @def MADRIP_API
 * Marks the functions libmadrip exports, those of its first version, 0.1.
 * Windows needs dllexport while building the DLL and dllimport when using
 * it; a static libmadrip needs neither, and its users define
 * MADRIP_STATIC (the pkg-config file and the Meson dependency do it for
 * them).
 *
 * @def MADRIP_DEPRECATED
 * Marks what a program should no longer use: a warning where it does.
 * None while building libmadrip or libmadrip-app, which keep what they
 * deprecated working, nor where MADRIP_DISABLE_DEPRECATION_WARNINGS is
 * defined.
 * @def MADRIP_DEPRECATED_FOR
 * As MADRIP_DEPRECATED, @p f to use in its place.
 * @def MADRIP_UNAVAILABLE
 * Marks what a program may not use, as MADRIP_VERSION_MAX_ALLOWED is
 * before @p major.@p minor, which added it: a warning where it does.
 *
 * @def MADRIP_AVAILABLE_IN_0_1
 * In place of MADRIP_API, on what a version added: MADRIP_UNAVAILABLE()
 * if MADRIP_VERSION_MAX_ALLOWED is before it.  0.1 is the first version,
 * so nothing is marked with this one: its functions are MADRIP_API.  It
 * is the pattern of the macros each later minor version brings,
 * MADRIP_AVAILABLE_IN_0_2 and on, which mark what it adds.
 * @def MADRIP_DEPRECATED_IN_0_1
 * In place of MADRIP_API, on what 0.1 deprecated: MADRIP_DEPRECATED if
 * MADRIP_VERSION_MIN_REQUIRED is 0.1 or later, else nothing (a program
 * that supports an older libmadrip uses what it had).
 * @def MADRIP_DEPRECATED_IN_0_1_FOR
 * As MADRIP_DEPRECATED_IN_0_1, @p f to use in its place.
 * @def MADRIP_AVAILABLE_IN_0_2
 * As MADRIP_AVAILABLE_IN_0_1, for 0.2.
 * @def MADRIP_DEPRECATED_IN_0_2
 * As MADRIP_DEPRECATED_IN_0_1, for 0.2.
 * @def MADRIP_DEPRECATED_IN_0_2_FOR
 * As MADRIP_DEPRECATED_IN_0_1_FOR, for 0.2.
 * @def MADRIP_AVAILABLE_IN_0_3
 * As MADRIP_AVAILABLE_IN_0_1, for 0.3.
 * @def MADRIP_DEPRECATED_IN_0_3
 * As MADRIP_DEPRECATED_IN_0_1, for 0.3.
 * @def MADRIP_DEPRECATED_IN_0_3_FOR
 * As MADRIP_DEPRECATED_IN_0_1_FOR, for 0.3.
 */

#ifndef MADRIP_EXPORT_H
#define MADRIP_EXPORT_H

#if defined(_WIN32) || defined(__CYGWIN__)
#if defined(MADRIP_STATIC)
#define MADRIP_API
#elif defined(MADRIP_BUILDING)
#define MADRIP_API __declspec(dllexport)
#else
#define MADRIP_API __declspec(dllimport)
#endif
#elif defined(__GNUC__) && __GNUC__ >= 4
#define MADRIP_API __attribute__((visibility("default")))
#else
#define MADRIP_API
#endif

#include <madrip/version.h>

#if defined(MADRIP_BUILDING) || defined(MADRIP_APP_BUILDING) ||                \
    defined(MADRIP_DISABLE_DEPRECATION_WARNINGS)
#define MADRIP_DEPRECATED
#define MADRIP_DEPRECATED_FOR(f)
#define MADRIP_UNAVAILABLE(major, minor)
#elif defined(__GNUC__) || defined(__clang__)
#define MADRIP_DEPRECATED __attribute__((__deprecated__))
#define MADRIP_DEPRECATED_FOR(f)                                               \
    __attribute__((__deprecated__("use " #f " instead")))
#define MADRIP_UNAVAILABLE(major, minor)                                       \
    __attribute__((                                                            \
        __deprecated__("not in libmadrip before " #major "." #minor)))
#elif defined(_MSC_VER)
#define MADRIP_DEPRECATED __declspec(deprecated)
#define MADRIP_DEPRECATED_FOR(f) __declspec(deprecated("use " #f " instead"))
#define MADRIP_UNAVAILABLE(major, minor)                                       \
    __declspec(deprecated("not in libmadrip before " #major "." #minor))
#else
#define MADRIP_DEPRECATED
#define MADRIP_DEPRECATED_FOR(f)
#define MADRIP_UNAVAILABLE(major, minor)
#endif

/* Each minor version's. */
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_1
#define MADRIP_DEPRECATED_IN_0_1 MADRIP_DEPRECATED MADRIP_API
#define MADRIP_DEPRECATED_IN_0_1_FOR(f) MADRIP_DEPRECATED_FOR(f) MADRIP_API
#else
#define MADRIP_DEPRECATED_IN_0_1 MADRIP_API
#define MADRIP_DEPRECATED_IN_0_1_FOR(f) MADRIP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_1
#define MADRIP_AVAILABLE_IN_0_1 MADRIP_UNAVAILABLE(0, 1) MADRIP_API
#else
#define MADRIP_AVAILABLE_IN_0_1 MADRIP_API
#endif
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_2
#define MADRIP_DEPRECATED_IN_0_2 MADRIP_DEPRECATED MADRIP_API
#define MADRIP_DEPRECATED_IN_0_2_FOR(f) MADRIP_DEPRECATED_FOR(f) MADRIP_API
#else
#define MADRIP_DEPRECATED_IN_0_2 MADRIP_API
#define MADRIP_DEPRECATED_IN_0_2_FOR(f) MADRIP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_2
#define MADRIP_AVAILABLE_IN_0_2 MADRIP_UNAVAILABLE(0, 2) MADRIP_API
#else
#define MADRIP_AVAILABLE_IN_0_2 MADRIP_API
#endif
#if MADRIP_VERSION_MIN_REQUIRED >= MADRIP_VERSION_0_3
#define MADRIP_DEPRECATED_IN_0_3 MADRIP_DEPRECATED MADRIP_API
#define MADRIP_DEPRECATED_IN_0_3_FOR(f) MADRIP_DEPRECATED_FOR(f) MADRIP_API
#else
#define MADRIP_DEPRECATED_IN_0_3 MADRIP_API
#define MADRIP_DEPRECATED_IN_0_3_FOR(f) MADRIP_API
#endif
#if MADRIP_VERSION_MAX_ALLOWED < MADRIP_VERSION_0_3
#define MADRIP_AVAILABLE_IN_0_3 MADRIP_UNAVAILABLE(0, 3) MADRIP_API
#else
#define MADRIP_AVAILABLE_IN_0_3 MADRIP_API
#endif

#endif
