/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * HTTP for the network providers, with libcurl.  A context keeps the
 * handles its requests were made with, and their connections, for its
 * next ones; each is one thread's at a time.  DNS lookups and TLS sessions
 * are shared by all of them.
 */

#ifndef MADRIP_HTTP_H
#define MADRIP_HTTP_H

#include "internal.h"
#include <madrip/core.h>

/* As MusicBrainz asks: the application, its version, and a contact. */
#define MADRIP_DEFAULT_USER_AGENT                                              \
    "madrip/" MADRIP_VERSION_STRING " ( https://github.com/nicosp/madrip )"

typedef struct madrip_http_response {
    long status; /* HTTP status: 200, 404... */
    char *body;  /* NUL-terminated */
    size_t size;
    /* The answer's Retry-After, in milliseconds from when it came (in
     * seconds or as a date, a day at most); -1 if it had none. */
    int64_t retry_after_ms;
} madrip_http_response;

/* GET @url.  Any HTTP status is a success here; the caller looks at it.
 * Fails with MADRIP_ERR_NETWORK if no answer came, MADRIP_ERR_CANCELLED if
 * @cancel asked to stop, MADRIP_ERR_OFFLINE if the context is offline, and
 * MADRIP_ERR_UNSUPPORTED without libcurl. */
madrip_status madrip_http_get(madrip_ctx *ctx, const char *url,
                              const char *accept, madrip_cancel_cb cancel,
                              void *opaque, madrip_http_response *response,
                              madrip_error *err);

/* MADRIP_ERR_OFFLINE if @ctx is offline (said in @err), else MADRIP_OK:
 * for a caller to check before it waits to make a request. */
madrip_status madrip_http_offline(madrip_ctx *ctx, madrip_error *err);

void madrip_http_response_free(madrip_http_response *response);

/* @s escaped for a URL's query: every byte but A-Z a-z 0-9 - . _ ~ as
 * %XX (RFC 3986). */
char *madrip_url_escape(const char *s);

/* Whether @s starts with @prefix, in ASCII letters of either case. */
static inline bool starts_nocase(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (madrip_ascii_tolower((unsigned char)*s) !=
            madrip_ascii_tolower((unsigned char)*prefix))
            return false;
    return true;
}

#endif
