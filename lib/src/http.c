/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    return offline ? madrip_fail(err, MADRIP_ERR_OFFLINE, MADRIP_E_OFFLINE,
                                 N_("offline: nothing is asked of the network"))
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
    response->retry_after_ms = -1;
    return madrip_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_E_BUILT_WITHOUT,
                       N_("%s needs %s, and this madrip was built without it"),
                       "the network", "libcurl");
}

#else

#include <curl/curl.h>

/* What a request is made with: one thread's at a time.  The connections it
 * has made, kept open, are the multi handle's. */
struct link {
    CURL *easy;
    CURLM *multi;
};

/* Links no request is using, at most. */
#define MAX_IDLE 4

/* A context's share handle and its locks, one per kind of data shared
 * (names and TLS sessions; not connections, which libcurl cannot share
 * among threads at once), and its idle links, the last used last. */
struct madrip_http {
    CURLSH *share;
    madrip_mutex locks[CURL_LOCK_DATA_LAST];
    madrip_mutex idle_lock;
    struct link idle[MAX_IDLE];
    int idle_count;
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
        return madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_NO_MEMORY,
                           N_("out of memory"));
    madrip_http *h = calloc(1, sizeof(*h));
    if (!h) {
        curl_global_cleanup();
        return madrip_fail_memory(err);
    }
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++)
        madrip_mutex_init(&h->locks[i]);
    madrip_mutex_init(&h->idle_lock);
    if ((h->share = curl_share_init())) {
        curl_share_setopt(h->share, CURLSHOPT_LOCKFUNC, lock_cb);
        curl_share_setopt(h->share, CURLSHOPT_UNLOCKFUNC, unlock_cb);
        curl_share_setopt(h->share, CURLSHOPT_USERDATA, h);
        curl_share_setopt(h->share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(h->share, CURLSHOPT_SHARE,
                          CURL_LOCK_DATA_SSL_SESSION);
    }
    *http = h;
    return MADRIP_OK;
}

static void link_close(struct link *l)
{
    if (l->easy)
        curl_easy_cleanup(l->easy);
    if (l->multi)
        curl_multi_cleanup(l->multi);
    l->easy = NULL;
    l->multi = NULL;
}

/* An idle link, or a new one; false if out of memory. */
static bool link_take(madrip_http *http, struct link *l)
{
    l->easy = NULL;
    l->multi = NULL;
    madrip_mutex_lock(&http->idle_lock);
    if (http->idle_count)
        *l = http->idle[--http->idle_count];
    madrip_mutex_unlock(&http->idle_lock);
    if (l->easy) {
        curl_easy_reset(l->easy);
        return true;
    }
    if ((l->easy = curl_easy_init()) && (l->multi = curl_multi_init()))
        return true;
    link_close(l);
    return false;
}

/* @l, its request over, for the next one. */
static void link_give(madrip_http *http, struct link *l)
{
    madrip_mutex_lock(&http->idle_lock);
    bool kept = http->idle_count < MAX_IDLE;
    if (kept)
        http->idle[http->idle_count++] = *l;
    madrip_mutex_unlock(&http->idle_lock);
    if (!kept)
        link_close(l);
}

void madrip_http_free(madrip_http *http)
{
    if (!http)
        return;
    while (http->idle_count)
        link_close(&http->idle[--http->idle_count]);
    madrip_mutex_destroy(&http->idle_lock);
    if (http->share)
        curl_share_cleanup(http->share);
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++)
        madrip_mutex_destroy(&http->locks[i]);
    free(http);
    curl_global_cleanup();
}

/* The most of an answer taken, once decompressed: an image or a list of
 * drives; and text to parse (XML, JSON), which takes many times its size
 * in memory. */
#define MAX_BODY (32u << 20)
#define MAX_TEXT (8u << 20)

struct body {
    madrip_bytes bytes; /* NUL-terminated once the transfer is done */
    size_t max;
    bool too_big;
};

static size_t write_cb(char *ptr, size_t size, size_t n, void *opaque)
{
    struct body *b = opaque;
    size_t bytes = size * n;
    if (b->bytes.len + bytes + 1 > b->max) {
        b->too_big = true;
        return 0;
    }
    madrip_bytes_put(&b->bytes, ptr, bytes);
    return b->bytes.failed ? 0 : bytes;
}

/* Whether @s starts with @prefix, in ASCII letters of either case. */
static bool starts_nocase(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (madrip_ascii_tolower((unsigned char)*s) !=
            madrip_ascii_tolower((unsigned char)*prefix))
            return false;
    return true;
}

/* A Retry-After of more than a day is a day. */
#define MAX_RETRY_AFTER_MS (24 * 3600 * INT64_C(1000))

/* A Retry-After header's value, in milliseconds from now: seconds, or an
 * HTTP date; -1 if it is neither. */
static int64_t retry_after(const char *value)
{
    while (*value == ' ' || *value == '\t')
        value++;
    if (*value >= '0' && *value <= '9') {
        int64_t seconds = 0;
        for (; *value >= '0' && *value <= '9'; value++) {
            seconds = seconds * 10 + (*value - '0');
            if (seconds > MAX_RETRY_AFTER_MS / 1000)
                return MAX_RETRY_AFTER_MS;
        }
        return seconds * 1000;
    }
    time_t when = curl_getdate(value, NULL);
    if (when == (time_t)-1)
        return -1;
    double ms = difftime(when, time(NULL)) * 1000.0;
    if (ms <= 0)
        return 0;
    return ms > (double)MAX_RETRY_AFTER_MS ? MAX_RETRY_AFTER_MS : (int64_t)ms;
}

