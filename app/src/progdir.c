/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The directory of the running program, each system's own way.  A file
 * of its own: the BSDs' sysctl and macOS's dyld need their systems' full
 * headers, which a POSIX feature macro would hide.
 */

#if defined(__linux__) || defined(__CYGWIN__) || defined(__GNU__)
#define _POSIX_C_SOURCE 200809L /* readlink */
#endif

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "app_internal.h"

#include <madrip/core.h>
#include <madrip-app/config.h>

#if defined(_WIN32)
/* windows.h, from app_internal.h */
#elif defined(__APPLE__)
#include <limits.h>
#include <mach-o/dyld.h>
#elif defined(__FreeBSD__) || defined(__DragonFly__) || defined(__NetBSD__)
#include <sys/types.h>
#include <sys/sysctl.h>
#else
#include <unistd.h>
#endif

/* The executable's path (malloc'd), or NULL. */
static char *program_path(void)
{
#if defined(_WIN32)
    DWORD size = MAX_PATH;
    for (int tries = 0; tries < 8; tries++, size *= 2) {
        wchar_t *w = malloc(size * sizeof(*w));
        if (!w)
            return NULL;
        DWORD n = GetModuleFileNameW(NULL, w, size);
        if (n == 0) {
            free(w);
            return NULL;
        }
        if (n < size) {
            int len = WideCharToMultiByte(CP_UTF8, 0, w, (int)n + 1, NULL, 0,
                                          NULL, NULL);
            char *s = len > 0 ? malloc((size_t)len) : NULL;
            if (s && WideCharToMultiByte(CP_UTF8, 0, w, (int)n + 1, s, len,
                                         NULL, NULL) != len) {
                free(s);
                s = NULL;
            }
            free(w);
            return s;
        }
        free(w); /* cut short: again, with more room */
    }
    return NULL;
#elif defined(__APPLE__)
    uint32_t size = 0;
    _NSGetExecutablePath(NULL, &size);
    char *raw = malloc(size ? size : 1);
    if (!raw || _NSGetExecutablePath(raw, &size) != 0) {
        free(raw);
        return NULL;
    }
    char *real = realpath(raw, NULL); /* links and ".." resolved */
    free(raw);
    return real;
#elif defined(__FreeBSD__) || defined(__DragonFly__) || defined(__NetBSD__)
#if defined(__NetBSD__)
    int mib[] = {CTL_KERN, KERN_PROC_ARGS, -1, KERN_PROC_PATHNAME};
#else
    int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
#endif
    size_t size = 0;
    if (sysctl(mib, 4, NULL, &size, NULL, 0) != 0 || size == 0)
        return NULL;
    char *s = malloc(size);
    if (s && sysctl(mib, 4, s, &size, NULL, 0) != 0) {
        free(s);
        s = NULL;
    }
    return s;
#elif defined(__linux__) || defined(__CYGWIN__) || defined(__GNU__)
    for (size_t size = 256; size <= 65536; size *= 2) {
        char *s = malloc(size);
        if (!s)
            return NULL;
        ssize_t n = readlink("/proc/self/exe", s, size);
        if (n < 0) {
            free(s);
            return NULL;
        }
        if ((size_t)n < size) {
            s[n] = '\0';
            return s;
        }
        free(s); /* cut short: again, with more room */
    }
    return NULL;
#else
    return NULL;
#endif
}

madrip_status madrip_app_program_dir(char **dir, madrip_error *err)
{
    if (!dir)
        return app_error(err, MADRIP_ERR_INVALID_ARGUMENT,
                                "nowhere to put the directory");
    *dir = NULL;
    char *path = program_path();
    if (!path)
        return app_error(err, MADRIP_ERR_UNSUPPORTED,
                                "this system does not say where the "
                                "program is");
    char *slash = strrchr(path, '/');
#ifdef _WIN32
    char *back = strrchr(path, '\\');
    if (!slash || (back && back > slash))
        slash = back;
#endif
    if (!slash) {
        free(path);
        return app_error(err, MADRIP_ERR_UNSUPPORTED,
                                "the program's path has no directory");
    }
    /* "/madrip" is in "/". */
    slash[slash == path ? 1 : 0] = '\0';
    *dir = path;
    app_clear_error(err);
    return MADRIP_OK;
}
