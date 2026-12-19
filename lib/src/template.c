/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * foobar2000's title formatting (see template.h).  A template is parsed
 * into a list of nodes: text, fields, [conditional] sections and
 * $functions, whose arguments are lists of nodes themselves.  Evaluating
 * a list gives a string and whether it is "true": a field found, or a
 * function that says so.
 */

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "provider.h" /* madrip_strbuf */
#include <madrip/core.h>
#include <madrip/tags.h>
#include <madrip/template.h>

typedef enum { N_TEXT, N_FIELD, N_COND, N_FUNC } node_kind;

typedef struct node node;

typedef struct list {
    node *items;
    size_t count, cap;
} list;

struct node {
    node_kind kind;
    char *text;  /* N_TEXT: the text; N_FIELD, N_FUNC: the name */
    list body;   /* N_COND */
    list *args;  /* N_FUNC */
    size_t nargs;
};

struct madrip_template {
    list root;
};

static void list_free(list *l);

static void node_free(node *n)
{
    free(n->text);
    list_free(&n->body);
    for (size_t i = 0; i < n->nargs; i++)
        list_free(&n->args[i]);
    free(n->args);
}

static void list_free(list *l)
{
    for (size_t i = 0; i < l->count; i++)
        node_free(&l->items[i]);
    free(l->items);
    memset(l, 0, sizeof(*l));
}

static node *list_add(list *l)
{
    if (l->count == l->cap) {
        size_t cap = l->cap ? l->cap * 2 : 8;
        node *n = realloc(l->items, cap * sizeof(*n));
        if (!n)
            return NULL;
        l->items = n;
        l->cap = cap;
    }
    node *n = &l->items[l->count++];
    memset(n, 0, sizeof(*n));
    return n;
}

/* --------------------------------------------------------------------- */
/* Parsing                                                                */

typedef struct parser {
    const char *src, *p;
    madrip_error *err;
    madrip_status st;
} parser;

/* The first error found: @e's, where the parse is. */
static bool failed(parser *ps, const madrip_error *e)
{
    if (ps->st == MADRIP_OK)
        /* TRANSLATORS: where in a template an error is: "template, at
         * character 12: ( without its )". */
        ps->st = madrip_wrap(ps->err, e, N_("template, at character %lu"),
                             (unsigned long)(ps->p - ps->src) + 1);
    return false;
}

/* @fmt, N_() marked, with @code. */
static bool fail(parser *ps, madrip_code code, const char *fmt, ...)
    MADRIP_PRINTF(3, 4);
static bool fail(parser *ps, madrip_code code, const char *fmt, ...)
{
    madrip_error e;
    va_list ap;
    va_start(ap, fmt);
    madrip_vfail(&e, MADRIP_ERR_INVALID_ARGUMENT, code, fmt, ap);
    va_end(ap);
    return failed(ps, &e);
}

static bool no_memory(parser *ps)
{
    if (ps->st == MADRIP_OK)
        ps->st = madrip_fail_memory(ps->err);
    return false;
}

static char *dup_range(const char *s, size_t n)
{
    char *d = malloc(n + 1);
    if (d) {
        memcpy(d, s, n);
        d[n] = '\0';
    }
    return d;
}

/* Text up to a special character, with 'quoted' parts taken as they are.
 * Inside a function's arguments ',' and ')' end it as well. */
static bool parse_text(parser *ps, list *out, bool in_args)
{
    madrip_strbuf b = {0};
    while (*ps->p) {
        char c = *ps->p;
        if (c == '%' || c == '$' || c == '[' || c == ']' ||
            (in_args && (c == ',' || c == ')')))
            break;
        if (c == '\'') {
            const char *start = ++ps->p;
            if (*ps->p == '\'') { /* '' is a quote */
                madrip_strbuf_add(&b, "'");
                ps->p++;
                continue;
            }
            const char *end = strchr(start, '\'');
            if (!end) {
                madrip_strbuf_free(&b);
                ps->p = start - 1;
                return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED,
                            N_("%s without its %s"), "'", "'");
            }
            char *q = dup_range(start, (size_t)(end - start));
            if (q)
                madrip_strbuf_add(&b, q);
            free(q);
            ps->p = end + 1;
            continue;
        }
        char one[2] = {c, '\0'};
        madrip_strbuf_add(&b, one);
        ps->p++;
    }
    if (b.failed) {
        madrip_strbuf_free(&b);
        return no_memory(ps);
    }
    if (b.len) {
        node *n = list_add(out);
        if (!n) {
            madrip_strbuf_free(&b);
            return no_memory(ps);
        }
        n->kind = N_TEXT;
        n->text = b.s;
    } else {
        madrip_strbuf_free(&b);
    }
    return true;
}

