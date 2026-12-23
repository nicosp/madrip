/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The configuration file: an INI file kept line by line, so that saving
 * it changes only what was changed.
 */

#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include "command.h"
#include <madrip-app/codes.h>
#include <madrip/rip.h>
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/encode.h>
#include <madrip/metadata.h>
#include <madrip/template.h>
#include <madrip/vocab.h>
#include <madrip-app/config.h>

enum line_kind { LINE_BLANK, LINE_COMMENT, LINE_SECTION, LINE_ENTRY };

struct line {
    enum line_kind kind;
    char *text;    /* as it is written, without the line break */
    char *section; /* LINE_SECTION: its name; LINE_ENTRY: its section's */
    char *key;     /* LINE_ENTRY */
    char *value;   /* LINE_ENTRY, unquoted */
    int number;    /* in the file read; 0 if made since */
};

struct madrip_config {
    struct line *lines;
    size_t count, capacity;
    char *name; /* for messages */
    bool crlf;  /* the file's lines end in CR LF, so new ones do too */
};

#define MAX_FILE_SIZE (1 << 20)

/* --------------------------------------------------------------------- */
/* Strings                                                                */

static char *copy_n(const char *s, size_t n)
{
    char *c = malloc(n + 1);
    if (c) {
        memcpy(c, s, n);
        c[n] = '\0';
    }
    return c;
}

static char *copy(const char *s)
{
    return copy_n(s, strlen(s));
}

static char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

static bool same(const char *a, const char *b)
{
    for (; *a && lower(*a) == lower(*b); a++, b++)
        ;
    return lower(*a) == lower(*b);
}

static bool starts_with(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (lower(*s) != lower(*prefix))
            return false;
    return true;
}

static bool is_space(char c)
{
    return c == ' ' || c == '\t';
}

