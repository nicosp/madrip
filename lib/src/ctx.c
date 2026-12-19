/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The context, and logging.
 *
 * Nothing in libmadrip is global but what its libraries force:
 *
 * - libcdio's log handler is one function for the whole process, and its
 *   default exits the process on errors.  It is replaced once, by
 *   cdio_handler(), which hands each message to the context the thread is
 *   working for: a thread-local that madrip_use_ctx() sets on entry to
 *   each call that can reach libcdio, and madrip_restore_ctx() puts back
 *   as it returns, so that a call made from a callback (another
 *   context's, say) leaves its caller's be, and no context is named once
 *   its call is over: a message from libcdio outside one goes nowhere.
 * - libcurl's global initialisation, which it counts itself
 *   (madrip_http_new() and madrip_http_free()).
 * - libcdio-paranoia's per-read callback takes no user pointer; read.c
 *   finds the read's statistics through a thread-local that lives as long
 *   as the read.
 */

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <cdio/logging.h>

#include "internal.h"
#include <madrip/core.h>
#include <madrip/metadata.h>

static MADRIP_THREAD_LOCAL madrip_ctx *current_ctx;

void madrip_log(const madrip_ctx *ctx, madrip_log_level level, const char *fmt,
                ...)
{
    if (!ctx || !ctx->log_handler)
        return;
    char message[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(message, sizeof(message), fmt, ap);
    va_end(ap);
    ctx->log_handler(ctx->log_opaque, level, message);
}

static void cdio_handler(cdio_log_level_t level, const char message[])
{
    /* libcdio logs as it fails: why it did is left for its caller. */
    int error = errno;
#ifdef _WIN32
    DWORD last_error = GetLastError();
#endif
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
    madrip_log(current_ctx, l, "libcdio: %s", message);
#ifdef _WIN32
    SetLastError(last_error);
#endif
    errno = error;
}

static madrip_once cdio_once = MADRIP_ONCE_INIT;

static void install_cdio_handler(void)
{
    cdio_log_set_handler(cdio_handler);
}

madrip_ctx *madrip_use_ctx(madrip_ctx *ctx)
{
    madrip_call_once(&cdio_once, install_cdio_handler);
    madrip_ctx *saved = current_ctx;
    current_ctx = ctx;
    return saved;
}

void madrip_restore_ctx(madrip_ctx *saved)
{
    current_ctx = saved;
}

madrip_ctx *madrip_ctx_new(madrip_error *err)
{
    madrip_ctx *c = calloc(1, sizeof(*c));
    if (!c) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    madrip_mutex_init(&c->lock);
    madrip_mutex_init(&c->musicbrainz_lock);
    c->network_timeout = MADRIP_NETWORK_TIMEOUT_DEFAULT;
    if (madrip_http_new(&c->http, err) != MADRIP_OK) {
        madrip_mutex_destroy(&c->musicbrainz_lock);
        madrip_mutex_destroy(&c->lock);
        free(c);
        return NULL;
    }
    /* libcdio's handler goes in now, before anything reaches libcdio. */
    madrip_call_once(&cdio_once, install_cdio_handler);
    madrip_clear_error(err);
    return c;
}

void madrip_free(void *ptr)
{
    free(ptr);
}

void madrip_ctx_free(madrip_ctx *ctx)
{
    if (!ctx)
        return;
    if (current_ctx == ctx)
        current_ctx = NULL;
    madrip_http_free(ctx->http);
    free(ctx->user_agent);
    free(ctx->offsets_server);
    free(ctx->offsets_data);
    madrip_mutex_destroy(&ctx->musicbrainz_lock);
    madrip_mutex_destroy(&ctx->lock);
    free(ctx);
}

void madrip_ctx_set_log_handler(madrip_ctx *ctx, madrip_log_cb handler,
                                void *handler_data)
{
    if (!ctx)
        return;
    ctx->log_handler = handler;
    ctx->log_opaque = handler_data;
}

madrip_status madrip_ctx_set_user_agent(madrip_ctx *ctx, const char *agent,
                                        madrip_error *err)
{
    if (!ctx)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context");
    char *copy = NULL;
    if (agent && *agent && !(copy = madrip_strdup(agent)))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    madrip_mutex_lock(&ctx->lock);
    free(ctx->user_agent);
    ctx->user_agent = copy;
    madrip_mutex_unlock(&ctx->lock);
    madrip_clear_error(err);
    return MADRIP_OK;
}

/* Printable, no '"', at most @max bytes: what a cue sheet's quoted
 * REM COMMENT and a log's first line take. */
static bool app_text(const char *s, size_t max)
{
    size_t n = 0;
    for (; s[n]; n++)
        if ((unsigned char)s[n] < 0x20 || s[n] == 0x7f || s[n] == '"')
            return false;
    return n > 0 && n <= max;
}

madrip_status madrip_ctx_set_application(madrip_ctx *ctx, const char *name,
                                         const char *version, madrip_error *err)
{
    if (!ctx)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context");
    if (name && !app_text(name, MADRIP_APP_NAME_MAX))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "an application name of 1 to %d bytes, "
                                "printable, without '\"'",
                                MADRIP_APP_NAME_MAX);
    if (name && version && !app_text(version, MADRIP_APP_VERSION_MAX))
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "an application version of 1 to %d bytes, "
                                "printable, without '\"'",
                                MADRIP_APP_VERSION_MAX);
    madrip_mutex_lock(&ctx->lock);
    snprintf(ctx->app_name, sizeof(ctx->app_name), "%s", name ? name : "");
    snprintf(ctx->app_version, sizeof(ctx->app_version), "%s",
             name && version ? version : "");
    madrip_mutex_unlock(&ctx->lock);
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_ctx_application(madrip_ctx *ctx, bool library, char *out,
                            size_t size)
{
    char name[MADRIP_APP_NAME_MAX + 1] = "",
                                    version[MADRIP_APP_VERSION_MAX + 1] = "";
    if (ctx) {
        madrip_mutex_lock(&ctx->lock);
        memcpy(name, ctx->app_name, sizeof(name));
        memcpy(version, ctx->app_version, sizeof(version));
        madrip_mutex_unlock(&ctx->lock);
    }
    if (!name[0])
        snprintf(out, size, "madrip %s", madrip_version());
    else if (library)
        snprintf(out, size, "%s%s%s (libmadrip %s)", name,
                 version[0] ? " " : "", version, madrip_version());
    else
        snprintf(out, size, "%s%s%s", name, version[0] ? " " : "", version);
}

madrip_status madrip_ctx_set_network_timeout(madrip_ctx *ctx, int seconds,
                                             madrip_error *err)
{
    if (!ctx)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no context");
    if (seconds < 0 || seconds > MADRIP_NETWORK_TIMEOUT_MAX)
        return madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "a network timeout of %d s: 1 to %d, or 0 "
                                "for the default",
                                seconds, MADRIP_NETWORK_TIMEOUT_MAX);
    madrip_mutex_lock(&ctx->lock);
    ctx->network_timeout = seconds ? seconds : MADRIP_NETWORK_TIMEOUT_DEFAULT;
    madrip_mutex_unlock(&ctx->lock);
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_ctx_set_offline(madrip_ctx *ctx, bool offline)
{
    if (!ctx)
        return;
    madrip_mutex_lock(&ctx->lock);
    ctx->offline = offline;
    madrip_mutex_unlock(&ctx->lock);
}