static bool parse_list(parser *ps, list *out, char close, bool in_args);

static bool parse_field(parser *ps, list *out)
{
    const char *start = ++ps->p;
    const char *end = strchr(start, '%');
    if (!end) {
        ps->p = start - 1;
        return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED, N_("%s without its %s"),
                    "%", "%");
    }
    if (end == start) {
        ps->p = start - 1;
        return fail(ps, MADRIP_E_TEMPLATE_EMPTY_FIELD,
                    N_("%%%%: a field without its name"));
    }
    node *n = list_add(out);
    if (!n || !(n->text = dup_range(start, (size_t)(end - start))))
        return no_memory(ps);
    n->kind = N_FIELD;
    ps->p = end + 1;
    return true;
}

/* The functions call() knows, with the arguments each takes: a template
 * naming another, or giving one too few or too many, is refused when it
 * is parsed rather than giving "[UNKNOWN FUNCTION]" in a file name.
 * MAX_ARGS is what call() can hold. */
#define MAX_ARGS 16
enum { ODD = 1 }; /* $replace(s,a,b,...): pairs after the text */
static const struct function_arity {
    const char *name;
    unsigned char min, max, flags;
} functions[] = {
    {"if", 2, 3, 0},
    {"if2", 2, 2, 0},
    {"if3", 2, MAX_ARGS, 0},
    {"ifequal", 4, 4, 0},
    {"ifgreater", 4, 4, 0},
    {"iflonger", 4, 4, 0},
    {"select", 2, MAX_ARGS, 0},
    {"and", 0, MAX_ARGS, 0},
    {"or", 0, MAX_ARGS, 0},
    {"xor", 0, MAX_ARGS, 0},
    {"not", 1, 1, 0},
    {"greater", 2, 2, 0},
    {"longer", 2, 2, 0},
    {"strcmp", 2, 2, 0},
    {"stricmp", 2, 2, 0},
    {"add", 1, MAX_ARGS, 0},
    {"sub", 1, MAX_ARGS, 0},
    {"mul", 1, MAX_ARGS, 0},
    {"div", 1, MAX_ARGS, 0},
    {"min", 1, MAX_ARGS, 0},
    {"max", 1, MAX_ARGS, 0},
    {"mod", 2, 2, 0},
    {"num", 2, 2, 0},
    {"left", 2, 2, 0},
    {"cut", 2, 2, 0},
    {"right", 2, 2, 0},
    {"substr", 3, 3, 0},
    {"len", 1, 1, 0},
    {"pad", 2, 3, 0},
    {"pad_right", 2, 3, 0},
    {"padcut", 2, 2, 0},
    {"repeat", 2, 2, 0},
    {"insert", 3, 3, 0},
    {"replace", 3, MAX_ARGS, ODD},
    {"trim", 1, 1, 0},
    {"lower", 1, 1, 0},
    {"upper", 1, 1, 0},
    {"caps", 1, 1, 0},
    {"caps2", 1, 1, 0},
    {"strchr", 2, 2, 0},
    {"strrchr", 2, 2, 0},
    {"strstr", 2, 2, 0},
    {"meta", 1, 2, 0},
    {"meta_sep", 2, 3, 0},
    {"meta_num", 1, 1, 0},
    {"meta_test", 1, MAX_ARGS, 0},
};

/* @n has just been parsed, from the '$' at @at. */
static bool check_function(parser *ps, const node *n, const char *at)
{
    const struct function_arity *f = NULL;
    for (size_t i = 0; i < sizeof(functions) / sizeof(*functions); i++)
        if (strcmp(functions[i].name, n->text) == 0)
            f = &functions[i];
    const char *end = ps->p;
    ps->p = at;
    if (!f)
        return fail(ps, MADRIP_E_TEMPLATE_FUNCTION,
                    N_("no function is called $%s"), n->text);
    size_t k = n->nargs;
    if (k < f->min || k > f->max || ((f->flags & ODD) && k % 2 == 0)) {
        madrip_error e;
        unsigned most = f->max < MAX_ARGS ? f->max : MAX_ARGS;
        if (f->flags & ODD)
            madrip_fail(&e, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_E_TEMPLATE_ODD_ARGUMENTS,
                        N_("$%s takes an odd number of arguments, %u to %u, "
                           "not %lu"),
                        n->text, f->min, most, (unsigned long)k);
        else if (f->min == f->max)
            madrip_fail_n(&e, MADRIP_ERR_INVALID_ARGUMENT,
                          MADRIP_E_TEMPLATE_ARGUMENTS, f->min,
                          NN_("$%s takes %u argument, not %lu",
                              "$%s takes %u arguments, not %lu"),
                          n->text, f->min, (unsigned long)k);
        else
            madrip_fail(&e, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_E_TEMPLATE_ARGUMENT_RANGE,
                        N_("$%s takes %u to %u arguments, not %lu"), n->text,
                        f->min, most, (unsigned long)k);
        return failed(ps, &e);
    }
    ps->p = end;
    return true;
}

