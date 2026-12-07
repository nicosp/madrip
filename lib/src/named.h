/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings given as text, a line each, "NAME.KEY=VALUE": a format's
 * (madrip_rip_options.format_options), a provider's (provider_options)
 * or a drive's (drive_options).  Apart from the rip, to be tried on
 * their own.
 */

#ifndef MADRIP_NAMED_H
#define MADRIP_NAMED_H

#include <madrip/core.h>

#include <stdbool.h>
#include <stdint.h>

/* Set @key to @value on what @opaque is. */
typedef madrip_status (*named_set)(void *opaque, const char *key,
                                   const char *value, madrip_error *err);

/* Whether every line of @text (NULL: none) is NAME.KEY=VALUE; empty lines
 * are let be.  MADRIP_ERR_INVALID_ARGUMENT, @what naming the option, for
 * one that is not. */
madrip_status named_check(const char *text, const char *what,
                          madrip_error *err);

/* @set called with the key and value of each of @name's lines of @text
 * (NAME in any case), in order; the others are let be.  Its error comes back
 * with the line's NAME.KEY before it. */
madrip_status named_apply(const char *text, const char *name, named_set set,
                          void *opaque, const char *what, madrip_error *err);

/* A drive's own settings, from its lines of drive_options. */
typedef struct named_drive {
    bool has_offset;
    int32_t offset; /* its read offset, if has_offset */
    int max_read;   /* the most sectors a read asks for; 0: not set */
} named_drive;

/* @name's lines of @text in @drive: offset, from -MADRIP_MAX_OFFSET to
 * MADRIP_MAX_OFFSET, and max-read, a number (which
 * madrip_drive_set_max_read() checks).  MADRIP_ERR_INVALID_ARGUMENT for
 * another key, or a value not a number in range. */
madrip_status named_drive_settings(const char *text, const char *name,
                                   named_drive *drive, madrip_error *err);

#endif
