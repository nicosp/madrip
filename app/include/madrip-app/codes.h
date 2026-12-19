/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made by lib/src/make_codes.py --app from app/src/codes.txt:
 * do not edit it.
 */

/**
 * @file codes.h
 * What went wrong in libmadrip-app (MADRIP_APP_E_), by code: in
 * madrip_error.code, the same in every language and every
 * version, and never one of libmadrip's (from 1001 on).  An
 * error libmadrip-app shares with libmadrip has libmadrip's
 * code, MADRIP_E_NO_MEMORY for one.  Each is documented with its
 * English text, which the message translates;
 * madrip_app_code_name() gives its name for a log or a bug
 * report.  Later versions add codes at the end; none is
 * renumbered.
 */
#ifndef MADRIP_APP_CODES_H
#define MADRIP_APP_CODES_H

/* clang-format off */

#include <madrip-app/export.h>
#include <madrip/codes.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An error's code, of libmadrip-app's own; in
 * madrip_error.code, a madrip_code, as libmadrip's are. */
typedef enum madrip_app_code {
    /** "%s(): an argument is missing, out of range, or of a size this libmadrip-app does not know" */
    MADRIP_APP_E_BAD_CALL = 1001,
    /** "a NUL byte" */
    MADRIP_APP_E_CONFIG_NUL = 1002,
    /** "a section's name ends in ]" */
    MADRIP_APP_E_CONFIG_SECTION_END = 1003,
    /** "a section's name is letters, digits, '.', '-' and '_'" */
    MADRIP_APP_E_CONFIG_SECTION_CHARS = 1004,
    /** "expected [section] or key = value" */
    MADRIP_APP_E_CONFIG_EXPECTED = 1005,
    /** "a key is letters, digits, '.', '-' and '_'" */
    MADRIP_APP_E_CONFIG_KEY_CHARS = 1006,
    /** "a key before any [section]" */
    MADRIP_APP_E_CONFIG_KEY_FIRST = 1007,
    /** "in quotes, a backslash comes before " or \\ only" */
    MADRIP_APP_E_CONFIG_QUOTE = 1008,
    /** "a quote that is not closed" */
    MADRIP_APP_E_CONFIG_QUOTE_OPEN = 1009,
    /** "text after the closing quote" */
    MADRIP_APP_E_CONFIG_AFTER_QUOTE = 1010,
    /** "%s: too large" */
    MADRIP_APP_E_CONFIG_TOO_LARGE = 1011,
    /** ""%s" is not a section's name" */
    MADRIP_APP_E_SECTION_NAME = 1012,
    /** ""%s" is not a key's name" */
    MADRIP_APP_E_KEY_NAME = 1013,
    /** "a value is one line" */
    MADRIP_APP_E_VALUE_LINES = 1014,
    /** "[%s] is not a section madrip knows" */
    MADRIP_APP_E_SECTION_UNKNOWN = 1015,
    /** "[%s] %s is not a setting madrip knows" */
    MADRIP_APP_E_SETTING_UNKNOWN = 1016,
    /** "[%s] %s is not a setting a drive has its own of (offset and max-read are)" */
    MADRIP_APP_E_SETTING_NOT_DRIVE = 1017,
    /** "no configuration file is in use" */
    MADRIP_APP_E_NO_FILE = 1018,
    /** ""%s" is not true or false" */
    MADRIP_APP_E_VALUE_BOOL = 1019,
    /** ""%s" is not a number from %ld to %ld" */
    MADRIP_APP_E_VALUE_RANGE = 1020,
    /** ""%s" is not one of %s, nor a number from %ld to %ld" */
    MADRIP_APP_E_VALUE_WORDS_OR_RANGE = 1021,
    /** ""%s" is not one of %s" */
    MADRIP_APP_E_VALUE_CHOICE = 1022,
    /** "%s is not set" */
    MADRIP_APP_E_ENV_UNSET = 1023,
    /** "%s: there is no home directory" */
    MADRIP_APP_E_NO_HOME = 1024,
    /** "cannot tell which directory the program is in" */
    MADRIP_APP_E_PROGRAM_DIR = 1025,
    /** "cannot run "%s" (%s)" */
    MADRIP_APP_E_AFTER_RUN = 1026,
    /** ""%s" did not end" */
    MADRIP_APP_E_AFTER_WAIT = 1027,
} madrip_app_code;
/* clang-format on */

/** The name of @p code, for a log or a bug report, of
 * libmadrip-app's codes and libmadrip's alike: "config-nul"
 * for MADRIP_APP_E_CONFIG_NUL, madrip_code_name()'s for one of
 * libmadrip's; NULL for one neither knows. */
MADRIP_APP_API const char *madrip_app_code_name(madrip_code code);

#ifdef __cplusplus
}
#endif

#endif