static bool parse_function(parser *ps, list *out)
{
    const char *at = ps->p;
    const char *start = ++ps->p;
    while (isalnum((unsigned char)*ps->p) || *ps->p == '_')
        ps->p++;
    if (ps->p == start || *ps->p != '(') {
        ps->p = start - 1;
        return fail(ps, MADRIP_E_TEMPLATE_DOLLAR,
                    N_("$ must start a function, as $name(...); "
                       "'$' is a dollar sign"));
    }
    node *n = list_add(out);
    if (!n || !(n->text = dup_range(start, (size_t)(ps->p - start))))
        return no_memory(ps);
    n->kind = N_FUNC;
    for (char *c = n->text; *c; c++)
        *c = (char)madrip_ascii_tolower((unsigned char)*c);
    ps->p++; /* ( */
    if (*ps->p == ')') {
        ps->p++;
        return check_function(ps, n, at);
    }
    for (;;) {
        list *args = realloc(n->args, (n->nargs + 1) * sizeof(*args));
        if (!args)
            return no_memory(ps);
        n->args = args;
        memset(&n->args[n->nargs], 0, sizeof(list));
        n->nargs++;
        if (!parse_list(ps, &n->args[n->nargs - 1], 0, true))
            return false;
        if (*ps->p == ',') {
            ps->p++;
            continue;
        }
        if (*ps->p == ')') {
            ps->p++;
            return check_function(ps, n, at);
        }
        return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED, N_("%s without its %s"),
                    "(", ")");
    }
}

/* A list of nodes, up to @close (']' for a section), or the end of an
 * argument (',' or ')'), or the end of the text. */
static bool parse_list(parser *ps, list *out, char close, bool in_args)
{
    for (;;) {
        if (!parse_text(ps, out, in_args))
            return false;
        char c = *ps->p;
        if (!c) {
            if (close)
                return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED,
                            N_("%s without its %s"), "[", "]");
            if (in_args)
                return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED,
                            N_("%s without its %s"), "(", ")");
            return true;
        }
        if (c == close) {
            ps->p++;
            return true;
        }
        if (in_args && (c == ',' || c == ')'))
            return true;
        if (c == ']')
            return fail(ps, MADRIP_E_TEMPLATE_UNMATCHED,
                        N_("%s without its %s"), "]", "[");
        if (c == '%') {
            if (!parse_field(ps, out))
                return false;
        } else if (c == '$') {
            if (!parse_function(ps, out))
                return false;
        } else if (c == '[') {
            ps->p++;
            node *n = list_add(out);
            if (!n)
                return no_memory(ps);
            n->kind = N_COND;
            if (!parse_list(ps, &n->body, ']', false))
                return false;
        }
    }
}

madrip_template *madrip_template_parse(const char *text, madrip_error *err)
{
    if (!text) {
        madrip_fail_arguments(err, __func__);
        return NULL;
    }
    madrip_template *t = calloc(1, sizeof(*t));
    if (!t) {
        madrip_fail_memory(err);
        return NULL;
    }
    parser ps = {text, text, err, MADRIP_OK};
    if (!parse_list(&ps, &t->root, 0, false)) {
        madrip_template_free(t);
        return NULL;
    }
    madrip_clear_error(err);
    return t;
}

void madrip_template_free(madrip_template *tmpl)
{
    if (!tmpl)
        return;
    list_free(&tmpl->root);
    free(tmpl);
}

/* --------------------------------------------------------------------- */
/* Evaluating                                                             */

typedef struct eval {
    const madrip_tags *tags;
    bool path;   /* make field values safe as one path component */
    bool failed; /* out of memory */
} eval;

typedef struct value {
    madrip_strbuf s;
    bool truth;
} value;

static const char *vstr(const value *v)
{
    return v->s.s ? v->s.s : "";
}

static void eval_list(eval *e, const list *l, value *out);

