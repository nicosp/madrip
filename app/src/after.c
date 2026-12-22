/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if defined(__linux__) && !defined(_GNU_SOURCE)
#define _GNU_SOURCE /* posix_spawn_file_actions_addclosefrom_np() */
#endif
#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* posix_spawn(), waitpid() */
#endif

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <wchar.h>
#include <windows.h>
#else
#include <spawn.h>
#include <sys/wait.h>
#ifndef __USE_GNU
extern char **environ; /* glibc declares it with _GNU_SOURCE */
#else
#include <unistd.h>
#endif
#endif

#include "app_internal.h"
#include <madrip-app/after.h>
#include <madrip-app/codes.h>
#include <madrip/metadata.h>
#include <madrip/tags.h>

/* --------------------------------------------------------------------- */
/* cmd: it puts a %VARIABLE%'s value in the line before it reads the line,
 * so that what the value holds is read as part of the command. */

void app_after_cmd_text(char *text)
{
    static const char from[] = "\"()&|<>^%", to[] = "'[]______";
    for (char *p = text; *p; p++) {
        const char *at = strchr(from, *p);
        if (at)
            *p = to[at - from];
        else if ((unsigned char)*p < 0x20 || *p == 0x7f)
            *p = '_';
    }
}

/* The variables that are paths, which stay as they are. */
static const char *const path_names[] = {
    "MADRIP_DIR", "MADRIP_LOG", "MADRIP_CUE", "MADRIP_FILES", "MADRIP_DEVICE"};

/* The length of the %NAME% or %NAME:...% at @p, if it is one of a path's
 * whose value in @environment cmd would read as more than text; else 0. */
static size_t unsafe_path(const char *p, char *const *environment)
{
    const char *end = strchr(p + 1, '%');
    size_t n = strcspn(p + 1, ":%");
    if (!end)
        return 0;
    for (size_t i = 0; i < sizeof(path_names) / sizeof(*path_names); i++) {
        const char *name = path_names[i];
        size_t k = 0;
        while (k < n && name[k] &&
               app_ascii_tolower((unsigned char)p[1 + k]) ==
                   app_ascii_tolower((unsigned char)name[k]))
            k++;
        if (k != n || name[k])
            continue;
        for (size_t j = 0; environment && environment[j]; j++)
            if (strncmp(environment[j], name, n) == 0 &&
                environment[j][n] == '=' &&
                strpbrk(environment[j] + n + 1, "&|<>^()"))
                return (size_t)(end - p) + 1;
    }
    return 0;
}

char *app_after_cmd_line(const char *command, char *const *environment)
{
    /* Two quotes more for each variable, of "%X%" at the least. */
    char *out = malloc(strlen(command) * 2 + 1), *o = out;
    bool quoted = false, escaped = false;
    for (const char *p = command; out && *p;) {
        size_t n = *p == '%' && !quoted ? unsafe_path(p, environment) : 0;
        if (n) {
            if (escaped)
                o--; /* a '^' that would escape the quote */
            *o++ = '"';
            memcpy(o, p, n);
            o += n;
            *o++ = '"';
            p += n;
            escaped = false;
            continue;
        }
        if (*p == '"' && !escaped)
            quoted = !quoted;
        escaped = *p == '^' && !quoted && !escaped;
        *o++ = *p++;
    }
    if (out)
        *o = '\0';
    return out;
}

char *madrip_app_after_command_line(const char *command,
                                    char *const *environment, madrip_error *err)
{
    if (!command) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
#ifdef _WIN32
    char *line = app_after_cmd_line(command, environment);
#else
    (void)environment;
    char *line = app_strdup(command);
#endif
    if (!line)
        app_fail_memory(err);
    else
        app_clear_error(err);
    return line;
}

/* --------------------------------------------------------------------- */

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