static bool valid_name(const char *s, size_t n)
{
    if (n == 0)
        return false;
    for (size_t i = 0; i < n; i++) {
        char c = s[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_'))
            return false;
    }
    return true;
}

/* --------------------------------------------------------------------- */
/* Lines                                                                  */

static void line_clear(struct line *l)
{
    free(l->text);
    free(l->section);
    free(l->key);
    free(l->value);
    memset(l, 0, sizeof(*l));
}

/* Make room for a line at @at; NULL without memory. */
static struct line *insert_line(madrip_config *c, size_t at)
{
    if (c->count == c->capacity) {
        size_t cap = c->capacity ? 2 * c->capacity : 32;
        struct line *l = realloc(c->lines, cap * sizeof(*l));
        if (!l)
            return NULL;
        c->lines = l;
        c->capacity = cap;
    }
    memmove(&c->lines[at + 1], &c->lines[at],
            (c->count - at) * sizeof(*c->lines));
    c->count++;
    memset(&c->lines[at], 0, sizeof(*c->lines));
    return &c->lines[at];
}

static void remove_line(madrip_config *c, size_t at)
{
    line_clear(&c->lines[at]);
    memmove(&c->lines[at], &c->lines[at + 1],
            (c->count - at - 1) * sizeof(*c->lines));
    c->count--;
}

/* "key = value", quoted if the spaces at its ends or a quote at its start
 * would be lost otherwise. */
static char *entry_text(const char *key, const char *value)
{
    size_t vl = strlen(value);
    bool quote = vl && (is_space(value[0]) || is_space(value[vl - 1]) ||
                        value[0] == '"');
    size_t n = strlen(key) + 3 + 2 * vl + 3;
    char *t = malloc(n);
    if (!t)
        return NULL;
    char *p = t;
    p += strlen(strcpy(p, key));
    p += strlen(strcpy(p, vl ? " = " : " ="));
    if (quote)
        *p++ = '"';
    for (const char *v = value; *v; v++) {
        if (quote && (*v == '"' || *v == '\\'))
            *p++ = '\\';
        *p++ = *v;
    }
    if (quote)
        *p++ = '"';
    *p = '\0';
    return t;
}

/* Fill @l as an entry; false without memory. */
static bool make_entry(struct line *l, const char *section, const char *key,
                       const char *value)
{
    l->kind = LINE_ENTRY;
    l->section = copy(section);
    l->key = copy(key);
    l->value = copy(value);
    l->text = entry_text(key, value);
    return l->section && l->key && l->value && l->text;
}

/* --------------------------------------------------------------------- */
/* Reading                                                                */

madrip_config *madrip_config_new(madrip_error *err)
{
    madrip_config *c = calloc(1, sizeof(*c));
    if (!c) {
        app_fail_memory(err);
        return NULL;
    }
    app_clear_error(err);
    return c;
}

/* *@to, a copy of @from (NULL for NULL); false without memory. */
static bool copy_field(char **to, const char *from)
{
    *to = from ? copy(from) : NULL;
    return !from || *to;
}

madrip_config *madrip_config_copy(const madrip_config *c, madrip_error *err)
{
    if (!c) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_config *d = madrip_config_new(err);
    if (!d)
        return NULL;
    d->crlf = c->crlf;
    bool ok = copy_field(&d->name, c->name);
    if (ok && c->count && !(d->lines = calloc(c->count, sizeof(*d->lines))))
        ok = false;
    if (ok)
        d->capacity = c->count;
    for (size_t i = 0; ok && i < c->count; i++) {
        const struct line *from = &c->lines[i];
        struct line *to = &d->lines[i];
        to->kind = from->kind;
        to->number = from->number;
        d->count++; /* freed with the rest, should a copy below fail */
        ok = copy_field(&to->text, from->text) &&
             copy_field(&to->section, from->section) &&
             copy_field(&to->key, from->key) &&
             copy_field(&to->value, from->value);
    }
    if (!ok) {
        madrip_config_free(d);
        app_fail_memory(err);
        return NULL;
    }
    return d;
}

void madrip_config_free(madrip_config *c)
{
    if (!c)
        return;
    for (size_t i = 0; i < c->count; i++)
        line_clear(&c->lines[i]);
    free(c->lines);
    free(c->name);
    free(c);
}

/* Why a line is none of the kinds: its message (N_() marked) and code. */
struct why {
    const char *message;
    int code;
};

#define WHY(w, c, m) ((w)->code = (c), (w)->message = (m))

/* Parse one line (without its break) into @l; why not in @why if it is
 * none of the kinds. */
static madrip_status parse_line(struct line *l, const char *s, size_t n,
                                const char *section, struct why *why)
{
    while (n && is_space(*s)) {
        s++;
        n--;
    }
    while (n && is_space(s[n - 1]))
        n--;
    if (n == 0) {
        l->kind = LINE_BLANK;
        return MADRIP_OK;
    }
    if (*s == '#' || *s == ';') {
        l->kind = LINE_COMMENT;
        return MADRIP_OK;
    }
    if (*s == '[') {
        if (s[n - 1] != ']') {
            WHY(why, MADRIP_APP_E_CONFIG_SECTION_END,
                N_("a section's name ends in ]"));
            return MADRIP_ERR_PARSE;
        }
        const char *name = s + 1;
        size_t nl = n - 2;
        while (nl && is_space(*name)) {
            name++;
            nl--;
        }
        while (nl && is_space(name[nl - 1]))
            nl--;
        if (!valid_name(name, nl)) {
            WHY(why, MADRIP_APP_E_CONFIG_SECTION_CHARS,
                N_("a section's name is letters, digits, '.', '-' and '_'"));
            return MADRIP_ERR_PARSE;
        }
        l->kind = LINE_SECTION;
        l->section = copy_n(name, nl);
        return l->section ? MADRIP_OK : MADRIP_ERR_NO_MEMORY;
    }

    const char *eq = memchr(s, '=', n);
    if (!eq) {
        WHY(why, MADRIP_APP_E_CONFIG_EXPECTED,
            N_("expected [section] or key = value"));
        return MADRIP_ERR_PARSE;
    }
    size_t kl = (size_t)(eq - s);
    while (kl && is_space(s[kl - 1]))
        kl--;
    if (!valid_name(s, kl)) {
        WHY(why, MADRIP_APP_E_CONFIG_KEY_CHARS,
            N_("a key is letters, digits, '.', '-' and '_'"));
        return MADRIP_ERR_PARSE;
    }
    if (!section) {
        WHY(why, MADRIP_APP_E_CONFIG_KEY_FIRST,
            N_("a key before any [section]"));
        return MADRIP_ERR_PARSE;
    }
    const char *v = eq + 1;
    size_t vl = n - (size_t)(v - s);
    while (vl && is_space(*v)) {
        v++;
        vl--;
    }

    char *value;
    if (vl && *v == '"') {
        value = malloc(vl);
        if (!value)
            return MADRIP_ERR_NO_MEMORY;
        size_t o = 0, i = 1;
        for (; i < vl && v[i] != '"'; i++) {
            if (v[i] == '\\') {
                if (i + 1 >= vl || (v[i + 1] != '"' && v[i + 1] != '\\')) {
                    free(value);
                    WHY(why, MADRIP_APP_E_CONFIG_QUOTE,
                        N_("in quotes, a backslash comes before \" or \\ "
                           "only"));
                    return MADRIP_ERR_PARSE;
                }
                i++;
            }
            value[o++] = v[i];
        }
        if (i >= vl || i != vl - 1) {
            free(value);
            if (i >= vl)
                WHY(why, MADRIP_APP_E_CONFIG_QUOTE_OPEN,
                    N_("a quote that is not closed"));
            else
                WHY(why, MADRIP_APP_E_CONFIG_AFTER_QUOTE,
                    N_("text after the closing quote"));
            return MADRIP_ERR_PARSE;
        }
        value[o] = '\0';
    } else {
        value = copy_n(v, vl);
        if (!value)
            return MADRIP_ERR_NO_MEMORY;
    }
    l->kind = LINE_ENTRY;
    l->value = value;
    l->key = copy_n(s, kl);
    l->section = copy(section);
    return l->key && l->section ? MADRIP_OK : MADRIP_ERR_NO_MEMORY;
}

madrip_config *madrip_config_parse(const char *text, size_t size,
                                   const char *name, madrip_error *err)
{
    if (!text && size) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_config *c = madrip_config_new(err);
    if (!c)
        return NULL;
    const char *where = name ? name : "configuration";
    madrip_error e;
    if (!(c->name = copy(name ? name : "configuration"))) {
        madrip_config_free(c);
        app_fail_memory(err);
        return NULL;
    }

    size_t pos = 0;
    if (size >= 3 && memcmp(text, "\xEF\xBB\xBF", 3) == 0)
        pos = 3; /* a byte order mark, which is not kept */
    const char *section = NULL;
    for (int number = 1; pos < size; number++) {
        const char *nl = memchr(text + pos, '\n', size - pos);
        size_t end = nl ? (size_t)(nl - text) : size;
        size_t n = end - pos;
        if (n && text[pos + n - 1] == '\r') {
            n--;
            if (number == 1)
                c->crlf = true;
        }
        if (memchr(text + pos, '\0', n)) {
            madrip_config_free(c);
            app_fail(&e, MADRIP_ERR_PARSE, MADRIP_APP_E_CONFIG_NUL,
                     N_("a NUL byte"));
            /* TRANSLATORS: a configuration file and a line of it. */
            app_wrap(err, &e, N_("%s:%d"), where, number);
            return NULL;
        }

        struct line *l = insert_line(c, c->count);
        struct why why = {NULL, 0};
        madrip_status st = l ? parse_line(l, text + pos, n, section, &why)
                             : MADRIP_ERR_NO_MEMORY;
        if (st == MADRIP_OK && !(l->text = copy_n(text + pos, n)))
            st = MADRIP_ERR_NO_MEMORY;
        if (st != MADRIP_OK) {
            madrip_config_free(c);
            if (st == MADRIP_ERR_NO_MEMORY)
                app_fail_memory(err);
            else {
                app_fail_text(&e, st, why.code, why.message);
                app_wrap(err, &e, N_("%s:%d"), where, number);
            }
            return NULL;
        }
        l->number = number;
        if (l->kind == LINE_SECTION)
            section = l->section;
        pos = nl ? end + 1 : size;
    }
    app_clear_error(err);
    return c;
}

madrip_config *madrip_config_load(const char *path, bool missing_ok,
                                  madrip_error *err)
{
    if (!path) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    errno = 0;
    FILE *f = app_fopen(path, "rb");
    if (!f) {
        if (errno == ENOENT && missing_ok) {
            /* Not there: an empty one, which saving creates. */
            madrip_config *c = madrip_config_new(err);
            if (c && !(c->name = copy(path))) {
                madrip_config_free(c);
                app_fail_memory(err);
                return NULL;
            }
            return c;
        }
        app_fail_file(err, MADRIP_ERR_OPEN, MADRIP_E_FILE_OPEN,
                      N_("%s: cannot open"), path);
        return NULL;
    }

    char *text = NULL;
    size_t size = 0, cap = 0;
    bool failed = false;
    for (;;) {
        if (size == cap) {
            cap = cap ? 2 * cap : 4096;
            char *t = cap <= MAX_FILE_SIZE ? realloc(text, cap) : NULL;
            if (!t) {
                failed = true;
                break;
            }
            text = t;
        }
        size_t got = fread(text + size, 1, cap - size, f);
        size += got;
        if (got == 0)
            break;
    }
    bool read_error = ferror(f) != 0;
    fclose(f);
    if (failed || read_error) {
        free(text);
        if (read_error)
            app_fail(err, MADRIP_ERR_READ, MADRIP_E_FILE_READ,
                     N_("%s: cannot read"), path);
        else if (cap > MAX_FILE_SIZE)
            app_fail(err, MADRIP_ERR_PARSE, MADRIP_APP_E_CONFIG_TOO_LARGE,
                     N_("%s: too large"), path);
        else
            app_fail_memory(err);
        return NULL;
    }
    madrip_config *c = madrip_config_parse(text, size, path, err);
    free(text);
    return c;
}

/* --------------------------------------------------------------------- */
/* Getting                                                                */

static bool matches(const struct line *l, const char *section, const char *key)
{
    return l->kind == LINE_ENTRY && same(l->section, section) &&
           (!key || same(l->key, key));
}

static const struct line *find_last(const madrip_config *c, const char *section,
                                    const char *key)
{
    if (!c || !section || !key)
        return NULL;
    for (size_t i = c->count; i-- > 0;)
        if (matches(&c->lines[i], section, key))
            return &c->lines[i];
    return NULL;
}

const char *madrip_config_get(const madrip_config *c, const char *section,
                              const char *key)
{
    const struct line *l = find_last(c, section, key);
    return l ? l->value : NULL;
}

/* @value as a bool, in any case. */
static bool parse_bool(const char *value, bool *out)
{
    char low[8];
    size_t n = strlen(value);
    if (n >= sizeof(low))
        return false;
    for (size_t i = 0; i <= n; i++)
        low[i] = lower(value[i]);
    return madrip_parse_bool(low, out);
}

bool madrip_config_get_bool(const madrip_config *c, const char *section,
                            const char *key, bool *value)
{
    const char *v = madrip_config_get(c, section, key);
    bool b;
    if (!v || !value || !parse_bool(v, &b))
        return false;
    *value = b;
    return true;
}

bool madrip_config_get_int(const madrip_config *c, const char *section,
                           const char *key, long *value)
{
    const char *v = madrip_config_get(c, section, key);
    long n;
    if (!v || !value || !madrip_parse_int(v, LONG_MIN, LONG_MAX, &n))
        return false;
    *value = n;
    return true;
}

const char *madrip_config_name(const madrip_config *c)
{
    return c && c->name ? c->name : "configuration";
}

int madrip_config_line(const madrip_config *c, const char *section,
                       const char *key)
{
    const struct line *l = find_last(c, section, key);
    return l ? l->number : 0;
}

size_t madrip_config_entry_count(const madrip_config *c, const char *section)
{
    size_t n = 0;
    for (size_t i = 0; c && section && i < c->count; i++)
        n += matches(&c->lines[i], section, NULL);
    return n;
}

bool madrip_config_entry_at(const madrip_config *c, const char *section,
                            size_t index, const char **key, const char **value,
                            int *line)
{
    for (size_t i = 0; c && section && i < c->count; i++) {
        const struct line *l = &c->lines[i];
        if (!matches(l, section, NULL) || index-- > 0)
            continue;
        if (key)
            *key = l->key;
        if (value)
            *value = l->value;
        if (line)
            *line = l->number;
        return true;
    }
    return false;
}

size_t madrip_config_section_count(const madrip_config *c)
{
    size_t n = 0;
    while (madrip_config_section_at(c, n))
        n++;
    return n;
}

const char *madrip_config_section_at(const madrip_config *c, size_t index)
{
    for (size_t i = 0; c && i < c->count; i++) {
        const struct line *l = &c->lines[i];
        if (l->kind != LINE_SECTION)
            continue;
        bool seen = false;
        for (size_t k = 0; k < i && !seen; k++)
            seen = c->lines[k].kind == LINE_SECTION &&
                   same(c->lines[k].section, l->section);
        if (!seen && index-- == 0)
            return l->section;
    }
    return NULL;
}

/* --------------------------------------------------------------------- */
/* Setting                                                                */

static madrip_status check_names(const char *section, const char *key,
                                 const char *value, madrip_error *err)
{
    if (!section || !valid_name(section, strlen(section)))
        return app_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_SECTION_NAME,
            N_("\"%s\" is not a section's name"), section ? section : "");
    if (!key || !valid_name(key, strlen(key)))
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_KEY_NAME,
                        N_("\"%s\" is not a key's name"), key ? key : "");
    if (value && strpbrk(value, "\r\n")) {
        madrip_error e;
        app_fail(&e, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_VALUE_LINES,
                 N_("a value is one line"));
        return app_wrap(err, &e, N_("[%s] %s"), section, key);
    }
    return MADRIP_OK;
}

