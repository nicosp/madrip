/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip watch's news, from the watch's thread to the main one, and what
 * --rip does with it: a disc put in and taken out before it is seen to is
 * not ripped, and a disc ripped is not ripped again until it is taken out.
 * Apart from main.c so that tests/test_watchqueue.c can drive it without
 * a drive.
 */

#ifndef MADRIP_CLI_WATCHQUEUE_H
#define MADRIP_CLI_WATCHQUEUE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#endif

#include <madrip/watch.h>

#define WATCH_QUEUE 32  /* news waiting */
#define WATCH_RIPPED 16 /* drives whose disc is ripped */

struct watch_news {
    madrip_watch_event event;
    char device[512];
};

struct watch_queue {
#ifdef _WIN32
    CRITICAL_SECTION lock;
    CONDITION_VARIABLE more;
#else
    pthread_mutex_t lock;
    pthread_cond_t more;
#endif
    struct watch_news news[WATCH_QUEUE];
    size_t count;
    size_t dropped; /* news that came with the queue full */
    /* The main thread's alone: the drives whose disc is ripped, not yet
     * taken out. */
    char ripped[WATCH_RIPPED][512];
    size_t ripped_count;
};

void watch_queue_init(struct watch_queue *q);
void watch_queue_destroy(struct watch_queue *q);

/* From the watch's callback: @event on @device, at the end; a disc taken
 * out takes the news of its arrival, if still waiting, with it. */
void watch_queue_put(struct watch_queue *q, madrip_watch_event event,
                     const char *device);

/* The next news into @out, false if none came in @ms milliseconds. */
bool watch_queue_next(struct watch_queue *q, struct watch_news *out, int ms);

/* What --rip does with news. */
enum watch_action {
    WATCH_NOTHING,          /* not a disc to rip */
    WATCH_RIP,              /* rip it */
    WATCH_RIPPED_ALREADY,   /* ripped, and not taken out since */
};

/* What to do with @n, a disc arriving in @only's drive (or any, with
 * NULL) to be ripped; a disc or drive gone is forgotten as ripped. */
enum watch_action watch_queue_action(struct watch_queue *q,
                                     const struct watch_news *n,
                                     const char *only);

/* @device's disc is ripped (or was tried): an arrival before it is taken
 * out is its own, come late. */
void watch_queue_ripped(struct watch_queue *q, const char *device);

/* Whether @a and @b are one drive: /dev/cdrom and /dev/sr0 are. */
bool watch_same_drive(const char *a, const char *b);

#endif
