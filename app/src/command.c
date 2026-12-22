/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Command formats (command.h): a program run for each track, given the
 * audio as a WAV file, on its standard input or in a temporary file, its
 * file taken from its standard output or from a temporary file it
 * writes.  Its arguments are a template (template.h), split into words
 * where the definition has spaces, not where a value has them: no shell
 * reads them, and a tag's text is only ever (part of) one argument.
 *
 * The definitions a context is given last as long as the process: a
 * context keeps its encoder classes, and a class is a definition's.  The
 * same definition given again is the one already made.
 */

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L /* mkdtemp() */
#endif
#ifdef __APPLE__
#define _DARWIN_C_SOURCE /* mkdtemp(), hidden there by _POSIX_C_SOURCE */
#endif

#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"
#include "command.h"
#include "proc.h"
#include "tagfile.h"
#include <madrip-app/codes.h>
#include <madrip/codec.h>
#include <madrip/template.h>

#ifdef _WIN32
#include <wchar.h>
#else
#include <pthread.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#define MAX_OPTIONS 16
#define MAX_VALUE 128
/* Where the words of the definition's arguments are parted. */
#define SEP '\x1f'

enum option_kind { OPTION_TEXT, OPTION_INT, OPTION_CHOICE };

typedef struct command_option {
    char *name;
    char *fallback; /* its default */
    enum option_kind kind;
    long min, max;
    char *words; /* CHOICE: '|' between them */
    char *description;
} command_option;

typedef struct command_def {
    char *name;
    char *description;
    char *extension;
    char *encode; /* as the file has it */
    madrip_template *args;
    bool lossless, raw;
    bool changes_input; /* %input% a copy of its own, not the shared one */
    bool uses_input, uses_output, uses_cover;
    char *tags_word;              /* tags =, NULL for auto */
    enum app_tag_kind tag_kind; /* what madrip writes, after the command */
    size_t n_options;
    command_option options[MAX_OPTIONS];
    char *options_text;
    char *key; /* every value, for telling a definition given again */
    madrip_encoder_info info;
    madrip_encoder_class cls;
    struct command_def *next;
} command_def;

typedef struct command_settings {
    const command_def *def;
    char values[MAX_OPTIONS][MAX_VALUE];
} command_settings;

/* Which context was given which names, to take out those a later
 * configuration no longer has. */
typedef struct given {
    madrip_ctx *ctx;
    char *name;
    struct given *next;
} given;

static command_def *defs;
static given *gifts;

#ifdef _WIN32
static SRWLOCK registry_lock = SRWLOCK_INIT;
static void registry_enter(void)
{
    AcquireSRWLockExclusive(&registry_lock);
}
static void registry_leave(void)
{
    ReleaseSRWLockExclusive(&registry_lock);
}
#else
static pthread_mutex_t registry_lock = PTHREAD_MUTEX_INITIALIZER;
static void registry_enter(void)
{
    pthread_mutex_lock(&registry_lock);
}
static void registry_leave(void)
{
    pthread_mutex_unlock(&registry_lock);
}
#endif

static bool same_ascii_prefix(const char *s, const char *prefix)
{
    for (; *prefix; s++, prefix++)
        if (app_ascii_tolower((unsigned char)*s) != *prefix)
            return false;
    return true;
}

static bool same_ascii(const char *a, const char *b)
{
    for (; *a && *b; a++, b++)
        if (app_ascii_tolower((unsigned char)*a) !=
            app_ascii_tolower((unsigned char)*b))
            return false;
    return *a == *b;
}

/* Whether @text has @word ("%input%"), in any case. */
static bool mentions(const char *text, const char *word)
{
    size_t n = strlen(word);
    for (const char *p = text; *p; p++) {
        size_t i = 0;
        while (i < n && p[i] &&
               app_ascii_tolower((unsigned char)p[i]) == word[i])
            i++;
        if (i == n)
            return true;
    }
    return false;
}

/* --------------------------------------------------------------------- */
/* Definitions                                                           */

static void def_free(command_def *d)
{
    if (!d)
        return;
    free(d->name);
    free(d->description);
    free(d->extension);
    free(d->encode);
    free(d->tags_word);
    madrip_template_free(d->args);
    for (size_t i = 0; i < d->n_options; i++) {
        free(d->options[i].name);
        free(d->options[i].fallback);
        free(d->options[i].words);
        free(d->options[i].description);
    }
    free(d->options_text);
    free(d->key);
    free(d);
}

static bool good_option_name(const char *s)
{
    if (!*s || strlen(s) > 32)
        return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= '0' && *s <= '9') ||
              *s == '-' || *s == '_'))
            return false;
    return true;
}

/* The fields the arguments have besides the track's tags. */
static bool reserved_field(const char *name)
{
    return same_ascii(name, "input") || same_ascii(name, "output") ||
           same_ascii(name, "cover");
}

static madrip_status bad_definition(madrip_error *err, const char *name,
                                    const char *key, const char *why)
{
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                    MADRIP_APP_E_COMMAND_DEFINITION, N_("[command.%s] %s: %s"),
                    name, key, why);
}

/* "DEFAULT (A to B): DESCRIPTION", "DEFAULT (a|b|c)", "DEFAULT": an
 * option's value as option.NAME has it, into @o. */