/* Add an entry after the last of its section, or in a new section at the
 * end. */
static madrip_status append_entry(madrip_config *c, const char *section,
                                  const char *key, const char *value,
                                  madrip_error *err)
{
    size_t had = c->count, at = c->count;
    bool found = false;
    for (size_t i = c->count; i-- > 0 && !found;) {
        const struct line *l = &c->lines[i];
        if ((l->kind == LINE_ENTRY || l->kind == LINE_SECTION) &&
            same(l->section, section)) {
            at = i + 1;
            found = true;
        }
    }
    if (!found) {
        /* A blank line between sections, then the header. */
        if (c->count && c->lines[c->count - 1].kind != LINE_BLANK) {
            struct line *b = insert_line(c, c->count);
            if (!b || !(b->text = copy("")))
                goto no_memory;
            b->kind = LINE_BLANK;
        }
        struct line *h = insert_line(c, c->count);
        if (!h)
            goto no_memory;
        h->kind = LINE_SECTION;
        h->section = copy(section);
        size_t n = strlen(section) + 3;
        h->text = malloc(n);
        if (!h->section || !h->text)
            goto no_memory;
        snprintf(h->text, n, "[%s]", section);
        at = c->count;
    }
    struct line *l = insert_line(c, at);
    if (!l)
        goto no_memory;
    if (!make_entry(l, section, key, value)) {
        remove_line(c, at);
        goto no_memory;
    }
    return MADRIP_OK;

no_memory:
    /* Take back what was added, which is all after the old end. */
    while (c->count > had)
        remove_line(c, c->count - 1);
    return app_fail_memory(err);
}

