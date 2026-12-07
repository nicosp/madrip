/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The settings a rip takes: overrides, over the configuration file, over
 * the schema's defaults.
 */

#include <ctype.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/metadata.h>
#include <madrip/rip.h>
#include <madrip-app/config.h>
#include <madrip-app/settings.h>

struct madrip_settings {
    madrip_config *file;      /* NULL: none read */
    char *path;               /* the file's */
    madrip_config_place place;
    bool loaded;              /* madrip_settings_load() was called */
    madrip_config *overrides; /* in memory only */
    madrip_tags *added;       /* madrip_settings_add_tag()'s, or NULL */
    madrip_tags *tags;        /* the file's [tags] under them, or NULL */
    /* What madrip_settings_rip_options() points to. */
    char *device, *directory;
    /* madrip_settings_get_path()'s, the last for each section and key. */
    struct expanded {
        char *section, *key, *value;
    } *paths;
    size_t path_count;
    char *format_options, *provider_options, *drive_options;
};

madrip_settings *madrip_settings_new(madrip_error *err)
{
    madrip_settings *s = calloc(1, sizeof(*s));
    if (!s) {
        app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return NULL;
    }
    if (!(s->overrides = madrip_config_new(err))) {
        free(s);
        return NULL;
    }
    app_clear_error(err);
    return s;
}

void madrip_settings_free(madrip_settings *s)
{
    if (!s)
        return;
    madrip_config_free(s->file);
    madrip_config_free(s->overrides);
    madrip_tags_free(s->added);
    madrip_tags_free(s->tags);
    free(s->device);
    free(s->directory);
    free(s->format_options);
    free(s->provider_options);
    free(s->drive_options);
    free(s->path);
    for (size_t i = 0; i < s->path_count; i++) {
        free(s->paths[i].section);
        free(s->paths[i].key);
        free(s->paths[i].value);
    }
    free(s->paths);
    free(s);
}

/* The file's [tags], the added ones over them; false without memory. */
static bool rebuild_tags(madrip_settings *s)
{
    madrip_tags_free(s->tags);
    s->tags = NULL;
    size_t count = madrip_config_count(s->file, "tags");
    if (!count && !s->added)
        return true;
    madrip_tags *t = madrip_tags_new();
    if (!t)
        return false;
    const char *key, *value;
    bool ok = true;
    for (size_t i = 0;
         ok && madrip_config_entry(s->file, "tags", i, &key, &value, NULL);
         i++)
        ok = madrip_tags_add(t, key, value, NULL) == MADRIP_OK;
    if (ok && s->added)
        ok = madrip_tags_merge(t, s->added, NULL) == MADRIP_OK;
    if (!ok) {
        madrip_tags_free(t);
        return false;
    }
    s->tags = t;
    return true;
}

madrip_status madrip_settings_load(madrip_settings *s, const char *path,
                                   madrip_ctx *ctx,
                                   madrip_config_warning_fn warn,
                                   void *warn_data, madrip_error *err)
{
    if (!s)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no settings");
    madrip_config_free(s->file);
    s->file = NULL;
    free(s->path);
    s->path = NULL;

    char *found = NULL;
    madrip_config_place place = MADRIP_CONFIG_USER;
    madrip_status st;
    if (path) {
        found = app_strdup(path);
        if (!found)
            return app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    } else {
        char *dir = NULL;
        madrip_error ignored;
        if (madrip_app_program_dir(&dir, &ignored) != MADRIP_OK)
            dir = NULL; /* then not next to the program */
        st = madrip_config_find(dir, &found, &place, err);
        free(dir);
        if (st != MADRIP_OK)
            return st;
    }

    madrip_config *c = NULL;
    if (found) {
        madrip_error e;
        c = madrip_config_load(found, false, &e);
        st = c ? madrip_config_validate(c, ctx, warn, warn_data, err)
               : app_error_forward(err, &e);
        if (st != MADRIP_OK) {
            madrip_config_free(c);
            free(found);
            rebuild_tags(s);
            return st;
        }
    }
    s->file = c;
    s->path = found;
    s->place = place;
    s->loaded = true;
    if (!rebuild_tags(s))
        return app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    app_clear_error(err);
    return MADRIP_OK;
}