/* What file systems refuse, in a value: '_'. */
static void add_safe(eval *e, madrip_strbuf *b, const char *s)
{
    if (!e->path) {
        madrip_strbuf_add(b, s);
        return;
    }
    char one[2] = {0, 0};
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        one[0] = c < 0x20 || strchr("/\\:*?\"<>|", c) ? '_' : (char)c;
        madrip_strbuf_add(b, one);
    }
}

/* Every value of @key joined by @sep (and @last before the last), or
 * false if it has none. */
static bool join_values(const madrip_tags *tags, const char *key,
                        const char *sep, const char *last, madrip_strbuf *b)
{
    const char *k, *v;
    size_t total = 0, n = 0;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, NULL); i++)
        total += strcmp(k, key) == 0;
    for (size_t i = 0; madrip_tags_at(tags, i, &k, &v); i++) {
        if (strcmp(k, key) != 0)
            continue;
        if (n)
            madrip_strbuf_add(b, n + 1 == total && last ? last : sep);
        madrip_strbuf_add(b, v);
        n++;
    }
    return n > 0;
}

static void upper_key(const char *name, char *key, size_t size)
{
    size_t o = 0;
    for (const char *c = name; *c && o + 1 < size; c++)
        key[o++] = (char)madrip_ascii_toupper((unsigned char)*c);
    key[o] = '\0';
}

/* The first of @keys the tags have, joined. */
static bool first_of(const madrip_tags *tags, const char *const *keys,
                     madrip_strbuf *b)
{
    for (; *keys; keys++)
        if (join_values(tags, *keys, ", ", NULL, b))
            return true;
    return false;
}

static void eval_field(eval *e, const char *name, value *out)
{
    char key[128];
    upper_key(name, key, sizeof(key));
    madrip_strbuf raw = {0};
    bool found;

    static const char *const album_artist[] = {"ALBUMARTIST", "ARTIST",
                                               "COMPOSER", "PERFORMER", NULL};
    static const char *const artist[] = {"ARTIST", "ALBUMARTIST", "COMPOSER",
                                         "PERFORMER", NULL};
    if (strcmp(key, "ALBUM ARTIST") == 0) {
        found = first_of(e->tags, album_artist, &raw);
    } else if (strcmp(key, "ARTIST") == 0) {
        found = first_of(e->tags, artist, &raw);
    } else if (strcmp(key, "TRACKNUMBER") == 0) {
        const char *n = madrip_tags_get(e->tags, "TRACKNUMBER");
        found = n != NULL;
        if (found) {
            char *end;
            long v = strtol(n, &end, 10);
            if (end != n && !*end && v >= 0 && v < 10)
                madrip_strbuf_addf(&raw, "%02ld", v);
            else
                madrip_strbuf_add(&raw, n);
        }
    } else if (strcmp(key, "TOTALTRACKS") == 0) {
        found = join_values(e->tags, "TRACKTOTAL", ", ", NULL, &raw);
    } else if (strcmp(key, "TOTALDISCS") == 0) {
        found = join_values(e->tags, "DISCTOTAL", ", ", NULL, &raw);
    } else {
        found = join_values(e->tags, key, ", ", NULL, &raw);
    }

    if (raw.failed)
        e->failed = true;
    if (found) {
        add_safe(e, &out->s, raw.s ? raw.s : "");
        out->truth = true;
    } else {
        madrip_strbuf_add(&out->s, "?");
    }
    madrip_strbuf_free(&raw);
}

/* --- helpers for functions --- */

static long long num(const char *s)
{
    while (isspace((unsigned char)*s))
        s++;
    return strtoll(s, NULL, 10);
}

static size_t utf8_len(const char *s)
{
    size_t n = 0;
    for (; *s; s++)
        n += ((unsigned char)*s & 0xC0) != 0x80;
    return n;
}

/* The byte offset of character @n of @s (or its end). */
static size_t utf8_offset(const char *s, long long n)
{
    size_t i = 0;
    for (long long c = 0; s[i] && c < n; c++) {
        i++;
        while (((unsigned char)s[i] & 0xC0) == 0x80)
            i++;
    }
    return i;
}

static void add_range(madrip_strbuf *b, const char *s, size_t from, size_t to)
{
    char *d = dup_range(s + from, to > from ? to - from : 0);
    if (!d) {
        b->failed = true;
        return;
    }
    madrip_strbuf_add(b, d);
    free(d);
}

/* Arguments, evaluated when first needed: $if must not evaluate the
 * branch it does not take (it does not matter here, as nothing has side
 * effects, but it keeps "true" right). */
typedef struct args {
    eval *e;
    const node *n;
    value *v;
    bool *done;
} args;