static madrip_status parse_option(const char *cmd, const char *key,
                                  const char *value, command_option *o,
                                  madrip_error *err)
{
    memset(o, 0, sizeof(*o));
    const char *name = key + strlen("option.");
    if (!good_option_name(name) || reserved_field(name))
        return bad_definition(
            err, cmd, key,
            app_tr(N_("an option's name is lower-case letters, digits, '-' "
                      "and '_', and not input, output or cover")));
    const char *p = value;
    while (*p == ' ')
        p++;
    const char *start = p;
    while (*p && *p != ' ' && *p != ':')
        p++;
    size_t n = (size_t)(p - start);
    if (n == 0 || n >= MAX_VALUE)
        return bad_definition(err, cmd, key,
                              app_tr(N_("it starts with the option's "
                                        "default, of at most 127 bytes")));
    o->kind = OPTION_TEXT;
    o->name = app_strdup(name);
    o->fallback = malloc(n + 1);
    if (o->fallback) {
        memcpy(o->fallback, start, n);
        o->fallback[n] = '\0';
    }
    while (*p == ' ')
        p++;
    if (*p == '(') {
        const char *close = strchr(p, ')');
        if (!close)
            return bad_definition(err, cmd, key,
                                  app_tr(N_("a '(' without its ')'")));
        size_t len = (size_t)(close - p - 1);
        char *range = malloc(len + 1);
        if (!range)
            return app_fail_memory(err);
        memcpy(range, p + 1, len);
        range[len] = '\0';
        long lo, hi;
        char extra;
        if (sscanf(range, "%ld to %ld %c", &lo, &hi, &extra) == 2) {
            free(range);
            if (lo > hi)
                return bad_definition(err, cmd, key,
                                      app_tr(N_("its range goes down")));
            o->kind = OPTION_INT;
            o->min = lo;
            o->max = hi;
        } else if (strchr(range, '|') && !strpbrk(range, " %'")) {
            o->kind = OPTION_CHOICE;
            o->words = range;
        } else {
            free(range);
            return bad_definition(
                err, cmd, key,
                app_tr(N_("what it takes is \"(1 to 5)\" or \"(a|b|c)\"")));
        }
        p = close + 1;
        while (*p == ' ')
            p++;
    }
    if (*p == ':') {
        p++;
        while (*p == ' ')
            p++;
        o->description = app_strdup(p);
    } else if (*p) {
        return bad_definition(
            err, cmd, key,
            app_tr(N_("its description follows a ':' after its default")));
    } else {
        o->description = app_strdup("");
    }
    if (!o->name || !o->fallback || !o->description)
        return app_fail_memory(err);
    return MADRIP_OK;
}

static bool one_of(const char *word, const char *words)
{
    size_t n = strlen(word);
    for (const char *p = words; *p;) {
        const char *bar = strchr(p, '|');
        size_t len = bar ? (size_t)(bar - p) : strlen(p);
        if (len == n && strncmp(p, word, n) == 0)
            return true;
        p += len + (bar != NULL);
        if (!bar)
            break;
    }
    return false;
}

static madrip_status check_option_value(const char *cmd,
                                        const command_option *o,
                                        const char *value, madrip_error *err)
{
    long v;
    switch (o->kind) {
    case OPTION_INT:
        if (app_parse_int(value, o->min, o->max, &v))
            return MADRIP_OK;
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_RANGE,
                        N_("%s: %s is %d to %d, not \"%s\""), cmd, o->name,
                        (int)o->min, (int)o->max, value);
    case OPTION_CHOICE:
        if (one_of(value, o->words))
            return MADRIP_OK;
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_E_OPTION_CHOICE,
                        N_("%s: %s is one of %s, not \"%s\""), cmd, o->name,
                        o->words, value);
    case OPTION_TEXT:
        break;
    }
    if (strlen(value) >= MAX_VALUE)
        return app_fail(
            err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_COMMAND_OPTION_LONG,
            N_("%s: %s is at most %d bytes"), cmd, o->name, MAX_VALUE - 1);
    return MADRIP_OK;
}

/* The arguments as a template: the words parted by SEP where the text
 * has spaces outside quotes ('...', as templates quote). */
static char *parted(const char *text)
{
    size_t n = strlen(text);
    char *out = malloc(n + 1);
    if (!out)
        return NULL;
    bool quoted = false;
    for (size_t i = 0; i <= n; i++) {
        char c = text[i];
        if (c == '\'')
            quoted = !quoted;
        out[i] = !quoted && (c == ' ' || c == '\t') ? SEP : c;
    }
    return out;
}

static madrip_status parse_encode(const char *cmd, const char *value,
                                  madrip_template **out, madrip_error *err)
{
    char *t = parted(value);
    if (!t)
        return app_fail_memory(err);
    madrip_error e;
    madrip_template *tmpl = madrip_template_parse(t, &e);
    free(t);
    if (!tmpl) {
        if (e.status == MADRIP_ERR_NO_MEMORY)
            return app_error_forward(err, &e);
        return bad_definition(err, cmd, "encode", e.message);
    }
    if (out)
        *out = tmpl;
    else
        madrip_template_free(tmpl);
    return MADRIP_OK;
}

static bool good_extension(const char *s)
{
    if (!*s || strlen(s) > 16)
        return false;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
              (*s >= '0' && *s <= '9')))
            return false;
    return true;
}

madrip_status app_command_check_value(const char *name, const char *key,
                                      const char *value, madrip_error *err)
{
    bool b;
    if (same_ascii(key, "encode"))
        return parse_encode(name, value, NULL, err);
    if (same_ascii(key, "description"))
        return MADRIP_OK;
    if (same_ascii(key, "extension"))
        return good_extension(value)
                   ? MADRIP_OK
                   : bad_definition(err, name, key,
                                    app_tr(N_("an extension is up to 16 "
                                              "letters and digits")));
    if (same_ascii(key, "lossless") || same_ascii(key, "changes_input"))
        return app_parse_bool(value, &b)
                   ? MADRIP_OK
                   : bad_definition(err, name, key,
                                    app_tr(N_("it is true or false")));
    if (same_ascii(key, "input"))
        return same_ascii(value, "wav") || same_ascii(value, "raw")
                   ? MADRIP_OK
                   : bad_definition(err, name, key,
                                    app_tr(N_("it is wav or raw")));
    if (same_ascii(key, "tags")) {
        enum app_tag_kind kind;
        if (!app_tag_kind_parse(value, NULL, &kind))
            return bad_definition(err, name, key,
                                  app_tr(N_("it is auto, none, flac, mp4, "
                                            "id3v2, ogg or apev2")));
        if (!app_tag_kind_available(kind))
            return bad_definition(err, name, key,
                                  app_tr(N_("this madrip was built without "
                                            "the encoder that writes them")));
        return MADRIP_OK;
    }
    if (strncmp(key, "option.", 7) == 0) {
        command_option o;
        madrip_status st = parse_option(name, key, value, &o, err);
        if (st == MADRIP_OK && o.kind != OPTION_TEXT) {
            madrip_error e;
            if (check_option_value(name, &o, o.fallback, &e) != MADRIP_OK)
                st = bad_definition(err, name, key,
                                    app_tr(N_("its default is not one it "
                                              "takes")));
        }
        free(o.name);
        free(o.fallback);
        free(o.words);
        free(o.description);
        return st;
    }
    return app_fail(
        err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_APP_E_SETTING_UNKNOWN,
        N_("[%s] %s is not a setting madrip knows"), "command", key);
}