bool madrip_settings_drive_section(const madrip_drive_info *drive,
                                   char *section, size_t size)
{
    static const char prefix[] = "drive.";
    size_t n = sizeof(prefix) - 1;
    if (!section || size <= n)
        return false;
    memcpy(section, prefix, n);
    return madrip_drive_info_name(drive, section + n, size - n);
}

madrip_status madrip_settings_save(madrip_settings *s, madrip_ctx *ctx,
                                   const char *section, const char *key,
                                   const char *value, madrip_error *err)
{
    if (!s || !section || !key)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no setting");
    if (!s->loaded)
        return app_error(err, MADRIP_ERR_UNSUPPORTED,
                         "no configuration file is in use");
    madrip_status st = MADRIP_OK;
    if (value && (st = madrip_config_check_value(ctx, section, key, value,
                                                 err)) != MADRIP_OK)
        return st;
    /* The file read, as it is now; written there, or where it was the
     * system's (not the user's to change) or none, to the user's. */
    char *write = NULL;
    if (s->path && s->place != MADRIP_CONFIG_SYSTEM)
        write = app_strdup(s->path);
    else if ((st = madrip_config_user_path(&write, err)) != MADRIP_OK)
        return st;
    if (!write)
        return app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    madrip_config *c = s->path ? madrip_config_load(s->path, true, err)
                               : madrip_config_new(err);
    if (!c) {
        free(write);
        return err ? err->status : MADRIP_ERR_NO_MEMORY;
    }
    st = madrip_config_set(c, section, key, value, err);
    if (st == MADRIP_OK)
        st = madrip_config_save(c, write, err);
    madrip_config_free(c);
    /* The settings take it, that key alone (what madrip_settings_get()
     * gave for the others stays), and the file is now the one written. */
    if (st == MADRIP_OK && !s->file && !(s->file = madrip_config_new(err)))
        st = err ? err->status : MADRIP_ERR_NO_MEMORY;
    if (st == MADRIP_OK)
        st = madrip_config_set(s->file, section, key, value, err);
    if (st != MADRIP_OK) {
        free(write);
        return st;
    }
    free(s->path);
    s->path = write;
    if (s->place == MADRIP_CONFIG_SYSTEM)
        s->place = MADRIP_CONFIG_USER;
    app_clear_error(err);
    return MADRIP_OK;
}

const char *madrip_settings_path(const madrip_settings *s,
                                 madrip_config_place *place)
{
    if (!s || !s->path)
        return NULL;
    if (place)
        *place = s->place;
    return s->path;
}

const madrip_config *madrip_settings_file(const madrip_settings *s)
{
    return s ? s->file : NULL;
}

madrip_status madrip_settings_override(madrip_settings *s, madrip_ctx *ctx,
                                       const char *section, const char *key,
                                       const char *value, madrip_error *err)
{
    if (!s)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no settings");
    madrip_status st = madrip_config_check_value(ctx, section, key, value,
                                                 err);
    if (st == MADRIP_OK)
        st = madrip_config_set(s->overrides, section, key, value, err);
    return st;
}

bool madrip_settings_add_tag(madrip_settings *s, const char *key,
                             const char *value)
{
    if (!s || !key || !value)
        return false;
    if (!s->added && !(s->added = madrip_tags_new()))
        return false;
    return madrip_tags_add(s->added, key, value, NULL) == MADRIP_OK &&
           rebuild_tags(s);
}

const char *madrip_settings_get(const madrip_settings *s,
                                const char *section, const char *key,
                                madrip_setting_source *source)
{
    if (source)
        *source = MADRIP_SETTING_DEFAULT;
    if (!s || !section || !key)
        return NULL;
    const madrip_config_key *k = madrip_config_schema_find(section, key);
    /* Empty, for all but text and paths (where it means none): not set. */
    bool empty_is_unset =
        k && k->type != MADRIP_CONFIG_STRING && k->type != MADRIP_CONFIG_PATH;
    const char *v = madrip_config_get(s->overrides, section, key);
    if (v && !(empty_is_unset && !v[0])) {
        if (source)
            *source = MADRIP_SETTING_OVERRIDE;
        return v;
    }
    if ((v = madrip_config_get(s->file, section, key)) &&
        !(empty_is_unset && !v[0])) {
        if (source)
            *source = MADRIP_SETTING_FILE;
        return v;
    }
    if (k && k == madrip_config_schema_find("output", "format")) {
        /* The one default that depends on the build. */
        const madrip_encoder_info *flac = madrip_encoder_find("flac");
        return flac && flac->available ? "flac" : "wav";
    }
    return k ? k->fallback : NULL;
}

