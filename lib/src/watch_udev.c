/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* udev's word of discs on Linux: a "change" with DISK_MEDIA_CHANGE=1
 * from the kernel's polling of the drive (block/disk-events.c), which
 * udev's cdrom_id, run by its rules, describes before udev passes it on:
 * ID_CDROM_MEDIA=1 if there is a disc.  A thread of the watch's waits for
 * them; a pipe wakes it to stop. */

#define _XOPEN_SOURCE 700 /* realpath(), O_CLOEXEC, poll(), pipe() */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h> /* CDSL_CURRENT is INT_MAX */
#include <linux/cdrom.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <libudev.h>

#include "internal.h"
#include "watch_private.h"

struct udev_watch {
    pthread_t thread;
    int wake[2]; /* its write end closed to stop the thread */
    struct udev *udev;
    struct udev_monitor *monitor;
};

/* What is in a drive at the start: the kernel's answer, which its own
 * polling keeps. */
static bool has_disc(const char *device)
{
    int fd = open(device, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return false;
    int status = ioctl(fd, CDROM_DRIVE_STATUS, CDSL_CURRENT);
    close(fd);
    return status == CDS_DISC_OK;
}

/* A number from a file in /sys; @fallback if it cannot be read. */
static long sys_number(const char *path, long fallback)
{
    FILE *f = fopen(path, "r");
    long n;
    if (!f)
        return fallback;
    if (fscanf(f, "%ld", &n) != 1)
        n = fallback;
    fclose(f);
    return n;
}

/* A disc put in makes an event only if the kernel polls the drive: udev's
 * rules turn that on (60-block.rules: events_dfl_poll_msecs, 2000), but
 * it may be off.  The first optical drive it does not poll, in @drive
 * (empty for none, and a drive plugged in later is polled by default). */
static void unpolled_drive(char *drive, size_t size)
{
    drive[0] = '\0';
    long fallback = sys_number("/sys/module/block/parameters/"
                               "events_dfl_poll_msecs",
                               0);
    DIR *dir = opendir("/sys/block");
    if (!dir)
        return;
    struct dirent *e;
    while (!drive[0] && (e = readdir(dir))) {
        if (strncmp(e->d_name, "sr", 2) != 0)
            continue;
        char path[300];
        snprintf(path, sizeof(path), "/sys/block/%s/events", e->d_name);
        FILE *f = fopen(path, "r");
        char events[64] = "";
        if (f) {
            if (!fgets(events, sizeof(events), f))
                events[0] = '\0';
            fclose(f);
        }
        snprintf(path, sizeof(path), "/sys/block/%s/events_poll_msecs",
                 e->d_name);
        long ms = sys_number(path, -1);
        if (ms < 0)
            ms = fallback;
        if (!strstr(events, "media_change") || ms <= 0)
            snprintf(drive, size, "/dev/%s", e->d_name);
    }
    closedir(dir);
}

/* What each drive seen is a link to, for knowing it again once it is
 * unplugged and its links are gone. */
static void remember_nodes(madrip_watch *w)
{
    for (size_t i = 0; i < w->drive_count; i++)
        if (!w->drives[i].node)
            w->drives[i].node = realpath(w->drives[i].device, NULL);
}

/* The drive @node (/dev/sr0) is, as madrip_drive_list() names it
 * (/dev/cdrom, a link to it): one seen, or one listed now; else @node. */
static void listed_name(madrip_watch *w, const char *node, char *name,
                        size_t size)
{
    snprintf(name, size, "%s", node);
    for (size_t i = 0; i < w->drive_count; i++) {
        if (w->drives[i].node && strcmp(w->drives[i].node, node) == 0) {
            snprintf(name, size, "%s", w->drives[i].device);
            return;
        }
    }
    char **list = madrip_drive_list(w->ctx, NULL);
    for (char **l = list; l && *l; l++) {
        char *real = realpath(*l, NULL);
        bool same = real && strcmp(real, node) == 0;
        free(real);
        if (same) {
            snprintf(name, size, "%s", *l);
            break;
        }
    }
    madrip_drive_list_free(list);
}

static void receive(madrip_watch *w, struct udev_monitor *monitor)
{
    struct udev_device *dev;
    while ((dev = udev_monitor_receive_device(monitor))) {
        const char *cdrom = udev_device_get_property_value(dev, "ID_CDROM");
        const char *node = udev_device_get_devnode(dev);
        const char *action = udev_device_get_action(dev);
        if (cdrom && strcmp(cdrom, "1") == 0 && node && action) {
            char name[PATH_MAX];
            listed_name(w, node, name, sizeof(name));
            if (strcmp(action, "remove") == 0) {
                madrip_watch_gone(w, name);
            } else {
                const char *media =
                    udev_device_get_property_value(dev, "ID_CDROM_MEDIA");
                madrip_watch_set(w, name, media && strcmp(media, "1") == 0);
                remember_nodes(w);
            }
        }
        udev_device_unref(dev);
    }
}

static void *run(void *opaque)
{
    madrip_watch *w = opaque;
    struct udev_watch *b = w->backend;
    madrip_use_ctx(w->ctx);
    struct pollfd fds[2] = {
        {b->wake[0], POLLIN, 0},
        {udev_monitor_get_fd(b->monitor), POLLIN, 0},
    };
    for (;;) {
        int n = poll(fds, 2, -1);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || fds[0].revents)
            break;
        if (fds[1].revents & POLLIN)
            receive(w, b->monitor);
    }
    return NULL;
}