/* Append @s to @buf (*@len of *@cap bytes); false if out of memory. */
static bool append(char **buf, size_t *len, size_t *cap, const char *s)
{
    size_t n = strlen(s);
    if (*len + n + 1 > *cap) {
        size_t c = (*cap ? *cap * 2 : 256) + n;
        char *p = realloc(*buf, c);
        if (!p)
            return false;
        *buf = p;
        *cap = c;
    }
    memcpy(*buf + *len, s, n + 1);
    *len += n;
    return true;
}

/* --------------------------------------------------------------------- */
/* A track                                                               */

/* The temporary WAV (or raw) file that %input% names: one for the
 * commands a writer runs, which madrip writes once; one of its own for a
 * command that changes its input. */
typedef struct shared_input {
    const madrip_writer *writer; /* NULL: a command's own */
    bool raw;
    char *dir, *path;
    FILE *f;            /* till the first finish */
    const void *filler; /* the stream that writes it */
    uint64_t written;
    int refs;
    struct shared_input *next;
} shared_input;

static shared_input *inputs; /* those shared, under registry_lock */

typedef struct command_stream {
    const command_def *def;
    madrip_file *file;
    app_proc *proc;
    char *dir, *in_path, *out_path, *cover_path;
    shared_input *input; /* with %input% */
    FILE *out;        /* its standard output, to be tagged */
    madrip_tags *tags;      /* what madrip tags it with, if it does */
    madrip_picture picture; /* and its cover: a copy, of these */
    unsigned char *picture_data;
    char *picture_mime;
    char *program;    /* where it is */
    char *shown;      /* as the definition names it */
    char **argv;
    uint64_t frames;  /* as open was told; 0 if not known */
    uint64_t written; /* frames given */
    uint64_t out_bytes;
    unsigned char buf[16384];
} command_stream;

static void settings_init(void *settings, void *data)
{
    command_settings *s = settings;
    const command_def *d = data;
    s->def = d;
    for (size_t i = 0; i < d->n_options; i++)
        snprintf(s->values[i], MAX_VALUE, "%s", d->options[i].fallback);
}

static madrip_status settings_set(void *settings, const char *name,
                                  const char *value, madrip_error *err)
{
    command_settings *s = settings;
    const command_def *d = s->def;
    for (size_t i = 0; i < d->n_options; i++)
        if (same_ascii(d->options[i].name, name)) {
            madrip_status st =
                check_option_value(d->name, &d->options[i], value, err);
            if (st == MADRIP_OK)
                snprintf(s->values[i], MAX_VALUE, "%s", value);
            return st;
        }
    return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT, MADRIP_E_OPTION_UNKNOWN,
                    N_("%s has no option \"%s\""), d->name, name);
}

#ifdef _WIN32
static wchar_t *wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = n > 0 ? malloc((size_t)n * sizeof(*w)) : NULL;
    if (w && MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n) != n) {
        free(w);
        w = NULL;
    }
    return w;
}
#endif

/* A directory of madrip's own for the temporary files, in the system's
 * temporary directory: on Windows by its short name, which is ASCII, for
 * a program that reads its arguments in the ANSI code page. */
static char *make_dir(madrip_error *err)
{
#ifdef _WIN32
    static volatile LONG counter;
    wchar_t tmp[MAX_PATH + 1], shortp[MAX_PATH + 1];
    DWORD n = GetTempPathW(MAX_PATH + 1, tmp);
    if (!n || n > MAX_PATH) {
        app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP,
                 N_("cannot make a temporary directory in %s"), "%TEMP%");
        return NULL;
    }
    DWORD sn = GetShortPathNameW(tmp, shortp, MAX_PATH + 1);
    const wchar_t *base = sn && sn <= MAX_PATH ? shortp : tmp;
    for (int tries = 0; tries < 100; tries++) {
        wchar_t dir[MAX_PATH + 64];
        swprintf(dir, MAX_PATH + 64, L"%lsmadrip-%lu-%ld", base,
                 (unsigned long)GetCurrentProcessId(),
                 (long)InterlockedIncrement(&counter));
        if (CreateDirectoryW(dir, NULL)) {
            int len =
                WideCharToMultiByte(CP_UTF8, 0, dir, -1, NULL, 0, NULL, NULL);
            char *u = len > 0 ? malloc((size_t)len) : NULL;
            if (u)
                WideCharToMultiByte(CP_UTF8, 0, dir, -1, u, len, NULL, NULL);
            else
                RemoveDirectoryW(dir);
            if (!u)
                app_fail_memory(err);
            return u;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS)
            break;
    }
    app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP,
             N_("cannot make a temporary directory in %s"), "%TEMP%");
    return NULL;
#else
    const char *base = getenv("TMPDIR");
    if (!base || *base != '/')
        base = "/tmp";
    size_t len = strlen(base) + 32;
    char *dir = malloc(len);
    if (!dir) {
        app_fail_memory(err);
        return NULL;
    }
    snprintf(dir, len, "%s/madrip-XXXXXX", base);
    if (!mkdtemp(dir)) {
        int e = errno;
        free(dir);
        app_fail(err, app_errno_status(e, MADRIP_ERR_WRITE),
                 MADRIP_APP_E_COMMAND_TEMP,
                 N_("cannot make a temporary directory in %s"), base);
        return NULL;
    }
    return dir;
#endif
}

static void remove_dir(const char *dir)
{
#ifdef _WIN32
    wchar_t *w = wide(dir);
    if (w)
        RemoveDirectoryW(w);
    free(w);
#else
    rmdir(dir);
#endif
}

static char *in_dir(const char *dir, const char *file, madrip_error *err)
{
    size_t len = strlen(dir) + strlen(file) + 2;
    char *p = malloc(len);
    if (!p) {
        app_fail_memory(err);
        return NULL;
    }
#ifdef _WIN32
    snprintf(p, len, "%s\\%s", dir, file);
#else
    snprintf(p, len, "%s/%s", dir, file);
#endif
    return p;
}

#ifdef _WIN32
static bool ascii(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s >= 0x80)
            return false;
    return true;
}
#endif

/* The directory of @path, its separator ending it ("" for the current
 * one); NULL if there is none to use.  On Windows an ASCII path, its short
 * name if need be, for a program that reads its arguments in the ANSI
 * code page: NULL if it has none. */