bool madrip_settings_get_bool(const madrip_settings *s, const char *section,
                              const char *key)
{
    const char *v = madrip_settings_get(s, section, key, NULL);
    char low[8];
    size_t n = v ? strlen(v) : sizeof(low);
    if (n >= sizeof(low))
        return false;
    for (size_t i = 0; i <= n; i++)
        low[i] = v[i] >= 'A' && v[i] <= 'Z' ? (char)(v[i] - 'A' + 'a') : v[i];
    bool b = false;
    return app_parse_bool(low, &b) && b;
}

long madrip_settings_get_int(const madrip_settings *s, const char *section,
                             const char *key, long fallback)
{
    const char *v = madrip_settings_get(s, section, key, NULL);
    long n;
    return v && app_parse_int(v, LONG_MIN, LONG_MAX, &n) ? n : fallback;
}

/* A path's value, "~/" expanded, in *@path (malloc'd; NULL for none). */
static madrip_status expanded_path(const madrip_settings *s,
                                   const char *section, const char *key,
                                   char **path, madrip_error *err)
{
    *path = NULL;
    const char *v = madrip_settings_get(s, section, key, NULL);
    if (!v || !*v) {
        app_clear_error(err); /* empty is not set: the default drive, say */
        return MADRIP_OK;
    }
    return madrip_config_expand_path(v, path, err);
}

/* @s's slot for @section and @key's expanded path, made if need be. */
static struct expanded *path_slot(madrip_settings *s, const char *section,
                                  const char *key)
{
    for (size_t i = 0; i < s->path_count; i++)
        if (strcmp(s->paths[i].section, section) == 0 &&
            strcmp(s->paths[i].key, key) == 0)
            return &s->paths[i];
    struct expanded *more =
        realloc(s->paths, (s->path_count + 1) * sizeof(*more));
    if (!more)
        return NULL;
    s->paths = more;
    struct expanded *e = &more[s->path_count];
    e->section = app_strdup(section);
    e->key = app_strdup(key);
    e->value = NULL;
    if (!e->section || !e->key) {
        free(e->section);
        free(e->key);
        return NULL;
    }
    s->path_count++;
    return e;
}

madrip_status madrip_settings_get_path(madrip_settings *s, const char *section,
                                       const char *key, const char **path,
                                       madrip_error *err)
{
    if (!path)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "nowhere to put the path");
    *path = NULL;
    if (!s || !section || !key)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no settings, section or key");
    char *value;
    madrip_status st = expanded_path(s, section, key, &value, err);
    if (st != MADRIP_OK || !value)
        return st;
    struct expanded *e = path_slot(s, section, key);
    if (!e) {
        free(value);
        return app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    free(e->value);
    e->value = value;
    *path = value;
    return MADRIP_OK;
}

/* Each option of @section, the file's then the overrides', to @set. */
static madrip_status apply(const madrip_settings *s, const char *section,
                           madrip_status (*set)(void *, const char *,
                                                const char *, madrip_error *),
                           void *target, madrip_error *err)
{
    const madrip_config *layers[] = {s->file, s->overrides};
    for (size_t l = 0; l < 2; l++) {
        const char *key, *value;
        int line;
        for (size_t i = 0;
             madrip_config_entry(layers[l], section, i, &key, &value, &line);
             i++) {
            madrip_error e;
            if (set(target, key, value, &e) == MADRIP_OK)
                continue;
            if (l == 0)
                return app_error(err, e.status, "%s:%d: [%s] %s: %s",
                                 s->path, line, section, key, e.message);
            return app_error(err, e.status, "%s", e.message);
        }
    }
    app_clear_error(err);
    return MADRIP_OK;
}

static madrip_status set_output(void *target, const char *key,
                                const char *value, madrip_error *err)
{
    return madrip_output_set_option(target, key, value, err);
}

static madrip_status set_provider(void *target, const char *key,
                                  const char *value, madrip_error *err)
{
    return madrip_provider_set_option(target, key, value, err);
}