/* The answer's Retry-After: each status line (a redirect's, then the
 * answer's) starts again without one. */
static size_t header_cb(char *buffer, size_t size, size_t n, void *opaque)
{
    int64_t *retry = opaque;
    size_t bytes = size * n;
    char line[256];
    size_t len = bytes < sizeof(line) - 1 ? bytes : sizeof(line) - 1;
    memcpy(line, buffer, len);
    line[len] = '\0';
    while (len && (line[len - 1] == '\r' || line[len - 1] == '\n'))
        line[--len] = '\0';
    if (starts_nocase(line, "HTTP/"))
        *retry = -1;
    else if (starts_nocase(line, "Retry-After:"))
        *retry = retry_after(line + 12);
    return bytes;
}

/* How often a request polls its cancel callback, in milliseconds. */
#define CANCEL_POLL_MS 100

/* @l's request, polling @cancel every CANCEL_POLL_MS as it goes: through
 * the name's lookup and the connection too, which libcurl's progress
 * callback is not called in.  *cancelled is set if it was. */
static CURLcode perform(struct link *l, madrip_cancel_cb cancel, void *opaque,
                        bool *cancelled)
{
    *cancelled = false;
    if (cancel && cancel(opaque)) {
        *cancelled = true;
        return CURLE_ABORTED_BY_CALLBACK;
    }
    if (curl_multi_add_handle(l->multi, l->easy) != CURLM_OK)
        return CURLE_OUT_OF_MEMORY;
    CURLcode rc = CURLE_OK;
    for (;;) {
        int running = 0;
        CURLMcode mc = curl_multi_perform(l->multi, &running);
        if (mc == CURLM_OK && running)
            mc = curl_multi_poll(l->multi, NULL, 0, CANCEL_POLL_MS, NULL);
        if (mc != CURLM_OK) {
            rc = mc == CURLM_OUT_OF_MEMORY ? CURLE_OUT_OF_MEMORY
                                           : CURLE_FAILED_INIT;
            break;
        }
        if (!running) {
            int left;
            for (CURLMsg *m; (m = curl_multi_info_read(l->multi, &left));)
                if (m->msg == CURLMSG_DONE && m->easy_handle == l->easy)
                    rc = m->data.result;
            break;
        }
        if (cancel && cancel(opaque)) {
            *cancelled = true;
            rc = CURLE_ABORTED_BY_CALLBACK;
            break;
        }
    }
    curl_multi_remove_handle(l->multi, l->easy);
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

    struct link l;
    if (!http || !link_take(http, &l))
        return madrip_fail_memory(err);
    CURL *curl = l.easy;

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
    bool text = accept && (strstr(accept, "/xml") || strstr(accept, "/json"));
    body.max = text ? MAX_TEXT : MAX_BODY;
    char errbuf[CURL_ERROR_SIZE] = "";

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (http->share)
        curl_easy_setopt(curl, CURLOPT_SHARE, http->share);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    /* From https, never to http. */
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR,
                     starts_nocase(url, "https:") ? "https" : "http,https");
#endif
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    /* The context's timeout: to connect, then for a transfer slower than
     * a byte a second. */
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, timeout);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, timeout);
    /* And one that trickles, in all. */
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, timeout * 20);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    int64_t retry = -1;
    curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, header_cb);
    curl_easy_setopt(curl, CURLOPT_HEADERDATA, &retry);
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

    madrip_log(ctx, MADRIP_LOG_DEBUG, "GET %s", url);
    bool cancelled;
    CURLcode rc = perform(&l, cancel, opaque, &cancelled);
    madrip_status st = MADRIP_OK;
    if (cancelled) {
        st = madrip_fail_cancelled(err);
    } else if (body.too_big) {
        st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_ANSWER_TOO_BIG,
                         N_("%s: the answer is over %u MiB"), url,
                         (unsigned)(body.max >> 20));
    } else if (body.bytes.failed) {
        st = madrip_fail_memory(err);
    } else if (rc != CURLE_OK) {
        st = madrip_fail(err, MADRIP_ERR_NETWORK, MADRIP_E_NETWORK,
                         N_("%s: no answer (%s)"), url,
                         errbuf[0] ? errbuf : curl_easy_strerror(rc));
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response->status);
        madrip_bytes_put(&body.bytes, "", 1);
        if (body.bytes.failed)
            st = madrip_fail_memory(err);
    }

    if (st == MADRIP_OK) {
        response->retry_after_ms = retry;
        response->body = (char *)body.bytes.data;
        response->size = body.bytes.len - 1; /* the NUL left out */
        madrip_log(ctx, MADRIP_LOG_DEBUG, "%ld, %lu bytes", response->status,
                   (unsigned long)response->size);
        madrip_clear_error(err);
    } else {
        free(body.bytes.data);
    }
    curl_easy_reset(curl); /* the options' pointers are this call's */
    curl_slist_free_all(headers);
    link_give(http, &l);
    return st;
}

#endif
