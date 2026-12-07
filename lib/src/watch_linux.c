/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* Linux's word of discs and drives, both from the kernel's polling of the
 * drive (block/disk-events.c), on a thread of the watch's that a pipe
 * wakes to stop:
 *
 * - udev's events: the kernel's, which udev's rules describe before it
 *   passes them on.  A disc's "change" with DISK_MEDIA_CHANGE=1 comes
 *   once cdrom_id has read it, ID_CDROM_MEDIA=1 if there is one; a
 *   drive's "add" once its device is made.
 * - the kernel's own (NETLINK_KOBJECT_UEVENT), where udev is not running
 *   or cannot be seen, as in a Flatpak's sandbox.  The kernel says a
 *   disc's media changed, not how: the drive is asked then, once.  Its
 *   polling reports a disc when it is ready (a drive spinning one up may
 *   report it before, as not ready, and again when it is). */

#define _XOPEN_SOURCE 700 /* realpath(), O_CLOEXEC, poll(), pipe() */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h> /* CDSL_CURRENT is INT_MAX */
#include <linux/cdrom.h>
#include <linux/netlink.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#ifdef MADRIP_HAVE_UDEV
#include <libudev.h>
#endif

#include "internal.h"
#include "watch_private.h"

struct linux_watch {
    pthread_t thread;
    int wake[2]; /* its write end closed to stop the thread */
    int kernel;  /* the kernel's events' socket, or -1 */
#ifdef MADRIP_HAVE_UDEV
    struct udev *udev;
    struct udev_monitor *monitor;
#endif
};

/* What is in a drive, as the kernel says, which its own polling keeps:
 * CDS_DISC_OK, CDS_NO_DISC, CDS_TRAY_OPEN or CDS_DRIVE_NOT_READY (a disc
 * spinning up); -1 if it cannot be asked. */
