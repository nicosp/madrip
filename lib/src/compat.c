/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* fseeko, ftello, clock_gettime, nanosleep */
#endif

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"

#ifdef _WIN32
#include <direct.h> /* _wmkdir */
#include <fcntl.h>
#include <io.h>     /* _chsize_s, _fileno */
#include <sys/stat.h>
#include <time.h>
#else
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h> /* ftruncate */
#include <sys/stat.h>
#include <time.h>
#endif

#include "internal.h"
#include <madrip/core.h>
#include <madrip/template.h>

#ifdef _WIN32
/* The errno for Windows' error @e, for those madrip tells apart. */
static int errno_of(DWORD e)
{
    switch (e) {
    case ERROR_SUCCESS:
        return 0;
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_INVALID_DRIVE:
    case ERROR_BAD_NETPATH:
    case ERROR_BAD_NET_NAME:
    case ERROR_DEV_NOT_EXIST:
        return ENOENT;
    case ERROR_ACCESS_DENIED:
    case ERROR_WRITE_PROTECT:
        return EACCES;
    case ERROR_DISK_FULL:
    case ERROR_HANDLE_DISK_FULL:
        return ENOSPC;
    default:
        return EIO;
    }
}

int madrip_system_error(void)
{
    return errno ? errno : errno_of(GetLastError());
}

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

FILE *madrip_fopen(const char *path, const char *mode)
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

FILE *madrip_fopen_beside(const char *path, char **tmp)
{
    size_t len = strlen(path) + 48;
    if (!(*tmp = malloc(len))) {
        errno = ENOMEM;
        return NULL;
    }
    int fd = -1;
    for (unsigned n = 0; n < 100 && fd < 0; n++) {
        snprintf(*tmp, len, "%s.%lu-%u.tmp", path,
                 (unsigned long)GetCurrentProcessId(), n);
        wchar_t *w = widen(*tmp);
        errno = EINVAL;
        if (w)
            fd = _wopen(w,
                        _O_RDWR | _O_CREAT | _O_EXCL | _O_BINARY | _O_NOINHERIT,
                        _S_IREAD | _S_IWRITE);
        int error = errno;
        free(w);
        errno = error;
        if (fd < 0 && error != EEXIST)
            break;
    }
    FILE *f = fd >= 0 ? _fdopen(fd, "w+b") : NULL;
    if (fd >= 0 && !f) {
        _close(fd);
        madrip_remove(*tmp);
    }
    return f;
}

int madrip_remove(const char *path)
{
    wchar_t *w = widen(path);
    int ret = w ? _wremove(w) : -1;
    free(w);
    return ret;
}

int madrip_rmdir(const char *path)
{
    wchar_t *w = widen(path);
    int ret = w ? _wrmdir(w) : -1;
    free(w);
    return ret;
}

int madrip_rename(const char *from, const char *to)
{
    wchar_t *wf = widen(from), *wt = widen(to);
    int ret =
        wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    int error = wf && wt ? errno_of(GetLastError()) : EINVAL;
    free(wf);
    free(wt);
    if (ret != 0)
        errno = error;
    return ret;
}

int madrip_fseek64(FILE *f, int64_t offset, int whence)
{
    return _fseeki64(f, offset, whence);
}

int madrip_dir_each(const char *dir, void (*fn)(void *, const char *),
                    void *opaque)
{
    size_t n = strlen(dir);
    char *pattern = malloc(n + 3);
    if (!pattern)
        return -1;
    memcpy(pattern, dir, n);
    memcpy(pattern + n, "\\*", 3);
    wchar_t *w = widen(pattern);
    free(pattern);
    WIN32_FIND_DATAW fd;
    HANDLE h = w ? FindFirstFileW(w, &fd) : INVALID_HANDLE_VALUE;
    free(w);
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    do {
        char name[MAX_PATH * 4];
        if (WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name,
                                (int)sizeof(name), NULL, NULL) > 0 &&
            strcmp(name, ".") != 0 && strcmp(name, "..") != 0)
            fn(opaque, name);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return 0;
}

bool madrip_file_age(const char *path, int64_t *seconds)
{
    wchar_t *w = widen(path);
    struct _stat64 st = {0};
    bool ok = w && _wstat64(w, &st) == 0;
    free(w);
    if (ok)
        *seconds = (int64_t)(time(NULL) - st.st_mtime);
    return ok;
}

int64_t madrip_ftell64(FILE *f)
{
    return _ftelli64(f);
}

