/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Without libFuzzer: each file given, or each file in each directory
 * given, to the fuzz target, once.  Built so in every build, it runs the
 * targets over their corpus as tests (and under the sanitizers in CI's).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#ifndef S_ISDIR /* MSVC's sys/stat.h has the bits, not the macro */
#define S_ISDIR(m) (((m) & _S_IFMT) == _S_IFDIR)
#endif
#else
#include <dirent.h>
#endif

#include "fuzz.h"

static int run_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "%s: cannot open\n", path);
        return 1;
    }
    size_t size = 0, room = 65536;
    uint8_t *data = malloc(room);
    size_t n;
    while (data && (n = fread(data + size, 1, room - size, f)) > 0) {
        size += n;
        if (size == room) {
            uint8_t *grown = realloc(data, room *= 2);
            if (!grown) {
                free(data);
                data = NULL;
            }
            data = grown;
        }
    }
    fclose(f);
    if (!data)
        return 1;
    LLVMFuzzerTestOneInput(data, size);
    free(data);
    return 0;
}

int main(int argc, char **argv)
{
    int failed = 0, files = 0;
    for (int i = 1; i < argc; i++) {
        struct stat st;
        if (stat(argv[i], &st) != 0) {
            fprintf(stderr, "%s: not there\n", argv[i]);
            failed = 1;
            continue;
        }
        if (!S_ISDIR(st.st_mode)) {
            failed |= run_file(argv[i]);
            files++;
            continue;
        }
        /* The directory's files (the corpus: ASCII names). */
#ifdef _WIN32
        char pattern[MAX_PATH];
        snprintf(pattern, sizeof(pattern), "%s\\*", argv[i]);
        WIN32_FIND_DATAA fd;
        HANDLE h = FindFirstFileA(pattern, &fd);
        for (BOOL more = h != INVALID_HANDLE_VALUE; more;
             more = FindNextFileA(h, &fd)) {
            const char *name = fd.cFileName;
#else
        DIR *d = opendir(argv[i]);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            const char *name = e->d_name;
#endif
            if (name[0] == '.')
                continue;
            size_t len = strlen(argv[i]) + strlen(name) + 2;
            char *path = malloc(len);
            if (!path)
                return 1;
            snprintf(path, len, "%s/%s", argv[i], name);
            failed |= run_file(path);
            files++;
            free(path);
        }
#ifdef _WIN32
        if (h != INVALID_HANDLE_VALUE)
            FindClose(h);
#else
        if (d)
            closedir(d);
#endif
    }
    printf("%d inputs\n", files);
    return failed || !files;
}
