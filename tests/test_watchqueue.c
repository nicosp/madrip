/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip watch's queue (cli/watchqueue.c), alone: the news in order, a
 * disc taken out before it was seen to not ripped, the drive asked for
 * kept to, and a disc ripped not ripped again until it is taken out.  No
 * drive is touched.
 */

#if !defined(_WIN32)
#define _XOPEN_SOURCE 700 /* nanosleep */
#endif

#include <stdio.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <pthread.h>
#endif

#include "watchqueue.h"

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

static struct watch_queue q;

/* The news waiting, as "arrived /dev/a, removed /dev/b", taken. */
static bool waiting(const char *expected)
{
    static const char *const names[] = {"arrived", "removed", "added",
                                        "unplugged"};
    char got[1024] = "";
    struct watch_news n;
    while (watch_queue_next(&q, &n, 0)) {
        size_t used = strlen(got);
        snprintf(got + used, sizeof(got) - used, "%s%s %s", used ? ", " : "",
                 names[n.event], n.device);
    }
    bool same = strcmp(got, expected) == 0;
    if (!same)
        fprintf(stderr, "news: \"%s\", not \"%s\"\n", got, expected);
    return same;
}

static enum watch_action act(madrip_watch_event event, const char *device,
                             const char *only)
{
    struct watch_news n = {event, ""};
    snprintf(n.device, sizeof(n.device), "%s", device);
    return watch_queue_action(&q, &n, only);
}

static void check_order(void)
{
    CHECK(waiting(""));
    watch_queue_put(&q, MADRIP_WATCH_DRIVE_ADDED, "/dev/a");
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/a");
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/b");
    CHECK(waiting("added /dev/a, arrived /dev/a, arrived /dev/b"));

    /* Taken out before it was seen to: its arrival goes, the other
     * drive's stays, and the removal is told. */
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/a");
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/b");
    watch_queue_put(&q, MADRIP_WATCH_REMOVED, "/dev/a");
    CHECK(waiting("arrived /dev/b, removed /dev/a"));
    /* In again: a new arrival. */
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/a");
    watch_queue_put(&q, MADRIP_WATCH_REMOVED, "/dev/a");
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/a");
    CHECK(waiting("removed /dev/a, arrived /dev/a"));

    /* More than it holds: the rest counted, not kept. */
    for (int i = 0; i < WATCH_QUEUE + 3; i++)
        watch_queue_put(&q, MADRIP_WATCH_DRIVE_ADDED, "/dev/a");
    CHECK(q.count == WATCH_QUEUE && q.dropped == 3);
    struct watch_news n;
    int got = 0;
    while (watch_queue_next(&q, &n, 0))
        got++;
    CHECK(got == WATCH_QUEUE);
    q.dropped = 0;
}

static void check_rips(void)
{
    /* Not discs: nothing. */
    CHECK(act(MADRIP_WATCH_DRIVE_ADDED, "/dev/a", NULL) == WATCH_NOTHING);
    CHECK(act(MADRIP_WATCH_REMOVED, "/dev/a", NULL) == WATCH_NOTHING);
    /* A disc, ripped; in another drive with one asked for, not. */
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/a", NULL) == WATCH_RIP);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/a", "/dev/a") == WATCH_RIP);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/b", "/dev/a") == WATCH_NOTHING);

    /* Ripped (at the start, say), its arrival late: not again. */
    watch_queue_ripped(&q, "/dev/a");
    watch_queue_ripped(&q, "/dev/a");
    CHECK(q.ripped_count == 1);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/a", NULL) == WATCH_RIPPED_ALREADY);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/b", NULL) == WATCH_RIP);
    /* Taken out, and in: ripped. */
    CHECK(act(MADRIP_WATCH_REMOVED, "/dev/a", NULL) == WATCH_NOTHING);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/a", NULL) == WATCH_RIP);
    /* Its drive unplugged: forgotten too. */
    watch_queue_ripped(&q, "/dev/b");
    CHECK(act(MADRIP_WATCH_DRIVE_REMOVED, "/dev/b", NULL) == WATCH_NOTHING);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/b", NULL) == WATCH_RIP);

    /* More drives than it keeps: the oldest forgotten. */
    char name[16];
    for (int i = 0; i < WATCH_RIPPED + 1; i++) {
        snprintf(name, sizeof(name), "/dev/x%d", i);
        watch_queue_ripped(&q, name);
    }
    CHECK(q.ripped_count == WATCH_RIPPED);
    CHECK(act(MADRIP_WATCH_ARRIVED, "/dev/x0", NULL) == WATCH_RIP);
    CHECK(act(MADRIP_WATCH_ARRIVED, name, NULL) == WATCH_RIPPED_ALREADY);
    q.ripped_count = 0;

#ifdef _WIN32
    /* Drive letters, either case. */
    watch_queue_ripped(&q, "D:");
    CHECK(act(MADRIP_WATCH_ARRIVED, "d:", NULL) == WATCH_RIPPED_ALREADY);
    q.ripped_count = 0;
#endif
}

#ifndef _WIN32
static void *later(void *opaque)
{
    (void)opaque;
    struct timespec t = {0, 50 * 1000000L};
    nanosleep(&t, NULL);
    watch_queue_put(&q, MADRIP_WATCH_ARRIVED, "/dev/late");
    return NULL;
}
#endif

/* Waiting: none in the time given, and news from another thread. */
static void check_wait(void)
{
    struct watch_news n;
    CHECK(!watch_queue_next(&q, &n, 20));
#ifndef _WIN32
    pthread_t t;
    CHECK(pthread_create(&t, NULL, later, NULL) == 0);
    bool got = false;
    for (int i = 0; i < 100 && !got; i++)
        got = watch_queue_next(&q, &n, 100);
    pthread_join(t, NULL);
    CHECK(got && n.event == MADRIP_WATCH_ARRIVED &&
          strcmp(n.device, "/dev/late") == 0);
#endif
}

int main(void)
{
    watch_queue_init(&q);
    check_order();
    check_rips();
    check_wait();
    watch_queue_destroy(&q);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