static char *dir_of(const char *path)
{
    if (!path || strcmp(path, "-") == 0)
        return NULL;
    size_t n = strlen(path);
#ifdef _WIN32
    while (n && path[n - 1] != '/' && path[n - 1] != '\\' && path[n - 1] != ':')
        n--;
#else
    while (n && path[n - 1] != '/')
        n--;
#endif
    char *d = malloc(n + 1);
    if (!d)
        return NULL;
    memcpy(d, path, n);
    d[n] = '\0';
#ifdef _WIN32
    if (!ascii(d)) {
        wchar_t *w = wide(d), shortp[MAX_PATH + 1];
        DWORD sn = w ? GetShortPathNameW(w, shortp, MAX_PATH + 1) : 0;
        free(w);
        free(d);
        d = NULL;
        int len = sn && sn <= MAX_PATH
                      ? WideCharToMultiByte(CP_UTF8, 0, shortp, -1, NULL, 0,
                                            NULL, NULL)
                      : 0;
        if (len > 0 && (d = malloc((size_t)len)) != NULL) {
            WideCharToMultiByte(CP_UTF8, 0, shortp, -1, d, len, NULL, NULL);
            if (!ascii(d)) {
                free(d);
                d = NULL;
            }
        }
    }
#endif
    return d;
}

/* @path made, empty, if it was not there: 1; 0 if it was; -1 if it
 * cannot be. */
static int create_new(const char *path)
{
#ifdef _WIN32
    wchar_t *w = wide(path);
    HANDLE h = w ? CreateFileW(w, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                               FILE_ATTRIBUTE_NORMAL, NULL)
                 : INVALID_HANDLE_VALUE;
    DWORD e = GetLastError();
    free(w);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return 1;
    }
    return e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS ? 0 : -1;
#else
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (fd >= 0) {
        close(fd);
        return 1;
    }
    return errno == EEXIST ? 0 : -1;
#endif
}

/* A new temporary file, .madrip-....EXT, beside @beside's file; in a
 * directory of madrip's own in the system's temporary one (*dir, made the
 * first time) when @beside is standard output, or a path no program could be
 * given.  Made empty, or with @reserve false only named, for a program
 * that will not write over a file. */
static char *temp_file(const madrip_file *beside, const char *ext, bool reserve,
                       char **dir, madrip_error *err)
{
    static unsigned long counter;
    char *base = *dir ? NULL : dir_of(madrip_file_path(beside));
    if (!base) {
        if (!*dir && !(*dir = make_dir(err)))
            return NULL;
        if (!(base = in_dir(*dir, "", err)))
            return NULL;
    }
#ifdef _WIN32
    unsigned long pid = (unsigned long)GetCurrentProcessId();
#else
    unsigned long pid = (unsigned long)getpid();
#endif
    size_t len = strlen(base) + strlen(ext) + 64;
    char *path = malloc(len);
    if (!path) {
        free(base);
        app_fail_memory(err);
        return NULL;
    }
    for (int tries = 0; tries < 100; tries++) {
        registry_enter();
        unsigned long n = ++counter;
        registry_leave();
        snprintf(path, len, "%s.madrip-%lu-%lu.%s", base, pid, n, ext);
        int made = create_new(path);
        if (made < 0)
            break;
        if (made > 0) {
            if (!reserve)
                app_remove(path);
            free(base);
            return path;
        }
    }
    app_fail_file(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                  N_("cannot write the temporary file %s"), path);
    free(path);
    free(base);
    return NULL;
}

static void put_le32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

/* A WAV header for @frames of CD audio: with 0, the longest a WAV file
 * says, for a length not known, which programs reading a pipe take. */
static void wav_header(unsigned char h[44], uint64_t frames)
{
    uint32_t data = frames ? (uint32_t)(frames * 4) : 0xFFFFFFFFu - 36;
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, data + 36);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    h[20] = 1; /* PCM */
    h[21] = 0;
    h[22] = 2; /* stereo */
    h[23] = 0;
    put_le32(h + 24, 44100);
    put_le32(h + 28, 44100 * 4);
    h[32] = 4;
    h[33] = 0;
    h[34] = 16;
    h[35] = 0;
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data);
}

static bool cancelled(void *data)
{
    return madrip_file_cancelled(((const command_stream *)data)->file);
}

static madrip_status out_cb(void *data, const unsigned char *buf, size_t n,
                            madrip_error *err)
{
    command_stream *s = data;
    s->out_bytes += n;
    if (s->out)
        return fwrite(buf, 1, n, s->out) == n
                   ? MADRIP_OK
                   : app_fail_file(
                         err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                         N_("cannot write the temporary file %s"), s->out_path);
    return madrip_file_write(s->file, buf, n, err);
}

/* @tags with the fields of the arguments: input, output, cover, the
 * options.  Control characters in a value are made spaces: one is what
 * parts the words. */
static madrip_tags *fields(const command_stream *s, const command_settings *set,
                           const madrip_tags *tags, madrip_error *err)
{
    madrip_error e;
    madrip_tags *t = madrip_tags_new(&e);
    if (!t) {
        app_error_forward(err, &e);
        return NULL;
    }
    const char *key, *value;
    bool ok = true;
    for (size_t i = 0; ok && madrip_tags_at(tags, i, &key, &value); i++) {
        char *v = app_proc_text(value);
        if (!(ok = v != NULL))
            break;
        for (char *p = v; *p; p++)
            if ((unsigned char)*p < 0x20 || *p == 0x7f)
                *p = ' ';
        ok = madrip_tags_add(t, key, v, &e) == MADRIP_OK;
        free(v);
    }
    for (size_t i = 0; ok && i < s->def->n_options; i++)
        ok = madrip_tags_set(t, s->def->options[i].name, set->values[i], &e) ==
             MADRIP_OK;
    ok = ok && (!s->in_path ||
                madrip_tags_set(t, "input", s->in_path, &e) == MADRIP_OK);
    ok = ok && (!s->def->uses_output ||
                madrip_tags_set(t, "output", s->out_path, &e) == MADRIP_OK);
    ok = ok && (!s->cover_path ||
                madrip_tags_set(t, "cover", s->cover_path, &e) == MADRIP_OK);
    if (!ok) {
        madrip_tags_free(t);
        app_fail_memory(err);
        return NULL;
    }
    return t;
}