/* A server's or the disc's text. */
static void env_text(struct env *e, const char *name, const char *value)
{
    env_add(e, name, value);
#ifdef _WIN32
    if (!e->failed)
        app_after_cmd_text(e->v[e->n - 1] + strlen(name) + 1);
#endif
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

char **madrip_app_after_environment(const madrip_rip *rip, madrip_error *err)
{
    const madrip_rip_summary *sum = madrip_rip_summary_get(rip);
    if (!sum) {
        app_fail_arguments(err, __func__);
        return NULL;
    }
    struct env e = {NULL, 0, 0, false};
    env_int(&e, "MADRIP_EXIT", sum->ok ? 0 : 3);

    const char *log = sum->log_path ? sum->log_path : "";
    char *dir = sum->log_path ? dir_of(sum->log_path) : app_strdup("");
    e.failed |= !dir;
    env_add(&e, "MADRIP_DIR", dir);
    free(dir);
    env_add(&e, "MADRIP_LOG", log);
    /* The cue sheet: beside the log, named as it. */
    char *cue = NULL;
    size_t len = strlen(log);
    if (sum->cue_sheet && len > 4 && strcmp(log + len - 4, ".log") == 0 &&
        (cue = app_strdup(log)))
        memcpy(cue + len - 4, ".cue", 4);
    env_add(&e, "MADRIP_CUE", cue ? cue : "");
    free(cue);

    /* Every track's files, one a line. */
    size_t size = 1;
    int count = sum->tracks + sum->data_tracks;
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

    env_int(&e, "MADRIP_TRACKS", sum->tracks);
    env_int(&e, "MADRIP_VERIFIED", sum->verified);
    env_int(&e, "MADRIP_UNVERIFIED", sum->unverified);
    env_int(&e, "MADRIP_CONTRADICTED", sum->contradicted);

    const madrip_toc *toc = madrip_rip_toc(rip);
    madrip_disc_ids *ids = toc ? madrip_disc_ids_compute(toc, NULL) : NULL;
    env_text(&e, "MADRIP_DISCID", ids ? ids->musicbrainz : "");
    madrip_free(ids);
    const madrip_release *rel = madrip_rip_chosen(rip);
    const madrip_tags *tags = rel ? madrip_release_album_tags(rel) : NULL;
    env_text(&e, "MADRIP_RELEASE",
             madrip_tags_get(tags, "MUSICBRAINZ_ALBUMID"));
    const char *artist = madrip_tags_get(tags, "ALBUMARTIST");
    env_text(&e, "MADRIP_ARTIST",
             artist ? artist : madrip_tags_get(tags, "ARTIST"));
    env_text(&e, "MADRIP_ALBUM", madrip_tags_get(tags, "ALBUM"));
    madrip_drive *drive = madrip_rip_drive(rip);
    env_add(&e, "MADRIP_DEVICE", drive ? madrip_drive_device(drive) : "");

    if (e.failed) {
        madrip_app_after_environment_free(e.v);
        app_fail_memory(err);
        return NULL;
    }
    app_clear_error(err);
    return e.v;
}

void madrip_app_after_environment_free(char **environment)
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

/* Whether "NAME=..." @entry's name is one of @over's, in UTF-8. */
/* What Windows says of @error, in UTF-8, in @buf; its number if it says
 * nothing. */
static const char *windows_error(DWORD error, char *buf, size_t size)
{
    wchar_t text[256];
    DWORD n = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM |
                                 FORMAT_MESSAGE_IGNORE_INSERTS,
                             NULL, error, 0, text, 256, NULL);
    while (n && (text[n - 1] == L'\r' || text[n - 1] == L'\n' ||
                 text[n - 1] == L'.'))
        text[--n] = L'\0';
    if (!n ||
        !WideCharToMultiByte(CP_UTF8, 0, text, -1, buf, (int)size, NULL, NULL))
        snprintf(buf, size, "%lu", (unsigned long)error);
    return buf;
}

static bool overridden_wide(const wchar_t *entry, char *const *over)
{
    int len = WideCharToMultiByte(CP_UTF8, 0, entry, -1, NULL, 0, NULL, NULL);
    char *u = len > 0 ? malloc((size_t)len) : NULL;
    bool r =
        u &&
        WideCharToMultiByte(CP_UTF8, 0, entry, -1, u, len, NULL, NULL) == len &&
        overridden(u, over);
    free(u);
    return r;
}