static value *arg(args *a, size_t i)
{
    if (!a->done[i]) {
        eval_list(a->e, &a->n->args[i], &a->v[i]);
        a->done[i] = true;
    }
    return &a->v[i];
}

static void put(value *out, const value *v)
{
    madrip_strbuf_add(&out->s, vstr(v));
    out->truth = out->truth || v->truth;
}

static void put_str(value *out, const char *s)
{
    madrip_strbuf_add(&out->s, s);
}

static int cmp_nocase(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = madrip_ascii_tolower((unsigned char)*a),
            y = madrip_ascii_tolower((unsigned char)*b);
        if (x != y)
            return x - y;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

static void caps(const char *s, bool lower_rest, madrip_strbuf *b)
{
    bool start = true;
    char one[2] = {0, 0};
    for (; *s; s++) {
        unsigned char c = (unsigned char)*s;
        if (c < 0x80) {
            one[0] = (char)(start        ? madrip_ascii_toupper(c)
                            : lower_rest ? madrip_ascii_tolower(c)
                                         : c);
            start = isspace(c) != 0;
        } else {
            one[0] = (char)c;
            start = false;
        }
        madrip_strbuf_add(b, one);
    }
}

/* Returns false for a function it does not know, or the wrong number of
 * arguments. */
static bool call(eval *e, const node *n, value *out)
{
    const char *f = n->text;
    size_t k = n->nargs;
    value v[MAX_ARGS];
    bool done[MAX_ARGS];
    if (k > MAX_ARGS)
        return false;
    memset(v, 0, sizeof(v));
    memset(done, 0, sizeof(done));
    args a = {e, n, v, done};
    bool known = true;
    char buf[64];

#define ARG(i) arg(&a, (i))
#define S(i) vstr(ARG(i))
#define N(i) num(S(i))

    if (strcmp(f, "if") == 0 && (k == 2 || k == 3)) {
        if (ARG(0)->truth)
            put(out, ARG(1));
        else if (k == 3)
            put(out, ARG(2));
    } else if (strcmp(f, "if2") == 0 && k == 2) {
        put(out, ARG(0)->truth ? ARG(0) : ARG(1));
    } else if (strcmp(f, "if3") == 0 && k >= 2) {
        size_t i = 0;
        while (i + 1 < k && !ARG(i)->truth)
            i++;
        put(out, ARG(i));
    } else if ((strcmp(f, "ifequal") == 0 || strcmp(f, "ifgreater") == 0) &&
               k == 4) {
        long long x = N(0), y = N(1);
        bool c = f[2] == 'e' ? x == y : x > y;
        put(out, ARG(c ? 2 : 3));
    } else if (strcmp(f, "iflonger") == 0 && k == 4) {
        put(out, ARG((long long)utf8_len(S(0)) > N(1) ? 2 : 3));
    } else if (strcmp(f, "select") == 0 && k >= 2) {
        long long i = N(0);
        if (i >= 1 && (size_t)i < k)
            put(out, ARG((size_t)i));
    } else if (strcmp(f, "and") == 0) {
        bool t = true;
        for (size_t i = 0; i < k; i++)
            t = ARG(i)->truth && t;
        out->truth = t;
    } else if (strcmp(f, "or") == 0) {
        bool t = false;
        for (size_t i = 0; i < k; i++)
            t = ARG(i)->truth || t;
        out->truth = t;
    } else if (strcmp(f, "xor") == 0) {
        bool t = false;
        for (size_t i = 0; i < k; i++)
            t = t != ARG(i)->truth;
        out->truth = t;
    } else if (strcmp(f, "not") == 0 && k == 1) {
        out->truth = !ARG(0)->truth;
    } else if (strcmp(f, "greater") == 0 && k == 2) {
        out->truth = N(0) > N(1);
    } else if (strcmp(f, "longer") == 0 && k == 2) {
        out->truth = utf8_len(S(0)) > utf8_len(S(1));
    } else if (strcmp(f, "strcmp") == 0 && k == 2) {
        out->truth = strcmp(S(0), S(1)) == 0;
    } else if (strcmp(f, "stricmp") == 0 && k == 2) {
        out->truth = cmp_nocase(S(0), S(1)) == 0;
    } else if ((strcmp(f, "add") == 0 || strcmp(f, "sub") == 0 ||
                strcmp(f, "mul") == 0 || strcmp(f, "div") == 0 ||
                strcmp(f, "min") == 0 || strcmp(f, "max") == 0) &&
               k >= 1) {
        long long r = N(0);
        bool t = ARG(0)->truth;
        for (size_t i = 1; i < k; i++) {
            long long x = N(i);
            t = t || ARG(i)->truth;
            if (strcmp(f, "add") == 0)
                r += x;
            else if (strcmp(f, "sub") == 0)
                r -= x;
            else if (strcmp(f, "mul") == 0)
                r *= x;
            else if (strcmp(f, "div") == 0)
                r = x ? r / x : r; /* foobar2000: dividing by 0 leaves it */
            else if (strcmp(f, "min") == 0)
                r = x < r ? x : r;
            else
                r = x > r ? x : r;
        }
        snprintf(buf, sizeof(buf), "%lld", r);
        put_str(out, buf);
        out->truth = t;
    } else if (strcmp(f, "mod") == 0 && k == 2) {
        long long y = N(1);
        snprintf(buf, sizeof(buf), "%lld", y ? N(0) % y : N(0));
        put_str(out, buf);
        out->truth = ARG(0)->truth || ARG(1)->truth;
    } else if (strcmp(f, "num") == 0 && k == 2) {
        long long w = N(1);
        snprintf(buf, sizeof(buf), "%0*lld", (int)(w > 0 && w < 40 ? w : 0),
                 N(0));
        put_str(out, buf);
        out->truth = ARG(0)->truth;
    } else if ((strcmp(f, "left") == 0 || strcmp(f, "cut") == 0) && k == 2) {
        long long c = N(1);
        add_range(&out->s, S(0), 0, utf8_offset(S(0), c < 0 ? 0 : c));
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "right") == 0 && k == 2) {
        long long len = (long long)utf8_len(S(0)), c = N(1);
        long long from = c >= len ? 0 : len - (c < 0 ? 0 : c);
        add_range(&out->s, S(0), utf8_offset(S(0), from), strlen(S(0)));
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "substr") == 0 && k == 3) {
        /* foobar2000 counts from 1, both ends included. */
        long long from = N(1), to = N(2);
        if (from < 1)
            from = 1;
        if (to >= from)
            add_range(&out->s, S(0), utf8_offset(S(0), from - 1),
                      utf8_offset(S(0), to));
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "len") == 0 && k == 1) {
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)utf8_len(S(0)));
        put_str(out, buf);
        out->truth = ARG(0)->truth;
    } else if ((strcmp(f, "pad") == 0 || strcmp(f, "pad_right") == 0) &&
               (k == 2 || k == 3)) {
        long long len = (long long)utf8_len(S(0)), w = N(1);
        const char *c = k == 3 && *S(2) ? S(2) : " ";
        char one[8] = {0};
        memcpy(one, c, utf8_offset(c, 1) < 7 ? utf8_offset(c, 1) : 1);
        bool right = f[3] == '_'; /* pad_right puts the padding first */
        if (!right)
            put_str(out, S(0));
        for (long long i = len; i < w && i < len + 1000; i++)
            put_str(out, one);
        if (right)
            put_str(out, S(0));
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "padcut") == 0 && k == 2) {
        long long w = N(1);
        if (w < 0)
            w = 0;
        add_range(&out->s, S(0), 0, utf8_offset(S(0), w));
        for (long long i = (long long)utf8_len(S(0)); i < w && i < 1000; i++)
            put_str(out, " ");
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "repeat") == 0 && k == 2) {
        for (long long i = 0; i < N(1) && i < 1000; i++)
            put_str(out, S(0));
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "insert") == 0 && k == 3) {
        size_t at = utf8_offset(S(0), N(2) < 0 ? 0 : N(2));
        add_range(&out->s, S(0), 0, at);
        put_str(out, S(1));
        put_str(out, S(0) + at);
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "replace") == 0 && k >= 3 && k % 2 == 1) {
        const char *s = S(0);
        while (*s) {
            bool hit = false;
            for (size_t i = 1; i + 1 < k && !hit; i += 2) {
                const char *from = S(i);
                size_t fl = strlen(from);
                if (fl && strncmp(s, from, fl) == 0) {
                    put_str(out, S(i + 1));
                    s += fl;
                    hit = true;
                }
            }
            if (!hit) {
                char one[2] = {*s++, '\0'};
                put_str(out, one);
            }
        }
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "trim") == 0 && k == 1) {
        const char *s = S(0), *end = s + strlen(s);
        while (*s == ' ')
            s++;
        while (end > s && end[-1] == ' ')
            end--;
        add_range(&out->s, s, 0, (size_t)(end - s));
        out->truth = ARG(0)->truth;
    } else if ((strcmp(f, "lower") == 0 || strcmp(f, "upper") == 0) && k == 1) {
        char one[2] = {0, 0};
        for (const char *s = S(0); *s; s++) {
            unsigned char c = (unsigned char)*s;
            one[0] = (char)(c < 0x80 ? (f[0] == 'l' ? madrip_ascii_tolower(c)
                                                    : madrip_ascii_toupper(c))
                                     : c);
            put_str(out, one);
        }
        out->truth = ARG(0)->truth;
    } else if ((strcmp(f, "caps") == 0 || strcmp(f, "caps2") == 0) && k == 1) {
        caps(S(0), f[4] != '2', &out->s);
        out->truth = ARG(0)->truth;
    } else if ((strcmp(f, "strchr") == 0 || strcmp(f, "strrchr") == 0 ||
                strcmp(f, "strstr") == 0) &&
               k == 2) {
        const char *s = S(0), *t = S(1), *hit = NULL;
        if (*t) {
            if (f[3] == 's') {
                hit = strstr(s, t);
            } else {
                size_t tl = utf8_offset(t, 1);
                for (const char *p = s; *p; p++)
                    if (strncmp(p, t, tl) == 0) {
                        hit = p;
                        if (f[3] == 'c')
                            break;
                    }
            }
        }
        /* The 1-based character position, 0 if not found. */
        size_t at = 0;
        if (hit) {
            at = 1;
            for (const char *q = s; q < hit; q++)
                at += ((unsigned char)*q & 0xC0) != 0x80;
        }
        snprintf(buf, sizeof(buf), "%lu", (unsigned long)at);
        put_str(out, buf);
        out->truth = ARG(0)->truth;
    } else if (strcmp(f, "meta") == 0 && (k == 1 || k == 2)) {
        char key[128];
        upper_key(S(0), key, sizeof(key));
        if (k == 1) {
            madrip_strbuf raw = {0};
            if (join_values(e->tags, key, ", ", NULL, &raw)) {
                add_safe(e, &out->s, raw.s ? raw.s : "");
                out->truth = true;
            }
            madrip_strbuf_free(&raw);
        } else {
            long long want = N(1);
            const char *kk, *vv;
            long long i = 0;
            for (size_t j = 0; madrip_tags_at(e->tags, j, &kk, &vv); j++) {
                if (strcmp(kk, key) == 0 && i++ == want) {
                    add_safe(e, &out->s, vv);
                    out->truth = true;
                    break;
                }
            }
        }
    } else if (strcmp(f, "meta_sep") == 0 && (k == 2 || k == 3)) {
        char key[128];
        upper_key(S(0), key, sizeof(key));
        madrip_strbuf raw = {0};
        if (join_values(e->tags, key, S(1), k == 3 ? S(2) : NULL, &raw)) {
            add_safe(e, &out->s, raw.s ? raw.s : "");
            out->truth = true;
        }
        madrip_strbuf_free(&raw);
    } else if (strcmp(f, "meta_num") == 0 && k == 1) {
        char key[128];
        upper_key(S(0), key, sizeof(key));
        long long count = 0;
        const char *kk;
        for (size_t j = 0; madrip_tags_at(e->tags, j, &kk, NULL); j++)
            count += strcmp(kk, key) == 0;
        snprintf(buf, sizeof(buf), "%lld", count);
        put_str(out, buf);
        out->truth = count > 0;
    } else if (strcmp(f, "meta_test") == 0 && k >= 1) {
        bool t = true;
        for (size_t i = 0; i < k && t; i++) {
            char key[128];
            upper_key(S(i), key, sizeof(key));
            t = madrip_tags_get(e->tags, key) != NULL;
        }
        out->truth = t;
    } else {
        known = false;
    }