static madrip_status make_argv(command_stream *s, const command_settings *set,
                               const madrip_tags *tags, madrip_error *err)
{
    madrip_tags *t = fields(s, set, tags, err);
    if (!t)
        return err ? err->status : MADRIP_ERR_NO_MEMORY;
    char *text = NULL;
    madrip_error e;
    madrip_status st = madrip_template_format(s->def->args, t, &text, &e);
    madrip_tags_free(t);
    if (st != MADRIP_OK)
        return app_error_forward(err, &e);
    size_t words = 1;
    for (const char *p = text; *p; p++)
        words += *p == SEP;
    s->argv = calloc(words + 1, sizeof(*s->argv));
    size_t n = 0;
    for (char *p = text; s->argv && p;) {
        char *sep = strchr(p, SEP);
        if (sep)
            *sep = '\0';
        if (*p && !(s->argv[n++] = app_strdup(p))) {
            madrip_free(text);
            return app_fail_memory(err);
        }
        p = sep ? sep + 1 : NULL;
    }
    madrip_free(text);
    if (!s->argv)
        return app_fail_memory(err);
    if (!n)
        return app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                        MADRIP_APP_E_COMMAND_EMPTY_LINE,
                        N_("%s: its encode gives no command"), s->def->name);
    if (!(s->shown = app_strdup(s->argv[0])))
        return app_fail_memory(err);
    if (!(s->program = app_proc_find(s->argv[0])))
        return app_fail(
            err, MADRIP_ERR_NOT_FOUND, MADRIP_APP_E_COMMAND_NOT_FOUND,
            N_("%s: cannot find the program %s"), s->def->name, s->argv[0]);
    return MADRIP_OK;
}

/* Its standard output into the temporary file, for madrip to tag before
 * it goes to the file: when it tags and the command writes no file. */
static madrip_status open_out(command_stream *s, madrip_error *err)
{
    if (s->def->tag_kind == APP_TAGS_NONE || s->def->uses_output || s->out)
        return MADRIP_OK;
    if (!(s->out = app_fopen(s->out_path, "wb")))
        return app_fail_file(
            err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
            N_("cannot write the temporary file %s"), s->out_path);
    return MADRIP_OK;
}

static void input_release(shared_input *in)
{
    if (!in)
        return;
    if (in->writer) {
        registry_enter();
        bool last = --in->refs == 0;
        if (last)
            for (shared_input **p = &inputs; *p; p = &(*p)->next)
                if (*p == in) {
                    *p = in->next;
                    break;
                }
        registry_leave();
        if (!last)
            return;
    }
    if (in->f)
        fclose(in->f);
    if (in->path)
        app_remove(in->path);
    if (in->dir)
        remove_dir(in->dir);
    free(in->path);
    free(in->dir);
    free(in);
}

/* @s's input: the writer's, shared, if another command of it made one
 * already; else a new one, which @s fills.  A command that changes its
 * input, or one no writer runs, has one of its own. */
static madrip_status input_get(command_stream *s, uint64_t frames,
                               madrip_error *err)
{
    const command_def *d = s->def;
    const madrip_writer *writer =
        d->changes_input ? NULL : madrip_file_writer(s->file);
    if (writer) {
        registry_enter();
        shared_input *in = inputs;
        while (in && !(in->writer == writer && in->raw == d->raw))
            in = in->next;
        if (in)
            in->refs++;
        registry_leave();
        if (in) {
            s->input = in;
            return MADRIP_OK;
        }
    }
    shared_input *in = calloc(1, sizeof(*in));
    if (!in)
        return app_fail_memory(err);
    in->raw = d->raw;
    in->refs = 1;
    in->filler = s;
    madrip_status st = MADRIP_OK;
    if (!(in->path =
              temp_file(s->file, d->raw ? "raw" : "wav", true, &in->dir, err)))
        st = err ? err->status : MADRIP_ERR_WRITE;
    if (st == MADRIP_OK) {
        unsigned char h[44];
        wav_header(h, frames);
        if (!(in->f = app_fopen(in->path, "wb")) ||
            (!d->raw && fwrite(h, 1, 44, in->f) != 44))
            st = app_fail_file(
                err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                N_("cannot write the temporary file %s"), in->path);
    }
    if (st != MADRIP_OK) {
        input_release(in);
        return st;
    }
    s->input = in;
    if (writer) {
        in->writer = writer;
        registry_enter();
        in->next = inputs;
        inputs = in;
        registry_leave();
    }
    return MADRIP_OK;
}

/* The input complete, its header right, closed: by the first command of
 * the writer to finish, when every one has had all of the audio. */
static madrip_status input_close(command_stream *s, madrip_error *err)
{
    shared_input *in = s->input;
    if (!in->f)
        return MADRIP_OK;
    bool ok = true;
    if (!in->raw && in->written != s->frames) {
        unsigned char h[44];
        wav_header(h, in->written);
        ok = fseek(in->f, 0, SEEK_SET) == 0 && fwrite(h, 1, 44, in->f) == 44;
    }
    if (fclose(in->f) != 0)
        ok = false;
    in->f = NULL;
    return ok ? MADRIP_OK
              : app_fail_file(
                    err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                    N_("cannot write the temporary file %s"), in->path);
}

