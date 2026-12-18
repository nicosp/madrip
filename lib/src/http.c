/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>

#include "bytes.h"
#include "compat.h"
#include "http.h"

#include <madrip/core.h>

void madrip_http_response_free(madrip_http_response *response)
{
    if (response) {
        free(response->body);
        response->body = NULL;
        response->size = 0;
    }
}

char *madrip_url_escape(const char *s)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t n = strlen(s);
    char *out = malloc(3 * n + 1), *o = out;
    if (!out)
        return NULL;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_' ||
            c == '~') {
            *o++ = (char)c;
        } else {
            *o++ = '%';
            *o++ = hex[c >> 4];
            *o++ = hex[c & 15];
        }
    }
    *o = '\0';
    return out;
}

madrip_status madrip_http_offline(madrip_ctx *ctx, madrip_error *err)
{
    madrip_mutex_lock(&ctx->lock);
    bool offline = ctx->offline;
    madrip_mutex_unlock(&ctx->lock);
    return offline ? madrip_set_error(err, MADRIP_ERR_OFFLINE,
                                      "offline: nothing is asked of the "
                                      "network")
                   : MADRIP_OK;
}

#ifndef MADRIP_HAVE_CURL

madrip_status madrip_http_new(madrip_http **http, madrip_error *err)
{
    (void)err;
    *http = NULL;
    return MADRIP_OK;
}

void madrip_http_free(madrip_http *http)
{
    (void)http;
}

madrip_status madrip_http_get(madrip_ctx *ctx, const char *url,
                              const char *accept, madrip_cancel_cb cancel,
                              void *opaque, madrip_http_response *response,
                              madrip_error *err)
{
    madrip_status st = madrip_http_offline(ctx, err);
    if (st != MADRIP_OK)
        return st;
    (void)url;
    (void)accept;
    (void)cancel;
    (void)opaque;
    memset(response, 0, sizeof(*response));
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "madrip was built without libcurl");
}

#else

#include <curl/curl.h>

/* A context's share handle and its locks, one per kind of data shared. */
struct madrip_http {
    CURLSH *share;
    madrip_mutex locks[CURL_LOCK_DATA_LAST];
};

static void lock_cb(CURL *handle, curl_lock_data data, curl_lock_access access,
                    void *user)
{
    (void)handle;
    (void)access;
    madrip_http *h = user;
    madrip_mutex_lock(&h->locks[data]);
}

static void unlock_cb(CURL *handle, curl_lock_data data, void *user)
{
    (void)handle;
    madrip_http *h = user;
    madrip_mutex_unlock(&h->locks[data]);
}

/* libcurl's global set-up is its own, and counted: each context takes it
 * and gives it back.  It is thread-safe from libcurl 7.84, which the build
 * requires (built with atomics or SRWLOCK, as every platform madrip builds
 * for has), so contexts may be made and freed on any thread. */
