/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* posix_spawn(), waitpid() */
#endif

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
extern char **environ;
#endif

#include "app_internal.h"
#include <madrip-app/after.h>
#include <madrip/metadata.h>
#include <madrip/tags.h>

/* A growing list of "NAME=VALUE" strings, NULL-terminated. */
struct env {
    char **v;
    size_t n, cap;
    bool failed;
};

static void env_add(struct env *e, const char *name, const char *value)
{
    if (e->failed)
        return;
    if (e->n + 2 > e->cap) {
        size_t cap = e->cap ? e->cap * 2 : 16;
        char **v = realloc(e->v, cap * sizeof(*v));
        if (!v) {
            e->failed = true;
            return;
        }
        e->v = v;
        e->cap = cap;
    }
    size_t len = strlen(name) + strlen(value ? value : "") + 2;
    char *s = malloc(len);
    if (!s) {
        e->failed = true;
        return;
    }
    snprintf(s, len, "%s=%s", name, value ? value : "");
    e->v[e->n++] = s;
    e->v[e->n] = NULL;
}

static void env_int(struct env *e, const char *name, int value)
{
    char s[16];
    snprintf(s, sizeof(s), "%d", value);
    env_add(e, name, s);
}

/* @path's directory, or "." (malloc'd). */
static char *dir_of(const char *path)
{
    size_t cut = 0;
    bool any = false;
    for (size_t i = 0; path[i]; i++)
        if (path[i] == '/' || path[i] == '\\') {
            cut = i;
            any = true;
        }
    if (!any)
        return app_strdup(".");
    char *d = malloc(cut + 2);
    if (d) {
        memcpy(d, path, cut ? cut : 1);
        d[cut ? cut : 1] = '\0';
    }
    return d;
}

char **madrip_after_environment(const madrip_rip *rip)
{
    madrip_rip_summary sum;
    madrip_error err;
    if (!rip || madrip_rip_summary_get(rip, &sum, &err) != MADRIP_OK)
        return NULL;
    struct env e = {NULL, 0, 0, false};
    env_int(&e, "MADRIP_EXIT",
            sum.exact < sum.tracks || sum.contradicted || sum.data_misread
                ? 3
                : 0);

    const char *log = sum.log_path ? sum.log_path : "";
    char *dir = sum.log_path ? dir_of(sum.log_path) : app_strdup("");
    e.failed |= !dir;
    env_add(&e, "MADRIP_DIR", dir);
    free(dir);
    env_add(&e, "MADRIP_LOG", log);
    /* The cue sheet: beside the log, named as it. */
    char *cue = NULL;
    size_t len = strlen(log);
    if (sum.cue_sheet && len > 4 && strcmp(log + len - 4, ".log") == 0 &&
        (cue = app_strdup(log)))
        memcpy(cue + len - 4, ".cue", 4);
    env_add(&e, "MADRIP_CUE", cue ? cue : "");
    free(cue);

    /* Every track's files, one a line. */
    size_t size = 1;
    int count = sum.tracks + sum.data_tracks;
    for (int i = 0; i < count; i++) {
        const madrip_rip_track *t = madrip_rip_track_at(rip, (size_t)i);
        for (size_t k = 0; t && k < t->path_count; k++)
            if (t->paths[k])
                size += strlen(t->paths[k]) + 1;
    }
    char *files = malloc(size);
    if (files) {
        files[0] = '\0';
        for (int i = 0; i < count; i++) {
            const madrip_rip_track *t = madrip_rip_track_at(rip, (size_t)i);
            for (size_t k = 0; t && k < t->path_count; k++)
                if (t->paths[k]) {
                    if (files[0])
                        strcat(files, "\n");
                    strcat(files, t->paths[k]);
                }
        }
    }
    e.failed |= !files;
    env_add(&e, "MADRIP_FILES", files);
    free(files);

    env_int(&e, "MADRIP_TRACKS", sum.tracks);
    env_int(&e, "MADRIP_VERIFIED", sum.verified);
    env_int(&e, "MADRIP_UNVERIFIED", sum.unverified);
    env_int(&e, "MADRIP_CONTRADICTED", sum.contradicted);

    madrip_disc_ids ids;
    const madrip_toc *toc = madrip_rip_toc(rip);
    env_add(&e, "MADRIP_DISCID",
            toc && madrip_disc_ids_compute(toc, &ids, &err) == MADRIP_OK
                ? ids.musicbrainz
                : "");
    const madrip_release *rel = madrip_rip_chosen(rip);
    const madrip_tags *tags = rel ? madrip_release_album_tags(rel) : NULL;
    env_add(&e, "MADRIP_RELEASE", madrip_tags_get(tags, "MUSICBRAINZ_ALBUMID"));
    const char *artist = madrip_tags_get(tags, "ALBUMARTIST");
    env_add(&e, "MADRIP_ARTIST",
            artist ? artist : madrip_tags_get(tags, "ARTIST"));
    env_add(&e, "MADRIP_ALBUM", madrip_tags_get(tags, "ALBUM"));
    madrip_drive *drive = madrip_rip_drive(rip);
    env_add(&e, "MADRIP_DEVICE", drive ? madrip_drive_device(drive) : "");

    if (e.failed) {
        madrip_after_environment_free(e.v);
        return NULL;
    }
    return e.v;
}

