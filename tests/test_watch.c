/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The watch's own logic (lib/src/watch.c), which no machine's drives
 * exercise: the events each change makes, in their order, and the methods
 * tried in turn.  watch.c is built into this test alone, with the drive
 * list and the system's notifications stood in for here; no drive is
 * touched.
 */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "watch_private.h"

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

/* ------------------------------------------------------------------ */
/* What watch.c takes from the rest of libmadrip                       */
/* ------------------------------------------------------------------ */

madrip_status madrip_set_error(madrip_error *err, madrip_status status,
                               const char *fmt, ...)
{
    if (err) {
        va_list ap;
        err->status = status;
        va_start(ap, fmt);
        vsnprintf(err->message, sizeof(err->message), fmt, ap);
        va_end(ap);
    }
    return status;
}

madrip_status madrip_fail(madrip_error *err, madrip_status status,
                          madrip_code code, const char *fmt, ...)
{
    if (err) {
        va_list ap;
        err->status = status;
        err->code = code;
        va_start(ap, fmt);
        vsnprintf(err->message, sizeof(err->message), fmt, ap);
        va_end(ap);
    }
    return status;
}

madrip_status madrip_fail_arguments(madrip_error *err, const char *function)
{
    return madrip_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                       MADRIP_E_INVALID_ARGUMENTS, "%s(): invalid arguments",
                       function);
}

madrip_status madrip_fail_memory(madrip_error *err)
{
    return madrip_fail(err, MADRIP_ERR_NO_MEMORY, MADRIP_E_NO_MEMORY,
                       "out of memory");
}

madrip_status madrip_wrap(madrip_error *err, const madrip_error *from,
                          const char *fmt, ...)
{
    if (err && from) {
        char prefix[256];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(prefix, sizeof(prefix), fmt, ap);
        va_end(ap);
        madrip_error inner = *from;
        *err = inner;
        snprintf(err->message, sizeof(err->message), "%.255s: %.700s", prefix,
                 inner.message);
    }
    return from ? from->status : MADRIP_ERR_INVALID_ARGUMENT;
}

void madrip_clear_error(madrip_error *err)
{
    if (err) {
        err->status = MADRIP_OK;
        err->code = MADRIP_CODE_NONE;
        err->message[0] = '\0';
    }
}

madrip_ctx *madrip_use_ctx(madrip_ctx *ctx)
{
    (void)ctx;
    return NULL;
}

void madrip_restore_ctx(madrip_ctx *saved)
{
    (void)saved;
}

void madrip_log(const madrip_ctx *ctx, madrip_log_level level, const char *fmt,
                ...)
{
    (void)ctx;
    (void)level;
    (void)fmt;
}

char *madrip_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *copy = malloc(n);
    if (copy)
        memcpy(copy, s, n);
    return copy;
}

bool madrip_sized_in(void *out, size_t size, const void *in, size_t first)
{
    size_t in_size;
    if (!in)
        return false;
    memcpy(&in_size, in, sizeof(in_size));
    if (in_size < first)
        return false;
    memcpy(out, in, first);
    memcpy(out, &size, sizeof(size));
    return true;
}

/* The drives there are, and which have a disc: what each test sets. */
static const char *listed[8];
static bool discs[8];

char **madrip_drive_list(madrip_ctx *ctx, madrip_error *err)
{
    (void)ctx;
    (void)err;
    size_t n = 0;
    while (listed[n])
        n++;
    char **list = calloc(n + 1, sizeof(*list));
    for (size_t i = 0; list && i < n; i++)
        list[i] = madrip_strdup(listed[i]);
    return list;
}

void madrip_drive_list_free(char **devices)
{
    for (char **d = devices; d && *d; d++)
        free(*d);
    free(devices);
}

static bool has_disc(const char *device)
{
    for (size_t i = 0; listed[i]; i++)
        if (strcmp(listed[i], device) == 0)
            return discs[i];
    return false;
}

/* The system's notifications: methods named in @refuse do not start. */
static unsigned refuse;
static madrip_watch *started;
static int stops;

madrip_status madrip_watch_start(madrip_watch *w, madrip_watch_method method,
                                 madrip_error *err)
{
    if (refuse & (1u << method))
        return madrip_set_error(err, MADRIP_ERR_UNSUPPORTED, "refused");
    madrip_watch_look(w, false, has_disc);
    w->backend = &started;
    started = w;
    return MADRIP_OK;
}

void madrip_watch_stop(madrip_watch *w)
{
    w->backend = NULL;
    started = NULL;
    stops++;
}

/* ------------------------------------------------------------------ */
/* The events                                                          */
/* ------------------------------------------------------------------ */

static char events[1024];

static void record(void *opaque, madrip_watch_event event, const char *device)
{
    static const char *const names[] = {"arrived", "removed", "added",
                                        "unplugged"};
    (void)opaque;
    size_t used = strlen(events);
    snprintf(events + used, sizeof(events) - used, "%s%s %s", used ? ", " : "",
             names[event], device);
}