static madrip_status open_parts(void *stream, const void *settings,
                                madrip_file *file, const madrip_tags *tags,
                                const madrip_picture *picture, uint64_t frames,
                                madrip_error *err)
{
    command_stream *s = stream;
    const command_settings *set = settings;
    const command_def *d = set->def;
    s->def = d;
    s->file = file;
    s->frames = frames;
    bool cover = d->uses_cover && picture && picture->data && picture->size;
    bool tagged = d->tag_kind != APP_TAGS_NONE;
    if (tagged) {
        /* Kept for finish, which tags the file. */
        madrip_error e;
        if (!(s->tags =
                  tags ? madrip_tags_copy(tags, &e) : madrip_tags_new(&e)))
            return app_error_forward(err, &e);
        if (picture && picture->data && picture->size) {
            unsigned char *data = malloc(picture->size);
            char *mime =
                app_strdup(picture->mime ? picture->mime : "image/jpeg");
            if (!data || !mime) {
                free(data);
                free(mime);
                return app_fail_memory(err);
            }
            memcpy(data, picture->data, picture->size);
            s->picture_data = data;
            s->picture_mime = mime;
            s->picture = *picture;
            s->picture.data = data;
            s->picture.mime = mime;
        }
    }
    if (d->uses_input) {
        madrip_status st = input_get(s, frames, err);
        if (st != MADRIP_OK)
            return st;
        if (!(s->in_path = app_strdup(s->input->path)))
            return app_fail_memory(err);
    }
    if (d->uses_output || tagged) {
        if (!(s->out_path =
                  temp_file(file, d->extension, !d->uses_output, &s->dir, err)))
            return err ? err->status : MADRIP_ERR_WRITE;
    }
    if (cover) {
        bool png = picture->mime && strcmp(picture->mime, "image/png") == 0;
        if (!(s->cover_path =
                  temp_file(file, png ? "png" : "jpg", true, &s->dir, err)))
            return err ? err->status : MADRIP_ERR_WRITE;
        FILE *f = app_fopen(s->cover_path, "wb");
        bool ok =
            f && fwrite(picture->data, 1, picture->size, f) == picture->size;
        if (f && fclose(f) != 0)
            ok = false;
        if (!ok)
            return app_fail_file(
                err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                N_("cannot write the temporary file %s"), s->cover_path);
    }
    madrip_status st = make_argv(s, set, tags, err);
    if (st != MADRIP_OK)
        return st;
    if ((st = open_out(s, err)) != MADRIP_OK || d->uses_input)
        return st;
    unsigned char h[44];
    wav_header(h, frames);
    if (!(s->proc = app_proc_start(s->program, s->argv, true,
                                   d->uses_output ? NULL : out_cb, s, cancelled,
                                   s, err)))
        return err ? err->status : MADRIP_ERR_UNSUPPORTED;
    return d->raw ? MADRIP_OK : app_proc_write(s->proc, h, 44, err);
}

static madrip_status stream_write(void *stream, const int16_t *samples,
                                  size_t frames, madrip_error *err)
{
    command_stream *s = stream;
    const uint16_t one = 1;
    bool little = *(const unsigned char *)&one == 1;
    size_t values = frames * 2;
    for (size_t at = 0; at < values;) {
        size_t n = values - at;
        if (n > sizeof(s->buf) / 2)
            n = sizeof(s->buf) / 2;
        const unsigned char *bytes;
        if (little) {
            bytes = (const unsigned char *)(samples + at);
        } else {
            for (size_t i = 0; i < n; i++) {
                uint16_t v = (uint16_t)samples[at + i];
                s->buf[2 * i] = (unsigned char)v;
                s->buf[2 * i + 1] = (unsigned char)(v >> 8);
            }
            bytes = s->buf;
        }
        if (s->input) {
            /* The one that fills it writes; the others have it so. */
            if (s->input->filler == s && s->input->f &&
                fwrite(bytes, 2, n, s->input->f) != n)
                return app_fail_file(
                    err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                    N_("cannot write the temporary file %s"), s->in_path);
        } else {
            madrip_status st = app_proc_write(s->proc, bytes, n * 2, err);
            if (st != MADRIP_OK)
                return st;
        }
        at += n;
    }
    s->written += frames;
    if (s->input && s->input->filler == s)
        s->input->written += frames;
    return MADRIP_OK;
}

/* Its last line, of what it said: at most 300 bytes of it, in @buf. */
static const char *last_line(app_proc *p, char *buf, size_t size)
{
    const char *m = app_proc_messages(p);
    size_t n = strlen(m);
    while (n && (m[n - 1] == '\n' || m[n - 1] == '\r' || m[n - 1] == ' '))
        n--;
    size_t start = n;
    while (start && m[start - 1] != '\n' && m[start - 1] != '\r')
        start--;
    size_t len = n - start;
    if (len > 300)
        len = 300;
    if (len >= size)
        len = size - 1;
    memcpy(buf, m + start, len);
    buf[len] = '\0';
    return buf;
}

static madrip_status copy_out(command_stream *s, madrip_error *err)
{
    FILE *f = app_fopen(s->out_path, "rb");
    if (!f)
        return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_NO_OUTPUT,
                        N_("%s wrote no file to %s"), s->shown, s->out_path);
    madrip_status st = MADRIP_OK;
    size_t n;
    s->out_bytes = 0;
    while (st == MADRIP_OK && (n = fread(s->buf, 1, sizeof(s->buf), f)) > 0) {
        s->out_bytes += n;
        st = madrip_file_write(s->file, s->buf, n, err);
    }
    if (st == MADRIP_OK && ferror(f))
        st =
            app_fail_file(err, MADRIP_ERR_READ, MADRIP_APP_E_COMMAND_READ_OUT,
                          N_("cannot read the temporary file %s"), s->out_path);
    fclose(f);
    return st;
}

static madrip_status stream_finish(void *stream, madrip_error *err)
{
    command_stream *s = stream;
    const command_def *d = s->def;
    if (cancelled(s)) /* another's, before it */
        return app_fail(err, MADRIP_ERR_CANCELLED, MADRIP_E_CANCELLED,
                        N_("cancelled"));
    if (s->input) {
        madrip_status closed = input_close(s, err);
        if (closed != MADRIP_OK)
            return closed;
        if (!(s->proc = app_proc_start(s->program, s->argv, false,
                                       d->uses_output ? NULL : out_cb, s,
                                       cancelled, s, err)))
            return err ? err->status : MADRIP_ERR_UNSUPPORTED;
    }
    int status = -1;
    madrip_status st = app_proc_wait(s->proc, &status, err);
    if (st != MADRIP_OK)
        return st;
    if (status != 0) {
        char line[512];
        last_line(s->proc, line, sizeof(line));
        return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_EXIT,
                        N_("%s ended with status %d (%s)"), s->shown, status,
                        *line ? line : app_tr(N_("it said nothing")));
    }
    if (s->out) {
        bool ok = fclose(s->out) == 0;
        s->out = NULL;
        if (!ok)
            return app_fail_file(
                err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_TEMP_FILE,
                N_("cannot write the temporary file %s"), s->out_path);
    }
    if (d->tag_kind == APP_TAGS_NONE) {
        if (d->uses_output && (st = copy_out(s, err)) != MADRIP_OK)
            return st;
    } else {
        /* Tagged where it is, then copied: what it wrote must be there. */
        FILE *f = app_fopen(s->out_path, "rb");
        int c = f ? fgetc(f) : EOF;
        if (f)
            fclose(f);
        if (!f)
            return app_fail(
                err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_NO_OUTPUT,
                N_("%s wrote no file to %s"), s->shown, s->out_path);
        if (c == EOF)
            return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_NOTHING,
                            N_("%s wrote nothing"), s->shown);
        madrip_error e;
        st = app_tag_file(d->tag_kind, s->out_path, s->tags,
                          s->picture.data ? &s->picture : NULL, &e);
        if (st != MADRIP_OK)
            return app_wrap(err, &e, N_("tagging what %s wrote"), s->shown);
        if ((st = copy_out(s, err)) != MADRIP_OK)
            return st;
    }
    if (!s->out_bytes)
        return app_fail(err, MADRIP_ERR_WRITE, MADRIP_APP_E_COMMAND_NOTHING,
                        N_("%s wrote nothing"), s->shown);
    return MADRIP_OK;
}