static int drive_status(const char *device)
{
    int fd = open(device, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
        return -1;
    int status = ioctl(fd, CDROM_DRIVE_STATUS, CDSL_CURRENT);
    close(fd);
    return status;
}

static bool has_disc(const char *device)
{
    return drive_status(device) == CDS_DISC_OK;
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
 * it may be off.  The first optical drive it is known not to poll, in
 * @drive (empty for none; a drive plugged in later is polled by
 * default).  What cannot be read is not known: a Flatpak's sandbox has a
 * drive's events_poll_msecs (-1, the default) but not /sys/module, where
 * the default is. */
static void unpolled_drive(char *drive, size_t size)
{
    drive[0] = '\0';
    long fallback = sys_number("/sys/module/block/parameters/"
                               "events_dfl_poll_msecs",
                               -1);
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
        bool media_change = true; /* unless it says otherwise */
        if (f) {
            char events[64] = "";
            if (fgets(events, sizeof(events), f))
                media_change = strstr(events, "media_change") != NULL;
            fclose(f);
        }
        snprintf(path, sizeof(path), "/sys/block/%s/events_poll_msecs",
                 e->d_name);
        long ms = sys_number(path, -1);
        if (ms < 0)
            ms = fallback; /* the default's, or -1: not known */
        if (!media_change || ms == 0)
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

/* Events lost, the socket's buffer full (ENOBUFS): the drives looked at
 * again, what changed told.  Not polling: once, when the system says. */
static void catch_up(madrip_watch *w)
{
    madrip_log(w->ctx, MADRIP_LOG_INFO,
               "watch: events lost; the drives looked at again");
    madrip_watch_look(w, true, has_disc);
    remember_nodes(w);
}

#ifdef MADRIP_HAVE_UDEV
static void udev_receive(madrip_watch *w, struct udev_monitor *monitor)
{
    struct udev_device *dev;
    for (;;) {
        errno = 0;
        if (!(dev = udev_monitor_receive_device(monitor))) {
            if (errno == ENOBUFS)
                catch_up(w);
            return;
        }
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

#endif

/* The kernel's event in @buf (@len bytes): "ACTION@DEVPATH", then
 * KEY=VALUE, each ending in a 0.  An optical drive's (sr, the SCSI CD
 * driver's): what it says done. */
static void kernel_event(madrip_watch *w, const char *buf, size_t len)
{
    const char *action = NULL, *subsystem = NULL, *devtype = NULL,
               *devname = NULL;
    bool media_change = false;
    for (const char *k = buf; k < buf + len; k += strlen(k) + 1) {
        if (!strncmp(k, "ACTION=", 7))
            action = k + 7;
        else if (!strncmp(k, "SUBSYSTEM=", 10))
            subsystem = k + 10;
        else if (!strncmp(k, "DEVTYPE=", 8))
            devtype = k + 8;
        else if (!strncmp(k, "DEVNAME=", 8))
            devname = k + 8;
        else if (!strcmp(k, "DISK_MEDIA_CHANGE=1"))
            media_change = true;
    }
    if (!action || !subsystem || strcmp(subsystem, "block") != 0 || !devtype ||
        strcmp(devtype, "disk") != 0 || !devname ||
        strncmp(devname, "sr", 2) != 0 || strchr(devname, '/'))
        return;
    char node[64], name[PATH_MAX];
    snprintf(node, sizeof(node), "/dev/%s", devname);
    listed_name(w, node, name, sizeof(name));
    if (!strcmp(action, "remove")) {
        madrip_watch_gone(w, name);
    } else if (!strcmp(action, "add")) {
        madrip_watch_set(w, name, has_disc(node));
        remember_nodes(w);
    } else if (!strcmp(action, "change") && media_change) {
        /* Not ready, a disc spinning up: as it was, till the event that
         * says it is. */
        int status = drive_status(node);
        if (status != CDS_DRIVE_NOT_READY)
            madrip_watch_set(w, name, status == CDS_DISC_OK);
    }
}

static void kernel_receive(madrip_watch *w, int sock)
{
    for (;;) {
        char buf[8192];
        struct sockaddr_nl from;
        struct iovec iov = {buf, sizeof(buf) - 1};
        struct msghdr msg = {0};
        msg.msg_name = &from;
        msg.msg_namelen = sizeof(from);
        msg.msg_iov = &iov;
        msg.msg_iovlen = 1;
        ssize_t len = recvmsg(sock, &msg, MSG_DONTWAIT);
        if (len < 0 && errno == ENOBUFS) {
            catch_up(w);
            continue;
        }
        if (len <= 0)
            return;
        /* The kernel's only: no process's posing as it. */
        if (msg.msg_namelen != sizeof(from) || from.nl_pid != 0 ||
            (msg.msg_flags & MSG_TRUNC))
            continue;
        buf[len] = '\0';
        kernel_event(w, buf, (size_t)len);
    }
}

static void *run(void *opaque)
{
    madrip_watch *w = opaque;
    struct linux_watch *b = w->backend;
    madrip_use_ctx(w->ctx);
    struct pollfd fds[2] = {{b->wake[0], POLLIN, 0}, {b->kernel, POLLIN, 0}};
#ifdef MADRIP_HAVE_UDEV
    if (b->monitor)
        fds[1].fd = udev_monitor_get_fd(b->monitor);
#endif
    for (;;) {
        int n = poll(fds, 2, -1);
        if (n < 0 && errno == EINTR)
            continue;
        if (n < 0 || fds[0].revents)
            break;
        if (!(fds[1].revents & POLLIN))
            continue;
#ifdef MADRIP_HAVE_UDEV
        if (b->monitor) {
            udev_receive(w, b->monitor);
            continue;
        }
#endif
        kernel_receive(w, b->kernel);
    }
    return NULL;
}

static void release(struct linux_watch *b)
{
    for (int i = 0; i < 2; i++)
        if (b->wake[i] >= 0)
            close(b->wake[i]);
    if (b->kernel >= 0)
        close(b->kernel);
#ifdef MADRIP_HAVE_UDEV
    if (b->monitor)
        udev_monitor_unref(b->monitor);
    if (b->udev)
        udev_unref(b->udev);
#endif
    free(b);
}

#ifdef MADRIP_HAVE_UDEV
static madrip_status udev_listen(struct linux_watch *b, madrip_error *err)
{
    /* udevd's socket: without it (in a container), nothing would come. */
    if (access("/run/udev/control", F_OK) != 0)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "udev is not running, or cannot be seen");
    if (!(b->udev = udev_new()) ||
        !(b->monitor = udev_monitor_new_from_netlink(b->udev, "udev")) ||
        udev_monitor_filter_add_match_subsystem_devtype(b->monitor, "block",
                                                        "disk") < 0 ||
        udev_monitor_enable_receiving(b->monitor) < 0)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "cannot listen to udev");
    return MADRIP_OK;
}
#endif

static madrip_status kernel_listen(struct linux_watch *b, madrip_error *err)
{
    b->kernel = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK,
                       NETLINK_KOBJECT_UEVENT);
    struct sockaddr_nl addr;
    memset(&addr, 0, sizeof(addr));
    addr.nl_family = AF_NETLINK;
    addr.nl_groups = 1; /* the kernel's; udev's is 2 */
    if (b->kernel < 0 ||
        bind(b->kernel, (struct sockaddr *)&addr, sizeof(addr)) != 0)
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "cannot listen to the kernel: %s",
                                MADRIP_STRERROR(errno));
    return MADRIP_OK;
}

madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err)
{
    struct linux_watch *b = calloc(1, sizeof(*b));
    if (!b)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    b->wake[0] = b->wake[1] = b->kernel = -1;
    madrip_status st;
#ifdef MADRIP_HAVE_UDEV
    if (method == MADRIP_WATCH_UDEV)
        st = udev_listen(b, err);
    else
#endif
        if (method == MADRIP_WATCH_KERNEL)
        st = kernel_listen(b, err);
    else
        st =
            madrip_set_error(err, MADRIP_ERR_UNSUPPORTED, "not on this system");
    if (st != MADRIP_OK) {
        release(b);
        return st;
    }
    /* Either way, a disc put in makes an event only if the kernel polls
     * the drive. */
    char drive[300];
    unpolled_drive(drive, sizeof(drive));
    if (drive[0]) {
        release(b);
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "the kernel does not poll %s (its "
                                "events_poll_msecs is 0)",
                                drive);
    }
    /* Listening already: what comes now waits for the thread. */
    madrip_watch_look(w, false, has_disc);
    remember_nodes(w);
    if (pipe(b->wake) != 0) {
        int error = errno;
        release(b);
        return madrip_set_error(
            err, madrip_errno_status(error, MADRIP_ERR_NO_MEMORY),
            "cannot watch the drives: %s", MADRIP_STRERROR(error));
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
            "cannot watch the drives: %s", MADRIP_STRERROR(error));
    }
    return MADRIP_OK;
}

void madrip_watch_stop(madrip_watch *w)
{
    struct linux_watch *b = w->backend;
    /* Closing the pipe's write end wakes the thread: POLLHUP. */
    close(b->wake[1]);
    b->wake[1] = -1;
    pthread_join(b->thread, NULL);
    release(b);
    w->backend = NULL;
}
