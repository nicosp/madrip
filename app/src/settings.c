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
#include "command.h"
#include <madrip-app/codes.h>
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/metadata.h>
#include <madrip/rip.h>
#include <madrip-app/config.h>
#include <madrip-app/settings.h>

/* A path's value, "~/" expanded once, as the settings are made. */
struct expanded {
    const madrip_config_key *key; /* the schema's, MADRIP_CONFIG_TYPE_PATH */
    char *value;                  /* NULL: none, or it could not be */
    madrip_error error;           /* why not, if it could not be */
};

struct madrip_settings {
    madrip_ctx *ctx; /* checks the values saved */
    madrip_config *file;      /* NULL: none read */
    char *path;               /* the file's */
    madrip_config_place place;
    bool has_file;            /* not no_file: madrip_settings_save() writes */
    madrip_config *overrides; /* never NULL */
    madrip_tags *added;       /* madrip_settings_options.tags, or NULL */
    madrip_tags *tags;        /* the file's [tags] under them, or NULL */
    struct expanded *paths; /* each of the schema's paths */
    size_t path_count;
    /* What madrip_settings_rip_options() points to. */
    char *format_options, *provider_options, *drive_options;
};

static madrip_status derive(madrip_settings *s, madrip_error *err);

void madrip_settings_options_init_sized(madrip_settings_options *o, size_t size)
{
    if (!o || size < sizeof(o->size))
        return;
    memset(o, 0, size);
    o->size = size;
}

void madrip_settings_free(madrip_settings *s)
{
    if (!s)
        return;
    madrip_config_free(s->file);
    madrip_config_free(s->overrides);
    madrip_tags_free(s->added);
    madrip_tags_free(s->tags);
    free(s->format_options);
    free(s->provider_options);
    free(s->drive_options);
    free(s->path);
    for (size_t i = 0; i < s->path_count; i++)
        free(s->paths[i].value);
    free(s->paths);
    free(s);
}

static madrip_settings *fail(madrip_settings *s)
{
    madrip_settings_free(s);
    return NULL;
}

static madrip_settings *out_of_memory(madrip_settings *s, madrip_error *err)
{
    app_fail_memory(err);
    return fail(s);
}

