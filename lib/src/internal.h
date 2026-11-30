/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_INTERNAL_H
#define MADRIP_INTERNAL_H

#include <cdio/cdio.h>
#include <cdio/paranoia/cdda.h>

#include <madrip/madrip.h>

#include "compat.h"

typedef struct madrip_http madrip_http;

/* Everything libmadrip keeps between calls lives here: nothing in the
 * library is global but what its libraries force (see ctx.c). */
struct madrip_ctx {
    madrip_log_cb log_handler;
    void *log_opaque;

    /* For what follows, which threads share. */
    madrip_mutex lock;
    char *user_agent;
    /* MusicBrainz: when this context last asked it, under its own lock,
     * held while a request waits its turn. */
    madrip_mutex musicbrainz_lock;
    int64_t musicbrainz_last_ms;
    bool musicbrainz_asked;
    /* AccurateRip's drive offsets, fetched on first use. */
    char *offsets_server;
    char *offsets_data;
    size_t offsets_size;

    /* The curl share handle and its locks; NULL without libcurl. */
    madrip_http *http;
};

struct madrip_drive {
    madrip_ctx *ctx;
    CdIo_t *cdio;
    char *device;
    bool is_image;
    /* Opened on the first paranoia read, and kept: identifying the drive
     * reads the TOC again. */
    cdrom_drive_t *cdda;
    madrip_subchannel subchannel; /* found out on first use */
};

#if defined(__GNUC__)
#define MADRIP_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define MADRIP_PRINTF(fmt, args)
#endif

/* Say that this thread now works for @ctx: libcdio's messages, which its
 * process-wide log handler receives, go to @ctx's handler.  Every entry
 * point that can reach libcdio calls it first. */
void madrip_use_ctx(madrip_ctx *ctx);

void madrip_log(const madrip_ctx *ctx, madrip_log_level level,
                const char *fmt, ...) MADRIP_PRINTF(3, 4);

/* The HTTP state of a context (http.c). */
madrip_status madrip_http_new(madrip_http **http, madrip_error *err);
void madrip_http_free(madrip_http *http);

/* Record @status and a message in @err (which may be NULL); returns @status
 * so that callers can write "return madrip_set_error(err, ...);". */
madrip_status madrip_set_error(madrip_error *err, madrip_status status,
                               const char *fmt, ...) MADRIP_PRINTF(3, 4);

/* Clear @err for a call that succeeds. */
void madrip_clear_error(madrip_error *err);

/* Whether the data track from LSN @start begins with an Apple partition
 * map: a hybrid disc's HFS side, which madrip can only keep raw. */
bool madrip_data_track_has_hfs(madrip_drive *drive, int32_t start);

/* @n bytes of @name as one safe component of a path (no separators, no
 * "." or "..", nothing Windows refuses), allocated; NULL without memory. */
char *madrip_path_component(const char *name, size_t n);

/* CRC-32 (IEEE, zlib's): start with 0, pass the result back in. */
uint32_t madrip_crc32(uint32_t crc, const void *data, size_t size);

char *madrip_strdup(const char *s);

#endif
