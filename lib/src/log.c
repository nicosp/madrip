/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdarg.h>
#include <stdio.h>

#include <cdio/logging.h>

#include "internal.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

static madrip_log_cb log_handler;
static void *log_opaque;

void madrip_set_log_handler(madrip_log_cb handler, void *opaque)
{
    madrip_init();
    log_handler = handler;
    log_opaque = opaque;
}

void madrip_log(madrip_log_level level, const char *fmt, ...)
{
    madrip_log_cb handler = log_handler;
    if (!handler)
        return;
    char message[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    handler(log_opaque, level, message);
}

/* libcdio's default handler prints, and exits the process on errors. */
static void cdio_handler(cdio_log_level_t level, const char message[])
{
    madrip_log_level l;
    switch (level) {
    case CDIO_LOG_DEBUG:
        l = MADRIP_LOG_DEBUG;
        break;
    case CDIO_LOG_INFO:
        l = MADRIP_LOG_INFO;
        break;
    case CDIO_LOG_WARN:
        l = MADRIP_LOG_WARNING;
        break;
    default:
        l = MADRIP_LOG_ERROR;
        break;
    }
    madrip_log(l, "libcdio: %s", message);
}

static void install(void)
{
    cdio_log_set_handler(cdio_handler);
    madrip_checksum_tables_init();
}

#ifdef _WIN32
static INIT_ONCE once = INIT_ONCE_STATIC_INIT;

static BOOL CALLBACK install_once(PINIT_ONCE o, PVOID param, PVOID *ctx)
{
    (void)o;
    (void)param;
    (void)ctx;
    install();
    return TRUE;
}

void madrip_init(void)
{
    InitOnceExecuteOnce(&once, install_once, NULL, NULL);
}
#else
static pthread_once_t once = PTHREAD_ONCE_INIT;

void madrip_init(void)
{
    pthread_once(&once, install);
}
#endif
