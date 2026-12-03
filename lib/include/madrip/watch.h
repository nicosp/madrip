/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

/**
 * @file watch.h
 * Noticing discs put in and taken out.
 *
 * A watch reports a drive's disc arriving or leaving, from the system's
 * own notifications: udev on Linux (whose events come from the kernel's
 * polling of the drive), DiskArbitration on macOS, and WM_DEVICECHANGE on
 * Windows (to a hidden window of the watch's own).  Where they cannot be
 * had, madrip_watch_new() fails: a caller that wants discs noticed anyway
 * polls the drives itself.  libmadrip never polls.
 *
 * It reports changes, not what is there: a caller reads the disc already
 * in a drive itself, and lists the drives (madrip_drive_list()).
 *
 * On macOS a drive without a disc has no device: it is added with its
 * first disc, and removed with it (/dev/rdiskN is the disc's).
 */

#ifndef MADRIP_WATCH_H
#define MADRIP_WATCH_H

#include <stdbool.h>
#include <stddef.h>

#include <madrip/core.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What happened to a drive's disc. */
typedef enum madrip_watch_event {
    MADRIP_WATCH_ARRIVED, /**< A disc is in, ready to read. */
    /** The disc is out, or its drive is going: then
     * MADRIP_WATCH_DRIVE_REMOVED follows. */
    MADRIP_WATCH_REMOVED,
    /** A drive plugged in; MADRIP_WATCH_ARRIVED follows if it has a
     * disc. */
    MADRIP_WATCH_DRIVE_ADDED,
    MADRIP_WATCH_DRIVE_REMOVED, /**< A drive unplugged. */
} madrip_watch_event;

/**
 * Told of a disc arriving or leaving @p device, or of the drive itself,
 * named as madrip_drive_list() names it.  It is called on a thread of the
 * watch's (or on macOS, its dispatch queue), never two at a time: it should
 * hand the news to the caller's own thread, and must not free the watch.
 */
typedef void (*madrip_watch_cb)(void *opaque, madrip_watch_event event,
                                const char *device);

/** What madrip_watch_new() takes: madrip_watch_options_init().  It may
 * grow in later versions, which is why it has its size. */
typedef struct madrip_watch_options {
    /** Its size as the caller's header has it, which
     * madrip_watch_options_init() sets: a later libmadrip, with fields
     * added, takes their defaults for what it does not cover. */
    size_t size;
    madrip_watch_cb callback; /**< Required. */
    void *opaque;             /**< The callback's opaque pointer. */
} madrip_watch_options;

/**
 * Fill the first @p size bytes of @p options with the defaults, and its
 * size with @p size: what madrip_watch_options_init() calls, with the
 * size the caller's header gives.  A size smaller than the first
 * version's is refused by madrip_watch_new().
 */
MADRIP_API void madrip_watch_options_init_sized(madrip_watch_options *options,
                                                size_t size);
/** Fill @p options with the defaults.  Then set at least the callback. */
#define madrip_watch_options_init(options)                                     \
    madrip_watch_options_init_sized((options), sizeof *(options))

/** A watch on the drives: madrip_watch_new(). */
typedef struct madrip_watch madrip_watch;

/**
 * Start watching every drive, those plugged in later too.  The context
 * must outlive the watch.  NULL if it fails, with why in @p err:
 * MADRIP_ERR_UNSUPPORTED where the system's notifications cannot be had
 * (libmadrip built without udev, udevd not running, or the kernel not
 * polling a drive, as /sys/block/srN/events_poll_msecs says; another
 * system than Linux, macOS and Windows); MADRIP_ERR_INVALID_ARGUMENT for
 * no callback, or options of a size no version has; MADRIP_ERR_NO_MEMORY.
 */
MADRIP_API madrip_watch *madrip_watch_new(madrip_ctx *ctx,
                                          const madrip_watch_options *options,
                                          madrip_error *err);

/** How @p watch hears of discs: "udev", "DiskArbitration" or
 * "WM_DEVICECHANGE". */
MADRIP_API const char *madrip_watch_method_name(const madrip_watch *watch);

/** Stop watching: no call of the callback is under way, or comes, once
 * it returns.  NULL is ignored. */
MADRIP_API void madrip_watch_free(madrip_watch *watch);

#ifdef __cplusplus
}
#endif

#endif
