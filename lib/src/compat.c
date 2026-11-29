/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* fseeko, ftello, clock_gettime, nanosleep */
#endif

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"

#ifndef _WIN32
#include <time.h>
#endif

#ifdef _WIN32
static wchar_t *widen(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, NULL, 0);
    if (n <= 0)
        return NULL;
    wchar_t *w = malloc((size_t)n * sizeof(*w));
    if (w && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s, -1, w, n) <= 0) {
        free(w);
        w = NULL;
    }
    return w;
}

FILE *madrip_fopen(const char *path, const char *mode)
{
    wchar_t *wpath = widen(path), *wmode = widen(mode);
    FILE *f = wpath && wmode ? _wfopen(wpath, wmode) : NULL;
    free(wpath);
    free(wmode);
    return f;
}

int madrip_remove(const char *path)
{
    wchar_t *w = widen(path);
    int ret = w ? _wremove(w) : -1;
    free(w);
    return ret;
}

int madrip_rename(const char *from, const char *to)
{
    wchar_t *wf = widen(from), *wt = widen(to);
    int ret = wf && wt && MoveFileExW(wf, wt, MOVEFILE_REPLACE_EXISTING) ? 0 : -1;
    free(wf);
    free(wt);
    return ret;
}

int madrip_fseek64(FILE *f, int64_t offset, int whence)
{
    return _fseeki64(f, offset, whence);
}

int64_t madrip_ftell64(FILE *f)
{
    return _ftelli64(f);
}
#else
FILE *madrip_fopen(const char *path, const char *mode)
{
    return fopen(path, mode);
}

int madrip_remove(const char *path)
{
    return remove(path);
}

int madrip_rename(const char *from, const char *to)
{
    return rename(from, to);
}

int madrip_fseek64(FILE *f, int64_t offset, int whence)
{
    return fseeko(f, (off_t)offset, whence);
}

int64_t madrip_ftell64(FILE *f)
{
    return (int64_t)ftello(f);
}
#endif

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

static BOOL CALLBACK run_once(PINIT_ONCE once, PVOID fn, PVOID *ctx)
{
    (void)once;
    (void)ctx;
    ((void (*)(void))fn)();
    return TRUE;
}

void madrip_call_once(madrip_once *once, void (*fn)(void))
{
    /* A function pointer through a data pointer: fine on Windows. */
    InitOnceExecuteOnce(once, run_once, (PVOID)fn, NULL);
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