static madrip_status stream_update_tags(const void *settings, const char *path,
                                        const madrip_tags *tags,
                                        const madrip_picture *picture,
                                        madrip_error *err)
{
    const command_settings *set = settings;
    madrip_tags *none = NULL;
    madrip_error e;
    if (!tags && !(tags = none = madrip_tags_new(&e)))
        return app_error_forward(err, &e);
    madrip_status st =
        app_tag_file(set->def->tag_kind, path, tags, picture, err);
    madrip_tags_free(none);
    return st;
}

static void stream_close(void *stream)
{
    command_stream *s = stream;
    app_proc_free(s->proc);
    if (s->input && s->input->filler == s)
        s->input->filler = NULL;
    input_release(s->input);
    if (s->out)
        fclose(s->out);
    madrip_tags_free(s->tags);
    free(s->picture_data);
    free(s->picture_mime);
    if (s->out_path)
        app_remove(s->out_path);
    if (s->cover_path)
        app_remove(s->cover_path);
    if (s->dir)
        remove_dir(s->dir);
    free(s->dir);
    free(s->in_path);
    free(s->out_path);
    free(s->cover_path);
    free(s->program);
    free(s->shown);
    for (size_t i = 0; s->argv && s->argv[i]; i++)
        free(s->argv[i]);
    free(s->argv);
}

/* A stream whose open failed is not closed by the writer: what it had
 * made, its temporary files among it, goes here. */
static madrip_status stream_open(void *stream, const void *settings,
                                 madrip_file *file, const madrip_tags *tags,
                                 const madrip_picture *picture, uint64_t frames,
                                 madrip_error *err)
{
    madrip_status st =
        open_parts(stream, settings, file, tags, picture, frames, err);
    if (st != MADRIP_OK)
        stream_close(stream);
    return st;
}

/* --------------------------------------------------------------------- */
/* Definitions given to contexts                                         */

/* [command.@name] of @c, made a definition; with the line at fault in
 * an error. */
static command_def *make_def(const madrip_config *c, const char *section,
                             madrip_error *err)
{
    const char *raw_name = section + strlen("command.");
    command_def *d = calloc(1, sizeof(*d));
    if (!d) {
        app_fail_memory(err);
        return NULL;
    }
    if (!(d->name = app_strdup(raw_name))) {
        app_fail_memory(err);
        goto fail;
    }
    for (char *p = d->name; *p; p++)
        *p = (char)app_ascii_tolower((unsigned char)*p);
    madrip_status st = MADRIP_OK;
    const char *key, *value;
    int line = 0;
    char *keytext = NULL;
    size_t klen = 0, kcap = 0;
    bool ok = append(&keytext, &klen, &kcap, d->name);
    for (size_t i = 0;
         st == MADRIP_OK &&
         madrip_config_entry_at(c, section, i, &key, &value, &line);
         i++) {
        st = app_command_check_value(d->name, key, value, err);
        if (st != MADRIP_OK)
            break;
        ok = ok && append(&keytext, &klen, &kcap, "\n") &&
             append(&keytext, &klen, &kcap, key) &&
             append(&keytext, &klen, &kcap, "=") &&
             append(&keytext, &klen, &kcap, value);
        if (same_ascii(key, "encode")) {
            free(d->encode);
            d->encode = NULL; /* def_free()'s, if memory runs out */
            madrip_template_free(d->args);
            d->args = NULL;
            ok = ok && (d->encode = app_strdup(value)) &&
                 parse_encode(d->name, value, &d->args, err) == MADRIP_OK;
        } else if (same_ascii(key, "description")) {
            free(d->description);
            d->description = NULL;
            ok = ok && (d->description = app_strdup(value));
        } else if (same_ascii(key, "extension")) {
            free(d->extension);
            d->extension = NULL;
            ok = ok && (d->extension = app_strdup(value));
        } else if (same_ascii(key, "lossless")) {
            app_parse_bool(value, &d->lossless);
        } else if (same_ascii(key, "changes_input")) {
            app_parse_bool(value, &d->changes_input);
        } else if (same_ascii(key, "input")) {
            d->raw = same_ascii(value, "raw");
        } else if (same_ascii(key, "tags")) {
            free(d->tags_word);
            d->tags_word = NULL;
            ok = ok && (d->tags_word = app_strdup(value));
        } else if (strncmp(key, "option.", 7) == 0) {
            const char *oname = key + 7;
            size_t at = d->n_options;
            for (size_t j = 0; j < d->n_options; j++)
                if (same_ascii(d->options[j].name, oname))
                    at = j;
            if (at == MAX_OPTIONS) {
                st = bad_definition(err, d->name, key,
                                    app_tr(N_("a command has at most 16 "
                                              "options")));
                break;
            }
            command_option o;
            st = parse_option(d->name, key, value, &o, err);
            if (st != MADRIP_OK)
                break;
            if (at < d->n_options) {
                command_option *old = &d->options[at];
                free(old->name);
                free(old->fallback);
                free(old->words);
                free(old->description);
            } else {
                d->n_options++;
            }
            d->options[at] = o;
        }
        if (!ok) {
            st = app_fail_memory(err);
            break;
        }
    }
    if (st == MADRIP_OK && !d->encode) {
        if (!madrip_config_entry_at(c, section, 0, NULL, NULL, &line))
            line = 0;
        st = app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                      MADRIP_APP_E_COMMAND_NO_ENCODE,
                      N_("[command.%s] has no encode: the command that "
                         "writes a track"),
                      d->name);
    }
    if (st != MADRIP_OK) {
        free(keytext);
        if (err && err->status != MADRIP_ERR_NO_MEMORY && line > 0)
            app_wrap(err, err, N_("%s:%d"), madrip_config_name(c), line);
        goto fail;
    }
    d->key = keytext;
    if (!d->extension && !(d->extension = app_strdup(d->name)))
        goto oom;
    d->uses_input = mentions(d->encode, "%input%");
    d->uses_output = mentions(d->encode, "%output%");
    d->uses_cover = mentions(d->encode, "%cover%");
    /* auto: by the extension, if this madrip can write them. */
    app_tag_kind_parse(d->tags_word ? d->tags_word : "auto", d->extension,
                       &d->tag_kind);
    if (!d->tags_word && !app_tag_kind_available(d->tag_kind))
        d->tag_kind = APP_TAGS_NONE;
    if (!d->description) {
        /* "NAME, with PROGRAM": its first word. */
        size_t n = strcspn(d->encode, " \t");
        size_t len = strlen(d->name) + n + 32;
        if (!(d->description = malloc(len)))
            goto oom;
        snprintf(d->description, len, "%s, with %.*s", d->name, (int)n,
                 d->encode);
    }
    /* The options as madrip formats lists them. */
    char *text = NULL;
    size_t tlen = 0, tcap = 0;
    ok = append(&text, &tlen, &tcap, "");
    for (size_t i = 0; ok && i < d->n_options; i++) {
        const command_option *o = &d->options[i];
        char range[64] = "";
        if (o->kind == OPTION_INT)
            snprintf(range, sizeof(range), " (%ld to %ld)", o->min, o->max);
        ok = append(&text, &tlen, &tcap, o->name) &&
             append(&text, &tlen, &tcap, "=") &&
             append(&text, &tlen, &tcap, o->fallback) &&
             append(&text, &tlen, &tcap, range) &&
             (o->kind != OPTION_CHOICE ||
              (append(&text, &tlen, &tcap, " (") &&
               append(&text, &tlen, &tcap, o->words) &&
               append(&text, &tlen, &tcap, ")"))) &&
             append(&text, &tlen, &tcap, ": ") &&
             append(&text, &tlen, &tcap, o->description) &&
             append(&text, &tlen, &tcap, "\n");
    }
    if (!ok) {
        free(text);
        goto oom;
    }
    d->options_text = text;

    d->info.size = sizeof(d->info);
    d->info.name = d->name;
    d->info.description = d->description;
    d->info.extension = d->extension;
    d->info.lossless = d->lossless;
    d->info.tags = d->tag_kind != APP_TAGS_NONE;
    d->info.options = d->options_text;
    d->info.available = true;
    d->info.library = NULL;
    madrip_encoder_class_init(&d->cls);
    d->cls.info = &d->info;
    d->cls.data = d;
    d->cls.settings_size = sizeof(command_settings);
    d->cls.init = settings_init;
    d->cls.set_option = settings_set;
    d->cls.stream_size = sizeof(command_stream);
    d->cls.open = stream_open;
    d->cls.write = stream_write;
    d->cls.finish = stream_finish;
    d->cls.close = stream_close;
    if (d->info.tags)
        d->cls.update_tags = stream_update_tags;
    return d;

