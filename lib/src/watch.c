/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "watch_private.h"

void madrip_watch_options_init_sized(madrip_watch_options *options, size_t size)
{
    if (!options)
        return;
    memset(options, 0, size);
    options->size = size;
}

/* The first version's fields: up to method_count. */
#define WATCH_OPTIONS_FIRST MADRIP_FIELD_END(madrip_watch_options, method_count)

/* Which this build has: fixed when it is built. */
#if defined(__linux__) && defined(MADRIP_HAVE_UDEV)
#define HAVE_UDEV true
#else
#define HAVE_UDEV false
#endif
#ifdef __linux__
#define HAVE_KERNEL true
#else
#define HAVE_KERNEL false
#endif
#ifdef __APPLE__
#define HAVE_DISKARBITRATION true
#else
#define HAVE_DISKARBITRATION false
#endif
#ifdef _WIN32
#define HAVE_WINDOWS true
#else
#define HAVE_WINDOWS false
#endif

/* In the order tried by default: udev before the kernel, which it
 * describes. */
/* The methods there are (madrip_watch_method). */
#define WATCH_METHODS 4

static const madrip_watch_method_info methods[WATCH_METHODS] = {
    {sizeof(madrip_watch_method_info), MADRIP_WATCH_UDEV, "udev",
     "udev's events, once it has read a disc put in (Linux)", HAVE_UDEV},
    {sizeof(madrip_watch_method_info), MADRIP_WATCH_KERNEL, "kernel",
     "The kernel's own events, where udev is not running or cannot be "
     "seen, as in a Flatpak (Linux)",
     HAVE_KERNEL},
    {sizeof(madrip_watch_method_info), MADRIP_WATCH_DISKARBITRATION,
     "diskarbitration", "DiskArbitration's callbacks (macOS)",
     HAVE_DISKARBITRATION},
    {sizeof(madrip_watch_method_info), MADRIP_WATCH_WINDOWS, "windows",
     "WM_DEVICECHANGE (Windows)", HAVE_WINDOWS},
};

const madrip_watch_method_info *madrip_watch_method_get(size_t index)
{
    return index < WATCH_METHODS ? &methods[index] : NULL;
}

bool madrip_watch_available(madrip_watch_method method)
{
    for (size_t i = 0; i < WATCH_METHODS; i++)
        if (methods[i].method == method)
            return methods[i].available;
    return false;
}

static const char *method_name(madrip_watch_method method)
{
    for (size_t i = 0; i < WATCH_METHODS; i++)
        if (methods[i].method == method)
            return methods[i].name;
    return NULL;
}

/* @s after what @buf, of @size, has: what fits of it. */
static void append(char *buf, size_t size, const char *s)
{
    size_t used = strlen(buf), n = strlen(s);
    if (used + 1 >= size)
        return;
    if (n > size - used - 1)
        n = size - used - 1;
    memcpy(buf + used, s, n);
    buf[used + n] = '\0';
}

static madrip_watch *watch_new_in(madrip_ctx *ctx,
                                  const madrip_watch_options *options,
                                  madrip_error *err)
{
    madrip_watch_options o;
    madrip_watch_options_init(&o);
    if (!ctx || !madrip_sized_in(&o, sizeof(o), options, WATCH_OPTIONS_FIRST) ||
        !o.callback) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no context, options (of a size madrip knows) or "
                         "callback");
        return NULL;
    }
    /* The methods asked for, or every one, in order. */
    madrip_watch_method all[WATCH_METHODS];
    const madrip_watch_method *tried = o.methods;
    size_t count = o.method_count;
    if (!tried) {
        for (size_t i = 0; i < WATCH_METHODS; i++)
            all[i] = methods[i].method;
        tried = all;
        count = WATCH_METHODS;
    }
    if (count == 0) {
        madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no method to watch the drives by");
        return NULL;
    }
    for (size_t i = 0; i < count; i++) {
        if (!method_name(tried[i])) {
            madrip_set_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                             "no watch method %d", (int)tried[i]);
            return NULL;
        }
    }

    madrip_watch *w = calloc(1, sizeof(*w));
    if (!w) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    w->ctx = ctx;
    w->o = o;
    w->o.methods = NULL; /* the caller's, gone after */
    /* Why each could not, for the error if none can. */
    char why[sizeof(err->message)] = "";
    madrip_status st = MADRIP_ERR_UNSUPPORTED;
    for (size_t i = 0; i < count; i++) {
        madrip_error e;
        const char *name = method_name(tried[i]);
        if (!madrip_watch_available(tried[i])) {
            madrip_set_error(&e, MADRIP_ERR_UNSUPPORTED,
                             "not on this system, or in this build");
        } else if (madrip_watch_start(w, tried[i], &e) == MADRIP_OK) {
            w->method = tried[i];
            madrip_log(ctx, MADRIP_LOG_DEBUG, "watching the drives: %s", name);
            madrip_clear_error(err);
            return w;
        }
        /* Running out of memory is not a method's failing. */
        if (e.status != MADRIP_ERR_UNSUPPORTED)
            st = e.status;
        if (why[0])
            append(why, sizeof(why), "; ");
        append(why, sizeof(why), name);
        append(why, sizeof(why), ": ");
        append(why, sizeof(why), e.message);
    }
    madrip_watch_free(w);
    madrip_set_error(err, st, "discs put in cannot be noticed (%s)", why);
    return NULL;
}

