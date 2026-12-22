/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* POSIX's strerror_r() */
#endif

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "app_internal.h"
#include <madrip/core.h>
#include <madrip-app/app.h>

void madrip_app_free(void *ptr)
{
    free(ptr);
}

void app_clear_error(madrip_error *err)
{
    if (err) {
        err->status = MADRIP_OK;
        err->code = MADRIP_CODE_NONE;
        err->message[0] = '\0';
    }
}

madrip_status app_error_forward(madrip_error *err, const madrip_error *from)
{
    if (err && err != from)
        *err = *from;
    return from->status;
}

madrip_status app_errno_status(int error, madrip_status otherwise)
{
    switch (error) {
    case ENOENT:
    case ENOTDIR:
        return MADRIP_ERR_NOT_FOUND;
    case EACCES:
    case EPERM:
#ifdef EROFS
    case EROFS:
#endif
        return MADRIP_ERR_PERMISSION;
    default:
        return otherwise;
    }
}

char *app_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *c = malloc(n);
    if (c)
        memcpy(c, s, n);
    return c;
}

bool app_parse_bool(const char *value, bool *out)
{
    static const char *const yes[] = {"1", "true", "yes", "on"};
    static const char *const no[] = {"0", "false", "no", "off"};
    for (size_t i = 0; i < 4; i++) {
        if (strcmp(value, yes[i]) == 0) {
            *out = true;
            return true;
        }
        if (strcmp(value, no[i]) == 0) {
            *out = false;
            return true;
        }
    }
    return false;
}

bool app_parse_int(const char *value, long min, long max, long *out)
{
    char *end;
    errno = 0;
    long n = strtol(value, &end, 10);
    if (!*value || *end || errno || n < min || n > max)
        return false;
    *out = n;
    return true;
}

#ifdef _WIN32
static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = malloc((size_t)n * sizeof(*w));
    if (w &&
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) <= 0) {
        free(w);
        w = NULL;
    }
    return w;
}

FILE *app_fopen(const char *path, const char *mode)
{
    /* "N": not for a program started meanwhile. */
    char m[8];
    snprintf(m, sizeof(m), "%sN", mode);
    wchar_t *wpath = widen(path), *wmode = widen(m);
    errno = EINVAL; /* not UTF-8, unless _wfopen() says otherwise */
    FILE *f = wpath && wmode ? _wfopen(wpath, wmode) : NULL;
    int error = errno;
    free(wpath);
    free(wmode);
    errno = error;
    return f;
}

int app_remove(const char *path)
{
    wchar_t *w = widen(path);
    int ret = w ? _wremove(w) : -1;
    free(w);
    return ret;
}

int app_rename(const char *from, const char *to)
{
    wchar_t *wf = widen(from), *wt = widen(to);
    int ret =
        wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    free(wf);
    free(wt);
    return ret;
}

char *app_link_target(const char *path)
{
    return app_strdup(path);
}

FILE *app_replace_begin(const char *path, char **tmp)
{
    static volatile LONG counter;
    size_t len = strlen(path) + 48;
    if (!(*tmp = malloc(len))) {
        errno = ENOMEM;
        return NULL;
    }
    int fd = -1;
    for (int tries = 0; tries < 100 && fd < 0; tries++) {
        snprintf(*tmp, len, "%s.%lu-%ld.tmp", path,
                 (unsigned long)GetCurrentProcessId(),
                 InterlockedIncrement(&counter));
        wchar_t *w = widen(*tmp);
        errno = EINVAL;
        if (w)
            fd = _wopen(
                w, _O_WRONLY | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                _S_IREAD | _S_IWRITE);
        int error = errno;
        free(w);
        errno = error;
        if (fd < 0 && error != EEXIST)
            break;
    }
    FILE *f = fd >= 0 ? _fdopen(fd, "wb") : NULL;
    if (fd >= 0 && !f) {
        _close(fd);
        app_remove(*tmp);
    }
    return f;
}

