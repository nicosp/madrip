/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include <madrip/core.h>

const char *madrip_status_string(madrip_status status)
{
    switch (status) {
    case MADRIP_OK:                    return "success";
    case MADRIP_ERR_INVALID_ARGUMENT:  return "invalid argument";
    case MADRIP_ERR_NO_MEMORY:         return "out of memory";
    case MADRIP_ERR_OPEN:              return "cannot open the drive or image";
    case MADRIP_ERR_NO_DISC:           return "no audio disc";
    case MADRIP_ERR_NOT_AUDIO:         return "not an audio track";
    case MADRIP_ERR_READ:              return "read error";
    case MADRIP_ERR_SINK:              return "the output failed";
    case MADRIP_ERR_CANCELLED:         return "cancelled";
    case MADRIP_ERR_NETWORK:           return "network error";
    case MADRIP_ERR_PARSE:             return "unexpected answer";
    case MADRIP_ERR_UNSUPPORTED:       return "not supported by this build";
    }
    return "unknown error";
}

const char *madrip_version(void)
{
    return MADRIP_VERSION_STRING;
}

madrip_status madrip_set_error(madrip_error *err, madrip_status status,
                               const char *fmt, ...)
{
    if (err) {
        va_list ap;
        err->status = status;
        va_start(ap, fmt);
        vsnprintf(err->message, sizeof(err->message), fmt, ap);
        va_end(ap);
    }
    return status;
}

void madrip_clear_error(madrip_error *err)
{
    if (err) {
        err->status = MADRIP_OK;
        err->message[0] = '\0';
    }
}

madrip_status madrip_error_forward(madrip_error *err, const madrip_error *from)
{
    if (err && err != from)
        *err = *from;
    return from->status;
}

char *madrip_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy)
        memcpy(copy, s, n);
    return copy;
}
