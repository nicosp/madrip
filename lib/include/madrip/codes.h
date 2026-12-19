/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Made by lib/src/make_codes.py from lib/src/codes.txt: do not
 * edit it.
 */

/**
 * @file codes.h
 * What went wrong (MADRIP_E_), or what a rip says (MADRIP_M_), by
 * code: in madrip_error.code and madrip_rip_message.code, the same
 * in every language and every version.  Each is documented with
 * its English text, which the message translates;
 * madrip_code_name() gives its name for a log or a bug report.
 * Later versions add codes at the end; none is renumbered.
 */
#ifndef MADRIP_CODES_H
#define MADRIP_CODES_H

/* clang-format off */

#include <madrip/export.h>

#ifdef __cplusplus
extern "C" {
#endif

/** An error's or a message's code. */
typedef enum madrip_code {
    MADRIP_CODE_NONE = 0, /**< none: no error */
    /** "%s: cannot create" */
    MADRIP_E_FILE_CREATE = 1,
    /** "%s: cannot open" */
    MADRIP_E_FILE_OPEN = 2,
    /** "%s: cannot read" */
    MADRIP_E_FILE_READ = 3,
    /** "%s: cannot write" */
    MADRIP_E_FILE_WRITE = 4,
    /** "%s: cannot replace it" */
    MADRIP_E_FILE_REPLACE = 5,
    /** "%s: cut short or damaged" */
    MADRIP_E_FILE_DAMAGED = 6,
    /** "%s: its audio is not what its MD5 says: the file is damaged" */
    MADRIP_E_FILE_MD5 = 7,
    /** "%s: not a %s file madrip can read" */
    MADRIP_E_FILE_FORMAT = 8,
    /** "%s: not lossless audio madrip can read (a lossy file's audio is not the disc's, and cannot be verified)" */
    MADRIP_E_FILE_NOT_LOSSLESS = 9,
    /** "%s: not CD audio (16-bit stereo at 44100 Hz)" */
    MADRIP_E_FILE_NOT_CD_AUDIO = 10,
    /** "%s: a %s file that does not say how long it is" */
    MADRIP_E_FILE_NO_LENGTH = 11,
    /** "%s: cannot encode" */
    MADRIP_E_ENCODE = 12,
    /** "%s(): an argument is missing, out of range, or of a size this libmadrip does not know" */
    MADRIP_E_INVALID_ARGUMENTS = 13,
    /** "out of memory" */
    MADRIP_E_NO_MEMORY = 14,
    /** "cancelled" */
    MADRIP_E_CANCELLED = 15,
    /** "%s(): %s() first" */
    MADRIP_E_CALL_FIRST = 16,
    /** "%s needs %s, and this madrip was built without it" */
    MADRIP_E_BUILT_WITHOUT = 17,
    /** "%s: %s answered %ld" */
    MADRIP_E_SERVER_ANSWER = 18,
    /** "%s: the answer is not one madrip can read" */
    MADRIP_E_ANSWER_UNREADABLE = 19,
    /** "%s: the answer is over %u MiB" */
    MADRIP_E_ANSWER_TOO_BIG = 20,
    /** "%s: %s is %d to %d, not "%s"" */
    MADRIP_E_OPTION_RANGE = 21,
    /** "%s: %s is true or false, not "%s"" */
    MADRIP_E_OPTION_BOOL = 22,
    /** "%s has no option "%s"" */
    MADRIP_E_OPTION_UNKNOWN = 23,
    /** "%s: %s is an http:// or https:// URL, not "%s"" */
    MADRIP_E_OPTION_URL = 24,
    /** "%s: %s is one of %s, not "%s"" */
    MADRIP_E_OPTION_CHOICE = 25,
} madrip_code;
/* clang-format on */

/** The name of @p code, for a log or a bug report:
 * "cue-track-order" for MADRIP_E_CUE_TRACK_ORDER; NULL for one this
 * libmadrip does not know. */
MADRIP_API const char *madrip_code_name(madrip_code code);

#ifdef __cplusplus
}
#endif

#endif