void madrip_after_environment_free(char **environment)
{
    for (size_t i = 0; environment && environment[i]; i++)
        free(environment[i]);
    free(environment);
}

/* Whether "NAME=..." @entry's name is one of @over's. */
static bool overridden(const char *entry, char *const *over)
{
    size_t n = strcspn(entry, "=");
    for (size_t i = 0; over && over[i]; i++)
        if (strncmp(entry, over[i], n) == 0 && over[i][n] == '=')
            return true;
    return false;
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

int madrip_after_run(const char *command, char *const *environment,
                     madrip_error *err)
{
    if (!command || !*command) {
        app_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no command");
        return -1;
    }
    /* The process's environment, wide, with @environment's over it. */
    size_t have = 0, add = 0;
    while (_wenviron && _wenviron[have])
        have++;
    while (environment && environment[add])
        add++;
    wchar_t **env = calloc(have + add + 1, sizeof(*env));
    size_t n = 0;
    bool ok = env != NULL;
    for (size_t i = 0; ok && i < add; i++)
        ok = (env[n++] = wide(environment[i])) != NULL;
    for (size_t i = 0; ok && i < have; i++) {
        /* Names compared in UTF-8, as @environment has them. */
        int len = WideCharToMultiByte(CP_UTF8, 0, _wenviron[i], -1, NULL, 0,
                                      NULL, NULL);
        char *u = len > 0 ? malloc((size_t)len) : NULL;
        if (u && WideCharToMultiByte(CP_UTF8, 0, _wenviron[i], -1, u, len,
                                     NULL, NULL) == len &&
            !overridden(u, environment))
            env[n++] = _wenviron[i];
        free(u);
    }
    /* cmd /s /c "COMMAND": the outer quotes taken off, the rest as is. */
    size_t len = strlen(command) + 3;
    char *quoted = malloc(len);
    if (quoted)
        snprintf(quoted, len, "\"%s\"", command);
    wchar_t *line = quoted ? wide(quoted) : NULL;
    free(quoted);
    int status = -1;
    if (ok && line) {
        const wchar_t *argv[] = {L"cmd.exe", L"/d", L"/s", L"/c", line, NULL};
        const wchar_t *shell = _wgetenv(L"COMSPEC");
        intptr_t r = _wspawnvpe(_P_WAIT, shell ? shell : L"cmd.exe", argv,
                                (const wchar_t *const *)env);
        if (r == -1)
            app_error(err, MADRIP_ERR_UNSUPPORTED, "cannot run \"%s\": %s",
                      command, strerror(errno));
        else
            status = (int)r;
    } else {
        app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
    }
    free(line);
    for (size_t i = 0; env && i < add && env[i]; i++)
        free(env[i]);
    free(env);
    if (status >= 0)
        app_clear_error(err);
    return status;
}

#else

int madrip_after_run(const char *command, char *const *environment,
                     madrip_error *err)
{
    if (!command || !*command) {
        app_error(err, MADRIP_ERR_INVALID_ARGUMENT, "no command");
        return -1;
    }
    size_t have = 0, add = 0;
    while (environ && environ[have])
        have++;
    while (environment && environment[add])
        add++;
    char **env = calloc(have + add + 1, sizeof(*env));
    if (!env) {
        app_error(err, MADRIP_ERR_NO_MEMORY, "out of memory");
        return -1;
    }
    size_t n = 0;
    for (size_t i = 0; i < have; i++)
        if (!overridden(environ[i], environment))
            env[n++] = environ[i];
    for (size_t i = 0; i < add; i++)
        env[n++] = environment[i];

    char sh[] = "sh", c[] = "-c";
    char *line = app_strdup(command);
    char *argv[] = {sh, c, line, NULL};
    pid_t pid;
    int rc = line ? posix_spawn(&pid, "/bin/sh", NULL, NULL, argv, env)
                  : ENOMEM;
    free(line);
    free(env);
    if (rc != 0) {
        app_error(err, app_errno_status(rc, MADRIP_ERR_UNSUPPORTED),
                  "cannot run \"%s\": %s", command, strerror(rc));
        return -1;
    }
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) {
            app_error(err, MADRIP_ERR_UNSUPPORTED, "\"%s\": %s", command,
                      strerror(errno));
            return -1;
        }
    app_clear_error(err);
    if (WIFEXITED(status))
        return WEXITSTATUS(status);
    return WIFSIGNALED(status) ? 128 + WTERMSIG(status) : -1;
}

#endif