/* The file's [tags], the added ones over them; false without memory. */
static bool merge_tags(madrip_settings *s)
{
    size_t count = madrip_config_entry_count(s->file, "tags");
    if (!count && !s->added)
        return true;
    madrip_tags *t = madrip_tags_new(NULL);
    if (!t)
        return false;
    const char *key, *value;
    bool ok = true;
    for (size_t i = 0;
         ok && madrip_config_entry_at(s->file, "tags", i, &key, &value, NULL);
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

/* Each of the schema's paths, expanded: a value that cannot be (a "~/"
 * without a home directory) keeps why, for madrip_settings_get_path(). */
static bool expand_paths(madrip_settings *s)
{
    size_t n = 0;
    for (size_t i = 0; madrip_config_schema_get(i); i++)
        n += madrip_config_schema_get(i)->type == MADRIP_CONFIG_TYPE_PATH;
    if (n && !(s->paths = calloc(n, sizeof(*s->paths))))
        return false;
    const madrip_config_key *k;
    for (size_t i = 0; (k = madrip_config_schema_get(i)) != NULL; i++) {
        if (k->type != MADRIP_CONFIG_TYPE_PATH)
            continue;
        struct expanded *e = &s->paths[s->path_count++];
        e->key = k;
        app_clear_error(&e->error);
        const char *v = madrip_settings_get(s, k->section, k->key, NULL);
        /* Empty is not set: the default drive, say. */
        if (v && *v &&
            madrip_config_expand_path(v, &e->value, &e->error) ==
                MADRIP_ERR_NO_MEMORY)
            return false;
    }
    return true;
}

/* Every override checked as the file's values are. */
static madrip_status check_overrides(madrip_ctx *ctx, const madrip_config *c,
                                     madrip_error *err)
{
    const char *section;
    for (size_t i = 0; (section = madrip_config_section_at(c, i)) != NULL;
         i++) {
        const char *key, *value;
        for (size_t j = 0;
             madrip_config_entry_at(c, section, j, &key, &value, NULL); j++) {
            madrip_error e;
            if (madrip_config_check_value(ctx, section, key, value, &e) !=
                MADRIP_OK)
                return app_wrap(err, &e, N_("[%s] %s"), section, key);
        }
    }
    return MADRIP_OK;
}

/* The configuration file @path, or the first madrip_config_find() finds,
 * read and checked into @s. */
static madrip_status read_file(madrip_settings *s, const char *path,
                               madrip_ctx *ctx, madrip_config_warning_cb warn,
                               void *warn_data, madrip_error *err)
{
    madrip_status st;
    s->place = path ? MADRIP_CONFIG_PLACE_GIVEN : MADRIP_CONFIG_PLACE_USER;
    if (path) {
        if (!(s->path = app_strdup(path)))
            return app_fail_memory(err);
    } else {
        char *dir = NULL;
        madrip_error ignored;
        if (madrip_app_program_dir(&dir, &ignored) != MADRIP_OK)
            dir = NULL; /* then not next to the program */
        st = madrip_config_find(dir, &s->path, &s->place, err);
        free(dir);
        if (st != MADRIP_OK)
            return st;
    }
    if (!s->path)
        return MADRIP_OK; /* none: save writes the user's */
    madrip_error e;
    if (!(s->file = madrip_config_load(s->path, false, &e)))
        return app_error_forward(err, &e);
    /* Its own encoders first: [format.NAME] may be one's options. */
    st = app_command_register(ctx, s->file, err);
    if (st != MADRIP_OK)
        return st;
    return madrip_config_validate(s->file, ctx, warn, warn_data, err);
}

madrip_settings *madrip_settings_new(madrip_ctx *ctx,
                                     const madrip_settings_options *options,
                                     madrip_error *err)
{
    madrip_settings_options o;
    madrip_settings_options_init(&o);
    if (options) {
        /* The first version's fields, 0.1's: all of them. */
        if (options->size < offsetof(madrip_settings_options, warn_data) +
                                sizeof(options->warn_data)) {
            app_fail_arguments(err, __func__);
            return NULL;
        }
        memcpy(&o, options,
               options->size < sizeof(o) ? options->size : sizeof(o));
        o.size = sizeof(o);
    }
    madrip_settings *s = calloc(1, sizeof(*s));
    if (!s) {
        app_fail_memory(err);
        return NULL;
    }
    s->ctx = ctx;
    s->overrides = o.overrides ? madrip_config_copy(o.overrides, err)
                               : madrip_config_new(err);
    if (!s->overrides)
        return fail(s);
    if (o.tags && !(s->added = madrip_tags_copy(o.tags, NULL)))
        return out_of_memory(s, err);
    if (!o.no_file) {
        s->has_file = true;
        if (read_file(s, o.path, ctx, o.warn, o.warn_data, err) != MADRIP_OK)
            return fail(s);
    }
    /* After the file, whose command formats the overrides may name. */
    if (o.overrides && check_overrides(ctx, s->overrides, err) != MADRIP_OK)
        return fail(s);
    if (derive(s, err) != MADRIP_OK)
        return fail(s);
    app_clear_error(err);
    return s;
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

madrip_settings *madrip_settings_save(const madrip_settings *s,
                                      const char *section, const char *key,
                                      const char *value, madrip_error *err)
{
    if (!s || !section || !key) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    if (!s->has_file) {
        app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_NO_FILE,
                 N_("no configuration file is in use"));
        return NULL;
    }
    if (value && madrip_config_check_value(s->ctx, section, key, value, err) !=
                     MADRIP_OK)
        return NULL;
    /* The file read, as it is now; written there, or where it was the
     * system's (not the user's to change) or none, to the user's. */
    madrip_settings *n = calloc(1, sizeof(*n));
    if (!n) {
        app_fail_memory(err);
        return NULL;
    }
    n->ctx = s->ctx;
    n->has_file = true;
    n->place = s->place == MADRIP_CONFIG_PLACE_SYSTEM ? MADRIP_CONFIG_PLACE_USER
                                                      : s->place;
    if (s->path && s->place != MADRIP_CONFIG_PLACE_SYSTEM) {
        if (!(n->path = app_strdup(s->path)))
            return out_of_memory(n, err);
    } else if (madrip_config_user_path(&n->path, err) != MADRIP_OK) {
        return fail(n);
    }
    madrip_config *c = s->path ? madrip_config_load(s->path, true, err)
                               : madrip_config_new(err);
    if (!c)
        return fail(n);
    madrip_status st = madrip_config_set(c, section, key, value, err);
    if (st == MADRIP_OK)
        st = madrip_config_save(c, n->path, err);
    madrip_config_free(c);
    if (st != MADRIP_OK)
        return fail(n);
    /* The new settings: @s's, that key alone of the file changed. */
    if (!(n->file = s->file ? madrip_config_copy(s->file, err)
                            : madrip_config_new(err)) ||
        !(n->overrides = madrip_config_copy(s->overrides, err)))
        return fail(n);
    if (s->added && !(n->added = madrip_tags_copy(s->added, NULL)))
        return out_of_memory(n, err);
    if (madrip_config_set(n->file, section, key, value, err) != MADRIP_OK ||
        derive(n, err) != MADRIP_OK)
        return fail(n);
    app_clear_error(err);
    return n;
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

const char *madrip_settings_get(const madrip_settings *s, const char *section,
                                const char *key, madrip_settings_source *source)
{
    if (source)
        *source = MADRIP_SETTINGS_SOURCE_DEFAULT;
    if (!s || !section || !key)
        return NULL;
    const madrip_config_key *k = madrip_config_schema_find(section, key);
    /* Empty, for all but text and paths (where it means none): not set. */
    bool empty_is_unset = k && k->type != MADRIP_CONFIG_TYPE_STRING &&
                          k->type != MADRIP_CONFIG_TYPE_PATH;
    const char *v = madrip_config_get(s->overrides, section, key);
    if (v && !(empty_is_unset && !v[0])) {
        if (source)
            *source = MADRIP_SETTINGS_SOURCE_OVERRIDE;
        return v;
    }
    if ((v = madrip_config_get(s->file, section, key)) &&
        !(empty_is_unset && !v[0])) {
        if (source)
            *source = MADRIP_SETTINGS_SOURCE_FILE;
        return v;
    }
    if (k && k == madrip_config_schema_find("output", "format")) {
        /* The one default that depends on the build. */
        const madrip_encoder_info *flac = madrip_encoder_find(s->ctx, "flac");
        return flac && flac->available ? "flac" : "wav";
    }
    return k ? k->fallback : NULL;
}

bool madrip_settings_get_bool(const madrip_settings *s, const char *section,
                              const char *key, bool *value)
{
    const char *v = madrip_settings_get(s, section, key, NULL);
    char low[8];
    size_t n = v ? strlen(v) : sizeof(low);
    if (!value || n >= sizeof(low))
        return false;
    for (size_t i = 0; i <= n; i++)
        low[i] = v[i] >= 'A' && v[i] <= 'Z' ? (char)(v[i] - 'A' + 'a') : v[i];
    return app_parse_bool(low, value);
}

/* The value as true or false; false where there is none. */
static bool setting_bool(const madrip_settings *s, const char *section,
                         const char *key)
{
    bool b = false;
    return madrip_settings_get_bool(s, section, key, &b) && b;
}

bool madrip_settings_get_int(const madrip_settings *s, const char *section,
                             const char *key, long *value)
{
    const char *v = madrip_settings_get(s, section, key, NULL);
    long n;
    if (!value || !v || !app_parse_int(v, LONG_MIN, LONG_MAX, &n))
        return false;
    *value = n;
    return true;
}

madrip_status madrip_settings_get_path(const madrip_settings *s,
                                       const char *section, const char *key,
                                       const char **path, madrip_error *err)
{
    if (!path)
        return app_fail_arguments(err, __func__);
    *path = NULL;
    const madrip_config_key *k =
        s && section && key ? madrip_config_schema_find(section, key) : NULL;
    for (size_t i = 0; k && i < s->path_count; i++) {
        const struct expanded *e = &s->paths[i];
        if (e->key != k)
            continue;
        if (e->error.status != MADRIP_OK)
            return app_error_forward(err, &e->error);
        *path = e->value;
        app_clear_error(err);
        return MADRIP_OK;
    }
    return app_fail_arguments(err, __func__); /* not a path setting */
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
             madrip_config_entry_at(layers[l], section, i, &key, &value, &line);
             i++) {
            madrip_error e;
            if (set(target, key, value, &e) == MADRIP_OK)
                continue;
            if (l == 0) {
                app_wrap(&e, &e, N_("[%s] %s"), section, key);
                return app_wrap(err, &e, N_("%s:%d"), s->path, line);
            }
            return app_error_forward(err, &e);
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
        return app_fail_arguments(err, __func__);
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
        return app_fail_arguments(err, __func__);
    char section[64];
    snprintf(section, sizeof(section), "metadata.%s",
             madrip_provider_get_info(provider)->name);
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
    if (!v ||
        !app_parse_int(v, MADRIP_MIN_READ_SECTORS, MADRIP_MAX_READ_SECTORS, &n))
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

void madrip_settings_network_setup(const madrip_settings *settings,
                                   madrip_ctx *ctx)
{
    if (!settings || !ctx)
        return;
    bool offline = false;
    madrip_settings_get_bool(settings, "network", "offline", &offline);
    madrip_ctx_set_offline(ctx, offline);
    long timeout = 0;
    if (madrip_settings_get_int(settings, "network", "timeout", &timeout) &&
        timeout > 0 && timeout <= MADRIP_NETWORK_TIMEOUT_MAX)
        madrip_ctx_set_network_timeout(ctx, (int)timeout, NULL);
    else
        madrip_ctx_set_network_timeout(ctx, 0, NULL);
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
             (section = madrip_config_section_at(layers[k], i)) != NULL; i++) {
            if (strlen(section) <= n || !starts_with_word(section, prefix))
                continue;
            const char *key, *value;
            for (size_t j = 0; madrip_config_entry_at(layers[k], section, j,
                                                      &key, &value, NULL);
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

/* [drive] @key's @value, not one of @words nor a number from @min to
 * @max. */
static madrip_status drive_value(madrip_error *err, const char *key,
                                 const char *value, const char *words, long min,
                                 long max)
{
    madrip_error e;
    app_fail(&e, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_VALUE_WORDS_OR_RANGE,
             N_("\"%s\" is not one of %s, nor a number from %ld to %ld"), value,
             words, min, max);
    return app_wrap(err, &e, N_("[%s] %s"), "drive", key);
}

/* @c's lists (formats, providers...) without the spaces a person puts in
 * them: libmadrip takes none.  False without memory. */
static bool tidy_lists(madrip_config *c)
{
    const madrip_config_key *k;
    for (size_t i = 0; c && (k = madrip_config_schema_get(i)) != NULL; i++) {
        if (k->type != MADRIP_CONFIG_TYPE_FORMATS &&
            k->type != MADRIP_CONFIG_TYPE_PROVIDERS &&
            k->type != MADRIP_CONFIG_TYPE_LIST)
            continue;
        const char *v = madrip_config_get(c, k->section, k->key);
        if (!v || !strpbrk(v, " \t"))
            continue;
        char *tidy = app_list(v);
        bool ok = tidy && madrip_config_set(c, k->section, k->key, tidy,
                                            NULL) == MADRIP_OK;
        free(tidy);
        if (!ok)
            return false;
    }
    return true;
}

/* What the settings work out once, as they are made: the tags, the
 * paths expanded, and the rip options' named settings. */
static madrip_status derive(madrip_settings *s, madrip_error *err)
{
    bool none[3];
    if (!tidy_lists(s->file) || !tidy_lists(s->overrides) || !merge_tags(s) ||
        !expand_paths(s))
        return app_fail_memory(err);
    s->format_options = section_lines(s, "format.", &none[0]);
    s->provider_options = section_lines(s, "metadata.", &none[1]);
    s->drive_options = section_lines(s, "drive.", &none[2]);
    if ((!s->format_options && !none[0]) ||
        (!s->provider_options && !none[1]) || (!s->drive_options && !none[2]))
        return app_fail_memory(err);
    return MADRIP_OK;
}

/* Each format of @formats given its options from the file, to find a
 * wrong one now, with its file and line, not when a rip starts. */
static madrip_status check_formats(const madrip_settings *s,
                                   const char *formats, madrip_error *err)
{
    for (const char *p = formats; p && *p;) {
        size_t n = strcspn(p, ",");
        char name[33];
        snprintf(name, sizeof(name), "%.*s", (int)n, p);
        madrip_error e;
        madrip_output *out = madrip_output_new(NULL, name, &e);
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
static madrip_status rip_options(const madrip_settings *s,
                                 madrip_rip_options *o, madrip_error *err)
{
    madrip_rip_options_init(o);
    madrip_status st;

    if ((st = madrip_settings_get_path(s, "drive", "device", &o->device,
                                       err)) != MADRIP_OK ||
        (st = madrip_settings_get_path(s, "output", "directory", &o->directory,
                                       err)) != MADRIP_OK)
        return st;

    const char *v = madrip_settings_get(s, "drive", "offset", NULL);
    long n;
    o->offset_auto = !v || same_word(v, "auto");
    if (!o->offset_auto) {
        if (!app_parse_int(v, -MADRIP_MAX_OFFSET, MADRIP_MAX_OFFSET, &n))
            return drive_value(err, "offset", v, "auto", -MADRIP_MAX_OFFSET,
                               MADRIP_MAX_OFFSET);
        o->offset = (int32_t)n;
    }
    v = madrip_settings_get(s, "drive", "paranoia", NULL);
    o->paranoia = !v                        ? MADRIP_PARANOIA_AUTO
                  : same_word(v, "off")     ? MADRIP_PARANOIA_OFF
                  : same_word(v, "overlap") ? MADRIP_PARANOIA_OVERLAP
                                            : MADRIP_PARANOIA_FULL;
    long retries = 20;
    madrip_settings_get_int(s, "drive", "retries", &retries);
    o->max_retries = (int)retries;
    o->plain_first = setting_bool(s, "drive", "plain-first");
    o->repair = setting_bool(s, "verify", "repair");
    v = madrip_settings_get(s, "drive", "secure-read", NULL);
    o->secure_read = v && same_word(v, "paranoia") ? MADRIP_SECURE_PARANOIA
                                                   : MADRIP_SECURE_REREAD;
    v = madrip_settings_get(s, "drive", "passes", NULL);
    o->passes = 0;
    if (v && !same_word(v, "auto")) {
        if (!app_parse_int(v, 1, MADRIP_PASSES_MAX, &n))
            return drive_value(err, "passes", v, "auto", 1, MADRIP_PASSES_MAX);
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
            return drive_value(err, speeds[i], v, i ? "same, max" : "auto, max",
                               1, 99);
    }

    o->formats = madrip_settings_get(s, "output", "format", NULL);
    if ((st = check_formats(s, o->formats, err)) != MADRIP_OK)
        return st;
    o->format_options = s->format_options;
    o->provider_options = s->provider_options;
    o->drive_options = s->drive_options;
    o->naming = madrip_settings_get(s, "output", "naming", NULL);
    o->album_naming = madrip_settings_get(s, "output", "album-naming", NULL);
    o->single_file = setting_bool(s, "output", "single-file");
    o->overwrite = setting_bool(s, "output", "overwrite");
    o->resume = setting_bool(s, "output", "resume");
    v = madrip_settings_get(s, "output", "deemphasis", NULL);
    o->deemphasis = v && same_word(v, "never")   ? MADRIP_RIP_DEEMPHASIS_NEVER
                    : v && same_word(v, "force") ? MADRIP_RIP_DEEMPHASIS_FORCE
                                                 : MADRIP_RIP_DEEMPHASIS_AUTO;
    v = madrip_settings_get(s, "output", "data-tracks", NULL);
    o->data_tracks = v && same_word(v, "raw")         ? MADRIP_DATA_RAW
                     : v && same_word(v, "iso")       ? MADRIP_DATA_ISO
                     : v && same_word(v, "directory") ? MADRIP_DATA_DIRECTORY
                                                      : MADRIP_DATA_NONE;
    o->tags = s->tags;
    o->replaygain = setting_bool(s, "replaygain", "enabled");
    v = madrip_settings_get(s, "replaygain", "peak", NULL);
    o->true_peak = !v || !same_word(v, "sample");

    madrip_settings_source source;
    o->providers = madrip_settings_get(s, "metadata", "providers", &source);
    o->skip_unbuilt_providers = source == MADRIP_SETTINGS_SOURCE_DEFAULT;
    v = madrip_settings_get(s, "verify", "methods", NULL);
    char methods[64];
    size_t mi = 0;
    for (; v && v[mi] && mi + 1 < sizeof(methods); mi++)
        methods[mi] = (char)app_ascii_tolower((unsigned char)v[mi]);
    methods[mi] = '\0';
    madrip_error e;
    if (v && madrip_verify_parse(methods, o->verify, MADRIP_VERIFY_MAX,
                                 &o->verify_count, &e) != MADRIP_OK)
        return app_wrap(err, &e, N_("[%s] %s"), "verify", "methods");
    v = madrip_settings_get(s, "accuraterip", "server", NULL);
    o->accuraterip_server = v && *v ? v : NULL;
    v = madrip_settings_get(s, "ctdb", "server", NULL);
    o->ctdb_server = v && *v ? v : NULL;
    v = madrip_settings_get(s, "ctdb", "parity-server", NULL);
    o->ctdb_parity_server = v && *v ? v : NULL;

    o->cover_art = setting_bool(s, "cover", "enabled");
    v = madrip_settings_get(s, "cover", "size", NULL);
    o->cover_size = !v || same_word(v, "original")    ? 0
                    : app_parse_int(v, 250, 1200, &n) ? (int)n
                                                      : 500;
    o->cover_embed = setting_bool(s, "cover", "embed");
    o->cover_file = madrip_settings_get(s, "cover", "file", NULL);
    v = madrip_settings_get(s, "cover", "server", NULL);
    o->cover_art_server = v && *v ? v : NULL;
    return MADRIP_OK;
}

madrip_status madrip_settings_rip_options_sized(const madrip_settings *s,
                                                madrip_rip_options *o,
                                                size_t size, madrip_error *err)
{
    /* The first version's fields, 0.1's: all of them. */
    if (!s || !o ||
        size < offsetof(madrip_rip_options, repair) + sizeof(o->repair))
        return app_fail_arguments(err, __func__);
    madrip_rip_options full;
    madrip_status st = rip_options(s, &full, err);
    if (st != MADRIP_OK)
        return st;
    /* A caller's struct larger than ours: what this build does not know
     * of it takes the running libmadrip's defaults; then what fits of
     * ours over them, and the caller's size. */
    if (size > sizeof(full))
        madrip_rip_options_init_sized(o, size);
    full.size = size;
    memcpy(o, &full, size < sizeof(full) ? size : sizeof(full));
    app_clear_error(err);
    return MADRIP_OK;
}