madrip_status madrip_settings_apply_output(const madrip_settings *s,
                                           madrip_output *output,
                                           madrip_error *err)
{
    if (!s || !output)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no settings or output");
    char section[64];
    snprintf(section, sizeof(section), "format.%s",
             madrip_output_encoder(output)->name);
    return apply(s, section, set_output, output, err);
}

madrip_status madrip_settings_apply_provider(const madrip_settings *s,
                                             madrip_provider *provider,
                                             madrip_error *err)
{
    if (!s || !provider)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no settings or provider");
    char section[64];
    snprintf(section, sizeof(section), "metadata.%s",
             madrip_provider_info_of(provider)->name);
    return apply(s, section, set_provider, provider, err);
}

const madrip_tags *madrip_settings_tags(const madrip_settings *s)
{
    return s ? s->tags : NULL;
}

/* --------------------------------------------------------------------- */
/* A rip's options                                                        */

static bool same_word(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a - 'A' + 'a') : *a;
        if (x != *b)
            return false;
    }
    return *a == *b;
}

/* Whether @s starts with @prefix, letters in any case. */
static bool starts_with_word(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++) {
        char x = *s >= 'A' && *s <= 'Z' ? (char)(*s - 'A' + 'a') : *s;
        if (x != *prefix)
            return false;
    }
    return true;
}

/* The drive's section's max-read, if a number madrip takes. */
static bool own_max_read(const madrip_settings *s,
                         const madrip_drive_info *drive, int *sectors)
{
    char section[160];
    long n;
    if (!madrip_settings_drive_section(drive, section, sizeof(section)))
        return false;
    const char *v = madrip_settings_get(s, section, "max-read", NULL);
    if (!v || !app_parse_int(v, MADRIP_MIN_READ_SECTORS,
                             MADRIP_MAX_READ_SECTORS, &n))
        return false;
    *sectors = (int)n;
    return true;
}

void madrip_settings_drive_setup(const madrip_settings *settings,
                                 madrip_drive *drive)
{
    madrip_drive_info info;
    madrip_error e;
    int sectors;
    if (settings && drive && !madrip_drive_is_image(drive) &&
        madrip_drive_get_info(drive, &info, &e) == MADRIP_OK &&
        own_max_read(settings, &info, &sectors))
        madrip_drive_set_max_read(drive, sectors, NULL);
}

/* Text that grows, for section_lines(). */
struct lines {
    char *s;
    size_t len, cap;
    bool failed;
};

static void add_line(struct lines *l, const char *name, const char *key,
                     const char *value)
{
    size_t need = l->len + strlen(name) + strlen(key) + strlen(value) + 4;
    if (l->failed)
        return;
    if (need > l->cap) {
        size_t cap = l->cap ? l->cap : 256;
        while (cap < need)
            cap *= 2;
        char *t = realloc(l->s, cap);
        if (!t) {
            l->failed = true;
            return;
        }
        l->s = t;
        l->cap = cap;
    }
    l->len += (size_t)snprintf(l->s + l->len, l->cap - l->len, "%s.%s=%s\n",
                               name, key, value);
}

/* A drive's offset or max-read, if a value madrip takes: what is not
 * ("auto", a word) is let be, as madrip ignores it. */
static bool drive_value_taken(const char *key, const char *value)
{
    long n;
    if (same_word(key, "offset"))
        return !same_word(value, "auto") &&
               app_parse_int(value, -MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, &n);
    if (same_word(key, "max-read"))
        return app_parse_int(value, MADRIP_MIN_READ_SECTORS,
                             MADRIP_MAX_READ_SECTORS, &n);
    return false;
}

/* The entries of the sections "PREFIX.NAME", the file's then the
 * overrides', as "NAME.KEY=VALUE" lines (madrip_rip_options'
 * format_options, provider_options, drive_options): malloc'd, NULL when
 * memory ran out (*@none for none at all). */
static char *section_lines(const madrip_settings *s, const char *prefix,
                           bool *none)
{
    struct lines l = {NULL, 0, 0, false};
    size_t n = strlen(prefix);
    bool drive = strcmp(prefix, "drive.") == 0;
    const madrip_config *layers[] = {s->file, s->overrides};
    for (size_t k = 0; k < 2; k++) {
        const char *section;
        for (size_t i = 0;
             (section = madrip_config_section(layers[k], i)) != NULL; i++) {
            if (strlen(section) <= n || !starts_with_word(section, prefix))
                continue;
            const char *key, *value;
            for (size_t j = 0;
                 madrip_config_entry(layers[k], section, j, &key, &value, NULL);
                 j++)
                if (!drive || drive_value_taken(key, value))
                    add_line(&l, section + n, key, value);
        }
    }
    *none = !l.failed && !l.s;
    if (l.failed) {
        free(l.s);
        return NULL;
    }
    return l.s;
}