madrip_status madrip_app_after_run(const char *command,
                                   char *const *environment, int *exit_status,
                                   madrip_error *err)
{
    if (exit_status)
        *exit_status = -1;
    if (!command || !*command) {
        return app_fail_arguments(err, __func__);
    }
    /* The environment block: the process's (as Windows has it, whatever
     * the C runtime has made of it), less what @environment sets, then
     * @environment; "NAME=VALUE" strings, ending in an empty one. */
    wchar_t *own = GetEnvironmentStringsW();
    size_t size = 1;
    for (const wchar_t *e = own; e && *e; e += wcslen(e) + 1)
        size += wcslen(e) + 1;
    wchar_t **add = NULL;
    size_t count = 0;
    while (environment && environment[count])
        count++;
    bool ok = (add = calloc(count + 1, sizeof(*add))) != NULL;
    for (size_t i = 0; ok && i < count; i++)
        if ((ok = (add[i] = wide(environment[i])) != NULL))
            size += wcslen(add[i]) + 1;
    wchar_t *block = ok ? malloc(size * sizeof(*block)) : NULL;
    size_t at = 0;
    if (block) {
        for (const wchar_t *e = own; e && *e; e += wcslen(e) + 1) {
            /* The per-drive "=C:" entries have no name: kept. */
            if (*e != L'=' && overridden_wide(e, environment))
                continue;
            size_t n = wcslen(e) + 1;
            memcpy(block + at, e, n * sizeof(*block));
            at += n;
        }
        for (size_t i = 0; i < count; i++) {
            size_t n = wcslen(add[i]) + 1;
            memcpy(block + at, add[i], n * sizeof(*block));
            at += n;
        }
        block[at] = L'\0';
    }
    if (own)
        FreeEnvironmentStringsW(own);
    for (size_t i = 0; add && i < count; i++)
        free(add[i]);
    free(add);

    /* cmd /d /s /c "COMMAND": with /s the outer quotes are taken off and
     * the rest is the command, as typed. */
    wchar_t shell[MAX_PATH];
    DWORD got = GetEnvironmentVariableW(L"COMSPEC", shell, MAX_PATH);
    if (!got || got >= MAX_PATH)
        wcscpy(shell, L"cmd.exe");
    char *safe = app_after_cmd_line(command, environment);
    size_t len = safe ? strlen(safe) + 3 : 0;
    char *quoted = safe ? malloc(len) : NULL;
    if (quoted)
        snprintf(quoted, len, "\"%s\"", safe);
    free(safe);
    wchar_t *cmd = quoted ? wide(quoted) : NULL;
    free(quoted);
    wchar_t *line = NULL;
    if (cmd) {
        size_t n = wcslen(shell) + wcslen(cmd) + 16;
        if ((line = malloc(n * sizeof(*line))))
            swprintf(line, n, L"\"%ls\" /d /s /c %ls", shell, cmd);
    }
    free(cmd);
    if (!block || !line) {
        free(block);
        free(line);
        return app_fail_memory(err);
    }

    STARTUPINFOW si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    BOOL started =
        CreateProcessW(NULL, line, NULL, NULL, TRUE, CREATE_UNICODE_ENVIRONMENT,
                       block, NULL, &si, &pi);
    DWORD error = GetLastError();
    free(block);
    free(line);
    if (!started) {
        char why[256];
        return app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_AFTER_RUN,
                        N_("cannot run \"%s\" (%s)"), command,
                        windows_error(error, why, sizeof(why)));
    }
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (exit_status)
        *exit_status = (int)code;
    app_clear_error(err);
    return MADRIP_OK;
}

#else

madrip_status madrip_app_after_run(const char *command,
                                   char *const *environment, int *exit_status,
                                   madrip_error *err)
{
    if (exit_status)
        *exit_status = -1;
    if (!command || !*command) {
        return app_fail_arguments(err, __func__);
    }
    size_t have = 0, add = 0;
    while (environ && environ[have])
        have++;
    while (environment && environment[add])
        add++;
    char **env = calloc(have + add + 1, sizeof(*env));
    if (!env) {
        return app_fail_memory(err);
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
    posix_spawn_file_actions_t fa;
    int rc = line ? posix_spawn_file_actions_init(&fa) : ENOMEM;
    if (!rc) {
#ifdef MADRIP_HAVE_SPAWN_CLOSEFROM
        /* Of madrip's files, only the standard ones: not the drive, which
         * something it starts would keep from being opened. */
        rc = posix_spawn_file_actions_addclosefrom_np(&fa, 3);
#endif
        if (!rc)
            rc = posix_spawn(&pid, "/bin/sh", &fa, NULL, argv, env);
        posix_spawn_file_actions_destroy(&fa);
    }
    free(line);
    free(env);
    if (rc != 0) {
        return app_fail(err, app_errno_status(rc, MADRIP_ERR_UNSUPPORTED),
                        MADRIP_APP_E_AFTER_RUN, N_("cannot run \"%s\" (%s)"),
                        command, APP_STRERROR(rc));
    }
    int status;
    while (waitpid(pid, &status, 0) < 0)
        if (errno != EINTR) {
            return app_fail(err, MADRIP_ERR_UNSUPPORTED,
                            MADRIP_APP_E_AFTER_WAIT, N_("\"%s\" did not end"),
                            command);
        }
    if (!WIFEXITED(status) && !WIFSIGNALED(status))
        return app_fail(err, MADRIP_ERR_UNSUPPORTED, MADRIP_APP_E_AFTER_WAIT,
                        N_("\"%s\" did not end"), command);
    if (exit_status)
        *exit_status =
            WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
    app_clear_error(err);
    return MADRIP_OK;
}

#endif