madrip_status madrip_config_set(madrip_config *c, const char *section,
                                const char *key, const char *value,
                                madrip_error *err)
{
    if (!c)
        return app_fail_arguments(err, __func__);
    madrip_status st = check_names(section, key, value, err);
    if (st != MADRIP_OK)
        return st;

    size_t first = c->count;
    for (size_t i = c->count; i-- > 0;) {
        if (!matches(&c->lines[i], section, key))
            continue;
        if (first != c->count)
            remove_line(c, first); /* a later one: only the first stays */
        first = i;
    }
    if (first == c->count) {
        if (value &&
            (st = append_entry(c, section, key, value, err)) != MADRIP_OK)
            return st;
    } else if (!value) {
        remove_line(c, first);
    } else {
        struct line *l = &c->lines[first];
        char *v = copy(value);
        char *t = entry_text(l->key, value);
        if (!v || !t) {
            free(v);
            free(t);
            return app_fail_memory(err);
        }
        free(l->value);
        free(l->text);
        l->value = v;
        l->text = t;
        l->number = 0;
    }
    app_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_config_remove_section(madrip_config *c,
                                           const char *section,
                                           madrip_error *err)
{
    if (!c || !section)
        return app_fail_arguments(err, __func__);
    if (!valid_name(section, strlen(section)))
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_APP_E_SECTION_NAME,
                        N_("\"%s\" is not a section's name"), section);
    for (size_t i = 0; i < c->count;) {
        const struct line *l = &c->lines[i];
        if (l->kind != LINE_SECTION || !same(l->section, section)) {
            i++;
            continue;
        }
        /* Its comment, above it with no blank line between. */
        size_t start = i;
        while (start > 0 && c->lines[start - 1].kind == LINE_COMMENT)
            start--;
        size_t end = i + 1;
        while (end < c->count && c->lines[end].kind != LINE_SECTION)
            end++;
        /* The comment before the next section, above it: the next's. */
        size_t keep = end;
        while (keep > i + 1 && c->lines[keep - 1].kind == LINE_COMMENT)
            keep--;
        for (size_t n = keep - start; n > 0; n--)
            remove_line(c, start);
        i = start + (end - keep);
    }
    app_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_config_add(madrip_config *c, const char *section,
                                const char *key, const char *value,
                                madrip_error *err)
{
    if (!c || !value)
        return app_fail_arguments(err, __func__);
    madrip_status st = check_names(section, key, value, err);
    if (st == MADRIP_OK)
        st = append_entry(c, section, key, value, err);
    if (st == MADRIP_OK)
        app_clear_error(err);
    return st;
}

/* --------------------------------------------------------------------- */
/* Saving                                                                 */

madrip_status madrip_config_save(const madrip_config *c, const char *path,
                                 madrip_error *err)
{
    if (!c || !path)
        return app_fail_arguments(err, __func__);
    /* Of a link, the file it is to: a link stays one. */
    char *target = app_link_target(path);
    if (!target)
        return app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                             N_("%s: cannot write"), path);
    madrip_status st = madrip_path_make_parents(target, err);
    if (st != MADRIP_OK) {
        free(target);
        return st;
    }
    char *tmp;
    FILE *f = app_replace_begin(target, &tmp);
    if (!f) {
        st = tmp ? app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                 N_("%s: cannot create"), tmp)
                 : app_fail_memory(err);
        free(tmp);
        free(target);
        return st;
    }
    const char *eol = c->crlf ? "\r\n" : "\n";
    bool ok = true;
    for (size_t i = 0; i < c->count && ok; i++)
        ok = fputs(c->lines[i].text, f) >= 0 && fputs(eol, f) >= 0;
    ok = app_replace_end(f, ok, tmp, target);
    free(tmp);
    free(target);
    if (!ok)
        return app_fail(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_WRITE,
                        N_("%s: cannot write"), path);
    app_clear_error(err);
    return MADRIP_OK;
}

/* --------------------------------------------------------------------- */
/* The schema                                                             */

/* gui/notice-discs: this system's ways, as madrip_watch_method_get()
 * names them. */
#if defined(__linux__)
#define NOTICE_DISCS "udev,kernel"
#elif defined(__APPLE__)
#define NOTICE_DISCS "diskarbitration"
#elif defined(_WIN32)
#define NOTICE_DISCS "windows"
#else
#define NOTICE_DISCS "none"
#endif

/* A number's macro as its text. */
#define NUMBER_(n) #n
#define NUMBER(n) NUMBER_(n)

/* What a drive's own section, [drive.MODEL], has besides [drive]'s
 * offset. */
static const madrip_config_key drive_own[] = {
    {"drive.MODEL", "max-read", MADRIP_CONFIG_TYPE_INT, "default",
     MADRIP_MIN_READ_SECTORS, MADRIP_MAX_READ_SECTORS, "default", NULL,
     "The sectors (2,352 bytes of audio each) the drive is asked for in "
     "one read, from 8 to 52; default reads 26 (61,152 bytes), under the "
     "64 KiB most drives and systems take. Less for a drive that fails "
     "or hangs on that; more only for one, and a system, that take it."},
};

