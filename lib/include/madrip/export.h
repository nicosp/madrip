/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_EXPORT_H
#define MADRIP_EXPORT_H

/* MADRIP_API marks the functions libmadrip exports.  Windows needs
 * dllexport while building the DLL and dllimport when using it; a static
 * libmadrip needs neither, and its users define MADRIP_STATIC (the
 * pkg-config file and the Meson dependency do it for them). */
#if defined(_WIN32) || defined(__CYGWIN__)
#  if defined(MADRIP_STATIC)
#    define MADRIP_API
#  elif defined(MADRIP_BUILDING)
#    define MADRIP_API __declspec(dllexport)
#  else
#    define MADRIP_API __declspec(dllimport)
#  endif
#elif defined(__GNUC__) && __GNUC__ >= 4
#  define MADRIP_API __attribute__((visibility("default")))
#else
#  define MADRIP_API
#endif

#endif