oom:
    app_fail_memory(err);
fail:
    def_free(d);
    return NULL;
}

#define MAX_COMMANDS 64

madrip_status app_command_register(madrip_ctx *ctx, const madrip_config *c,
                                   madrip_error *err)
{
    if (!ctx)
        return MADRIP_OK;
    command_def *made[MAX_COMMANDS];
    size_t n = 0;
    madrip_status st = MADRIP_OK;
    for (size_t i = 0; c && st == MADRIP_OK; i++) {
        const char *section = madrip_config_section_at(c, i);
        if (!section)
            break;
        if (strlen(section) <= 8 || !same_ascii_prefix(section, "command."))
            continue;
        int line = 0;
        if (!madrip_config_entry_at(c, section, 0, NULL, NULL, &line))
            line = 0;
        if (n == MAX_COMMANDS) {
            st = app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                          MADRIP_APP_E_COMMAND_TOO_MANY,
                          N_("[%s]: at most %d commands are taken"), section,
                          MAX_COMMANDS);
            break;
        }
        command_def *d = make_def(c, section, err);
        if (!d) {
            st = err ? err->status : MADRIP_ERR_INVALID_ARGUMENT;
            break;
        }
        if (madrip_encoder_find(NULL, d->name)) {
            st = app_fail(err, MADRIP_ERR_INVALID_ARGUMENT,
                          MADRIP_APP_E_COMMAND_BUILTIN,
                          N_("[command.%s]: %s is one of madrip's own "
                             "formats"),
                          d->name, d->name);
            if (line > 0)
                app_wrap(err, err, N_("%s:%d"), madrip_config_name(c), line);
            def_free(d);
            break;
        }
        made[n++] = d;
    }
    if (st != MADRIP_OK) {
        for (size_t i = 0; i < n; i++)
            def_free(made[i]);
        return st;
    }

    registry_enter();
    /* A definition given before, the same, is the one made then. */
    for (size_t i = 0; i < n; i++) {
        command_def *old = defs;
        while (old && strcmp(old->key, made[i]->key) != 0)
            old = old->next;
        if (old) {
            def_free(made[i]);
            made[i] = old;
        } else {
            made[i]->next = defs;
            defs = made[i];
        }
    }
    /* What this context was given that the configuration has no more. */
    for (given **g = &gifts; *g;) {
        bool keep = (*g)->ctx != ctx;
        for (size_t i = 0; !keep && i < n; i++)
            keep = strcmp((*g)->name, made[i]->name) == 0;
        if (keep) {
            g = &(*g)->next;
            continue;
        }
        madrip_error ignored;
        madrip_ctx_remove_encoder(ctx, (*g)->name, &ignored);
        given *gone = *g;
        *g = gone->next;
        free(gone->name);
        free(gone);
    }
    for (size_t i = 0; st == MADRIP_OK && i < n; i++) {
        st = madrip_ctx_add_encoder(ctx, &made[i]->cls, err);
        bool have = false;
        for (given *g = gifts; g && !have; g = g->next)
            have = g->ctx == ctx && strcmp(g->name, made[i]->name) == 0;
        if (st == MADRIP_OK && !have) {
            given *g = calloc(1, sizeof(*g));
            if (!g || !(g->name = app_strdup(made[i]->name))) {
                free(g);
                st = app_fail_memory(err);
                break;
            }
            g->ctx = ctx;
            g->next = gifts;
            gifts = g;
        }
    }
    registry_leave();
    if (st == MADRIP_OK)
        app_clear_error(err);
    return st;
}