static const madrip_config_key schema[] = {
    {"drive", "device", MADRIP_CONFIG_TYPE_PATH, NULL, 0, 0, NULL, "--device",
     "The drive or disc image (.cue, .bin, .toc, .nrg) to read; the "
     "system's default drive, as libcdio finds it, if empty or not set."},
    {"drive", "offset", MADRIP_CONFIG_TYPE_INT, "auto", -MADRIP_MAX_OFFSET,
     MADRIP_MAX_OFFSET, "auto", "--offset",
     "The drive's read offset in samples; auto takes it from AccurateRip's "
     "list of drives, or finds it from the disc (0 for images)."},
    {"drive", "paranoia", MADRIP_CONFIG_TYPE_CHOICE, "off|overlap|full", 0, 0,
     NULL, "--paranoia",
     "How hard to check what is read: full for drives and off for images "
     "if not set."},
    {"drive", "retries", MADRIP_CONFIG_TYPE_INT, NULL, 1, 1000, "20",
     "--retries", "Retries of a sector that does not read back the same."},
    {"drive", "speed", MADRIP_CONFIG_TYPE_INT, "auto|max", 1, 99, "auto",
     "--speed",
     "How fast the drive reads, in times a CD's speed: auto leaves it as "
     "it is.  Drives round to a speed of their own; the log says how fast "
     "each track went."},
    {"drive", "paranoia-speed", MADRIP_CONFIG_TYPE_INT, "same|max", 1, 99,
     "same", "--paranoia-speed",
     "How fast paranoia reads (tracks no database knows, and the plain "
     "read's fallback): slower reads can recover sectors faster ones "
     "miss."},
    {"drive", "plain-first", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "true",
     "--plain-first, --no-plain-first",
     "Read a track AccurateRip or the CTDB knows without paranoia first, "
     "which is fast: their rips check it.  Only if they do not vouch for "
     "it is it read again (secure-read), after the disc's first pass.  "
     "With secure-read re-read every track is read plainly first, so "
     "this only matters with paranoia."},
    {"drive", "secure-read", MADRIP_CONFIG_TYPE_CHOICE, "paranoia|re-read", 0,
     0, "re-read", "--secure-read",
     "How a track no database vouches for is read again, after the whole "
     "disc's first pass: with paranoia, or plainly again and compared "
     "sector by sector (re-read, EAC's Test & Copy), then only the sectors "
     "that differ, or that the drive's C2 pointers flag, read again until "
     "they agree; paranoia for those that never do.  Agreeing reads are "
     "consistent, not verified."},
    {"drive", "passes", MADRIP_CONFIG_TYPE_INT, "auto", 1, MADRIP_PASSES_MAX,
     "auto", "--passes",
     "How many of a track's reads must give the same CRC32 (re-read: of "
     "each sector), the first pass's counted: auto is 1 for paranoia (its "
     "read kept) and 2 for re-read.  A read that differs means more reads, up "
     "to twice this "
     "many."},

    {"output", "directory", MADRIP_CONFIG_TYPE_PATH, NULL, 0, 0, NULL,
     "--output",
     "Where the files go, with a directory per format when there are "
     "several; - is standard output.  None by default: madrip rip asks for "
     "it, the window asks where."},
    {"output", "format", MADRIP_CONFIG_TYPE_FORMATS, NULL, 0, 0, "flac",
     "--format",
     "The formats to write, all at once (flac when this build has it, else "
     "wav)."},
    {"output", "naming", MADRIP_CONFIG_TYPE_TEMPLATE, NULL, 0, 0,
     MADRIP_TEMPLATE_DEFAULT, "--naming",
     "The files' names, in foobar2000's title formatting, '/' between "
     "directories."},
    {"output", "deemphasis", MADRIP_CONFIG_TYPE_CHOICE, "auto|never|force", 0,
     0, "auto", "--deemphasis",
     "Audio mastered with pre-emphasis: de-emphasised where the disc flags "
     "it (auto), so that it plays right; kept as read (never), the cue "
     "sheet's FLAGS PRE saying so; or every track (force), for discs not "
     "flagged."},
    {"output", "data-tracks", MADRIP_CONFIG_TYPE_CHOICE,
     "none|raw|iso|directory", 0, 0, "none", "--data-tracks",
     "Data tracks (an Enhanced CD's, a mixed-mode disc's): not kept "
     "(none); every 2352-byte sector as on the disc (raw, a .bin); the "
     "file system, made to mount (iso, an .iso); or its files, copied "
     "into a directory (directory).  Beside the log."},
    {"output", "single-file", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "false",
     "--single-file, --no-single-file",
     "One file per format for the whole disc, named as the cue sheet and "
     "log beside it, instead of one per track."},
    {"output", "overwrite", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "false",
     "--overwrite, --no-overwrite",
     "Write over a rip's files already there.  Otherwise a disc whose "
     "tracks' files, or whose log, are there already is not ripped, and "
     "the files are left as they were: two discs no database knows are "
     "named alike."},
    {"output", "after", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, "", "--after",
     "A command run after each rip, through the shell (sh, or cmd on "
     "Windows): what the rip made is in its environment, MADRIP_DIR, "
     "MADRIP_LOG, MADRIP_CUE, MADRIP_FILES, MADRIP_EXIT and more, never in "
     "the command's text.  None if empty."},
    {"output", "resume", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "false",
     "--resume, --no-resume",
     "Go on with a rip that was stopped: a track whose files are there "
     "already is kept if one of them is lossless (FLAC, WAV, PCM) and "
     "AccurateRip or the CTDB vouches for its audio; the rest is ripped "
     "again, written over."},
    {"output", "album-naming", MADRIP_CONFIG_TYPE_TEMPLATE, NULL, 0, 0,
     MADRIP_TEMPLATE_ALBUM_DEFAULT, "--album-naming",
     "The cue sheet's and log's names, next to the first track."},

    {"metadata", "providers", MADRIP_CONFIG_TYPE_PROVIDERS, NULL, 0, 0,
     "musicbrainz,cdtext,ctdb", "--metadata",
     "Where to look the disc up, in order, or none."},

    {"verify", "methods", MADRIP_CONFIG_TYPE_LIST, "accuraterip|ctdb", 0, 0,
     "accuraterip,ctdb", "--verify",
     "The databases to verify each track by, in order, until one vouches "
     "for it: AccurateRip and the CUETools database (CTDB); or none."},
    {"verify", "repair", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "true",
     "--repair",
     "When the CTDB contradicts tracks of a whole rip and has parity data "
     "for the disc, repair them from it as the rip ends, the files "
     "written over and the log rewritten.  Only lossless rips that are "
     "not de-emphasised."},

    {"accuraterip", "server", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, NULL,
     "--accuraterip-server",
     "Another AccurateRip server than the real one, as http://host:port."},

    {"ctdb", "server", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, NULL,
     "--ctdb-server",
     "Another CTDB server than https://db.cue.tools, as https://host:port."},
    {"ctdb", "parity-server", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, NULL,
     "--ctdb-parity-server",
     "Where the CTDB's parity data, which repairs a rip, is, if not at "
     "https://s3.amazonaws.com/p.cuetools.net: as https://host/directory.  "
     "Over http, someone on the network could change what a repair "
     "writes."},

    {"network", "offline", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "false",
     "--offline, --no-offline",
     "Ask nothing of the network: no MusicBrainz, AccurateRip, CTDB, "
     "cover art or list of drive offsets.  The disc's CD-Text and a "
     "drive's own offset are still used."},
    {"network", "timeout", MADRIP_CONFIG_TYPE_INT, NULL, 1,
     MADRIP_NETWORK_TIMEOUT_MAX, NUMBER(MADRIP_NETWORK_TIMEOUT_DEFAULT),
     "--timeout",
     "Seconds to wait for a server, to connect and then while less than "
     "a byte a second comes, before going on without it."},

    {"cover", "enabled", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "true",
     "--cover-art, --no-cover-art",
     "Fetch the release's front cover from the Cover Art Archive."},
    {"cover", "size", MADRIP_CONFIG_TYPE_CHOICE, "250|500|1200|original", 0, 0,
     "500", "--cover-size",
     "How wide at most, in pixels, or as it was put there (original)."},
    {"cover", "embed", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "true",
     "--cover-embed, --no-cover-embed",
     "Embed it in each file that can have one (FLAC, Opus, MP3)."},
    {"cover", "file", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, "cover",
     "--cover-file",
     "Save it beside the cue sheet and log as NAME.jpg or NAME.png; empty "
     "saves none."},
    {"cover", "server", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, NULL,
     "--cover-art-server",
     "Another Cover Art Archive than the real one, as http://host:port."},

    {"replaygain", "enabled", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "true",
     "--replaygain, --no-replaygain", "Measure and tag ReplayGain."},
    {"replaygain", "peak", MADRIP_CONFIG_TYPE_CHOICE, "true|sample", 0, 0,
     "true", "--peak",
     "The ReplayGain peak to tag: the true peak or the sample "
     "peak."},

    {"gui", "theme", MADRIP_CONFIG_TYPE_CHOICE, "auto|light|dark", 0, 0, "auto",
     NULL,
     "The window's colours: the system's (auto, following it as it "
     "changes), light or dark."},
    {"gui", "language", MADRIP_CONFIG_TYPE_STRING, NULL, 0, 0, "auto", NULL,
     "The window's language: the system's (auto), or one such as en or el; "
     "English where there is no translation."},
    {"gui", "notice-discs", MADRIP_CONFIG_TYPE_LIST,
     "udev|kernel|diskarbitration|windows", 0, 0, NOTICE_DISCS, NULL,
     "How to notice discs put in and taken out, and drives plugged in, in "
     "order, the first that can be had used; or none.  Each system has "
     "its own: udev's events and the kernel's (Linux), DiskArbitration "
     "(macOS), Windows'."},

    {"cli", "quiet", MADRIP_CONFIG_TYPE_BOOL, NULL, 0, 0, "false",
     "--quiet, --no-quiet", "No progress."},
    {"cli", "verbose", MADRIP_CONFIG_TYPE_INT, NULL, 0, 2, "0", "--verbose",
     "More messages: 1, or 2 for debugging; each -v adds one."},
};

#define SCHEMA_COUNT (sizeof(schema) / sizeof(schema[0]))

const madrip_config_key *madrip_config_schema_get(size_t index)
{
    return index < SCHEMA_COUNT ? &schema[index] : NULL;
}

