/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include <madrip/core.h>

const char *madrip_status_string(madrip_status status)
{
    switch (status) {
    case MADRIP_OK:
        return "success";
    case MADRIP_ERR_INVALID_ARGUMENT:
        return "invalid argument";
    case MADRIP_ERR_NO_MEMORY:
        return "out of memory";
    case MADRIP_ERR_OPEN:
        return "cannot open the drive or image";
    case MADRIP_ERR_NO_DISC:
        return "no audio disc";
    case MADRIP_ERR_NOT_AUDIO:
        return "not an audio track";
    case MADRIP_ERR_READ:
        return "read error";
    case MADRIP_ERR_SINK:
        return "the output failed";
    case MADRIP_ERR_CANCELLED:
        return "cancelled";
    case MADRIP_ERR_NETWORK:
        return "network error";
    case MADRIP_ERR_PARSE:
        return "unexpected answer";
    case MADRIP_ERR_UNSUPPORTED:
        return "not supported";
    case MADRIP_ERR_PERMISSION:
        return "permission denied";
    case MADRIP_ERR_NOT_FOUND:
        return "no such file, directory or drive";
    case MADRIP_ERR_WRITE:
        return "cannot write";
    case MADRIP_ERR_EXISTS:
        return "a file is there already";
    case MADRIP_ERR_STATE:
        return "not now: called out of order";
    case MADRIP_ERR_OFFLINE:
        return "offline";
    }
    return "unknown error";
}

madrip_status madrip_errno_status(int error, madrip_status otherwise)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return MADRIP_ERR_NOT_FOUND;
    case EACCES:
    case EPERM:
#ifdef EROFS
    case EROFS:
#endif
        return MADRIP_ERR_PERMISSION;
    default:
        return otherwise;
    }
}

const char *madrip_version(void)
{
    return MADRIP_VERSION_STRING;
}

bool madrip_check_version(int major, int minor, int micro)
{
    if (major != MADRIP_VERSION_MAJOR)
        return false;
    if (minor != MADRIP_VERSION_MINOR)
        return minor < MADRIP_VERSION_MINOR;
    return micro <= MADRIP_VERSION_MICRO;
}

bool madrip_sized_in(void *out, size_t size, const void *in, size_t first)
{
    size_t in_size;
    if (!in)
        return false;
    memcpy(&in_size, in, sizeof(in_size));
    if (in_size < first)
        return false;
    memcpy(out, in, first);
    memcpy(out, &size, sizeof(size));
    return true;
}

void *madrip_result_dup(const void *result, size_t size, madrip_error *err)
{
    void *copy = malloc(size);
    if (!copy) {
        madrip_fail_memory(err);
        return NULL;
    }
    memcpy(copy, result, size);
    return copy;
}

void madrip_sized_out(void *out, size_t size, const void *full,
                      size_t full_size)
{
    memcpy(out, full, size < full_size ? size : full_size);
    memcpy(out, &size, sizeof(size));
}

size_t madrip_utf8_sequence(const unsigned char *d, size_t left)
{
    size_t n = d[0] < 0x80   ? 1
               : d[0] < 0xC2 ? 0
               : d[0] < 0xE0 ? 2
               : d[0] < 0xF0 ? 3
               : d[0] < 0xF5 ? 4
                             : 0;
    if (!n || n > left)
        return 0;
    for (size_t i = 1; i < n; i++)
        if ((d[i] & 0xC0) != 0x80)
            return 0;
    if ((d[0] == 0xE0 && d[1] < 0xA0) || (d[0] == 0xED && d[1] >= 0xA0) ||
        (d[0] == 0xF0 && d[1] < 0x90) || (d[0] == 0xF4 && d[1] >= 0x90))
        return 0;
    return n;
}

/* A control character (C0, DEL or C1) at @d, of a sequence of @n bytes. */
static bool control(const unsigned char *d, size_t n)
{
    return (n == 1 && (d[0] < 0x20 || d[0] == 0x7F)) ||
           (n == 2 && d[0] == 0xC2 && d[1] < 0xA0);
}

char *madrip_text(const char *s, bool controls)
{
    const unsigned char *d = (const unsigned char *)s;
    size_t left = strlen(s), o = 0;
    char *out = malloc(3 * left + 1);
    if (!out)
        return NULL;
    while (left) {
        size_t n = madrip_utf8_sequence(d, left);
        if (!n) {
            memcpy(out + o, "\xEF\xBF\xBD", 3); /* U+FFFD */
            o += 3;
            n = 1;
        } else if (!controls && control(d, n)) {
            out[o++] = ' ';
        } else {
            memcpy(out + o, d, n);
            o += n;
        }
        d += n;
        left -= n;
    }
    out[o] = '\0';
    return out;
}

void madrip_plain(char *s)
{
    unsigned char *d = (unsigned char *)s;
    for (; *d; d++) {
        size_t n = d[0] == 0xC2 && d[1] ? 2 : 1;
        if (*d != '\n' && *d != '\t' && control(d, n))
            memset(d, '?', n);
    }
}

char *madrip_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy)
        memcpy(copy, s, n);
    return copy;
}

void madrip_free_const(const void *p)
{
    union {
        const void *c;
        void *m;
    } u = {p};
    free(u.m);
}

madrip_status madrip_pcm_feed(madrip_pcm_sink sink, void *sink_data,
                              const int16_t *samples, size_t frames,
                              madrip_error *err)
{
    madrip_error e;
    madrip_clear_error(&e);
    madrip_status st = sink(sink_data, samples, frames, &e);
    if (st == MADRIP_OK)
        return MADRIP_OK;
    if (e.status == MADRIP_OK || !e.message[0])
        return madrip_fail(err, st, MADRIP_E_SINK,
                           N_("the audio's receiver failed: %s"),
                           madrip_status_string(st));
    return madrip_error_forward(err, &e);
}

void madrip_fetch_options_init_sized(madrip_fetch_options *options, size_t size)
{
    if (!options || size < sizeof(options->size))
        return;
    memset(options, 0, size);
    options->size = size;
}

/* The first version's fields, 0.1's: all of them. */
#define FETCH_OPTIONS_FIRST MADRIP_FIELD_END(madrip_fetch_options, cancel_data)

bool madrip_fetch_options_in(const madrip_fetch_options *options,
                             madrip_fetch_options *out, madrip_error *err)
{
    madrip_fetch_options_init(out);
    if (!options ||
        madrip_sized_in(out, sizeof(*out), options, FETCH_OPTIONS_FIRST))
        return true;
    madrip_fail_arguments(err, __func__);
    return false;
}