#undef ARG
#undef S
#undef N
    for (size_t i = 0; i < k; i++) {
        e->failed = e->failed || v[i].s.failed;
        madrip_strbuf_free(&v[i].s);
    }
    return known;
}

static void eval_list(eval *e, const list *l, value *out)
{
    for (size_t i = 0; i < l->count; i++) {
        const node *n = &l->items[i];
        switch (n->kind) {
        case N_TEXT:
            madrip_strbuf_add(&out->s, n->text);
            break;
        case N_FIELD:
            eval_field(e, n->text, out);
            break;
        case N_COND: {
            value inner = {{0}, false};
            eval_list(e, &n->body, &inner);
            if (inner.truth) {
                madrip_strbuf_add(&out->s, vstr(&inner));
                out->truth = true;
            }
            e->failed = e->failed || inner.s.failed;
            madrip_strbuf_free(&inner.s);
            break;
        }
        case N_FUNC: {
            value r = {{0}, false};
            if (!call(e, n, &r)) {
                /* foobar2000 shows an unknown function this way;
                 * madrip_template_parse() refuses one, so this is only
                 * a guard. */
                madrip_strbuf_addf(&out->s, "[UNKNOWN FUNCTION]");
            } else {
                madrip_strbuf_add(&out->s, vstr(&r));
                out->truth = out->truth || r.truth;
            }
            e->failed = e->failed || r.s.failed;
            madrip_strbuf_free(&r.s);
            break;
        }
        }
    }
    e->failed = e->failed || out->s.failed;
}

