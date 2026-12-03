/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _XOPEN_SOURCE 700 /* realpath */
#endif

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "watchqueue.h"

void watch_queue_init(struct watch_queue *q)
{
    memset(q, 0, sizeof(*q));
#ifdef _WIN32
    InitializeCriticalSection(&q->lock);
    InitializeConditionVariable(&q->more);
#else
    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->more, NULL);
#endif
}

void watch_queue_destroy(struct watch_queue *q)
{
#ifdef _WIN32
    DeleteCriticalSection(&q->lock);
#else
    pthread_cond_destroy(&q->more);
    pthread_mutex_destroy(&q->lock);
#endif
}

static void lock(struct watch_queue *q)
{
#ifdef _WIN32
    EnterCriticalSection(&q->lock);
#else
    pthread_mutex_lock(&q->lock);
#endif
}

static void unlock(struct watch_queue *q)
{
#ifdef _WIN32
    LeaveCriticalSection(&q->lock);
#else
    pthread_mutex_unlock(&q->lock);
#endif
}

void watch_queue_put(struct watch_queue *q, madrip_watch_event event,
                     const char *device)
{
    lock(q);
    if (event == MADRIP_WATCH_REMOVED) {
        /* A disc put in and out before it was seen to: not to rip. */
        for (size_t i = 0; i < q->count; i++) {
            if (q->news[i].event == MADRIP_WATCH_ARRIVED &&
                strcmp(q->news[i].device, device) == 0) {
                memmove(&q->news[i], &q->news[i + 1],
                        (q->count - i - 1) * sizeof(q->news[0]));
                q->count--;
                i--;
            }
        }
    }
    if (q->count < WATCH_QUEUE) {
        struct watch_news *n = &q->news[q->count++];
        n->event = event;
        snprintf(n->device, sizeof(n->device), "%s", device);
    } else {
        q->dropped++;
    }
#ifdef _WIN32
    WakeConditionVariable(&q->more);
#else
    pthread_cond_signal(&q->more);
#endif
    unlock(q);
}

bool watch_queue_next(struct watch_queue *q, struct watch_news *out, int ms)
{
    lock(q);
    if (!q->count && ms > 0) {
#ifdef _WIN32
        SleepConditionVariableCS(&q->more, &q->lock, (DWORD)ms);
#else
        struct timespec until;
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_nsec += (long)ms * 1000000L;
        until.tv_sec += until.tv_nsec / 1000000000L;
        until.tv_nsec %= 1000000000L;
        pthread_cond_timedwait(&q->more, &q->lock, &until);
#endif
    }
    bool got = q->count > 0;
    if (got) {
        *out = q->news[0];
        memmove(&q->news[0], &q->news[1], (q->count - 1) * sizeof(q->news[0]));
        q->count--;
    }
    unlock(q);
    return got;
}

bool watch_same_drive(const char *a, const char *b)
{
#ifdef _WIN32
    return _stricmp(a, b) == 0;
#else
    if (strcmp(a, b) == 0)
        return true;
    char ra[PATH_MAX], rb[PATH_MAX];
    return realpath(a, ra) && realpath(b, rb) && strcmp(ra, rb) == 0;
#endif
}

static size_t find_ripped(const struct watch_queue *q, const char *device)
{
    for (size_t i = 0; i < q->ripped_count; i++)
        if (watch_same_drive(q->ripped[i], device))
            return i;
    return q->ripped_count;
}

void watch_queue_ripped(struct watch_queue *q, const char *device)
{
    if (find_ripped(q, device) < q->ripped_count)
        return;
    if (q->ripped_count == WATCH_RIPPED) /* the oldest forgotten */
        memmove(&q->ripped[0], &q->ripped[1],
                --q->ripped_count * sizeof(q->ripped[0]));
    snprintf(q->ripped[q->ripped_count++], sizeof(q->ripped[0]), "%s", device);
}

enum watch_action watch_queue_action(struct watch_queue *q,
                                     const struct watch_news *n,
                                     const char *only)
{
    if (n->event == MADRIP_WATCH_REMOVED ||
        n->event == MADRIP_WATCH_DRIVE_REMOVED) {
        size_t i = find_ripped(q, n->device);
        if (i < q->ripped_count) {
            memmove(&q->ripped[i], &q->ripped[i + 1],
                    (q->ripped_count - i - 1) * sizeof(q->ripped[0]));
            q->ripped_count--;
        }
        return WATCH_NOTHING;
    }
    if (n->event != MADRIP_WATCH_ARRIVED ||
        (only && !watch_same_drive(only, n->device)))
        return WATCH_NOTHING;
    return find_ripped(q, n->device) < q->ripped_count ? WATCH_RIPPED_ALREADY
                                                       : WATCH_RIP;
}