/* Each format of @formats given its options from the file, to find a
 * wrong one now, with its file and line, not when a rip starts. */
static madrip_status check_formats(const madrip_settings *s,
                                   const char *formats, madrip_error *err)
{
    for (const char *p = formats; p && *p;) {
        size_t n = strcspn(p, ",");
        char name[32];
        snprintf(name, sizeof(name), "%.*s", (int)n, p);
        madrip_error e;
        madrip_output *out = madrip_output_new(name, &e);
        /* A format this build lacks: the rip says so. */
        madrip_status st =
            out ? madrip_settings_apply_output(s, out, err) : MADRIP_OK;
        madrip_output_free(out);
        if (st != MADRIP_OK)
            return st;
        p += n + (p[n] == ',');
    }
    return MADRIP_OK;
}

/* The settings' options, as this library has them: the caller's may be
 * of another version (madrip_settings_rip_options_sized()). */
static madrip_status rip_options(madrip_settings *s, madrip_rip_options *o,
                                 madrip_error *err)
{
    madrip_rip_options_init(o);
    madrip_status st;

    free(s->device);
    free(s->directory);
    free(s->format_options);
    free(s->provider_options);
    free(s->drive_options);
    s->device = s->directory = NULL;
    s->format_options = s->provider_options = s->drive_options = NULL;
    if ((st = expanded_path(s, "drive", "device", &s->device, err)) !=
            MADRIP_OK ||
        (st = expanded_path(s, "output", "directory", &s->directory, err)) !=
            MADRIP_OK)
        return st;
    o->device = s->device;
    o->directory = s->directory;

    const char *v = madrip_settings_get(s, "drive", "offset", NULL);
    long n;
    o->offset_auto = !v || same_word(v, "auto");
    if (!o->offset_auto) {
        if (!app_parse_int(v, -MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, &n))
            return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                             "[drive] offset: \"%s\" is not auto or a "
                             "number", v);
        o->offset = (int32_t)n;
    }
    v = madrip_settings_get(s, "drive", "paranoia", NULL);
    o->paranoia = !v                        ? MADRIP_PARANOIA_AUTO
                  : same_word(v, "off")     ? MADRIP_PARANOIA_OFF
                  : same_word(v, "overlap") ? MADRIP_PARANOIA_OVERLAP
                                            : MADRIP_PARANOIA_FULL;
    o->max_retries = (int)madrip_settings_get_int(s, "drive", "retries", 20);
    o->plain_first = madrip_settings_get_bool(s, "drive", "plain-first");
    o->repair = madrip_settings_get_bool(s, "verify", "repair");
    v = madrip_settings_get(s, "drive", "secure-read", NULL);
    o->secure_read = v && same_word(v, "paranoia") ? MADRIP_SECURE_PARANOIA
                                                   : MADRIP_SECURE_REREAD;
    v = madrip_settings_get(s, "drive", "passes", NULL);
    o->passes = 0;
    if (v && !same_word(v, "auto")) {
        if (!app_parse_int(v, 1, MADRIP_PASSES_MAX, &n))
            return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                             "[drive] passes: \"%s\" is not auto or 1 to "
                             "%d",
                             v, MADRIP_PASSES_MAX);
        o->passes = (int)n;
    }
    const char *speeds[2] = {"speed", "paranoia-speed"};
    int *into[2] = {&o->speed, &o->paranoia_speed};
    for (int i = 0; i < 2; i++) {
        v = madrip_settings_get(s, "drive", speeds[i], NULL);
        if (!v || same_word(v, "auto") || same_word(v, "same"))
            *into[i] = -1;
        else if (same_word(v, "max"))
            *into[i] = MADRIP_SPEED_MAX;
        else if (app_parse_int(v, 1, 99, &n))
            *into[i] = (int)n;
        else
            return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                             "[drive] %s: \"%s\" is not %s, max or a speed "
                             "from 1 to 99", speeds[i], v,
                             i ? "same" : "auto");
    }

    o->formats = madrip_settings_get(s, "output", "format", NULL);
    if ((st = check_formats(s, o->formats, err)) != MADRIP_OK)
        return st;
    bool none[3];
    s->format_options = section_lines(s, "format.", &none[0]);
    s->provider_options = section_lines(s, "metadata.", &none[1]);
    s->drive_options = section_lines(s, "drive.", &none[2]);
    if ((!s->format_options && !none[0]) ||
        (!s->provider_options && !none[1]) || (!s->drive_options && !none[2]))
        return app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    o->format_options = s->format_options;
    o->provider_options = s->provider_options;
    o->drive_options = s->drive_options;
    o->naming = madrip_settings_get(s, "output", "naming", NULL);
    o->album_naming = madrip_settings_get(s, "output", "album-naming", NULL);
    o->single_file = madrip_settings_get_bool(s, "output", "single-file");
    o->overwrite = madrip_settings_get_bool(s, "output", "overwrite");
    o->resume = madrip_settings_get_bool(s, "output", "resume");
    v = madrip_settings_get(s, "output", "deemphasis", NULL);
    o->deemphasis = v && same_word(v, "never")   ? MADRIP_DEEMPHASIS_NEVER
                    : v && same_word(v, "force") ? MADRIP_DEEMPHASIS_FORCE
                                                 : MADRIP_DEEMPHASIS_AUTO;
    v = madrip_settings_get(s, "output", "data-tracks", NULL);
    o->data_tracks = v && same_word(v, "raw")         ? MADRIP_DATA_RAW
                     : v && same_word(v, "iso")       ? MADRIP_DATA_ISO
                     : v && same_word(v, "directory") ? MADRIP_DATA_DIRECTORY
                                                      : MADRIP_DATA_NONE;
    o->tags = s->tags;
    o->replaygain = madrip_settings_get_bool(s, "replaygain", "enabled");
    v = madrip_settings_get(s, "replaygain", "peak", NULL);
    o->true_peak = !v || !same_word(v, "sample");

    madrip_setting_source source;
    o->providers = madrip_settings_get(s, "metadata", "providers", &source);
    o->skip_unbuilt_providers = source == MADRIP_SETTING_DEFAULT;
    v = madrip_settings_get(s, "verify", "methods", NULL);
    char methods[64];
    size_t mi = 0;
    for (; v && v[mi] && mi + 1 < sizeof(methods); mi++)
        methods[mi] = (char)tolower((unsigned char)v[mi]);
    methods[mi] = '\0';
    madrip_error e;
    if (v && madrip_verify_parse(methods, o->verify, &o->verify_count, &e) !=
                 MADRIP_OK)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "[verify] methods: %s", e.message);
    v = madrip_settings_get(s, "accuraterip", "server", NULL);
    o->accuraterip_server = v && *v ? v : NULL;
    v = madrip_settings_get(s, "ctdb", "server", NULL);
    o->ctdb_server = v && *v ? v : NULL;

    o->cover_art = madrip_settings_get_bool(s, "cover", "enabled");
    v = madrip_settings_get(s, "cover", "size", NULL);
    o->cover_size = !v || same_word(v, "original") ? 0
                    : app_parse_int(v, 250, 1200, &n) ? (int)n
                                                       : 500;
    o->cover_embed = madrip_settings_get_bool(s, "cover", "embed");
    o->cover_file = madrip_settings_get(s, "cover", "file", NULL);
    v = madrip_settings_get(s, "cover", "server", NULL);
    o->cover_art_server = v && *v ? v : NULL;
    return MADRIP_OK;
}

madrip_status madrip_settings_rip_options_sized(madrip_settings *s,
                                                madrip_rip_options *o,
                                                size_t size, madrip_error *err)
{
    /* The first version's fields: up to cover_art_server. */
    if (!s || !o ||
        size < offsetof(madrip_rip_options, cover_art_server) +
                   sizeof(o->cover_art_server))
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                         "no settings, or no options of a size madrip "
                         "knows");
    madrip_rip_options full;
    madrip_status st = rip_options(s, &full, err);
    if (st != MADRIP_OK)
        return st;
    /* What fits of them, and the caller's size. */
    full.size = size;
    memcpy(o, &full, size < sizeof(full) ? size : sizeof(full));
    app_clear_error(err);
    return MADRIP_OK;
}