madrip_watch *madrip_watch_new(madrip_ctx *ctx,
                               const madrip_watch_options *options,
                               madrip_error *err)
{
    madrip_ctx *saved = madrip_use_ctx(ctx);
    madrip_watch *ret = watch_new_in(ctx, options, err);
    madrip_restore_ctx(saved);
    return ret;
}

madrip_watch_method madrip_watch_get_method(const madrip_watch *watch)
{
    return watch ? watch->method : MADRIP_WATCH_UDEV;
}

static void drop(struct watch_drive *d)
{
    free(d->device);
    free(d->node);
}

void madrip_watch_free(madrip_watch *watch)
{
    if (!watch)
        return;
    if (watch->backend)
        madrip_watch_stop(watch);
    for (size_t i = 0; i < watch->drive_count; i++)
        drop(&watch->drives[i]);
    free(watch->drives);
    free(watch);
}

static struct watch_drive *find(madrip_watch *w, const char *device)
{
    for (size_t i = 0; i < w->drive_count; i++)
        if (strcmp(w->drives[i].device, device) == 0)
            return &w->drives[i];
    return NULL;
}

static struct watch_drive *add(madrip_watch *w, const char *device)
{
    struct watch_drive *more =
        realloc(w->drives, (w->drive_count + 1) * sizeof(*more));
    if (!more)
        return NULL;
    w->drives = more;
    struct watch_drive *d = &w->drives[w->drive_count];
    memset(d, 0, sizeof(*d));
    if (!(d->device = madrip_strdup(device)))
        return NULL;
    w->drive_count++;
    return d;
}

static void report(madrip_watch *w, madrip_watch_event event,
                   const char *device)
{
    w->o.callback(w->o.callback_data, event, device);
}

void madrip_watch_set(madrip_watch *w, const char *device, bool disc)
{
    struct watch_drive *d = find(w, device);
    if (!d) {
        if (!(d = add(w, device)))
            return;
        report(w, MADRIP_WATCH_DRIVE_ADDED, device);
    }
    if (d->disc == disc)
        return;
    d->disc = disc;
    report(w, disc ? MADRIP_WATCH_ARRIVED : MADRIP_WATCH_REMOVED, device);
}

void madrip_watch_gone(madrip_watch *w, const char *device)
{
    struct watch_drive *d = find(w, device);
    if (!d)
        return;
    struct watch_drive gone = *d;
    *d = w->drives[--w->drive_count];
    if (gone.disc)
        report(w, MADRIP_WATCH_REMOVED, gone.device);
    report(w, MADRIP_WATCH_DRIVE_REMOVED, gone.device);
    drop(&gone);
}

static void watch_look_in(madrip_watch *w, bool report_changes,
                          watch_has_disc has_disc)
{
    char **list = madrip_drive_list(w->ctx, NULL);
    if (!list)
        return;
    /* Drives gone, with their discs. */
    for (size_t i = 0; i < w->drive_count;) {
        bool listed = false;
        for (char **l = list; *l && !listed; l++)
            listed = strcmp(*l, w->drives[i].device) == 0;
        if (listed) {
            i++;
        } else if (report_changes) {
            madrip_watch_gone(w, w->drives[i].device);
        } else {
            drop(&w->drives[i]);
            w->drives[i] = w->drives[--w->drive_count];
        }
    }
    /* Drives come, and discs in or out. */
    for (char **l = list; *l; l++) {
        bool disc = has_disc(*l);
        if (report_changes) {
            madrip_watch_set(w, *l, disc);
        } else {
            struct watch_drive *d = find(w, *l);
            if (d || (d = add(w, *l)))
                d->disc = disc;
        }
    }
    madrip_drive_list_free(list);
}

void madrip_watch_look(madrip_watch *w, bool report_changes,
                       watch_has_disc has_disc)
{
    madrip_ctx *saved = madrip_use_ctx(w ? w->ctx : NULL);
    watch_look_in(w, report_changes, has_disc);
    madrip_restore_ctx(saved);
}
