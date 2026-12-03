/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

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

/* The first version's fields: up to opaque. */
#define WATCH_OPTIONS_FIRST MADRIP_FIELD_END(madrip_watch_options, opaque)

madrip_watch *madrip_watch_new(madrip_ctx *ctx,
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
    madrip_watch *w = calloc(1, sizeof(*w));
    if (!w) {
        madrip_set_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    w->ctx = ctx;
    w->o = o;
    madrip_use_ctx(ctx);
    if (madrip_watch_start(w, err) != MADRIP_OK) {
        madrip_watch_free(w);
        return NULL;
    }
    madrip_log(ctx, MADRIP_LOG_DEBUG, "watching the drives: %s", w->method);
    madrip_clear_error(err);
    return w;
}

const char *madrip_watch_method_name(const madrip_watch *watch)
{
    return watch ? watch->method : NULL;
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
    w->o.callback(w->o.opaque, event, device);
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

void madrip_watch_look(madrip_watch *w, bool report_changes,
                       watch_has_disc has_disc)
{
    madrip_use_ctx(w->ctx);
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
