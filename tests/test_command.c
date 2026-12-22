/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Command formats ([command.NAME]): command_tool (its first argument) run
 * as their encoder, through the pipes and through temporary files; its
 * arguments; what fails, and how it says so; definitions that are not.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* sleep() */
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#undef OUT /* a file's name here */
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#include <madrip-app/madrip-app.h>
#include <madrip/codec.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__,   \
                    #cond);                                                    \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CHECK_OK(call, err)                                                    \
    do {                                                                       \
        if ((call) != MADRIP_OK) {                                             \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define CONF "test-command.conf"
#define OUT "test-command.out"
#define ARGS "test-command.args"

static const char *tool;
static madrip_ctx *ctx;

static void write_text(const char *path, const char *text)
{
    FILE *f = fopen(path, "wb");
    if (!f) {
        failures++;
        return;
    }
    fputs(text, f);
    fclose(f);
}

/* Read @path whole (malloc'd), its length in @size; NULL if it is not. */
static unsigned char *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    size_t cap = 4096, n = 0, got;
    unsigned char *d = malloc(cap);
    while (d && (got = fread(d + n, 1, cap - n, f)) > 0) {
        n += got;
        if (n == cap) {
            unsigned char *p = realloc(d, cap * 2);
            if (!p) {
                free(d);
                d = NULL;
                break;
            }
            d = p;
            cap *= 2;
        }
    }
    fclose(f);
    *size = n;
    return d;
}

/* A configuration of @body, each "TOOL" in it command_tool's path, read
 * into new settings: NULL if it fails, why in @err. */
static madrip_settings *settings_of(const char *body, madrip_error *err)
{
    size_t len = strlen(body) + 1;
    for (const char *p = body; (p = strstr(p, "TOOL")); p += 4)
        len += strlen(tool);
    char *text = malloc(len);
    if (!text)
        return NULL;
    char *o = text;
    for (const char *p = body; *p;) {
        if (strncmp(p, "TOOL", 4) == 0) {
            o += sprintf(o, "%s", tool);
            p += 4;
        } else {
            *o++ = *p++;
        }
    }
    *o = '\0';
    write_text(CONF, text);
    free(text);
    madrip_settings_options so;
    madrip_settings_options_init(&so);
    so.path = CONF;
    return madrip_settings_new(ctx, &so, err);
}

#define FRAMES 10000

static int16_t samples[FRAMES * 2];

/* Encode the samples with @format (@option=@value if given) to OUT, with
 * @tags; @frames is what the writer is told of their length. */
static madrip_status encode(const char *format, const char *option,
                            const char *value, const madrip_tags *tags,
                            uint64_t frames, madrip_error *err)
{
    remove(OUT);
    madrip_output *out = madrip_output_new(ctx, format, err);
    if (!out)
        return err->status;
    madrip_status st = MADRIP_OK;
    if (option)
        st = madrip_output_set_option(out, option, value, err);
    const char *path = OUT;
    madrip_writer *w =
        st == MADRIP_OK ? madrip_writer_open(1, &out, &path, tags, frames, err)
                        : NULL;
    if (w) {
        /* In pieces, as a rip gives them. */
        for (size_t at = 0; st == MADRIP_OK && at < FRAMES; at += 1176)
            st = madrip_writer_feed(w, samples + at * 2,
                                    FRAMES - at < 1176 ? FRAMES - at : 1176,
                                    err);
        if (st == MADRIP_OK)
            st = madrip_writer_finish(w, err);
        else
            madrip_writer_abort(w);
    } else if (st == MADRIP_OK) {
        st = err->status;
    }
    madrip_output_free(out);
    return st;
}

/* Whether @path is command_tool's file of the samples. */
static bool written_right_at(const char *path)
{
    size_t n = 0;
    unsigned char *d = read_all(path, &n);
    bool ok = d && n == 12 + FRAMES * 4 && memcmp(d, "CMDT", 4) == 0;
    uint64_t frames = 0;
    for (int i = 0; ok && i < 8; i++)
        frames |= (uint64_t)d[4 + i] << (8 * i);
    ok = ok && frames == FRAMES;
    for (size_t i = 0; ok && i < FRAMES * 2; i++)
        ok = (int16_t)(d[12 + 2 * i] | d[13 + 2 * i] << 8) == samples[i];
    free(d);
    return ok;
}

static bool written_right(void)
{
    return written_right_at(OUT);
}

/* The first line of @path, NUL-terminated, or NULL. */
static char *first_line(const char *path)
{
    size_t n = 0;
    char *d = (char *)read_all(path, &n);
    if (!d)
        return NULL;
    char *end = memchr(d, '\n', n);
    if (end)
        *end = '\0';
    return d;
}

/* @names, one writer for them all: whether it finished. */
static madrip_status encode_all(size_t count, const char *const *names,
                                madrip_error *err)
{
    madrip_output *outs[8] = {NULL};
    const char *paths[8];
    static char path_text[8][40];
    madrip_status st = MADRIP_OK;
    for (size_t i = 0; i < count && st == MADRIP_OK; i++) {
        snprintf(path_text[i], sizeof(path_text[i]), "test-command-%zu.out", i);
        paths[i] = path_text[i];
        remove(paths[i]);
        if (!(outs[i] = madrip_output_new(ctx, names[i], err)))
            st = err->status;
    }
    madrip_writer *w = st == MADRIP_OK ? madrip_writer_open(count, outs, paths,
                                                            NULL, FRAMES, err)
                                       : NULL;
    if (w) {
        for (size_t at = 0; st == MADRIP_OK && at < FRAMES; at += 1176)
            st = madrip_writer_feed(w, samples + at * 2,
                                    FRAMES - at < 1176 ? FRAMES - at : 1176,
                                    err);
        if (st == MADRIP_OK)
            st = madrip_writer_finish(w, err);
        else
            madrip_writer_abort(w);
    } else if (st == MADRIP_OK) {
        st = err->status;
    }
    for (size_t i = 0; i < count; i++)
        madrip_output_free(outs[i]);
    return st;
}

/* How many of madrip's temporary files are in the current directory. */
static int temp_files(void)
{
    int n = 0;
#ifdef _WIN32
    WIN32_FIND_DATAA d;
    HANDLE h = FindFirstFileA(".madrip-*", &d);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do
        n++;
    while (FindNextFileA(h, &d));
    FindClose(h);
#else
    DIR *dir = opendir(".");
    if (!dir)
        return -1;
    for (struct dirent *e; (e = readdir(dir)) != NULL;)
        n += strncmp(e->d_name, ".madrip-", 8) == 0;
    closedir(dir);
#endif
    return n;
}

/* A command that cannot start, or ends in an error, leaves no temporary
 * file, its own or the one it shares. */
static void test_nothing_left(void)
{
    madrip_error err;
    madrip_settings *s =
        settings_of("[command.good]\n"
                    "encode = 'TOOL' encode %input% %output%\n"
                    "[command.gone]\n"
                    "encode = no-such-program-for-madrip %input% %output%\n"
                    "[command.bad]\n"
                    "encode = 'TOOL' fail 3 no %input% %output%\n",
                    &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    int before = temp_files();
    static const char *const cases[][2] = {
        {"gone", "good"}, {"good", "gone"}, {"good", "bad"}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        CHECK(encode_all(2, cases[i], &err) != MADRIP_OK);
        CHECK(temp_files() == before);
        remove("test-command-0.out");
        remove("test-command-1.out");
    }
    madrip_settings_free(s);
}

/* Titles that would be more than one argument, to a program that reads its
 * command line in Windows' ANSI code page. */
static void test_ansi(void)
{
    static const char *const titles[] = {
        /* fullwidth quotes (U+FF02) */
        ("a\xEF\xBC\x82 --output=evil \xEF\xBC\x82"
         "b"),
        /* a yen sign (U+00A5), before the quote that ends the argument */
        "a b\xC2\xA5",
        /* a wide space (U+3000) */
        "a\xE3\x80\x80--output=evil", "a\"b\\"};
    madrip_error err;
    madrip_settings *s =
        settings_of("[command.ansi]\n"
                    "encode = 'TOOL' ansi " ARGS " - - %title% --end\n",
                    &err);
    CHECK(s != NULL);
    if (!s)
        return;
    for (size_t i = 0; i < sizeof(titles) / sizeof(*titles); i++) {
        madrip_tags *tags = madrip_tags_new(&err);
        madrip_tags_set(tags, "TITLE", titles[i], &err);
        CHECK_OK(encode("ansi", NULL, NULL, tags, FRAMES, &err), err);
        madrip_tags_free(tags);
        size_t n = 0;
        char *got = (char *)read_all(ARGS, &n);
        int lines = 0;
        for (size_t k = 0; got && k < n; k++)
            lines += got[k] == '\n';
        CHECK(lines == 2);
        CHECK(got && n > 6 && memcmp(got + n - 6, "--end\n", 6) == 0);
        if (lines != 2)
            fprintf(stderr, "title %d is:\n%.*s", (int)i, (int)n,
                    got ? got : "");
        free(got);
    }
    madrip_settings_free(s);
}

static time_t cancel_from;

static bool cancel_after_a_second(void *data)
{
    ++*(int *)data;
    return time(NULL) > cancel_from + 1;
}

static bool there(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f)
        fclose(f);
    return f != NULL;
}

static void wait_seconds(int s)
{
#ifdef _WIN32
    Sleep((DWORD)s * 1000);
#else
    sleep((unsigned)s);
#endif
}

/* A track given up as its encoder does not read what it is fed, or is
 * not done with its file: at once, the encoder ended with what it
 * started, and nothing left; and an encoder done, but for something it
 * left running with its output, not waited for. */
static void test_giving_up(void)
{
    madrip_error err;
    madrip_settings *s =
        settings_of("[command.deaf]\n"
                    "encode = 'TOOL' hang test-command-late.out\n"
                    "[command.slow]\n"
                    "encode = 'TOOL' hang test-command-late.out %input%\n"
                    "[command.leaves]\n"
                    "encode = 'TOOL' leave - -\n"
                    "[command.files]\n"
                    "encode = 'TOOL' files " ARGS " - -\n",
                    &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    int before = temp_files();
    static const char *const names[] = {"deaf", "slow"};
    for (int i = 0; i < 2; i++) {
        remove("test-command-late.out");
        remove(OUT);
        madrip_output *out = NULL;
        out = madrip_output_new(ctx, names[i], &err);
        CHECK(out != NULL);
        const char *path = OUT;
        /* More than a pipe holds. */
        madrip_writer *w =
            madrip_writer_open(1, &out, &path, NULL, 100 * FRAMES, &err);
        CHECK(w != NULL);
        if (!w) {
            madrip_output_free(out);
            continue;
        }
        int polled = 0;
        cancel_from = time(NULL);
        madrip_writer_set_cancel(w, cancel_after_a_second, &polled);
        madrip_status st = MADRIP_OK;
        for (int k = 0; k < 100 && st == MADRIP_OK; k++)
            st = madrip_writer_feed(w, samples, FRAMES, &err);
        /* The one that reads a file is fed it all, and waited for. */
        CHECK((st == MADRIP_OK) == (i == 1));
        if (st == MADRIP_OK)
            st = madrip_writer_finish(w, &err);
        else
            madrip_writer_abort(w);
        CHECK(st == MADRIP_ERR_CANCELLED);
        CHECK(polled > 0 && time(NULL) < cancel_from + 8);
        CHECK(!there(OUT));
        CHECK(temp_files() == before);
        madrip_output_free(out);
        /* What it started, which would make this file, is ended too. */
        wait_seconds(4);
        CHECK(!there("test-command-late.out"));
    }

    time_t start = time(NULL);
    CHECK_OK(encode("leaves", NULL, NULL, NULL, FRAMES, &err), err);
    CHECK(written_right());
    CHECK(time(NULL) < start + 12);

#ifdef __linux__
    /* A file opened as libcdio opens a drive, without O_CLOEXEC. */
    int fd = open(CONF, O_RDONLY);
    CHECK(fd > 2);
    CHECK_OK(encode("files", NULL, NULL, NULL, FRAMES, &err), err);
    CHECK(written_right());
    size_t n = 1;
    unsigned char *given = read_all(ARGS, &n);
    CHECK(given && n == 0);
    if (given && n)
        fprintf(stderr, "given: %.*s\n", (int)n, (const char *)given);
    free(given);
    if (fd >= 0)
        close(fd);
#endif
    madrip_settings_free(s);
}

/* The commands of one writer read one temporary WAV, which madrip writes
 * once, and removes after; one that changes its input reads a copy of its
 * own. */
static void test_shared_input(void)
{
    madrip_error err;
    madrip_settings *s = settings_of(
        "[command.spoils]\n"
        "encode = 'TOOL' spoil %input% -\n"
        "changes_input = true\n"
        "[command.first]\n"
        "encode = 'TOOL' encode %input% - test-command-first.args %input%\n"
        "[command.second]\n"
        "encode = 'TOOL' encode %input% - test-command-second.args %input%\n"
        "[command.piped]\n"
        "encode = 'TOOL' encode - -\n"
        "[command.raw-in]\n"
        "encode = 'TOOL' raw %input% -\n"
        "input = raw\n",
        &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    static const char *const names[] = {"spoils", "first", "second", "piped",
                                        "raw-in"};
    CHECK_OK(encode_all(5, names, &err), err);
    for (int i = 0; i < 5; i++) {
        char path[40];
        snprintf(path, sizeof(path), "test-command-%d.out", i);
        if (!written_right_at(path))
            fprintf(stderr, "%s: not as written\n", names[i]);
        CHECK(written_right_at(path));
        remove(path);
    }
    char *a = first_line("test-command-first.args");
    char *b = first_line("test-command-second.args");
    CHECK(a && b && strcmp(a, b) == 0);
    /* Beside the files, which are in the current directory. */
    CHECK(a && strncmp(a, ".madrip-", 8) == 0 &&
          strcmp(a + strlen(a) - 4, ".wav") == 0);
    /* Gone after, its directory with it. */
    FILE *f = a ? fopen(a, "rb") : NULL;
    CHECK(!f);
    if (f)
        fclose(f);
    free(a);
    free(b);
    madrip_settings_free(s);

    /* Without changes_input it spoils the others' input: the reason for
     * the key. */
    s = settings_of("[command.spoils]\n"
                    "encode = 'TOOL' spoil %input% -\n"
                    "[command.first]\n"
                    "encode = 'TOOL' encode %input% -\n",
                    &err);
    CHECK(s != NULL);
    static const char *const two[] = {"spoils", "first"};
    CHECK(s && encode_all(2, two, &err) == MADRIP_ERR_WRITE);
    remove("test-command-0.out");
    remove("test-command-1.out");
    remove("test-command-first.args");
    remove("test-command-second.args");
    madrip_settings_free(s);
}

static void test_ways(void)
{
    madrip_error err;
    madrip_settings *s = settings_of("[command.pipes]\n"
                                     "encode = 'TOOL' encode - -\n"
                                     "[command.in-file]\n"
                                     "encode = 'TOOL' encode %input% -\n"
                                     "[command.out-file]\n"
                                     "encode = 'TOOL' encode - %output%\n"
                                     "extension = cmdt\n"
                                     "[command.files]\n"
                                     "encode = 'TOOL' encode %input% %output%\n"
                                     "[command.raw]\n"
                                     "encode = 'TOOL' raw - -\n"
                                     "input = raw\n",
                                     &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    static const char *const names[] = {"pipes", "in-file", "out-file", "files",
                                        "raw"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        CHECK_OK(encode(names[i], NULL, NULL, NULL, FRAMES, &err), err);
        if (!written_right())
            fprintf(stderr, "%s: not as written\n", names[i]);
        CHECK(written_right());
        /* A length not known up front: the temporary file's header is
         * made right after, the pipe's says the longest. */
        CHECK_OK(encode(names[i], NULL, NULL, NULL, 0, &err), err);
        CHECK(written_right());
    }
    const madrip_encoder_info *info = madrip_encoder_find(ctx, "out-file");
    CHECK(info && strcmp(info->extension, "cmdt") == 0 && !info->lossless);
    info = madrip_encoder_find(ctx, "pipes");
    CHECK(info && strcmp(info->extension, "pipes") == 0);
    CHECK(info &&
          strstr(info->description, "pipes, with ") == info->description);
    madrip_settings_free(s);
}

/* What its arguments are made of: the tags, the options, quotes; a group
 * of what is not there dropped whole. */
static void test_arguments(void)
{
    madrip_error err;
    madrip_settings *s = settings_of(
        "[command.args]\n"
        "encode = 'TOOL' encode - - " ARGS " %title% [--artist %artist%] "
        "[--genre %genre%] 'two  words' %level% x%level%y '%title%'\n"
        "option.level = 3 (1 to 5): how hard\n"
        "option.mode = fast (fast|slow)\n",
        &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    const madrip_encoder_info *info = madrip_encoder_find(ctx, "args");
    CHECK(info && strcmp(info->options, "level=3 (1 to 5): how hard\n"
                                        "mode=fast (fast|slow): \n") == 0);
    madrip_tags *tags = madrip_tags_new(&err);
    madrip_tags_set(tags, "TITLE", "T\xc3\xadtulo; rm -rf ~", &err);
    madrip_tags_set(tags, "ARTIST", "A\tB\nC", &err);
    CHECK_OK(encode("args", "level", "4", tags, FRAMES, &err), err);
    CHECK(written_right());
    size_t n = 0;
    char *got = (char *)read_all(ARGS, &n);
    const char *want = "T\xc3\xadtulo; rm -rf ~\n--artist\nA B C\n"
                       "two  words\n4\nx4y\n%title%\n";
    CHECK(got && n == strlen(want) && memcmp(got, want, n) == 0);
    if (got && (n != strlen(want) || memcmp(got, want, n) != 0))
        fprintf(stderr, "arguments:\n%.*s", (int)n, got);
    free(got);
    madrip_tags_free(tags);

    /* An option's value is checked, as -O's and [format.args]'s are. */
    CHECK(encode("args", "level", "9", NULL, FRAMES, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_OPTION_RANGE);
    CHECK(encode("args", "mode", "medium", NULL, FRAMES, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_OPTION_CHOICE);
    CHECK(encode("args", "speed", "1", NULL, FRAMES, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_OPTION_UNKNOWN);
    CHECK(madrip_config_check_value(ctx, "format.args", "level", "0", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(
        madrip_config_check_value(ctx, "format.args", "mode", "slow", &err),
        err);
    madrip_settings_free(s);
}

static void test_failures(void)
{
    madrip_error err;
    madrip_settings *s =
        settings_of("[command.fails]\n"
                    "encode = 'TOOL' fail 3 'bad bitrate'\n"
                    "[command.missing]\n"
                    "encode = no-such-program-for-madrip -\n"
                    "[command.stops]\n"
                    "encode = 'TOOL' encode - - " ARGS " %unclosed\n"
                    "[command.nothing]\n"
                    "encode = 'TOOL' fail 0 ok\n"
                    "[command.no-file]\n"
                    "encode = 'TOOL' fail 0 ok %output%\n"
                    "[command.flood]\n"
                    "encode = 'TOOL' flood 3000000\n",
                    &err);
    if (!s) {
        /* %unclosed is a syntax error: a definition's, said with its
         * line. */
        CHECK((int)err.code == MADRIP_APP_E_COMMAND_DEFINITION);
        CHECK(strstr(err.message, CONF ":6:") != NULL);
        s = settings_of("[command.fails]\n"
                        "encode = 'TOOL' fail 3 'bad bitrate'\n"
                        "[command.missing]\n"
                        "encode = no-such-program-for-madrip -\n"
                        "[command.nothing]\n"
                        "encode = 'TOOL' fail 0 ok\n"
                        "[command.no-file]\n"
                        "encode = 'TOOL' fail 0 ok %output%\n"
                        "[command.flood]\n"
                        "encode = 'TOOL' flood 3000000\n",
                        &err);
    } else {
        CHECK(false && "a definition with %unclosed taken");
    }
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    CHECK(encode("fails", NULL, NULL, NULL, FRAMES, &err) == MADRIP_ERR_WRITE);
    CHECK((int)err.code == MADRIP_APP_E_COMMAND_EXIT);
    CHECK(strstr(err.message, "status 3") &&
          strstr(err.message, "bad bitrate"));
    CHECK(encode("missing", NULL, NULL, NULL, FRAMES, &err) ==
          MADRIP_ERR_NOT_FOUND);
    CHECK((int)err.code == MADRIP_APP_E_COMMAND_NOT_FOUND);
    CHECK(strstr(err.message, "no-such-program-for-madrip") != NULL);
    CHECK(encode("nothing", NULL, NULL, NULL, FRAMES, &err) ==
          MADRIP_ERR_WRITE);
    CHECK((int)err.code == MADRIP_APP_E_COMMAND_NOTHING);
    CHECK(encode("no-file", NULL, NULL, NULL, FRAMES, &err) ==
          MADRIP_ERR_WRITE);
    CHECK((int)err.code == MADRIP_APP_E_COMMAND_NO_OUTPUT);
    /* Megabytes on its standard error, while it is fed: read as it goes,
     * so neither waits for the other. */
    CHECK_OK(encode("flood", NULL, NULL, NULL, FRAMES, &err), err);
    size_t n = 0;
    unsigned char *d = read_all(OUT, &n);
    CHECK(d && n == 44 + FRAMES * 4);
    free(d);
    madrip_settings_free(s);
}

/* Whether OUT is command_tool's file of the samples, then an APEv2 tag
 * whose Title is @title. */
static bool tagged_right(const char *title)
{
    size_t n = 0;
    unsigned char *d = read_all(OUT, &n);
    size_t audio = 12 + FRAMES * 4;
    bool ok = d && n > audio + 64 && memcmp(d, "CMDT", 4) == 0 &&
              memcmp(d + audio, "APETAGEX", 8) == 0 &&
              memcmp(d + n - 32, "APETAGEX", 8) == 0;
    for (size_t i = 0; ok && i < FRAMES * 2; i++)
        ok = (int16_t)(d[12 + 2 * i] | d[13 + 2 * i] << 8) == samples[i];
    /* Its Title item: the key, NUL, the value. */
    bool found = false;
    for (size_t i = audio + 32; ok && i + 6 + strlen(title) <= n - 32; i++)
        if (memcmp(d + i, "Title\0", 6) == 0) {
            uint32_t len = (uint32_t)d[i - 8] | (uint32_t)d[i - 7] << 8 |
                           (uint32_t)d[i - 6] << 16 | (uint32_t)d[i - 5] << 24;
            found = len == strlen(title) && memcmp(d + i + 6, title, len) == 0;
            break;
        }
    free(d);
    return ok && found;
}

/* tags =: madrip tags what the command wrote, by its container. */
static void test_tagged(void)
{
    madrip_error err;
    madrip_settings *s = settings_of("[command.tag-pipes]\n"
                                     "encode = 'TOOL' encode - -\n"
                                     "tags = apev2\n"
                                     "[command.tag-files]\n"
                                     "encode = 'TOOL' encode %input% %output%\n"
                                     "extension = ape\n"
                                     "[command.tag-wrong]\n"
                                     "encode = 'TOOL' encode - -\n"
                                     "tags = ogg\n"
                                     "[command.untagged]\n"
                                     "encode = 'TOOL' encode - -\n"
                                     "extension = ape\n"
                                     "tags = none\n",
                                     &err);
    CHECK(s != NULL);
    if (!s) {
        fprintf(stderr, "%s\n", err.message);
        return;
    }
    madrip_tags *tags = madrip_tags_new(NULL);
    madrip_tags_set(tags, "TITLE", "Café", NULL);
    static const char *const names[] = {"tag-pipes", "tag-files"};
    for (size_t i = 0; i < 2; i++) {
        const madrip_encoder_info *info = madrip_encoder_find(ctx, names[i]);
        CHECK(info && info->tags);
        CHECK_OK(encode(names[i], NULL, NULL, tags, FRAMES, &err), err);
        if (!tagged_right("Café"))
            fprintf(stderr, "%s: not as tagged\n", names[i]);
        CHECK(tagged_right("Café"));
        /* Rewritten after, as madrip's own formats' are. */
        madrip_output *out = madrip_output_new(ctx, names[i], &err);
        madrip_tags *t2 = madrip_tags_new(NULL);
        madrip_tags_set(t2, "TITLE", "Second", NULL);
        CHECK(out != NULL);
        if (out)
            CHECK_OK(madrip_output_update_tags(out, OUT, t2, &err), err);
        CHECK(tagged_right("Second"));
        madrip_tags_free(t2);
        madrip_output_free(out);
    }
    /* none: as the command wrote it, and so no tags to rewrite. */
    const madrip_encoder_info *info = madrip_encoder_find(ctx, "untagged");
    CHECK(info && !info->tags);
    CHECK_OK(encode("untagged", NULL, NULL, tags, FRAMES, &err), err);
    CHECK(written_right());
    /* Not the container it says: the track fails, saying why. */
    CHECK(encode("tag-wrong", NULL, NULL, tags, FRAMES, &err) ==
          MADRIP_ERR_PARSE);
    CHECK(err.code == MADRIP_E_FILE_FORMAT);
    CHECK(strstr(err.message, "tagging what") != NULL);
    madrip_tags_free(tags);
    madrip_settings_free(s);
}

static void test_definitions(void)
{
    madrip_error err;
    struct {
        const char *text;
        int code;
        const char *where;
    } bad[] = {
        {"[command.x]\nextension = x\n", MADRIP_APP_E_COMMAND_NO_ENCODE,
         CONF ":2:"},
        {"[command.x]\nencode = a\noption.q = 9 (1 to 5)\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
        {"[command.x]\nencode = a\noption.input = 1\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
        {"[command.x]\nencode = a\noption.q = 1 (one)\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
        {"[command.x]\nencode = a\nextension = .mp3\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
        {"[command.x]\nencode = a\ninput = flac\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
        {"[command.x]\nencode = a\nlossy = yes\n", MADRIP_APP_E_SETTING_UNKNOWN,
         CONF ":3:"},
        {"[command.flac]\nencode = flac -\n", MADRIP_APP_E_COMMAND_BUILTIN,
         CONF ":2:"},
        {"[command.x]\nencode = a\ntags = vorbis\n",
         MADRIP_APP_E_COMMAND_DEFINITION, CONF ":3:"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        madrip_settings *s = settings_of(bad[i].text, &err);
        CHECK(!s);
        if (s) {
            fprintf(stderr, "taken:\n%s", bad[i].text);
            madrip_settings_free(s);
            continue;
        }
        if (err.code != (madrip_code)bad[i].code ||
            !strstr(err.message, bad[i].where))
            fprintf(stderr, "%s: %d %s\n", bad[i].text, (int)err.code,
                    err.message);
        CHECK(err.code == (madrip_code)bad[i].code);
        CHECK(strstr(err.message, bad[i].where) != NULL);
    }

    /* A command the file no longer has is no longer the context's; one
     * it still has is, its options as now defined. */
    madrip_settings *s = settings_of("[command.one]\nencode = a\n"
                                     "[command.two]\nencode = b\n",
                                     &err);
    CHECK(s && madrip_encoder_find(ctx, "one") &&
          madrip_encoder_find(ctx, "two"));
    madrip_settings_free(s);
    s = settings_of("[command.one]\nencode = a\noption.q = 1 (0 to 2)\n"
                    "[format.one]\nq = 2\n",
                    &err);
    CHECK(s && madrip_encoder_find(ctx, "one") &&
          !madrip_encoder_find(ctx, "two"));
    const madrip_encoder_info *info = madrip_encoder_find(ctx, "one");
    CHECK(info && strstr(info->options, "q=1 (0 to 2)") != NULL);
    madrip_settings_free(s);
    /* [format.one]'s value is checked against [command.one]'s option. */
    s = settings_of("[command.one]\nencode = a\noption.q = 1 (0 to 2)\n"
                    "[format.one]\nq = 3\n",
                    &err);
    CHECK(!s && err.code == MADRIP_E_OPTION_RANGE);
    madrip_settings_free(s);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_command COMMAND_TOOL\n");
        return 2;
    }
    tool = argv[1];
    for (size_t i = 0; i < FRAMES * 2; i++)
        samples[i] = (int16_t)((i * 7919) % 65536 - 32768);
    madrip_error err;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    test_ways();
    test_arguments();
    test_ansi();
    test_failures();
    test_tagged();
    test_shared_input();
    test_nothing_left();
    test_giving_up();
    test_definitions();
    madrip_ctx_free(ctx);
    remove(CONF);
    remove(OUT);
    remove(ARGS);
    if (failures)
        fprintf(stderr, "%d failures\n", failures);
    return failures ? 1 : 0;
}