/* What came since the last call, as "arrived /dev/a, removed /dev/b". */
static bool came(const char *expected)
{
    bool same = strcmp(events, expected) == 0;
    if (!same)
        fprintf(stderr, "events: \"%s\", not \"%s\"\n", events, expected);
    events[0] = '\0';
    return same;
}

static madrip_watch *watch_by(const madrip_watch_method *methods, size_t count,
                              madrip_error *err)
{
    madrip_watch_options o;
    madrip_watch_options_init(&o);
    o.callback = record;
    o.methods = methods;
    o.method_count = count;
    return madrip_watch_new((madrip_ctx *)&o, &o, err);
}

/* Discs and drives coming and going: each change once, in order. */
static void check_events(void)
{
    madrip_error err;
    listed[0] = "/dev/a";
    discs[0] = true;
    listed[1] = "/dev/b";
    discs[1] = false;
    listed[2] = NULL;

    madrip_watch *w = watch_by(NULL, 0, &err);
    CHECK(w && started == w);
    if (!w)
        return;
    /* What is there at the start is no change. */
    CHECK(came(""));

    madrip_watch_set(w, "/dev/b", true);
    CHECK(came("arrived /dev/b"));
    madrip_watch_set(w, "/dev/b", true); /* again: no change */
    CHECK(came(""));
    madrip_watch_set(w, "/dev/b", false);
    CHECK(came("removed /dev/b"));

    /* A drive not seen: it, then its disc. */
    madrip_watch_set(w, "/dev/c", true);
    CHECK(came("added /dev/c, arrived /dev/c"));
    /* One without a disc: it alone. */
    madrip_watch_set(w, "/dev/d", false);
    CHECK(came("added /dev/d"));

    /* A drive gone: its disc first, if it had one. */
    madrip_watch_gone(w, "/dev/a");
    CHECK(came("removed /dev/a, unplugged /dev/a"));
    madrip_watch_gone(w, "/dev/d");
    CHECK(came("unplugged /dev/d"));
    madrip_watch_gone(w, "/dev/a"); /* gone already */
    CHECK(came(""));

    /* Looking again at the list: /dev/c gone with its disc, /dev/b's
     * disc in, /dev/e new with one. */
    listed[0] = "/dev/b";
    discs[0] = true;
    listed[1] = "/dev/e";
    discs[1] = true;
    madrip_watch_look(w, true, has_disc);
    CHECK(came("removed /dev/c, unplugged /dev/c, arrived /dev/b, "
               "added /dev/e, arrived /dev/e"));
    madrip_watch_look(w, true, has_disc); /* nothing changed */
    CHECK(came(""));

    madrip_watch_free(w);
    CHECK(!started && stops == 1);
    CHECK(came(""));
}

/* The methods: tried in the caller's order, the first that starts kept;
 * if none does, each one's reason. */
static void check_methods(void)
{
    madrip_error err;
    listed[0] = NULL;
    /* Room for more methods than there are. */
    madrip_watch_method available[16];
    size_t count = 0;
    bool has_missing = false;
    madrip_watch_method missing = MADRIP_WATCH_KERNEL;
    for (size_t i = 0; madrip_watch_method_get(i) && i < 16; i++) {
        const madrip_watch_method_info *m = madrip_watch_method_get(i);
        if (m->available)
            available[count++] = m->method;
        else {
            missing = m->method;
            has_missing = true;
        }
    }

    /* Each available one alone. */
    for (size_t i = 0; i < count; i++) {
        madrip_watch *w = watch_by(&available[i], 1, &err);
        CHECK(w && madrip_watch_get_method(w) == available[i]);
        madrip_watch_free(w);
    }
    /* The first refused: the next. */
    if (count >= 2) {
        refuse = 1u << available[0];
        madrip_watch *w = watch_by(available, count, &err);
        CHECK(w && madrip_watch_get_method(w) == available[1]);
        madrip_watch_free(w);
    }
    /* All refused, and one this system has not: each says why. */
    refuse = ~0u;
    madrip_watch_method tried[16 + 1];
    size_t n = 0;
    if (has_missing)
        tried[n++] = missing;
    for (size_t i = 0; i < count; i++)
        tried[n++] = available[i];
    CHECK(!watch_by(tried, n, &err) && err.status == MADRIP_ERR_UNSUPPORTED);
    CHECK(strstr(err.message, "discs put in cannot be noticed"));
    for (size_t i = 0; i < n; i++)
        CHECK(strstr(err.message,
                     madrip_watch_method_get((size_t)tried[i])->name));
    if (has_missing)
        CHECK(strstr(err.message, "not on this system"));
    CHECK(strstr(err.message, "refused") || count == 0);
    refuse = 0;
    CHECK(!started);
}

int main(void)
{
    check_events();
    check_methods();
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
