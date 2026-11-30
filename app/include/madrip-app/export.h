/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file export.h
 * MADRIP_APP_API marks libmadrip-app's functions, as MADRIP_API does
 * libmadrip's: each library marks its own, so that building one does not
 * export the other's.
 */

#ifndef MADRIP_APP_EXPORT_H
#define MADRIP_APP_EXPORT_H

#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(MADRIP_APP_STATIC)
#    define MADRIP_APP_API
#  elif defined(MADRIP_APP_BUILDING)
#    define MADRIP_APP_API __declspec(dllexport)
#  else
#    define MADRIP_APP_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && __GNUC__ >= 4
#  define MADRIP_APP_API __attribute__((visibility("default")))
#else
#  define MADRIP_APP_API
#endif

#endif