const madrip_config_key *madrip_config_schema_find(const char *section,
                                                   const char *key)
{
    for (size_t i = 0; section && key && i < SCHEMA_COUNT; i++)
        if (same(schema[i].section, section) && same(schema[i].key, key))
            return &schema[i];
    return NULL;
}

static bool schema_section(const char *section)
{
    for (size_t i = 0; i < SCHEMA_COUNT; i++)
        if (same(schema[i].section, section))
            return true;
    return false;
}

/* Is @word one of @words, '|' between them? */
static bool one_of(const char *word, const char *words)
{
    size_t wl = strlen(word);
    for (const char *p = words; p && *p;) {
        const char *bar = strchr(p, '|');
        size_t n = bar ? (size_t)(bar - p) : strlen(p);
        bool eq = n == wl;
        for (size_t i = 0; eq && i < n; i++)
            eq = lower(p[i]) == lower(word[i]);
        if (eq)
            return true;
        p = bar ? bar + 1 : p + n;
    }
    return false;
}

/* "off, overlap, full", for messages: keywords, not words to translate,
 * so commas only. */
static void list_words(const char *words, char *out, size_t size)
{
    size_t o = 0;
    for (const char *p = words; *p && o + 6 < size; p++) {
        if (*p == '|') {
            const char *sep = ", ";
            size_t sl = strlen(sep);
            memcpy(out + o, sep, sl);
            o += sl;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = '\0';
}

/* The next of the comma-separated @*p, without the spaces around it: its
 * start, its length in *n; @*p past its comma, or NULL after the last. */
static const char *list_item(const char **p, size_t *n)
{
    const char *item = *p + strspn(*p, " \t");
    size_t len = strcspn(item, ",");
    *p = item[len] ? item + len + 1 : NULL;
    while (len && (item[len - 1] == ' ' || item[len - 1] == '\t'))
        len--;
    *n = len;
    return item;
}

/* Whether @value has @word (of @n bytes) before @item. */
static bool listed_before(const char *value, const char *item, const char *word,
                          size_t n)
{
    for (const char *p = value; p && p < item;) {
        size_t len;
        const char *q = list_item(&p, &len);
        if (q < item && len == n && strncmp(q, word, n) == 0)
            return true;
    }
    return false;
}

char *app_list(const char *value)
{
    char *out = malloc(strlen(value) + 1), *o = out;
    for (const char *p = value; out && p;) {
        size_t n;
        const char *item = list_item(&p, &n);
        memcpy(o, item, n);
        o += n;
        if (p)
            *o++ = ',';
    }
    if (out)
        *o = '\0';
    return out;
}

/* MADRIP_CONFIG_TYPE_LIST: words of k->values, each once, or none. */
static madrip_status check_word_list(const madrip_config_key *k,
                                     const char *value, madrip_error *err)
{
    if (same(value, "none"))
        return MADRIP_OK;
    char words[256];
    list_words(k->values, words, sizeof(words));
    for (const char *p = value; p;) {
        size_t n;
        const char *item = list_item(&p, &n);
        char word[64];
        if (n == 0 || n >= sizeof(word))
            return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_BAD_LIST,
                            N_("\"%s\" is not a list of names"), value);
        memcpy(word, item, n);
        word[n] = '\0';
        if (!one_of(word, k->values))
            return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                            MADRIP_APP_E_VALUE_CHOICE,
                            N_("\"%s\" is not one of %s"), word, words);
        if (listed_before(value, item, word, n))
            return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                            MADRIP_E_LISTED_TWICE, N_("%s is listed twice"),
                            word);
    }
    return MADRIP_OK;
}

/* @name is not a format (@format) or a metadata provider madrip knows:
 * libmadrip's own errors. */
static madrip_status unknown_name(madrip_error *err, bool format,
                                  const char *name)
{
    if (format)
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_E_UNKNOWN_FORMAT, N_("unknown format \"%s\""),
                        name);
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_UNKNOWN_PROVIDER,
                    N_("unknown metadata provider \"%s\""), name);
}

/* @value, a list of formats (@ctx's: a program's own too) or of
 * providers. */
static madrip_status check_list(const madrip_ctx *ctx, const char *value,
                                bool formats, madrip_error *err)
{
    if (!formats && same(value, "none"))
        return MADRIP_OK;
    for (const char *p = value; p;) {
        size_t n;
        const char *item = list_item(&p, &n);
        char name[33]; /* the longest a format's may be, 32 */
        if (n == 0 || n >= sizeof(name))
            return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_BAD_LIST,
                            N_("\"%s\" is not a list of names"), value);
        memcpy(name, item, n);
        name[n] = '\0';
        if (formats ? !madrip_encoder_find(ctx, name)
                    : !madrip_provider_find(name))
            return unknown_name(err, formats, name);
        if (listed_before(value, item, name, n))
            return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                            MADRIP_E_LISTED_TWICE, N_("%s is listed twice"),
                            name);
    }
    return MADRIP_OK;
}

static madrip_status check_schema_value(const madrip_ctx *ctx,
                                        const madrip_config_key *k,
                                        const char *value, madrip_error *err)
{
    char words[128];
    /* Empty, for all but text and paths (where it means none): not set,
     * the default. */
    if (!value[0] && k->type != MADRIP_CONFIG_TYPE_STRING &&
        k->type != MADRIP_CONFIG_TYPE_PATH)
        return MADRIP_OK;
    switch (k->type) {
    case MADRIP_CONFIG_TYPE_STRING:
    case MADRIP_CONFIG_TYPE_PATH:
        return MADRIP_OK;
    case MADRIP_CONFIG_TYPE_BOOL: {
        bool b;
        if (parse_bool(value, &b))
            return MADRIP_OK;
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_APP_E_VALUE_BOOL,
                        N_("\"%s\" is not true or false"), value);
    }
    case MADRIP_CONFIG_TYPE_INT: {
        long n;
        if (one_of(value, k->values) ||
            madrip_parse_int(value, k->min, k->max, &n))
            return MADRIP_OK;
        if (k->values) {
            list_words(k->values, words, sizeof(words));
            return app_fail(
                err, MADRIP_ERR_INVALID_ARGUMENT,
                MADRIP_APP_E_VALUE_WORDS_OR_RANGE,
                N_("\"%s\" is not one of %s, nor a number from %ld to %ld"),
                value, words, k->min, k->max);
        }
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_APP_E_VALUE_RANGE,
                        N_("\"%s\" is not a number from %ld to %ld"), value,
                        k->min, k->max);
    }
    case MADRIP_CONFIG_TYPE_CHOICE:
        if (one_of(value, k->values))
            return MADRIP_OK;
        list_words(k->values, words, sizeof(words));
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_APP_E_VALUE_CHOICE,
                        N_("\"%s\" is not one of %s"), value, words);
    case MADRIP_CONFIG_TYPE_TEMPLATE: {
        madrip_error e;
        madrip_template *t = madrip_template_parse(value, &e);
        if (!t)
            return app_error_forward(err, &e);
        madrip_template_free(t);
        return MADRIP_OK;
    }
    case MADRIP_CONFIG_TYPE_FORMATS:
        return check_list(ctx, value, true, err);
    case MADRIP_CONFIG_TYPE_PROVIDERS:
        return check_list(ctx, value, false, err);
    case MADRIP_CONFIG_TYPE_LIST:
        return check_word_list(k, value, err);
    }
    return MADRIP_OK;
}