madrip_status madrip_http_new(madrip_http **http, madrip_error *err)
{
    *http = NULL;
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return madrip_set_error(err, MADRIP_ERR_NETWORK,
                                "libcurl could not be set up");
    madrip_http *h = calloc(1, sizeof(*h));
    if (!h) {
        curl_global_cleanup();
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++)
        madrip_mutex_init(&h->locks[i]);
    if ((h->share = curl_share_init())) {
        curl_share_setopt(h->share, CURLSHOPT_LOCKFUNC, lock_cb);
        curl_share_setopt(h->share, CURLSHOPT_UNLOCKFUNC, unlock_cb);
        curl_share_setopt(h->share, CURLSHOPT_USERDATA, h);
        curl_share_setopt(h->share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(h->share, CURLSHOPT_SHARE,
                          CURL_LOCK_DATA_SSL_SESSION);
        curl_share_setopt(h->share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
    }
    *http = h;
    return MADRIP_OK;
}

void madrip_http_free(madrip_http *http)
{
    if (!http)
        return;
    if (http->share)
        curl_share_cleanup(http->share);
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++)
        madrip_mutex_destroy(&http->locks[i]);
    free(http);
    curl_global_cleanup();
}

#define MAX_BODY (32u << 20)

struct body {
    madrip_bytes bytes; /* NUL-terminated once the transfer is done */
    bool too_big;
};

static size_t write_cb(char *ptr, size_t size, size_t n, void *opaque)
{
    struct body *b = opaque;
    size_t bytes = size * n;
    if (b->bytes.len + bytes + 1 > MAX_BODY) {
        b->too_big = true;
        return 0;
    }
    madrip_bytes_put(&b->bytes, ptr, bytes);
    return b->bytes.failed ? 0 : bytes;
}

/* How often a request polls its cancel callback, in milliseconds. */
#define CANCEL_POLL_MS 100

/* curl_easy_perform(), but polling @cancel every CANCEL_POLL_MS as it goes:
 * through the name's lookup and the connection too, which libcurl's
 * progress callback is not called in.  *cancelled is set if it was. */
static CURLcode perform(CURL *curl, madrip_cancel_cb cancel, void *opaque,
                        bool *cancelled)
{
    *cancelled = false;
    if (!cancel)
        return curl_easy_perform(curl);
    if (cancel(opaque)) {
        *cancelled = true;
        return CURLE_ABORTED_BY_CALLBACK;
    }
    CURLM *multi = curl_multi_init();
    if (!multi)
        return CURLE_OUT_OF_MEMORY;
    if (curl_multi_add_handle(multi, curl) != CURLM_OK) {
        curl_multi_cleanup(multi);
        return CURLE_OUT_OF_MEMORY;
    }
    CURLcode rc = CURLE_OK;
    for (;;) {
        int running = 0;
        CURLMcode mc = curl_multi_perform(multi, &running);
        if (mc == CURLM_OK && running)
            mc = curl_multi_poll(multi, NULL, 0, CANCEL_POLL_MS, NULL);
        if (mc != CURLM_OK) {
            rc = mc == CURLM_OUT_OF_MEMORY ? CURLE_OUT_OF_MEMORY
                                           : CURLE_FAILED_INIT;
            break;
        }
        if (!running) {
            int left;
            for (CURLMsg *m; (m = curl_multi_info_read(multi, &left));)
                if (m->msg == CURLMSG_DONE && m->easy_handle == curl)
                    rc = m->data.result;
            break;
        }
        if (cancel(opaque)) {
            *cancelled = true;
            rc = CURLE_ABORTED_BY_CALLBACK;
            break;
        }
    }
    curl_multi_remove_handle(multi, curl);
    curl_multi_cleanup(multi);
    return rc;
}

madrip_status madrip_http_get(madrip_ctx *ctx, const char *url,
                              const char *accept, madrip_cancel_cb cancel,
                              void *opaque, madrip_http_response *response,
                              madrip_error *err)
{
    memset(response, 0, sizeof(*response));
    madrip_status off = madrip_http_offline(ctx, err);
    if (off != MADRIP_OK)
        return off;
    madrip_http *http = ctx->http;

    CURL *curl = curl_easy_init();
    if (!curl)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    char agent[256];
    madrip_mutex_lock(&ctx->lock);
    snprintf(agent, sizeof(agent), "%s",
             ctx->user_agent ? ctx->user_agent : MADRIP_DEFAULT_USER_AGENT);
    long timeout = ctx->network_timeout;
    madrip_mutex_unlock(&ctx->lock);

    struct curl_slist *headers = NULL;
    char accept_header[128];
    if (accept) {
        snprintf(accept_header, sizeof(accept_header), "Accept: %s", accept);
        headers = curl_slist_append(NULL, accept_header);
    }

    struct body body = {0};
    char errbuf[CURL_ERROR_SIZE] = "";

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (http && http->share)
        curl_easy_setopt(curl, CURLOPT_SHARE, http->share);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#endif
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    /* The context's timeout: to connect, then for a transfer slower than
     * a byte a second. */
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, timeout);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, timeout);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    madrip_log(ctx, MADRIP_LOG_DEBUG, "GET %s", url);
    bool cancelled;
    CURLcode rc = perform(curl, cancel, opaque, &cancelled);
    madrip_status st = MADRIP_OK;
    if (cancelled) {
        st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
    } else if (body.too_big) {
        st = madrip_set_error(err, MADRIP_ERR_NETWORK,
                              "%s: the answer is over %u MiB", url,
                              MAX_BODY >> 20);
    } else if (body.bytes.failed) {
        st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    } else if (rc != CURLE_OK) {
        st = madrip_set_error(err, MADRIP_ERR_NETWORK, "%s: %s", url,
                              errbuf[0] ? errbuf : curl_easy_strerror(rc));
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response->status);
        madrip_bytes_put(&body.bytes, "", 1);
        if (body.bytes.failed)
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }

    if (st == MADRIP_OK) {
        response->body = (char *)body.bytes.data;
        response->size = body.bytes.len - 1; /* the NUL left out */
        madrip_log(ctx, MADRIP_LOG_DEBUG, "%ld, %lu bytes", response->status,
                   (unsigned long)response->size);
        madrip_clear_error(err);
    } else {
        free(body.bytes.data);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return st;
}

#endif
