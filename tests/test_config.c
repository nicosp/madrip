/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The configuration file: reading, changing and saving it as it was, the
 * schema, and where it is.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* setenv */
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <madrip-app/madrip-app.h>

#include "app_internal.h" /* what the API leaves out */

#ifdef _WIN32
#include <direct.h>
#define getcwd _getcwd
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static int failures;

/* An empty directory, removed; false for one with anything in it. */
static int remove_empty_dir(const char *path)
{
#ifdef _WIN32
    return _rmdir(path) == 0;
#else
    return rmdir(path) == 0;
#endif
}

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

/* A constructor's call: what it makes, set in @var, NULL a failure. */
#define CHECK_NEW(var, call, err)                                              \
    do {                                                                       \
        if (!((var) = (call))) {                                               \
            fprintf(stderr, "%s:%d: %s: %s\n", __FILE__, __LINE__, #call,      \
                    (err).message);                                            \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#define FILE_NAME "test-config.conf"

static madrip_config *parse(const char *text)
{
    madrip_error err;
    madrip_config *c = NULL;
    CHECK_NEW(c, madrip_config_parse(text, strlen(text), "t.conf", &err), err);
    return c;
}

/* What saving @c writes (malloc'd). */
static char *saved(const madrip_config *c)
{
    madrip_error err;
    CHECK_OK(madrip_config_save(c, FILE_NAME, &err), err);
    FILE *f = fopen(FILE_NAME, "rb");
    if (!f)
        return NULL;
    static char buf[8192];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = '\0';
    char *s = malloc(n + 1);
    if (s)
        memcpy(s, buf, n + 1);
    return s;
}

static bool saves_as(const madrip_config *c, const char *want)
{
    char *got = saved(c);
    bool same = got && strcmp(got, want) == 0;
    if (!same)
        fprintf(stderr, "saved:\n---\n%s---\nnot:\n---\n%s---\n",
                got ? got : "(nothing)", want);
    free(got);
    return same;
}

static void bad(const char *text, const char *where)
{
    madrip_error err;
    madrip_config *c = NULL;
    CHECK(!(c = madrip_config_parse(text, strlen(text), "t.conf", &err)) &&
          err.status == MADRIP_ERR_PARSE);
    CHECK(c == NULL);
    if (!strstr(err.message, where)) {
        fprintf(stderr, "\"%s\": \"%s\" does not say \"%s\"\n", text,
                err.message, where);
        failures++;
    }
}

static void test_reading(void)
{
    madrip_config *c = parse("# madrip\n"
                             "\n"
                             "[output]\n"
                             "format = flac,mp3\n"
                             "  Naming=%artist%/%title%  \n"
                             "; another comment\n"
                             "[Drive]\n"
                             "retries = 5\n"
                             "retries = 7\n"
                             "device =\n"
                             "[tags]\n"
                             "COMMENT = \" spaced \"\n"
                             "GENRE = \"say \\\"hi\\\" \\\\ there\"\n"
                             "[output]\n"
                             "directory = ~/Music\n");
    if (!c)
        return;
    CHECK(strcmp(madrip_config_get(c, "output", "format"), "flac,mp3") == 0);
    /* Names in any case; spaces around the value are not part of it. */
    CHECK(strcmp(madrip_config_get(c, "OUTPUT", "naming"),
                 "%artist%/%title%") == 0);
    /* The last value; an empty one. */
    CHECK(strcmp(madrip_config_get(c, "drive", "retries"), "7") == 0);
    CHECK(madrip_config_line(c, "drive", "retries") == 9);
    CHECK(strcmp(madrip_config_get(c, "drive", "device"), "") == 0);
    CHECK(madrip_config_get(c, "drive", "offset") == NULL);
    CHECK(madrip_config_line(c, "drive", "offset") == 0);
    /* Quotes keep spaces; \" and \\ inside. */
    CHECK(strcmp(madrip_config_get(c, "tags", "COMMENT"), " spaced ") == 0);
    CHECK(strcmp(madrip_config_get(c, "tags", "genre"),
                 "say \"hi\" \\ there") == 0);
    /* A section twice adds up. */
    CHECK(madrip_config_entry_count(c, "output") == 3);
    const char *key, *value;
    int line;
    CHECK(madrip_config_entry_at(c, "output", 2, &key, &value, &line));
    CHECK(strcmp(key, "directory") == 0 && line == 15);
    CHECK(!madrip_config_entry_at(c, "output", 3, &key, &value, NULL));
    CHECK(strcmp(madrip_config_section_at(c, 0), "output") == 0);
    CHECK(strcmp(madrip_config_section_at(c, 1), "Drive") == 0);
    CHECK(strcmp(madrip_config_section_at(c, 2), "tags") == 0);
    CHECK(madrip_config_section_at(c, 3) == NULL);
    CHECK(madrip_config_section_count(c) == 3 &&
          madrip_config_section_count(NULL) == 0);

    long n = 0;
    bool b = false;
    CHECK(madrip_config_get_int(c, "drive", "retries", &n) && n == 7);
    CHECK(!madrip_config_get_int(c, "output", "format", &n) && n == 7);
    CHECK(!madrip_config_get_bool(c, "drive", "retries", &b));
    madrip_config_free(c);

    c = parse("[a]\nx = Yes\ny = OFF\nz = maybe\n");
    if (c) {
        CHECK(madrip_config_get_bool(c, "a", "x", &b) && b);
        CHECK(madrip_config_get_bool(c, "a", "y", &b) && !b);
        CHECK(!madrip_config_get_bool(c, "a", "z", &b));
        madrip_config_free(c);
    }

    /* Nothing at all, and a byte order mark. */
    c = parse("");
    CHECK(c && madrip_config_section_at(c, 0) == NULL);
    madrip_config_free(c);
    c = parse("\xEF\xBB\xBF[a]\nk = v");
    CHECK(c && strcmp(madrip_config_get(c, "a", "k"), "v") == 0);
    madrip_config_free(c);
    /* NULLs. */
    CHECK(madrip_config_get(NULL, "a", "k") == NULL);
    CHECK(madrip_config_entry_count(NULL, "a") == 0);

    bad("[a\n", "t.conf:1:");
    bad("[a]\nnot a setting\n", "t.conf:2: expected");
    bad("k = v\n", "before any [section]");
    bad("[a b]\n", "section's name");
    bad("[a]\nkey word = v\n", "a key is");
    bad("[a]\nk = \"open\n", "not closed");
    bad("[a]\nk = \"a\" b\n", "after the closing quote");
    bad("[a]\nk = \"a\\q\"\n", "backslash");
    madrip_error err;
    madrip_config *none = NULL;
    static const char nul[] = "[a]\nk = \0\n";
    CHECK(!(none = madrip_config_parse(nul, sizeof(nul) - 1, "t.conf", &err)) &&
          err.status == MADRIP_ERR_PARSE);
    CHECK(strstr(err.message, "t.conf:2: a NUL byte") != NULL);
}

static void test_changing(void)
{
    madrip_error err;
    const char *text = "# My settings\n"
                       "[output]\n"
                       "# the formats\n"
                       "format = flac\n"
                       "naming = %title%\n"
                       "\n"
                       "[tags]\n"
                       "COMMENT = one\n"
                       "COMMENT = two\n";
    madrip_config *c = parse(text);
    if (!c)
        return;
    /* Unchanged, it saves as it was read. */
    CHECK(saves_as(c, text));

    /* A value changed in place; a new key after its section's last; a new
     * section at the end, after a blank line. */
    CHECK_OK(madrip_config_set(c, "output", "format", "flac,mp3", &err), err);
    CHECK_OK(madrip_config_set(c, "Output", "directory", "~/Music", &err), err);
    CHECK_OK(madrip_config_set(c, "drive", "retries", "5", &err), err);
    CHECK(madrip_config_line(c, "output", "format") == 0);
    CHECK(saves_as(c, "# My settings\n"
                      "[output]\n"
                      "# the formats\n"
                      "format = flac,mp3\n"
                      "naming = %title%\n"
                      "directory = ~/Music\n"
                      "\n"
                      "[tags]\n"
                      "COMMENT = one\n"
                      "COMMENT = two\n"
                      "\n"
                      "[drive]\n"
                      "retries = 5\n"));

    /* Set replaces every value, in the first's place; add adds one;
     * NULL removes. */
    CHECK_OK(madrip_config_set(c, "tags", "comment", "three", &err), err);
    CHECK_OK(madrip_config_add(c, "tags", "GENRE", "Pop", &err), err);
    CHECK_OK(madrip_config_add(c, "tags", "GENRE", "Dance", &err), err);
    CHECK_OK(madrip_config_set(c, "output", "naming", NULL, &err), err);
    CHECK_OK(madrip_config_set(c, "output", "absent", NULL, &err), err);
    /* Values that need quotes get them. */
    CHECK_OK(madrip_config_set(c, "drive", "device", " a \"b\" ", &err), err);
    CHECK_OK(madrip_config_set(c, "drive", "offset", "\"x\\y", &err), err);
    CHECK_OK(madrip_config_set(c, "drive", "paranoia", "", &err), err);
    CHECK(saves_as(c, "# My settings\n"
                      "[output]\n"
                      "# the formats\n"
                      "format = flac,mp3\n"
                      "directory = ~/Music\n"
                      "\n"
                      "[tags]\n"
                      "COMMENT = three\n"
                      "GENRE = Pop\n"
                      "GENRE = Dance\n"
                      "\n"
                      "[drive]\n"
                      "retries = 5\n"
                      "device = \" a \\\"b\\\" \"\n"
                      "offset = \"\\\"x\\\\y\"\n"
                      "paranoia =\n"));
    /* ...and read back as they were set. */
    madrip_config *back = NULL;
    CHECK_NEW(back, madrip_config_load(FILE_NAME, false, &err), err);
    if (back) {
        CHECK(strcmp(madrip_config_get(back, "drive", "device"), " a \"b\" ") ==
              0);
        CHECK(strcmp(madrip_config_get(back, "drive", "offset"), "\"x\\y") ==
              0);
        CHECK(madrip_config_entry_count(back, "tags") == 3);
        madrip_config_free(back);
    }

    /* Names and values it will not write. */
    CHECK(madrip_config_set(c, "a b", "k", "v", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_config_set(c, "a", "k=", "v", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_config_set(c, "a", "k", "two\nlines", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(madrip_config_add(c, "a", "k", NULL, &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_config_free(c);

    /* An empty configuration, and CR LF kept. */
    CHECK_NEW(c, madrip_config_new(&err), err);
    CHECK_OK(madrip_config_set(c, "output", "format", "wav", &err), err);
    CHECK(saves_as(c, "[output]\nformat = wav\n"));
    madrip_config_free(c);
    c = parse("[a]\r\nk = v\r\n");
    if (c) {
        CHECK(strcmp(madrip_config_get(c, "a", "k"), "v") == 0);
        CHECK_OK(madrip_config_set(c, "a", "j", "w", &err), err);
        CHECK(saves_as(c, "[a]\r\nk = v\r\nj = w\r\n"));
        madrip_config_free(c);
    }

    /* Loading: a file that is not there. */
    remove(FILE_NAME);
    CHECK(!(c = madrip_config_load(FILE_NAME, false, &err)) &&
          err.status == MADRIP_ERR_NOT_FOUND);
    CHECK_NEW(c, madrip_config_load(FILE_NAME, true, &err), err);
    CHECK(c && madrip_config_section_at(c, 0) == NULL);
    madrip_config_free(c);
    /* Saving makes the directories, and leaves no temporary file. */
    CHECK_NEW(c, madrip_config_new(&err), err);
    CHECK_OK(madrip_config_set(c, "a", "k", "v", &err), err);
    CHECK_OK(madrip_config_save(c, "test-config-dir/sub/madrip.conf", &err),
             err);
    madrip_config_free(c);
    CHECK(remove("test-config-dir/sub/madrip.conf") == 0);
    CHECK(remove_empty_dir("test-config-dir/sub")); /* nothing else in it */
    CHECK(remove_empty_dir("test-config-dir"));
    remove(FILE_NAME);
}

#ifndef _WIN32
/* Saving through symbolic links: the file they are to is written, with
 * the permissions it had, and they stay links. */
static void test_saving_links(void)
{
    static const char real[] = "test-config-links/dots/real.conf";
    madrip_error err;
    madrip_config *c;
    struct stat st;
    CHECK_NEW(c, madrip_config_new(&err), err);
    CHECK_OK(madrip_config_set(c, "a", "k", "v", &err), err);
    CHECK_OK(madrip_config_save(c, real, &err), err);
    CHECK(chmod(real, 0600) == 0);
    /* A link to a link, each relative to its own directory. */
    CHECK(symlink("real.conf", "test-config-links/dots/link") == 0);
    CHECK(symlink("dots/link", "test-config-links/madrip.conf") == 0);
    CHECK_OK(madrip_config_set(c, "a", "k", "w", &err), err);
    CHECK_OK(madrip_config_save(c, "test-config-links/madrip.conf", &err), err);
    CHECK(lstat("test-config-links/madrip.conf", &st) == 0 &&
          S_ISLNK(st.st_mode));
    CHECK(lstat("test-config-links/dots/link", &st) == 0 &&
          S_ISLNK(st.st_mode));
    CHECK(lstat(real, &st) == 0 && S_ISREG(st.st_mode) &&
          (st.st_mode & 0777) == 0600);
    madrip_config *r;
    CHECK_NEW(r, madrip_config_load(real, false, &err), err);
    CHECK(r && strcmp(madrip_config_get(r, "a", "k"), "w") == 0);
    madrip_config_free(r);

    /* To a file not there yet: made. */
    CHECK(remove(real) == 0);
    CHECK_OK(madrip_config_save(c, "test-config-links/madrip.conf", &err), err);
    CHECK(lstat(real, &st) == 0 && S_ISREG(st.st_mode));
    CHECK(lstat("test-config-links/madrip.conf", &st) == 0 &&
          S_ISLNK(st.st_mode));

    /* Links that go round: an error, not for ever. */
    CHECK(symlink("round", "test-config-links/round") == 0);
    CHECK(madrip_config_save(c, "test-config-links/round", &err) ==
          MADRIP_ERR_WRITE);
    madrip_config_free(c);

    remove("test-config-links/round");
    remove("test-config-links/madrip.conf");
    remove("test-config-links/dots/link");
    remove(real);
    CHECK(remove_empty_dir("test-config-links/dots"));
    CHECK(remove_empty_dir("test-config-links"));
}
#endif

/* A list with spaces, as a person writes one: taken, and given to
 * libmadrip without them; the file as it was. */
static void test_lists(madrip_ctx *test_ctx)
{
    madrip_error err;
    static const char text[] = "[output]\nformat = pcm , wav\n"
                               "[metadata]\nproviders = cdtext, ctdb\n"
                               "[verify]\nmethods = ctdb ,accuraterip\n";
    FILE *f = fopen("test-config-lists.conf", "wb");
    CHECK(f && fputs(text, f) >= 0);
    if (f)
        fclose(f);
    madrip_settings_options o;
    madrip_settings_options_init(&o);
    o.path = "test-config-lists.conf";
    madrip_settings *s = NULL;
    CHECK_NEW(s, madrip_settings_new(test_ctx, &o, &err), err);
    if (s) {
        CHECK(strcmp(madrip_settings_get(s, "output", "format", NULL),
                     "pcm,wav") == 0);
        CHECK(strcmp(madrip_settings_get(s, "metadata", "providers", NULL),
                     "cdtext,ctdb") == 0);
        madrip_rip_options ro;
        CHECK_OK(madrip_settings_rip_options(s, &ro, &err), err);
        CHECK(ro.verify_count == 2 && ro.verify[0] == MADRIP_VERIFY_CTDB);
        madrip_settings_free(s);
    }
    remove("test-config-lists.conf");
    static const char *const bad[] = {"pcm, pcm", "pcm,, wav", "pcm, ", ", pcm",
                                      "pcm wav"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++)
        CHECK(madrip_config_check_value(test_ctx, "output", "format", bad[i],
                                        &err) == MADRIP_ERR_INVALID_ARGUMENT);
    CHECK_OK(madrip_config_check_value(test_ctx, "output", "format",
                                       " pcm ,wav ", &err),
             err);
}

/* The command run after a rip, as Windows' cmd is given it: what a tag or
 * a path holds is not read as part of the command. */
static void test_after(void)
{
    char text[] = "x\" & del | \xC3\xA9 (100%) ^<a>\n!";
    app_after_cmd_text(text);
    CHECK(strcmp(text, "x' _ del _ \xC3\xA9 [100_] __a__!") == 0);

    char dir[] = "MADRIP_DIR=C:\\A & B", log[] = "MADRIP_LOG=C:\\A - B",
         album[] = "MADRIP_ALBUM=A & B";
    char *const env[] = {dir, log, album, NULL};
    static const struct {
        const char *command, *line;
    } cases[] = {
        {"echo %MADRIP_DIR%", "echo \"%MADRIP_DIR%\""},
        {"echo %madrip_dir%>x & y", "echo \"%madrip_dir%\">x & y"},
        {"copy a %MADRIP_DIR%\\b", "copy a \"%MADRIP_DIR%\"\\b"},
        {"echo %MADRIP_DIR:~0,3%!", "echo \"%MADRIP_DIR:~0,3%\"!"},
        /* In quotes already; and a quote that '^' makes only text. */
        {"echo \"%MADRIP_DIR%\" %MADRIP_DIR%",
         "echo \"%MADRIP_DIR%\" \"%MADRIP_DIR%\""},
        {"echo ^\"%MADRIP_DIR%", "echo ^\"\"%MADRIP_DIR%\""},
        {"echo ^%MADRIP_DIR%", "echo \"%MADRIP_DIR%\""},
        /* Nothing to guard against: as typed. */
        {"echo %MADRIP_LOG% %MADRIP_ALBUM% 100% %PATH% %MADRIP_DIRS%",
         "echo %MADRIP_LOG% %MADRIP_ALBUM% 100% %PATH% %MADRIP_DIRS%"},
        {"echo %MADRIP_DIR", "echo %MADRIP_DIR"},
        {"", ""},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        char *line = app_after_cmd_line(cases[i].command, env);
        CHECK(line && strcmp(line, cases[i].line) == 0);
        if (line && strcmp(line, cases[i].line) != 0)
            fprintf(stderr, "  %s: %s\n", cases[i].command, line);
        free(line);
    }

    madrip_error err;
    char *line = madrip_app_after_command_line("echo %MADRIP_DIR%", env, &err);
#ifdef _WIN32
    CHECK(line && strcmp(line, "echo \"%MADRIP_DIR%\"") == 0);
#else
    CHECK(line && strcmp(line, "echo %MADRIP_DIR%") == 0);
#endif
    madrip_app_free(line);
    CHECK(!madrip_app_after_command_line(NULL, env, &err) &&
          err.status == MADRIP_ERR_INVALID_ARGUMENT);

#ifdef _WIN32
    /* By cmd itself: each would end with 7, were the value a command. */
    char bad[] = "MADRIP_DIR=C:\\A & exit 7",
         tag[] = "MADRIP_ALBUM=A\" & exit 7";
    app_after_cmd_text(tag + strlen("MADRIP_ALBUM="));
    char *const run[] = {bad, tag, NULL};
    static const char *const commands[] = {
        "echo %MADRIP_DIR%", "echo \"%MADRIP_DIR%\"", "echo %MADRIP_ALBUM%",
        "echo \"%MADRIP_ALBUM%\""};
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); i++) {
        int status = -1;
        CHECK_OK(madrip_app_after_run(commands[i], run, &status, &err), err);
        CHECK(status == 0);
    }
#endif
}

/* madrip_config_remove_section(): a section gone, with its comment
 * above it; the next section's comment kept. */
static void test_removing(void)
{
    madrip_error err;
    madrip_config *c = parse("# Mine\n"
                             "[output]\n"
                             "format = flac,x\n"
                             "\n"
                             "# my encoder\n"
                             "[command.x]\n"
                             "encode = x -\n"
                             "# its option\n"
                             "option.q = 1\n"
                             "\n"
                             "# the formats\n"
                             "[format.x]\n"
                             "q = 2\n"
                             "[Command.X]\n"
                             "extension = xx\n");
    if (!c)
        return;
    CHECK_OK(madrip_config_remove_section(c, "command.x", &err), err);
    CHECK(saves_as(c, "# Mine\n"
                      "[output]\n"
                      "format = flac,x\n"
                      "\n"
                      "# the formats\n"
                      "[format.x]\n"
                      "q = 2\n"));
    CHECK(!madrip_config_get(c, "command.x", "extension"));
    CHECK_OK(madrip_config_remove_section(c, "format.x", &err), err);
    CHECK_OK(madrip_config_remove_section(c, "nothing", &err), err);
    CHECK(saves_as(c, "# Mine\n"
                      "[output]\n"
                      "format = flac,x\n"
                      "\n"));
    CHECK(madrip_config_remove_section(c, "bad name", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    madrip_config_free(c);
}

static void test_schema(madrip_ctx *ctx)
{
    madrip_error err;
    size_t count = 0;
    for (const madrip_config_key *k; (k = madrip_config_schema_get(count));
         count++) {
        CHECK(k->section && k->key && k->description);
        /* A command-line option for each, but the window's own. */
        CHECK(k->option ? strcmp(k->section, "gui") != 0
                        : strcmp(k->section, "gui") == 0);
        CHECK(madrip_config_schema_find(k->section, k->key) == k);
        /* Each default is a value of its own type. */
        if (k->fallback &&
            madrip_config_check_value(ctx, k->section, k->key, k->fallback,
                                      &err) != MADRIP_OK) {
            fprintf(stderr, "[%s] %s: the default \"%s\": %s\n", k->section,
                    k->key, k->fallback, err.message);
            failures++;
        }
    }
    CHECK(count >= 15);
    CHECK(madrip_config_schema_find("DRIVE", "Paranoia") != NULL);
    CHECK(madrip_config_schema_find("drive", "tracks") == NULL);

    struct {
        const char *section, *key, *value;
        bool ok;
    } values[] = {
        {"drive", "paranoia", "overlap", true},
        {"drive", "paranoia", "Full", true},
        {"drive", "paranoia", "most", false},
        {"drive", "retries", "1000", true},
        {"drive", "retries", "0", false},
        {"drive", "retries", "ten", false},
        {"drive", "offset", "auto", true},
        {"drive", "offset", "-48", true},
        {"drive", "offset", "6000", false},
        {"drive", "speed", "8", true},
        {"drive", "speed", "MAX", true},
        {"drive", "speed", "auto", true},
        {"drive", "speed", "0", false},
        {"drive", "speed", "100", false},
        {"drive", "speed", "fast", false},
        {"drive", "paranoia-speed", "same", true},
        {"drive", "paranoia-speed", "4", true},
        {"drive", "paranoia-speed", "auto", false},
        {"verify", "methods", "ctdb,accuraterip", true},
        {"verify", "methods", "CTDB", true},
        {"verify", "methods", "double-read", false},
        {"verify", "methods", "none", true},
        {"verify", "methods", "ctdb,ctdb", false},
        {"verify", "methods", "ctdb,,accuraterip", false},
        {"verify", "methods", "fast", false},
        {"replaygain", "peak", "sample", true},
        {"replaygain", "peak", "loud", false},
        {"cli", "verbose", "3", false},
        {"output", "naming", "%artist%/%title%", true},
        {"output", "naming", "$if(%artist%", false},
        {"output", "format", "flac,wav", true},
        {"output", "format", "flac,ogg", false},
        {"output", "format", "wav,wav", false},
        {"output", "format", "wav,", false},
        {"metadata", "providers", "none", true},
        {"metadata", "providers", "cdtext,musicbrainz", true},
        {"metadata", "providers", "discogs", false},
        {"tags", "COMMENT", "anything", true},
        {"format.wav", "level", "1", false}, /* wav takes no options */
        {"format.ogg", "quality", "5", false},
        {"metadata.cdtext", "x", "1", false},
        {"metadata.nothing", "x", "1", false},
        {"output", "colour", "blue", false},
        {"elsewhere", "k", "v", false},
    };
    for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
        madrip_status st = madrip_config_check_value(
            ctx, values[i].section, values[i].key, values[i].value, &err);
        if ((st == MADRIP_OK) != values[i].ok) {
            fprintf(stderr, "[%s] %s = %s: %s, not %s\n", values[i].section,
                    values[i].key, values[i].value,
                    st == MADRIP_OK ? "taken" : err.message,
                    values[i].ok ? "taken" : "refused");
            failures++;
        }
    }
    CHECK(madrip_config_check_value(ctx, "drive", "paranoia", "most", &err) ==
          MADRIP_ERR_INVALID_ARGUMENT);
    CHECK(strstr(err.message, "\"most\" is not one of off, overlap, full") !=
          NULL);
    CHECK(err.code == (madrip_code)MADRIP_APP_E_VALUE_CHOICE);

    /* Formats' and providers' own options, where this build has them. */
    const madrip_encoder_info *flac = madrip_encoder_find(NULL, "flac");
    if (flac && flac->available) {
        CHECK(madrip_config_check_value(ctx, "format.flac", "compression-level",
                                        "5", &err) == MADRIP_OK);
        CHECK(madrip_config_check_value(ctx, "format.flac", "compression-level",
                                        "99", &err) != MADRIP_OK);
    }
    const madrip_provider_info *mb = madrip_provider_find("musicbrainz");
    if (mb && mb->available) {
        CHECK(madrip_config_check_value(ctx, "metadata.musicbrainz", "interval",
                                        "2000", &err) == MADRIP_OK);
        CHECK(madrip_config_check_value(ctx, "metadata.musicbrainz", "interval",
                                        "-1", &err) != MADRIP_OK);
        /* Without a context, they are taken as they are. */
        CHECK(madrip_config_check_value(NULL, "metadata.musicbrainz",
                                        "interval", "-1", &err) == MADRIP_OK);
    }
}

static int warnings;
static madrip_code last_warning; /* its code */

static void count_warning(void *opaque, const madrip_error *warning)
{
    (void)opaque;
    last_warning = warning->code;
    warnings++;
}

static void test_validate(madrip_ctx *ctx)
{
    madrip_error err;
    madrip_config *c = parse("[output]\n"
                             "format = wav\n"
                             "colour = blue\n"         /* unknown key */
                             "[elsewhere]\n"           /* unknown section */
                             "k = v\n"
                             "[format.ogg]\n"          /* unknown format */
                             "quality = 5\n"
                             "[tags]\n"
                             "COMMENT = hi\n");
    if (!c)
        return;
    warnings = 0;
    CHECK_OK(madrip_config_validate(c, ctx, count_warning, NULL, &err), err);
    CHECK(warnings == 3);
    CHECK_OK(madrip_config_validate(c, ctx, NULL, NULL, &err), err);
    madrip_config_free(c);

    c = parse("[drive]\nretries = 5\n\n[drive]\nparanoia = most\n");
    if (c) {
        CHECK(madrip_config_validate(c, ctx, NULL, NULL, &err) ==
              MADRIP_ERR_INVALID_ARGUMENT);
        CHECK(strstr(err.message, "t.conf:5: [drive] paranoia:") != NULL);
        madrip_config_free(c);
    }

    /* The context's formats, not libmadrip's: one it was left without is
     * unknown there. */
    madrip_ctx *without = madrip_ctx_new(&err);
    CHECK(without != NULL);
    if (!without)
        return;
    CHECK_OK(madrip_ctx_remove_encoder(without, "wav", &err), err);
    CHECK_OK(madrip_config_check_value(ctx, "output", "format", "wav", &err),
             err);
    CHECK(madrip_config_check_value(without, "output", "format", "wav", &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == MADRIP_E_UNKNOWN_FORMAT);
    CHECK(madrip_config_check_value(without, "format.wav", "tags", "true",
                                    &err) == MADRIP_ERR_INVALID_ARGUMENT);
    if ((c = parse("[format.wav]\ntags = true\n"))) {
        last_warning = 0;
        warnings = 0;
        CHECK_OK(madrip_config_validate(c, ctx, count_warning, NULL, &err),
                 err);
        CHECK(warnings == 0);
        CHECK_OK(madrip_config_validate(c, without, count_warning, NULL, &err),
                 err);
        CHECK(warnings == 1 && last_warning == MADRIP_E_UNKNOWN_FORMAT);
        madrip_config_free(c);
    }
    madrip_ctx_free(without);
}

#ifdef _WIN32
static void set_env(const char *name, const char *value)
{
    _putenv_s(name, value ? value : "");
}
#else
static void set_env(const char *name, const char *value)
{
    if (value)
        setenv(name, value, 1);
    else
        unsetenv(name);
}
#endif

static void test_paths(void)
{
    madrip_error err;
    char *path = NULL;
#ifdef _WIN32
    set_env("APPDATA", "C:\\Users\\me\\AppData\\Roaming");
    CHECK_OK(madrip_config_user_path(&path, &err), err);
    CHECK(path && strcmp(path, "C:\\Users\\me\\AppData\\Roaming/madrip/"
                               "madrip.conf") == 0);
    madrip_app_free(path);
    set_env("USERPROFILE", "C:\\Users\\me");
    CHECK_OK(madrip_config_expand_path("~/Music", &path, &err), err);
    CHECK(path && strcmp(path, "C:\\Users\\me/Music") == 0);
    madrip_app_free(path);
#else
    set_env("XDG_CONFIG_HOME", "/xdg");
    CHECK_OK(madrip_config_user_path(&path, &err), err);
    CHECK(path && strcmp(path, "/xdg/madrip/madrip.conf") == 0);
    madrip_app_free(path);
    /* A relative one is ignored, as the specification says. */
    set_env("XDG_CONFIG_HOME", "relative");
    set_env("HOME", "/home/me");
    CHECK_OK(madrip_config_user_path(&path, &err), err);
#ifdef __APPLE__
    CHECK(path && strcmp(path, "/home/me/Library/Application Support/"
                               "madrip/madrip.conf") == 0);
#else
    CHECK(path && strcmp(path, "/home/me/.config/madrip/madrip.conf") == 0);
#endif
    madrip_app_free(path);
    CHECK_OK(madrip_config_expand_path("~/Music", &path, &err), err);
    CHECK(path && strcmp(path, "/home/me/Music") == 0);
    madrip_app_free(path);
    CHECK_OK(madrip_config_expand_path("~", &path, &err), err);
    CHECK(path && strcmp(path, "/home/me") == 0);
    madrip_app_free(path);
    set_env("XDG_CONFIG_HOME", NULL);
    set_env("HOME", NULL);
    CHECK(madrip_config_user_path(&path, &err) == MADRIP_ERR_UNSUPPORTED);
    CHECK(path == NULL);
#endif
    /* Only a "~/" at the start is the home directory. */
    CHECK_OK(madrip_config_expand_path("a/~/b", &path, &err), err);
    CHECK(path && strcmp(path, "a/~/b") == 0);
    madrip_app_free(path);
    CHECK_OK(madrip_config_expand_path("~user/b", &path, &err), err);
    CHECK(path && strcmp(path, "~user/b") == 0);
    madrip_app_free(path);
}

/* Make a configuration file at @path. */
static void make_file(const char *path)
{
    madrip_error err;
    madrip_config *c = NULL;
    CHECK_NEW(c, madrip_config_new(&err), err);
    CHECK_OK(madrip_config_set(c, "output", "format", "wav", &err), err);
    CHECK_OK(madrip_config_save(c, path, &err), err);
    madrip_config_free(c);
}

/* The file found is @want, of kind @kind. */
static void finds(const char *program_dir, const char *want,
                  madrip_config_place kind, int line)
{
    madrip_error err;
    char *path = NULL;
    madrip_config_place place = MADRIP_CONFIG_PLACE_SYSTEM;
    CHECK_OK(madrip_config_find(program_dir, &path, &place, &err), err);
    if (!path || strcmp(path, want) != 0 || place != kind) {
        fprintf(stderr, "%s:%d: found %s (%d), not %s (%d)\n", __FILE__, line,
                path ? path : "nothing", (int)place, want, (int)kind);
        failures++;
    }
    madrip_app_free(path);
}

/* Next to the program, the user's, the system's: the first there. */
static void test_search(const char *program)
{
    madrip_error err;
    char cwd[1024], prog[1100], user[1100], sys1[1100];
    if (!getcwd(cwd, sizeof(cwd))) {
        failures++;
        return;
    }
    snprintf(prog, sizeof(prog), "%s/search/prog", cwd);
#ifdef _WIN32
    snprintf(user, sizeof(user), "%s/search/user", cwd);
    snprintf(sys1, sizeof(sys1), "%s/search/sys", cwd);
    set_env("APPDATA", user);
    set_env("PROGRAMDATA", sys1);
    const char *system_dirs[] = {sys1};
#else
    char sys2[1100], dirs[2300];
    snprintf(user, sizeof(user), "%s/search/user", cwd);
    snprintf(sys1, sizeof(sys1), "%s/search/sys1", cwd);
    snprintf(sys2, sizeof(sys2), "%s/search/sys2", cwd);
    /* A relative directory in between, which does not count. */
    snprintf(dirs, sizeof(dirs), "%s:relative:%s", sys1, sys2);
    set_env("XDG_CONFIG_HOME", user);
    set_env("XDG_CONFIG_DIRS", dirs);
    const char *system_dirs[] = {sys1, sys2};
#endif
    const size_t system_count = sizeof(system_dirs) / sizeof(system_dirs[0]);

    char want[6][1200];
    madrip_config_place kinds[6];
    size_t n = 0;
    snprintf(want[n], sizeof(want[n]), "%s/madrip.conf", prog);
    kinds[n++] = MADRIP_CONFIG_PLACE_PROGRAM;
    snprintf(want[n], sizeof(want[n]), "%s/madrip/madrip.conf", user);
    kinds[n++] = MADRIP_CONFIG_PLACE_USER;
    for (size_t i = 0; i < system_count; i++) {
        snprintf(want[n], sizeof(want[n]), "%s/madrip/madrip.conf",
                 system_dirs[i]);
        kinds[n++] = MADRIP_CONFIG_PLACE_SYSTEM;
    }
    for (size_t i = 0;; i++) {
        char *path = NULL;
        madrip_config_place place;
        CHECK_OK(madrip_config_search_path(prog, i, &path, &place, &err), err);
        if (!path) {
            /* The build's SYSCONFDIR may follow; nothing is left out. */
            CHECK(i >= n && i <= n + 1);
            break;
        }
        if (i < n) {
            if (strcmp(path, want[i]) != 0 || place != kinds[i]) {
                fprintf(stderr, "place %lu: %s (%d), not %s (%d)\n",
                        (unsigned long)i, path, (int)place, want[i],
                        (int)kinds[i]);
                failures++;
            }
        } else {
            CHECK(place == MADRIP_CONFIG_PLACE_SYSTEM);
            CHECK(strstr(path, "/madrip/madrip.conf") != NULL);
        }
        madrip_app_free(path);
    }
    /* Without the program's directory, the user's comes first. */
    char *first = NULL;
    CHECK_OK(madrip_config_search_path(NULL, 0, &first, NULL, &err), err);
    CHECK(first && strcmp(first, want[1]) == 0);
    madrip_app_free(first);

    /* The first that is there, the system's last. */
    char *none = NULL;
    madrip_config_place place;
    CHECK_OK(madrip_config_find(prog, &none, &place, &err), err);
    /* Only the build's own SYSCONFDIR may already hold one. */
    CHECK(!none || place == MADRIP_CONFIG_PLACE_SYSTEM);
    madrip_app_free(none);
    for (size_t i = n; i-- > 0;) {
        make_file(want[i]);
        finds(prog, want[i], kinds[i], __LINE__);
    }
    /* The program's directory is skipped when not given. */
    finds(NULL, want[1], MADRIP_CONFIG_PLACE_USER, __LINE__);
    for (size_t i = 0; i < n; i++)
        CHECK(remove(want[i]) == 0);
#ifndef _WIN32
    set_env("XDG_CONFIG_DIRS", NULL);
#endif

    /* This program's own directory. */
    char *dir = NULL;
    CHECK_OK(madrip_app_program_dir(&dir, &err), err);
    if (dir) {
        const char *base = strrchr(program, '/');
#ifdef _WIN32
        const char *back = strrchr(program, '\\');
        if (!base || (back && back > base))
            base = back;
#endif
        char exe[2048];
        snprintf(exe, sizeof(exe), "%s/%s", dir, base ? base + 1 : program);
        FILE *f = fopen(exe, "rb");
#ifdef _WIN32
        if (!f) {
            strcat(exe, ".exe");
            f = fopen(exe, "rb");
        }
#endif
        if (!f) {
            fprintf(stderr, "%s is not this program\n", exe);
            failures++;
        } else {
            fclose(f);
        }
        madrip_app_free(dir);
    }
}

/* Each error has its code: libmadrip-app's own, or libmadrip's for one
 * they share; wrapped, the code of what went wrong. */
static void test_codes(madrip_ctx *ctx)
{
    madrip_error err;
    struct {
        const char *text;
        madrip_app_code code;
        const char *message;
    } bad[] = {
        {"key = 1\n", MADRIP_APP_E_CONFIG_KEY_FIRST,
         "t.conf:1: a key before any [section]"},
        {"[rip\n", MADRIP_APP_E_CONFIG_SECTION_END,
         "t.conf:1: a section's name ends in ]"},
        {"[rip]\nno equals\n", MADRIP_APP_E_CONFIG_EXPECTED,
         "t.conf:2: expected [section] or key = value"},
        {"[rip]\nk = \"open\n", MADRIP_APP_E_CONFIG_QUOTE_OPEN,
         "t.conf:2: a quote that is not closed"},
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(*bad); i++) {
        madrip_config *c = madrip_config_parse(bad[i].text, strlen(bad[i].text),
                                               "t.conf", &err);
        CHECK(c == NULL && err.status == MADRIP_ERR_PARSE);
        CHECK(err.code == (madrip_code)bad[i].code);
        if (strcmp(err.message, bad[i].message) != 0) {
            fprintf(stderr, "%s, not %s\n", err.message, bad[i].message);
            failures++;
        }
        madrip_config_free(c);
    }
    const char nul[] = "[rip]\nk = a\0b\n";
    CHECK(!madrip_config_parse(nul, sizeof(nul) - 1, "t.conf", &err) &&
          err.code == (madrip_code)MADRIP_APP_E_CONFIG_NUL);

    /* Values: their own codes, and libmadrip's for an unknown format. */
    CHECK(madrip_config_check_value(ctx, "output", "overwrite", "maybe",
                                    &err) != MADRIP_OK &&
          err.code == (madrip_code)MADRIP_APP_E_VALUE_BOOL);
    CHECK(madrip_config_check_value(ctx, "output", "format", "flac,nope",
                                    &err) != MADRIP_OK &&
          err.code == MADRIP_E_UNKNOWN_FORMAT &&
          strcmp(err.message, "unknown format \"nope\"") == 0);
    CHECK(madrip_config_check_value(ctx, "output", "format", "pcm,pcm", &err) !=
              MADRIP_OK &&
          err.code == MADRIP_E_LISTED_TWICE);
    CHECK(madrip_config_check_value(ctx, "rip", "nonsense", "1", &err) !=
              MADRIP_OK &&
          err.code == (madrip_code)MADRIP_APP_E_SETTING_UNKNOWN);
    CHECK(madrip_config_check_value(ctx, "drive.X", "speed", "4", &err) !=
              MADRIP_OK &&
          err.code == (madrip_code)MADRIP_APP_E_SETTING_NOT_DRIVE);

    /* A wrong call, and success clearing the code. */
    CHECK(madrip_config_set(NULL, "a", "b", "c", &err) ==
              MADRIP_ERR_INVALID_ARGUMENT &&
          err.code == (madrip_code)MADRIP_APP_E_BAD_CALL &&
          strstr(err.message, "madrip_config_set()") == err.message);
    madrip_config *c = madrip_config_new(&err);
    CHECK(c && madrip_config_set(c, "rip", "k", "a\nb", &err) != MADRIP_OK &&
          err.code == (madrip_code)MADRIP_APP_E_VALUE_LINES &&
          strcmp(err.message, "[rip] k: a value is one line") == 0);
    CHECK(c && madrip_config_set(c, "rip", "k", "v", &err) == MADRIP_OK &&
          err.code == MADRIP_CODE_NONE && !err.message[0]);
    madrip_config_free(c);

    /* Names, of both libraries' codes. */
    CHECK(
        strcmp(madrip_app_code_name((madrip_code)MADRIP_APP_E_CONFIG_KEY_FIRST),
               "config-key-first") == 0);
    CHECK(strcmp(madrip_app_code_name(MADRIP_E_NO_MEMORY), "no-memory") == 0);
    CHECK(madrip_app_code_name((madrip_code)999) == NULL);
    CHECK(madrip_app_code_name((madrip_code)5000) == NULL);
}

int main(int argc, char **argv)
{
    (void)argc;
    madrip_error err;
    madrip_ctx *ctx = NULL;
    if (!(ctx = madrip_ctx_new(&err))) {
        fprintf(stderr, "%s\n", err.message);
        return 1;
    }
    test_reading();
    test_changing();
#ifndef _WIN32
    test_saving_links();
#endif
    test_after();
    test_lists(ctx);
    test_removing();
    test_schema(ctx);
    test_validate(ctx);
    test_codes(ctx);
    test_search(argv[0]);
    test_paths();
    madrip_ctx_free(ctx);
    if (failures)
        fprintf(stderr, "%d checks failed\n", failures);
    return failures ? 1 : 0;
}
