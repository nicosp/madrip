/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Where the translations are (madrip_translations_dir()): on Windows and
 * macOS, share/locale beside the module libmadrip is in, made here beside
 * this program before the first call (in a static build, the module); on
 * the rest, the install's locale directory.
 *
 *   test_translations LOCALEDIR
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h> /* _mkdir */
#define make_dir(path) _mkdir(path)
#else
#include <sys/stat.h>
#define make_dir(path) mkdir((path), 0755)
#endif

#include <madrip/madrip.h>

static int failures;

#define CHECK(cond)                                                            \
    do {                                                                       \
        if (!(cond)) {                                                         \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            failures++;                                                        \
        }                                                                      \
    } while (0)

#if defined(_WIN32) || defined(__APPLE__)
static bool ends_with(const char *s, const char *end)
{
    size_t n = strlen(s), m = strlen(end);
    return n >= m && strcmp(s + n - m, end) == 0;
}
#endif

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_translations LOCALEDIR\n");
        return 2;
    }
#if defined(_WIN32) || defined(__APPLE__)
    /* share/locale beside this program, which a static build's libmadrip
     * is in. */
    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", argv[0]);
    char *slash = strrchr(dir, '/');
#ifdef _WIN32
    char *back = strrchr(dir, '\\');
    if (!slash || (back && back > slash))
        slash = back;
#endif
    CHECK(slash != NULL);
    if (slash) {
        snprintf(slash, sizeof(dir) - (size_t)(slash - dir), "/share");
        make_dir(dir);
        snprintf(slash, sizeof(dir) - (size_t)(slash - dir), "/share/locale");
        make_dir(dir);
    }
#endif

    const char *found = madrip_translations_dir();
    printf("translations: %s\n", found);
    CHECK(found && found[0]);
    CHECK(madrip_translations_dir() == found); /* the same, once found */
#if defined(_WIN32)
    /* This program's, or a shared libmadrip's elsewhere: the install's
     * then, as it has none beside it. */
    CHECK(ends_with(found, "\\share\\locale") || strcmp(found, argv[1]) == 0);
#elif defined(__APPLE__)
    CHECK(ends_with(found, "/share/locale"));
#else
    CHECK(strcmp(found, argv[1]) == 0);
#endif
    return failures ? 1 : 0;
}