int madrip_ftruncate64(FILE *f, int64_t size)
{
    if (fflush(f) != 0)
        return -1;
    errno_t e = _chsize_s(_fileno(f), size);
    if (e)
        errno = e;
    return e ? -1 : 0;
}

bool madrip_file_seekable(FILE *f)
{
    struct _stat64 st;
    return _fstat64(_fileno(f), &st) == 0 && (st.st_mode & _S_IFREG);
}
#else
int madrip_system_error(void)
{
    return errno;
}

FILE *madrip_fopen(const char *path, const char *mode)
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

FILE *madrip_fopen_beside(const char *path, char **tmp)
{
    size_t len = strlen(path) + 48;
    if (!(*tmp = malloc(len))) {
        errno = ENOMEM;
        return NULL;
    }
    int fd = -1;
    for (unsigned n = 0; n < 100 && fd < 0; n++) {
        snprintf(*tmp, len, "%s.%ld-%u.tmp", path, (long)getpid(), n);
        fd = open(*tmp, O_RDWR | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (fd < 0 && errno != EEXIST)
            break;
    }
    FILE *f = fd >= 0 ? fdopen(fd, "w+b") : NULL;
    if (fd >= 0 && !f) {
        close(fd);
        remove(*tmp);
    }
    return f;
}

int madrip_remove(const char *path)
{
    return remove(path);
}

int madrip_rmdir(const char *path)
{
    return rmdir(path);
}

int madrip_rename(const char *from, const char *to)
{
    return rename(from, to);
}

int madrip_fseek64(FILE *f, int64_t offset, int whence)
{
    return fseeko(f, (off_t)offset, whence);
}

int madrip_dir_each(const char *dir, void (*fn)(void *, const char *),
                    void *opaque)
{
    DIR *d = opendir(dir);
    if (!d)
        return -1;
    for (struct dirent *e; (e = readdir(d));)
        if (strcmp(e->d_name, ".") != 0 && strcmp(e->d_name, "..") != 0)
            fn(opaque, e->d_name);
    closedir(d);
    return 0;
}

bool madrip_file_age(const char *path, int64_t *seconds)
{
    struct stat st;
    if (stat(path, &st) != 0)
        return false;
    *seconds = (int64_t)(time(NULL) - st.st_mtime);
    return true;
}

int64_t madrip_ftell64(FILE *f)
{
    return (int64_t)ftello(f);
}

int madrip_ftruncate64(FILE *f, int64_t size)
{
    if (fflush(f) != 0)
        return -1;
    return ftruncate(fileno(f), (off_t)size);
}

bool madrip_file_seekable(FILE *f)
{
    struct stat st;
    return fstat(fileno(f), &st) == 0 && S_ISREG(st.st_mode);
}
#endif

int madrip_mkdir(const char *path)
{
#ifdef _WIN32
    wchar_t *w = widen(path);
    errno = EINVAL;
    int r = w ? _wmkdir(w) : -1;
    int error = errno;
    free(w);
    errno = error;
    return r == 0 || errno == EEXIST ? 0 : -1;
#else
    return mkdir(path, 0777) == 0 || errno == EEXIST ? 0 : -1;
#endif
}

madrip_status madrip_path_make_parents(const char *file, madrip_error *err)
{
    if (!file)
        return madrip_fail_arguments(err, __func__);
    char *p = madrip_strdup(file);
    if (!p)
        return madrip_fail_memory(err);
    /* Each directory on the way, but not a root or a drive ("C:\"). */
    for (char *c = p + 1; *c; c++) {
        if (*c != '/' && *c != '\\')
            continue;
        if (c[-1] == '/' || c[-1] == '\\' || c[-1] == ':')
            continue;
        char sep = *c;
        *c = '\0';
        int r = madrip_mkdir(p);
        if (r != 0) {
            /* The directory, @p cut at it; madrip_mkdir()'s errno. */
            madrip_status st =
                madrip_fail_file(err, MADRIP_ERR_WRITE, MADRIP_E_FILE_CREATE,
                                 N_("%s: cannot create"), p);
            free(p);
            return st;
        }
        *c = sep;
    }
    free(p);
    madrip_clear_error(err);
    return MADRIP_OK;
}

void madrip_samples_to_le(const int16_t *samples, size_t count,
                          unsigned char *out)
{
    for (size_t i = 0; i < count; i++) {
        uint16_t v = (uint16_t)samples[i];
        out[2 * i] = (unsigned char)(v & 0xFF);
        out[2 * i + 1] = (unsigned char)(v >> 8);
    }
}

bool madrip_parse_bool(const char *value, bool *out)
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

bool madrip_parse_int(const char *value, long min, long max, long *out)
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
void madrip_mutex_init(madrip_mutex *m)
{
    InitializeSRWLock(m);
}

void madrip_mutex_destroy(madrip_mutex *m)
{
    (void)m; /* SRW locks hold nothing to free */
}

void madrip_mutex_lock(madrip_mutex *m)
{
    AcquireSRWLockExclusive(m);
}

void madrip_mutex_unlock(madrip_mutex *m)
{
    ReleaseSRWLockExclusive(m);
}

/* The function to call, in a structure: ISO C converts no function
 * pointer to a data pointer, which InitOnceExecuteOnce() passes. */
struct once_call {
    void (*fn)(void);
};

static BOOL CALLBACK run_once(PINIT_ONCE once, PVOID call, PVOID *ctx)
{
    (void)once;
    (void)ctx;
    ((struct once_call *)call)->fn();
    return TRUE;
}

void madrip_call_once(madrip_once *once, void (*fn)(void))
{
    struct once_call call = {fn}; /* InitOnceExecuteOnce() returns after */
    InitOnceExecuteOnce(once, run_once, &call, NULL);
}

int64_t madrip_monotonic_ms(void)
{
    return (int64_t)GetTickCount64();
}

void madrip_sleep_ms(int64_t ms)
{
    if (ms > 0)
        Sleep((DWORD)ms);
}
#else
void madrip_mutex_init(madrip_mutex *m)
{
    pthread_mutex_init(m, NULL);
}

void madrip_mutex_destroy(madrip_mutex *m)
{
    pthread_mutex_destroy(m);
}

void madrip_mutex_lock(madrip_mutex *m)
{
    pthread_mutex_lock(m);
}

void madrip_mutex_unlock(madrip_mutex *m)
{
    pthread_mutex_unlock(m);
}

void madrip_call_once(madrip_once *once, void (*fn)(void))
{
    pthread_once(once, fn);
}

int64_t madrip_monotonic_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

void madrip_sleep_ms(int64_t ms)
{
    struct timespec ts = {(time_t)(ms / 1000), (long)(ms % 1000) * 1000000};
    while (ms > 0 && nanosleep(&ts, &ts) != 0 && errno == EINTR)
        ;
}
#endif

const char *madrip_strerror(int error, char *buf, size_t size)
{
#ifdef _WIN32
    if (strerror_s(buf, size, error) != 0)
#else
    /* POSIX's, which returns an int: _GNU_SOURCE is not defined here. */
    if (strerror_r(error, buf, size) != 0)
#endif
        snprintf(buf, size, "error %d", error);
    return buf;
}

bool madrip_gmtime(time_t t, struct tm *out)
{
#ifdef _WIN32
    return gmtime_s(out, &t) == 0;
#else
    return gmtime_r(&t, out) != NULL;
#endif
}

void madrip_fixed(char *out, size_t size, double v, int decimals, bool plus)
{
    if (decimals < 0)
        decimals = 0;
    if (decimals > 9)
        decimals = 9;
    unsigned long long scale = 1;
    for (int i = 0; i < decimals; i++)
        scale *= 10;
    /* Rounded by hand: the tools built from this file link no libm. */
    double r = (v < 0 ? -v : v) * (double)scale + 0.5;
    if (!(r < 1e18)) { /* too large, infinite or not a number */
        snprintf(out, size, "%s", v < 0 ? "-inf" : "inf");
        return;
    }
    unsigned long long n = (unsigned long long)r;
    const char *sign = v < 0 && n ? "-" : plus ? "+" : "";
    if (decimals > 0)
        snprintf(out, size, "%s%llu.%0*llu", sign, n / scale, decimals,
                 n % scale);
    else
        snprintf(out, size, "%s%llu", sign, n);
}

double madrip_parse_fixed(const char *s, const char **end)
{
    const char *p = s;
    bool negative = *p == '-';
    if (*p == '-' || *p == '+')
        p++;
    double v = 0;
    bool digits = false;
    for (; *p >= '0' && *p <= '9'; p++, digits = true)
        v = v * 10 + (*p - '0');
    if (*p == '.') {
        double place = 0.1;
        for (p++; *p >= '0' && *p <= '9'; p++, digits = true, place /= 10)
            v += (*p - '0') * place;
    }
    if (end)
        *end = digits ? p : s;
    return digits ? (negative ? -v : v) : 0;
}
