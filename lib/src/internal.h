/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MADRIP_INTERNAL_H
#define MADRIP_INTERNAL_H

#include <cdio/cdio.h>
#include <cdio/paranoia/cdda.h>

#include <madrip/madrip.h>

struct madrip_drive {
    CdIo_t *cdio;
    char *device;
    bool is_image;
    /* Opened on the first paranoia read, and kept: identifying the drive
     * reads the TOC again. */
    cdrom_drive_t *cdda;
};

#if defined(__GNUC__)
#define MADRIP_PRINTF(fmt, args) __attribute__((format(printf, fmt, args)))
#else
#define MADRIP_PRINTF(fmt, args)
#endif

/* Replace libcdio's log handler, which exits on errors; idempotent and
 * thread-safe.  Every entry point that can reach libcdio first calls it. */
void madrip_init(void);
void madrip_checksum_tables_init(void);

void madrip_log(madrip_log_level level, const char *fmt, ...)
    MADRIP_PRINTF(2, 3);

/* Record @status and a message in @err (which may be NULL); returns @status
 * so that callers can write "return madrip_set_error(err, ...);". */
madrip_status madrip_set_error(madrip_error *err, madrip_status status,
                               const char *fmt, ...) MADRIP_PRINTF(3, 4);

/* Clear @err for a call that succeeds. */
void madrip_clear_error(madrip_error *err);

char *madrip_strdup(const char *s);

#endif