bool app_replace_end(FILE *f, bool good, const char *tmp, const char *path)
{
    bool ok = good && fflush(f) == 0 && _commit(_fileno(f)) == 0;
    ok = fclose(f) == 0 && ok;
    if (ok && app_rename(tmp, path) == 0)
        return true;
    app_remove(tmp);
    return false;
}
#else
char *app_link_target(const char *path)
{
    char *at = app_strdup(path);
    struct stat st;
    /* As many links as the system follows, more or less. */
    for (int i = 0; at && lstat(at, &st) == 0 && S_ISLNK(st.st_mode); i++) {
        char to[4096];
        ssize_t n = i < 40 ? readlink(at, to, sizeof(to)) : -1;
        if (n <= 0 || (size_t)n >= sizeof(to)) {
            free(at);
            errno = n < 0 && i < 40 ? errno : ELOOP;
            return NULL;
        }
        /* Relative: to the directory the link is in. */
        const char *slash = strrchr(at, '/');
        size_t dir = slash && to[0] != '/' ? (size_t)(slash - at) + 1 : 0;
        char *next = malloc(dir + (size_t)n + 1);
        if (next) {
            memcpy(next, at, dir);
            memcpy(next + dir, to, (size_t)n);
            next[dir + (size_t)n] = '\0';
        }
        free(at);
        at = next;
    }
    if (!at)
        errno = ENOMEM;
    return at;
}

/* The new file @fd as private as the one it takes the place of. */
static bool as_before(int fd, const struct stat *old)
{
    struct stat now;
    mode_t mode = old->st_mode & 0777;
    if (fstat(fd, &now) != 0)
        return false;
    if (now.st_gid != old->st_gid && fchown(fd, (uid_t)-1, old->st_gid) != 0)
        mode &= (mode_t)~070; /* another group's: not given what that had */
    /* root's, for a user's file; no one else can give a file away. */
    if (now.st_uid != old->st_uid && fchown(fd, old->st_uid, (gid_t)-1) != 0)
        errno = 0;
    return fchmod(fd, mode) == 0;
}

FILE *app_replace_begin(const char *path, char **tmp)
{
    struct stat old;
    bool there = stat(path, &old) == 0 && S_ISREG(old.st_mode);
    size_t len = strlen(path) + 48;
    if (!(*tmp = malloc(len))) {
        errno = ENOMEM;
        return NULL;
    }
    int fd = -1;
    for (unsigned n = 0; n < 100 && fd < 0; n++) {
        snprintf(*tmp, len, "%s.%ld-%u.tmp", path, (long)getpid(), n);
        fd = open(*tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC,
                  there ? 0600 : 0666);
        if (fd < 0 && errno != EEXIST)
            break;
    }
    FILE *f = NULL;
    if (fd >= 0 && (!there || as_before(fd, &old)))
        f = fdopen(fd, "wb");
    if (fd >= 0 && !f) {
        int error = errno;
        close(fd);
        remove(*tmp);
        errno = error;
    }
    return f;
}

bool app_replace_end(FILE *f, bool good, const char *tmp, const char *path)
{
    bool ok = good && fflush(f) == 0;
    /* Some file systems have no fsync(): what they say is not a failure to
     * write. */
    if (ok && fsync(fileno(f)) != 0 && errno != EINVAL && errno != ENOTSUP)
        ok = false;
    ok = fclose(f) == 0 && ok;
    if (ok && rename(tmp, path) == 0)
        return true;
    remove(tmp);
    return false;
}

FILE *app_fopen(const char *path, const char *mode)
{
    /* Not for a program started from any thread meanwhile. */
    char m[8];
#if defined(__linux__) || defined(__FreeBSD__) || defined(__NetBSD__) ||       \
    defined(__OpenBSD__)
    snprintf(m, sizeof(m), "%se", mode); /* O_CLOEXEC */
#else
    snprintf(m, sizeof(m), "%s", mode);
#endif
    FILE *f = fopen(path, m);
    if (f)
        fcntl(fileno(f), F_SETFD, FD_CLOEXEC);
    return f;
}

int app_remove(const char *path)
{
    return remove(path);
}

int app_rename(const char *from, const char *to)
{
    return rename(from, to);
}
#endif

const char *app_strerror(int error, char *buf, size_t size)
{
#ifdef _WIN32
    if (strerror_s(buf, size, error) != 0)
#else
    if (strerror_r(error, buf, size) != 0)
#endif
        snprintf(buf, size, "error %d", error);
    return buf;
}
