/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "http.h"

static madrip_mutex agent_lock = MADRIP_MUTEX_INIT;
static char *user_agent; /* NULL: the default */

madrip_status madrip_set_user_agent(const char *agent, madrip_error *err)
{
    char *copy = NULL;
    if (agent && *agent && !(copy = madrip_strdup(agent)))
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    madrip_mutex_lock(&agent_lock);
    free(user_agent);
    user_agent = copy;
    madrip_mutex_unlock(&agent_lock);
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_http_response_free(madrip_http_response *response)
{
    if (response) {
        free(response->body);
        response->body = NULL;
        response->size = 0;
    }
}

#ifndef MADRIP_HAVE_CURL

madrip_status madrip_http_get(const char *url, const char *accept,
                              madrip_cancel_cb cancel, void *opaque,
                              madrip_http_response *response,
                              madrip_error *err)
{
    (void)url;
    (void)accept;
    (void)cancel;
    (void)opaque;
    memset(response, 0, sizeof(*response));
    return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                            "madrip was built without libcurl");
}

char *madrip_url_escape(const char *s)
{
    return madrip_strdup(s);
}

#else

#include <curl/curl.h>

/* The share handle and its locks, one per kind of data shared. */
static CURLSH *share;
static madrip_mutex share_locks[CURL_LOCK_DATA_LAST];
static madrip_once curl_once = MADRIP_ONCE_INIT;
static bool curl_ok;

static void lock_cb(CURL *handle, curl_lock_data data,
                    curl_lock_access access, void *user)
{
    (void)handle;
    (void)access;
    (void)user;
    madrip_mutex_lock(&share_locks[data]);
}

static void unlock_cb(CURL *handle, curl_lock_data data, void *user)
{
    (void)handle;
    (void)user;
    madrip_mutex_unlock(&share_locks[data]);
}

#ifndef _WIN32
static void cleanup_curl(void)
{
    if (share)
        curl_share_cleanup(share);
    share = NULL;
    curl_global_cleanup();
    madrip_mutex_lock(&agent_lock);
    free(user_agent);
    user_agent = NULL;
    madrip_mutex_unlock(&agent_lock);
}
#endif

/* Set up on the first request, not when the library loads: in a Windows
 * DLL that would run under the loader lock, where curl must not be set up
 * (or cleaned up, so on Windows process exit cleans up instead). */
static void init_curl(void)
{
    for (int i = 0; i < CURL_LOCK_DATA_LAST; i++)
        madrip_mutex_init(&share_locks[i]);
    if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK)
        return;
    curl_ok = true;
    if ((share = curl_share_init())) {
        curl_share_setopt(share, CURLSHOPT_LOCKFUNC, lock_cb);
        curl_share_setopt(share, CURLSHOPT_UNLOCKFUNC, unlock_cb);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_DNS);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
        curl_share_setopt(share, CURLSHOPT_SHARE, CURL_LOCK_DATA_CONNECT);
    }
#ifndef _WIN32
    atexit(cleanup_curl);
#endif
}

#define MAX_BODY (32u << 20)

struct body {
    char *data;
    size_t size, capacity;
    bool too_big;
};

static size_t write_cb(char *ptr, size_t size, size_t n, void *opaque)
{
    struct body *b = opaque;
    size_t bytes = size * n;
    if (b->size + bytes + 1 > MAX_BODY) {
        b->too_big = true;
        return 0;
    }
    if (b->size + bytes + 1 > b->capacity) {
        size_t cap = b->capacity ? b->capacity : 16384;
        while (cap < b->size + bytes + 1)
            cap *= 2;
        char *d = realloc(b->data, cap);
        if (!d)
            return 0;
        b->data = d;
        b->capacity = cap;
    }
    memcpy(b->data + b->size, ptr, bytes);
    b->size += bytes;
    b->data[b->size] = '\0';
    return bytes;
}

struct cancel {
    madrip_cancel_cb cb;
    void *opaque;
};

static int progress_cb(void *opaque, curl_off_t dltotal, curl_off_t dlnow,
                       curl_off_t ultotal, curl_off_t ulnow)
{
    (void)dltotal;
    (void)dlnow;
    (void)ultotal;
    (void)ulnow;
    struct cancel *c = opaque;
    return c->cb(c->opaque) ? 1 : 0;
}

madrip_status madrip_http_get(const char *url, const char *accept,
                              madrip_cancel_cb cancel, void *opaque,
                              madrip_http_response *response,
                              madrip_error *err)
{
    memset(response, 0, sizeof(*response));
    madrip_call_once(&curl_once, init_curl);
    if (!curl_ok)
        return madrip_set_error(err, MADRIP_ERR_NETWORK,
                                "libcurl could not be set up");

    CURL *curl = curl_easy_init();
    if (!curl)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");

    char agent[256];
    madrip_mutex_lock(&agent_lock);
    snprintf(agent, sizeof(agent), "%s",
             user_agent ? user_agent : "madrip/" MADRIP_VERSION_STRING);
    madrip_mutex_unlock(&agent_lock);

    struct curl_slist *headers = NULL;
    char accept_header[128];
    if (accept) {
        snprintf(accept_header, sizeof(accept_header), "Accept: %s", accept);
        headers = curl_slist_append(NULL, accept_header);
    }

    struct body body = {0};
    struct cancel c = {cancel, opaque};
    char errbuf[CURL_ERROR_SIZE] = "";

    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, agent);
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    if (share)
        curl_easy_setopt(curl, CURLOPT_SHARE, share);
#if LIBCURL_VERSION_NUM >= 0x075500
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
#endif
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
    /* Give up on a transfer slower than a byte a second for a minute. */
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    if (headers)
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    if (cancel) {
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, progress_cb);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &c);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    }

    madrip_log(MADRIP_LOG_DEBUG, "GET %s", url);
    CURLcode rc = curl_easy_perform(curl);
    madrip_status st = MADRIP_OK;
    if (rc == CURLE_ABORTED_BY_CALLBACK) {
        st = madrip_set_error(err, MADRIP_ERR_CANCELLED, "cancelled");
    } else if (body.too_big) {
        st = madrip_set_error(err, MADRIP_ERR_NETWORK,
                              "%s: the answer is over %u MiB", url,
                              MAX_BODY >> 20);
    } else if (rc != CURLE_OK) {
        st = madrip_set_error(err, MADRIP_ERR_NETWORK, "%s: %s", url,
                              errbuf[0] ? errbuf : curl_easy_strerror(rc));
    } else {
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response->status);
        if (!body.data && !(body.data = calloc(1, 1)))
            st = madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }

    if (st == MADRIP_OK) {
        response->body = body.data;
        response->size = body.size;
        madrip_log(MADRIP_LOG_DEBUG, "%ld, %zu bytes", response->status,
                   body.size);
        madrip_clear_error(err);
    } else {
        free(body.data);
    }
    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
    return st;
}

char *madrip_url_escape(const char *s)
{
    /* curl_easy_escape needs no handle since 7.82; keep working before. */
    madrip_call_once(&curl_once, init_curl);
    CURL *curl = curl_easy_init();
    char *e = curl ? curl_easy_escape(curl, s, 0) : NULL;
    char *copy = e ? madrip_strdup(e) : NULL;
    curl_free(e);
    if (curl)
        curl_easy_cleanup(curl);
    return copy;
}

#endif