static void release(struct udev_watch *b)
{
    for (int i = 0; i < 2; i++)
        if (b->wake[i] >= 0)
            close(b->wake[i]);
    if (b->monitor)
        udev_monitor_unref(b->monitor);
    if (b->udev)
        udev_unref(b->udev);
    free(b);
}

madrip_status madrip_watch_start(madrip_watch *w, madrip_error *err)
{
    /* udevd's socket: without it (in a container), nothing would come. */
    if (access("/run/udev/control", F_OK) != 0)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "udev is not running: discs put in cannot "
                                "be noticed");
    char drive[300];
    unpolled_drive(drive, sizeof(drive));
    if (drive[0])
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "the kernel does not poll %s for discs (its "
                                "events_poll_msecs, or "
                                "block.events_dfl_poll_msecs, is 0): discs "
                                "put in cannot be noticed",
                                drive);

    struct udev_watch *b = calloc(1, sizeof(*b));
    if (!b)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    b->wake[0] = b->wake[1] = -1;
    if (!(b->udev = udev_new()) ||
        !(b->monitor = udev_monitor_new_from_netlink(b->udev, "udev")) ||
        udev_monitor_filter_add_match_subsystem_devtype(b->monitor, "block",
                                                        "disk") < 0 ||
        udev_monitor_enable_receiving(b->monitor) < 0) {
        release(b);
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "cannot listen to udev: discs put in cannot "
                                "be noticed");
    }
    /* Listening already: what comes now waits for the thread. */
    madrip_watch_look(w, false, has_disc);
    remember_nodes(w);
    if (pipe(b->wake) != 0) {
        int error = errno;
        release(b);
        return madrip_set_error(
            err, madrip_errno_status(error, MADRIP_ERR_NO_MEMORY),
            "cannot watch the drives: %s", strerror(error));
    }
    fcntl(b->wake[0], F_SETFD, FD_CLOEXEC);
    fcntl(b->wake[1], F_SETFD, FD_CLOEXEC);
    w->backend = b;
    int error = pthread_create(&b->thread, NULL, run, w);
    if (error) {
        w->backend = NULL;
        release(b);
        return madrip_set_error(
            err, madrip_errno_status(error, MADRIP_ERR_NO_MEMORY),
            "cannot watch the drives: %s", strerror(error));
    }
    w->method = "udev";
    return MADRIP_OK;
}

void madrip_watch_stop(madrip_watch *w)
{
    struct udev_watch *b = w->backend;
    /* Closing the pipe's write end wakes the thread: POLLHUP. */
    close(b->wake[1]);
    b->wake[1] = -1;
    pthread_join(b->thread, NULL);
    release(b);
    w->backend = NULL;
}
