/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* What watch.c shares with each system's way of noticing discs:
 * watch_linux.c (udev's events and the kernel's), watch_darwin.c
 * (DiskArbitration), watch_win32.c (WM_DEVICECHANGE) and watch_none.c
 * (another system: none). */

#ifndef MADRIP_WATCH_PRIVATE_H
#define MADRIP_WATCH_PRIVATE_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>
#include <madrip/watch.h>

/* A drive as last seen: whether it had a disc. */
struct watch_drive {
    char *device; /* as madrip_drive_list() names it */
    char *node;   /* watch_udev.c's: the device it is a link to, or NULL */
    bool disc;
};

struct madrip_watch {
    madrip_ctx *ctx;
    madrip_watch_options o;
    madrip_watch_method method; /* the one that started */
    struct watch_drive *drives;
    size_t drive_count;
    void *backend; /* the system's */
};

/* Whether a drive, as madrip_drive_list() names it, has a disc. */
typedef bool (*watch_has_disc)(const char *device);

/* Every drive looked at, as @has_disc says, and the changes since the
 * last look reported if @report (the first only notes what is there).
 * Only where the callback may be called: before the system's
 * notifications start, or on their thread. */
void madrip_watch_look(madrip_watch *w, bool report, watch_has_disc has_disc);

/* @device has a disc (@disc) or none, as the system says: reported if
 * that is a change, after the drive itself if it is new. */
void madrip_watch_set(madrip_watch *w, const char *device, bool disc);
/* @device is gone: its disc reported gone, if it had one, then it. */
void madrip_watch_gone(madrip_watch *w, const char *device);

/* Whether this system and build have @method. */
bool madrip_watch_available(madrip_watch_method method);

/* Start @method (one available), setting w->backend: what is in the
 * drives noted first (madrip_watch_look(), not reporting), so that only
 * changes are reported.  An error, with nothing to stop, if it cannot be
 * had. */
madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err);
/* Stop them: no callback under way or to come. */
void madrip_watch_stop(madrip_watch *w);

#endif