static madrip_status run(const madrip_template *tmpl, const madrip_tags *tags,
                         bool path, char **text, madrip_error *err)
{
    if (!tmpl || !text)
        return madrip_fail_arguments(err, __func__);
    *text = NULL;
    madrip_tags *empty = NULL;
    if (!tags && !(tags = empty = madrip_tags_new(NULL)))
        return madrip_fail_memory(err);
    eval e = {tags, path, false};
    value out = {{0}, false};
    eval_list(&e, &tmpl->root, &out);
    madrip_tags_free(empty);
    if (e.failed) {
        madrip_strbuf_free(&out.s);
        return madrip_fail_memory(err);
    }
    if (!out.s.s && !(out.s.s = calloc(1, 1)))
        return madrip_fail_memory(err);
    *text = out.s.s;
    madrip_clear_error(err);
    return MADRIP_OK;
}

madrip_status madrip_template_format(const madrip_template *tmpl,
                                     const madrip_tags *tags, char **text,
                                     madrip_error *err)
{
    return run(tmpl, tags, false, text, err);
}

/* --------------------------------------------------------------------- */
/* Paths                                                                  */

#define COMPONENT_MAX 200

static bool reserved(const char *c, size_t n)
{
    /* CON, PRN, AUX, NUL, COM1-9, LPT1-9, with or without an extension. */
    static const char *const names[] = {"CON", "PRN", "AUX", "NUL"};
    size_t base = 0;
    while (base < n && c[base] != '.')
        base++;
    char up[8];
    if (base > 4)
        return false;
    for (size_t i = 0; i < base; i++)
        up[i] = (char)madrip_ascii_toupper((unsigned char)c[i]);
    up[base] = '\0';
    for (size_t i = 0; i < 4; i++)
        if (strcmp(up, names[i]) == 0)
            return true;
    return base == 4 &&
           (strncmp(up, "COM", 3) == 0 || strncmp(up, "LPT", 3) == 0) &&
           up[3] >= '1' && up[3] <= '9';
}

