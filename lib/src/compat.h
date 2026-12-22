/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What differs between Windows and POSIX, in one place.
 */

#ifndef MADRIP_COMPAT_H
#define MADRIP_COMPAT_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

/* Options. */
bool madrip_parse_bool(const char *value, bool *out);
bool madrip_parse_int(const char *value, long min, long max, long *out);

/* Files, with UTF-8 names on Windows too.  What fails sets errno, from
 * GetLastError() where Windows' call is not the C library's. */
FILE *madrip_fopen(const char *path, const char *mode);
/* A new file beside @path, to take its place (madrip_rename()), read and
 * written: made by this call, never one, or a link, that is there already.
 * *@tmp is its name (malloc'd; NULL out of memory).  NULL if it cannot be. */
FILE *madrip_fopen_beside(const char *path, char **tmp);
int madrip_remove(const char *path);
/* Rename @from to @to, replacing @to. */
int madrip_rename(const char *from, const char *to);
/* Make the directory @path; 0 if it is there already. */
int madrip_mkdir(const char *path);
/* Remove the empty directory @path. */
int madrip_rmdir(const char *path);
/* Call @fn with each name in the directory @dir ("." and ".." left out);
 * -1 if it cannot be listed. */
int madrip_dir_each(const char *dir, void (*fn)(void *opaque, const char *name),
                    void *opaque);
/* errno after a call that failed, or on Windows, if it is 0, what
 * GetLastError() says, as an errno: for libraries that use either. */
int madrip_system_error(void);
/* Seconds since @path was last changed; false if it cannot be told. */
bool madrip_file_age(const char *path, int64_t *seconds);
int madrip_fseek64(FILE *f, int64_t offset, int whence);
int64_t madrip_ftell64(FILE *f);
/* Cut or extend the file @f is open on to @size bytes, after flushing
 * it; 0 on success. */
int madrip_ftruncate64(FILE *f, int64_t size);
/* Whether @f is open on a regular file, which can be gone back in: not a
 * pipe or a terminal (on Windows, seeking in a pipe does not fail). */
bool madrip_file_seekable(FILE *f);

/* A letter's case, A to Z and a to z alone: ctype's toupper() and
 * tolower() follow LC_CTYPE, which a program may have set, and where it
 * is Turkish, toupper('i') is not 'I'.  Names, keys and keywords here are
 * ASCII. */
static inline int madrip_ascii_toupper(int c)
{
    return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c;
}
static inline int madrip_ascii_tolower(int c)
{
    return c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

/* @v with @decimals digits after a '.', whatever the process's locale
 * (whose LC_NUMERIC printf's %f follows, and a program may have set: Qt
 * does), for what is written to files: tags and logs.  "+" before a
 * positive one if @plus. */
void madrip_fixed(char *out, size_t size, double v, int decimals, bool plus);
/* A number written so, "-6.20" (an optional sign, digits, a '.' and
 * digits), whatever the locale; *@end after it, at @s if there is none. */
double madrip_parse_fixed(const char *s, const char **end);

/* Samples to little-endian bytes, for formats that store them so. */
void madrip_samples_to_le(const int16_t *samples, size_t count,
                          unsigned char *out);

/* Mutexes and run-once, statically initialised: MADRIP_MUTEX_INIT and
 * MADRIP_ONCE_INIT. */
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
typedef SRWLOCK madrip_mutex;
#define MADRIP_MUTEX_INIT SRWLOCK_INIT
typedef INIT_ONCE madrip_once;
#define MADRIP_ONCE_INIT INIT_ONCE_STATIC_INIT
#else
#include <pthread.h>
typedef pthread_mutex_t madrip_mutex;
#define MADRIP_MUTEX_INIT PTHREAD_MUTEX_INITIALIZER
typedef pthread_once_t madrip_once;
#define MADRIP_ONCE_INIT PTHREAD_ONCE_INIT
#endif

/* For a mutex that cannot be statically initialised (in an array). */
void madrip_mutex_init(madrip_mutex *m);
void madrip_mutex_destroy(madrip_mutex *m);
void madrip_mutex_lock(madrip_mutex *m);
void madrip_mutex_unlock(madrip_mutex *m);
void madrip_call_once(madrip_once *once, void (*fn)(void));

/* C11's _Thread_local, which MSVC spells its own way. */
#if defined(_MSC_VER)
#define MADRIP_THREAD_LOCAL __declspec(thread)
#else
#define MADRIP_THREAD_LOCAL _Thread_local
#endif

/* Milliseconds from an arbitrary start, never going back. */
int64_t madrip_monotonic_ms(void);

/* strerror(), thread-safe: @error's text in @buf, which it returns. */
const char *madrip_strerror(int error, char *buf, size_t size);
/* gmtime(), thread-safe: @t in UTC in *@out; false if it cannot be. */
bool madrip_gmtime(time_t t, struct tm *out);
/* madrip_strerror() into a buffer that lasts to the end of the enclosing
 * block: for an error's message, as strerror() was. */
#define MADRIP_STRERROR(error) madrip_strerror((error), (char[128]){0}, 128)
void madrip_sleep_ms(int64_t ms);

/* A flag one thread sets and another reads: madrip_rip_cancel()'s. */
#if defined(_MSC_VER) && !defined(__clang__)
#include <intrin.h>
static inline void madrip_flag_set(volatile long *flag)
{
    _InterlockedExchange(flag, 1);
}
static inline bool madrip_flag_get(volatile long *flag)
{
    return _InterlockedCompareExchange(flag, 0, 0) != 0;
}
#else
static inline void madrip_flag_set(volatile long *flag)
{
    __atomic_store_n(flag, 1, __ATOMIC_SEQ_CST);
}
static inline bool madrip_flag_get(volatile long *flag)
{
    return __atomic_load_n(flag, __ATOMIC_SEQ_CST) != 0;
}
#endif

#endif