/* [@section] @key is not a setting: of madrip's, or of a drive's own. */
static madrip_status not_setting(madrip_error *err, const char *section,
                                 const char *key)
{
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                    MADRIP_APP_E_SETTING_UNKNOWN,
                    N_("[%s] %s is not a setting madrip knows"), section, key);
}

static madrip_status not_drive_setting(madrip_error *err, const char *section,
                                       const char *key)
{
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                    MADRIP_APP_E_SETTING_NOT_DRIVE,
                    N_("[%s] %s is not a setting a drive has its own of "
                       "(offset and max-read are)"),
                    section, key);
}

/* What follows "format." or "metadata.". */
static const char *after_dot(const char *section)
{
    const char *dot = strchr(section, '.');
    return dot ? dot + 1 : "";
}

madrip_status madrip_config_check_value(madrip_ctx *ctx, const char *section,
                                        const char *key, const char *value,
                                        madrip_error *err)
{
    if (!section || !key || !value)
        return app_fail_arguments(err, __func__);
    const madrip_config_key *k = madrip_config_schema_find(section, key);
    madrip_status st = MADRIP_OK;
    if (k) {
        st = check_schema_value(ctx, k, value, err);
    } else if (starts_with(section, "format.")) {
        const char *name = after_dot(section);
        const madrip_encoder_info *info = madrip_encoder_find(ctx, name);
        if (!info)
            return unknown_name(err, true, name);
        if (info->available) {
            madrip_error e;
            madrip_output *out = madrip_output_new(ctx, info->name, &e);
            st = out ? madrip_output_set_option(out, key, value, err)
                     : app_error_forward(err, &e);
            madrip_output_free(out);
        }
    } else if (starts_with(section, "metadata.")) {
        const char *name = after_dot(section);
        const madrip_provider_info *info = madrip_provider_find(name);
        if (!info)
            return unknown_name(err, false, name);
        if (ctx && info->available) {
            madrip_error e;
            madrip_provider *p = madrip_provider_new(ctx, info->name, &e);
            st = p ? madrip_provider_set_option(p, key, value, err)
                   : app_error_forward(err, &e);
            madrip_provider_free(p);
        }
    } else if (starts_with(section, "command.")) {
        st = app_command_check_value(after_dot(section), key, value, err);
    } else if (starts_with(section, "drive.")) {
        /* A drive's own: [drive.MODEL], as [drive] has them. */
        k = same(key, "offset")     ? madrip_config_schema_find("drive", key)
            : same(key, "max-read") ? &drive_own[0]
                                    : NULL;
        if (!k)
            return not_drive_setting(err, section, key);
        st = check_schema_value(ctx, k, value, err);
    } else if (same(section, "tags")) {
        madrip_tags *tags = madrip_tags_new(NULL);
        if (!tags)
            return app_fail_memory(err);
        st = madrip_tags_add(tags, key, value, err);
        madrip_tags_free(tags);
        if (st != MADRIP_OK)
            return st;
        /* MusicBrainz's vocabulary, for the tags that have one. */
        madrip_error e;
        if (madrip_vocab_check(key, value, NULL, 0, &e) != MADRIP_OK) {
            /* Its "KEY: " the caller says already. */
            size_t n = strlen(key);
            if (strncmp(e.message, key, n) == 0 && e.message[n] == ':' &&
                e.message[n + 1] == ' ')
                memmove(e.message, e.message + n + 2,
                        strlen(e.message + n + 2) + 1);
            return app_error_forward(err, &e);
        }
    } else {
        return not_setting(err, section, key);
    }
    if (st == MADRIP_OK)
        app_clear_error(err);
    return st;
}

/* @e, as a warning about @name's line @line, to @warn. */
static void warn_error(madrip_config_warning_cb warn, void *opaque,
                       const char *name, int line, const madrip_error *e)
{
    if (!warn)
        return;
    madrip_error w;
    app_wrap(&w, e, N_("%s:%d"), name, line);
    warn(opaque, &w);
}

madrip_status madrip_config_validate(const madrip_config *c, madrip_ctx *ctx,
                                     madrip_config_warning_cb warn,
                                     void *warn_data, madrip_error *err)
{
    if (!c)
        return app_fail_arguments(err, __func__);
    const char *name = c->name ? c->name : "configuration";
    for (size_t i = 0; i < c->count; i++) {
        const struct line *l = &c->lines[i];
        if (l->kind == LINE_SECTION) {
            bool known = schema_section(l->section) || same(l->section, "tags");
            madrip_error e;
            bool bad = false;
            if (starts_with(l->section, "format.")) {
                known = true;
                bad = !madrip_encoder_find(ctx, after_dot(l->section)) &&
                      unknown_name(&e, true, after_dot(l->section));
            } else if (starts_with(l->section, "drive.")) {
                known = true; /* a drive's own: any model */
            } else if (starts_with(l->section, "command.")) {
                known = true; /* an encoder of the user's own */
            } else if (starts_with(l->section, "metadata.")) {
                known = true;
                bad = !madrip_provider_find(after_dot(l->section)) &&
                      unknown_name(&e, false, after_dot(l->section));
            }
            if (!known) {
                app_fail(&e, MADRIP_ERR_INVALID_ARGUMENT,
                         MADRIP_APP_E_SECTION_UNKNOWN,
                         N_("[%s] is not a section madrip knows"), l->section);
                bad = true;
            }
            if (bad)
                warn_error(warn, warn_data, name, l->number, &e);
            continue;
        }
        if (l->kind != LINE_ENTRY)
            continue;
        if (schema_section(l->section) &&
            !madrip_config_schema_find(l->section, l->key)) {
            madrip_error e;
            not_setting(&e, l->section, l->key);
            warn_error(warn, warn_data, name, l->number, &e);
            continue;
        }
        if (starts_with(l->section, "drive.") && !same(l->key, "offset") &&
            !same(l->key, "max-read")) {
            madrip_error e;
            not_drive_setting(&e, l->section, l->key);
            warn_error(warn, warn_data, name, l->number, &e);
            continue;
        }
        if ((starts_with(l->section, "format.") &&
             !madrip_encoder_find(ctx, after_dot(l->section))) ||
            (starts_with(l->section, "metadata.") &&
             !madrip_provider_find(after_dot(l->section))) ||
            (!schema_section(l->section) && !same(l->section, "tags") &&
             !starts_with(l->section, "format.") &&
             !starts_with(l->section, "drive.") &&
             !starts_with(l->section, "command.") &&
             !starts_with(l->section, "metadata.")))
            continue; /* warned about with its section */
        madrip_error e;
        if (madrip_config_check_value(ctx, l->section, l->key, l->value, &e) !=
            MADRIP_OK) {
            app_wrap(&e, &e, N_("[%s] %s"), l->section, l->key);
            return app_wrap(err, &e, N_("%s:%d"), name, l->number);
        }
    }
    app_clear_error(err);
    return MADRIP_OK;
}