/* One component of the path, made safe, added to @b. */
static void add_component(madrip_strbuf *b, const char *c, size_t n)
{
    /* Spaces at either end, and dots at the end, go. */
    while (n && *c == ' ') {
        c++;
        n--;
    }
    while (n && (c[n - 1] == ' ' || c[n - 1] == '.'))
        n--;
    if (n > COMPONENT_MAX) {
        n = COMPONENT_MAX;
        while (n && ((unsigned char)c[n] & 0xC0) == 0x80)
            n--;
        while (n && (c[n - 1] == ' ' || c[n - 1] == '.'))
            n--;
    }
    if (!n) {
        madrip_strbuf_add(b, "_");
        return;
    }
    if (reserved(c, n))
        madrip_strbuf_add(b, "_");
    char one[2] = {0, 0};
    for (size_t i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)c[i];
        one[0] = ch < 0x20 || strchr(":*?\"<>|/\\", ch) ? '_' : (char)ch;
        madrip_strbuf_add(b, one);
    }
}

char *madrip_path_component(const char *name, size_t n)
{
    madrip_strbuf b = {0};
    add_component(&b, name, n);
    if (b.failed || !b.s) {
        madrip_strbuf_free(&b);
        return NULL;
    }
    return b.s;
}

madrip_status madrip_template_path(const madrip_template *tmpl,
                                   const madrip_tags *tags, char **path,
                                   madrip_error *err)
{
    char *raw;
    madrip_status st = run(tmpl, tags, true, &raw, err);
    if (st != MADRIP_OK)
        return st;
    madrip_strbuf b = {0};
    const char *p = raw;
    while (*p) {
        size_t n = strcspn(p, "/\\");
        if (n) {
            if (b.len)
                madrip_strbuf_add(&b, "/");
            add_component(&b, p, n);
        }
        p += n;
        if (*p)
            p++;
    }
    free(raw);
    if (!b.len)
        madrip_strbuf_add(&b, "_");
    if (b.failed) {
        madrip_strbuf_free(&b);
        return madrip_fail_memory(err);
    }
    *path = b.s;
    madrip_clear_error(err);
    return MADRIP_OK;
}
