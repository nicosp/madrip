/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/* DiskArbitration's word of CDs appearing and disappearing, on a serial
 * dispatch queue of the watch's: no run loop needed.  A CD's media is
 * what libcdio lists as /dev/rdiskN; without a disc a drive has none. */

#include <stdio.h>
#include <stdlib.h>

#include <CoreFoundation/CoreFoundation.h>
#include <DiskArbitration/DiskArbitration.h>
#include <dispatch/dispatch.h>

#include "internal.h"
#include "watch_private.h"

struct darwin_watch {
    DASessionRef session;
    dispatch_queue_t queue;
};

/* A disc's device is its drive's while it is in: it comes with it
 * (the drive added, then the disc) and goes with it. */
static void changed(DADiskRef disk, madrip_watch *w, bool disc)
{
    const char *name = DADiskGetBSDName(disk);
    if (!name)
        return;
    char device[64];
    snprintf(device, sizeof(device), "/dev/r%s", name);
    if (disc)
        madrip_watch_set(w, device, true);
    else
        madrip_watch_gone(w, device);
}

static void appeared(DADiskRef disk, void *opaque)
{
    changed(disk, opaque, true);
}

static void disappeared(DADiskRef disk, void *opaque)
{
    changed(disk, opaque, false);
}

/* A drive listed has a disc: without one it has no device. */
static bool listed(const char *device)
{
    (void)device;
    return true;
}

static void nothing(void *opaque)
{
    (void)opaque;
}

static void release(struct darwin_watch *d, madrip_watch *w)
{
    if (d->session) {
        DAUnregisterCallback(d->session, (void *)appeared, w);
        DAUnregisterCallback(d->session, (void *)disappeared, w);
        DASessionSetDispatchQueue(d->session, NULL);
    }
    if (d->queue) {
        /* Whatever the queue had under way, done. */
        dispatch_sync_f(d->queue, NULL, nothing);
        dispatch_release(d->queue);
    }
    if (d->session)
        CFRelease(d->session);
    free(d);
}

madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err)
{
    (void)method; /* the one this system has: madrip_watch_new() asks */
    struct darwin_watch *d = calloc(1, sizeof(*d));
    if (!d)
        return madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    d->session = DASessionCreate(kCFAllocatorDefault);
    d->queue = dispatch_queue_create("madrip.watch", DISPATCH_QUEUE_SERIAL);
    /* CDs, whole: not their sessions' partitions. */
    const void *keys[] = {kDADiskDescriptionMediaKindKey};
    const void *values[] = {CFSTR("IOCDMedia")};
    CFDictionaryRef match = CFDictionaryCreate(
        kCFAllocatorDefault, keys, values, 1, &kCFTypeDictionaryKeyCallBacks,
        &kCFTypeDictionaryValueCallBacks);
    if (!d->session || !d->queue || !match) {
        if (match)
            CFRelease(match);
        release(d, w);
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED,
                                "cannot listen to DiskArbitration: discs "
                                "put in cannot be noticed");
    }
    DARegisterDiskAppearedCallback(d->session, match, appeared, w);
    DARegisterDiskDisappearedCallback(d->session, match, disappeared, w);
    CFRelease(match);
    /* Discs already in appear first: noted here, they are no change. */
    madrip_watch_look(w, false, listed);
    w->backend = d;
    DASessionSetDispatchQueue(d->session, d->queue);
    return MADRIP_OK;
}

void madrip_watch_stop(madrip_watch *w)
{
    release(w->backend, w);
    w->backend = NULL;
}