/* --------------------------------------------------------------------- */
/* Where it is                                                            */

/* An environment variable, in UTF-8 (malloc'd), or NULL. */
static char *env(const char *name)
{
#ifdef _WIN32
    wchar_t wname[64];
    size_t n = strlen(name);
    if (n >= 64)
        return NULL;
    for (size_t i = 0; i <= n; i++)
        wname[i] = (wchar_t)(unsigned char)name[i];
    const wchar_t *w = _wgetenv(wname);
    if (!w || !*w)
        return NULL;
    int size = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = size > 0 ? malloc((size_t)size) : NULL;
    if (s &&
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s, size, NULL, NULL) != size) {
        free(s);
        s = NULL;
    }
    return s;
#else
    const char *v = getenv(name);
    return v && *v ? copy(v) : NULL;
#endif
}

static char *join(const char *a, const char *b)
{
    size_t n = strlen(a) + strlen(b) + 1;
    char *s = malloc(n);
    if (s)
        snprintf(s, n, "%s%s", a, b);
    return s;
}

static char *home(void)
{
#ifdef _WIN32
    return env("USERPROFILE");
#else
    return env("HOME");
#endif
}

madrip_status madrip_config_user_path(char **path, madrip_error *err)
{
    if (!path)
        return app_fail_arguments(err, __func__);
    *path = NULL;
    const char *file = "/madrip/madrip.conf";
    char *base;
#ifdef _WIN32
    base = env("APPDATA");
    if (!base)
        return app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_ENV_UNSET,
                        N_("%s is not set"), "APPDATA");
#else
    base = env("XDG_CONFIG_HOME");
    if (base && base[0] != '/') {
        free(base); /* the specification says a relative one is ignored */
        base = NULL;
    }
    if (!base) {
        char *h = home();
        if (!h)
            return app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_ENV_UNSET,
                            N_("%s is not set"), "HOME");
#ifdef __APPLE__
        base = join(h, "/Library/Application Support");
#else
        base = join(h, "/.config");
#endif
        free(h);
    }
#endif
    *path = base ? join(base, file) : NULL;
    free(base);
    if (!*path)
        return app_fail_memory(err);
    app_clear_error(err);
    return MADRIP_OK;
}

#define MAX_PLACES 16
#define FILE_IN_DIR "/madrip/madrip.conf"

struct places {
    char *path[MAX_PLACES];
    madrip_config_place place[MAX_PLACES];
    size_t count;
    bool failed; /* out of memory */
};

/* Take @path (malloc'd) as the next place; NULL is out of memory. */
static void add_place(struct places *p, char *path, madrip_config_place kind)
{
    if (!path) {
        p->failed = true;
        return;
    }
    if (p->count == MAX_PLACES) {
        free(path);
        return;
    }
    p->path[p->count] = path;
    p->place[p->count++] = kind;
}

static void free_places(struct places *p)
{
    for (size_t i = 0; i < p->count; i++)
        free(p->path[i]);
}

/* Every place, in the order they are looked in. */
static void list_places(const char *program_dir, struct places *p)
{
    memset(p, 0, sizeof(*p));
    if (program_dir)
        add_place(p, join(program_dir, "/madrip.conf"),
                  MADRIP_CONFIG_PLACE_PROGRAM);

    char *user = NULL;
    if (madrip_config_user_path(&user, NULL) == MADRIP_OK)
        add_place(p, user, MADRIP_CONFIG_PLACE_USER);

#if defined(_WIN32)
    char *data = env("PROGRAMDATA");
    if (data)
        add_place(p, join(data, FILE_IN_DIR), MADRIP_CONFIG_PLACE_SYSTEM);
    free(data);
#else
    /* $XDG_CONFIG_DIRS, ':' between them; only absolute ones count.  On
     * macOS, as for the user's file, only when it is set: else
     * /Library/Application Support. */
    char *dirs = env("XDG_CONFIG_DIRS");
#ifdef __APPLE__
    const char *list = dirs ? dirs : "/Library/Application Support";
#else
    const char *list = dirs ? dirs : "/etc/xdg";
#endif
    for (const char *d = list; *d;) {
        size_t n = strcspn(d, ":");
        if (n && d[0] == '/') {
            char *dir = copy_n(d, n);
            add_place(p, dir ? join(dir, FILE_IN_DIR) : NULL,
                      MADRIP_CONFIG_PLACE_SYSTEM);
            free(dir);
        }
        d += n + (d[n] == ':');
    }
    free(dirs);
#endif
#if defined(MADRIP_APP_SYSCONFDIR) && !defined(_WIN32)
    add_place(p, copy(MADRIP_APP_SYSCONFDIR FILE_IN_DIR),
              MADRIP_CONFIG_PLACE_SYSTEM);
#endif
}

madrip_status madrip_config_search_path(const char *program_dir, size_t index,
                                        char **path, madrip_config_place *place,
                                        madrip_error *err)
{
    if (!path)
        return app_fail_arguments(err, __func__);
    *path = NULL;
    struct places p;
    list_places(program_dir, &p);
    if (p.failed) {
        free_places(&p);
        return app_fail_memory(err);
    }
    if (index < p.count) {
        *path = p.path[index];
        p.path[index] = NULL;
        if (place)
            *place = p.place[index];
    }
    free_places(&p);
    app_clear_error(err);
    return MADRIP_OK;
}

/* Is there a file at @path?  One that is there but cannot be read
 * counts, so that reading it says why. */
static bool is_there(const char *path)
{
    errno = 0;
    FILE *f = app_fopen(path, "rb");
    if (f) {
        fclose(f);
        return true;
    }
    return errno != ENOENT && errno != ENOTDIR && errno != 0;
}

madrip_status madrip_config_find(const char *program_dir, char **path,
                                 madrip_config_place *place, madrip_error *err)
{
    if (!path)
        return app_fail_arguments(err, __func__);
    *path = NULL;
    struct places p;
    list_places(program_dir, &p);
    if (p.failed) {
        free_places(&p);
        return app_fail_memory(err);
    }
    for (size_t i = 0; i < p.count && !*path; i++) {
        if (is_there(p.path[i])) {
            *path = p.path[i];
            p.path[i] = NULL;
            if (place)
                *place = p.place[i];
        }
    }
    free_places(&p);
    app_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_config_expand_path(const char *value, char **out,
                                        madrip_error *err)
{
    if (!value || !out)
        return app_fail_arguments(err, __func__);
    *out = NULL;
    if (value[0] == '~' &&
        (value[1] == '/' || value[1] == '\\' || value[1] == '\0')) {
        char *h = home();
        if (!h)
            return app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_NO_HOME,
                            N_("%s: there is no home directory"), value);
        *out = join(h, value + 1);
        free(h);
    } else {
        *out = copy(value);
    }
    if (!*out)
        return app_fail_memory(err);
    app_clear_error(err);
    return MADRIP_OK;
}
