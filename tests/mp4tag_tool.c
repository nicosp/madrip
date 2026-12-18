/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * lib/src/mp4tags.c alone, for test_mp4tags.py: on every system, though
 * only macOS writes ALAC.
 *   mp4tag_tool FILE [--cover IMAGE] [--tags TAGS] KEY=VALUE...
 * gives FILE those tags (a key given twice, two values), and TAGS's, a
 * UTF-8 file of KEY=VALUE lines (Windows' command line is not UTF-8), and
 * IMAGE, a JPEG or PNG, as its cover.
 *   mp4tag_tool FILE --copy-from OTHER
 * gives FILE OTHER's tags, as they are (madrip repair's).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "compat.h"
#include "mp4tags.h"

static unsigned char *read_all(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *d = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *size = (size_t)n;
    return d;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: mp4tag_tool FILE [--cover IMAGE] "
                        "KEY=VALUE...\n");
        return 2;
    }
    if (argc == 4 && strcmp(argv[2], "--copy-from") == 0) {
        FILE *from = madrip_fopen(argv[3], "rb");
        FILE *to = madrip_fopen(argv[1], "r+b");
        madrip_error err;
        madrip_status st =
            from && to ? madrip_mp4_copy_tags(from, argv[3], to, argv[1], &err)
                       : MADRIP_ERR_OPEN;
        if (from)
            fclose(from);
        if (to && fclose(to) != 0 && st == MADRIP_OK)
            st = MADRIP_ERR_WRITE;
        if (st != MADRIP_OK)
            fprintf(stderr, "%s\n",
                    from && to ? err.message : "cannot open the files");
        return st == MADRIP_OK ? 0 : st == MADRIP_ERR_PARSE ? 3 : 1;
    }
    madrip_tags *tags = madrip_tags_new(NULL);
    unsigned char *image = NULL;
    madrip_picture picture = {0};
    int status = 1;
    for (int i = 2; tags && i < argc; i++) {
        if (strcmp(argv[i], "--tags") == 0 && i + 1 < argc) {
            size_t n;
            char *text = (char *)read_all(argv[++i], &n);
            if (!text) {
                perror(argv[i]);
                goto out;
            }
            text[n] = '\0';
            for (char *line = strtok(text, "\n"); line;
                 line = strtok(NULL, "\n")) {
                char *eq = strchr(line, '=');
                if (!eq)
                    continue;
                *eq = '\0';
                if (madrip_tags_add(tags, line, eq + 1, NULL) != MADRIP_OK) {
                    fprintf(stderr, "bad tag: %s\n", line);
                    free(text);
                    goto out;
                }
            }
            free(text);
            continue;
        }
        if (strcmp(argv[i], "--cover") == 0 && i + 1 < argc) {
            image = read_all(argv[++i], &picture.size);
            picture.data = image;
            picture.mime =
                image && picture.size > 4 && memcmp(image + 1, "PNG", 3) == 0
                    ? "image/png"
                    : "image/jpeg";
            continue;
        }
        char *eq = strchr(argv[i], '=');
        if (!eq) {
            fprintf(stderr, "not KEY=VALUE: %s\n", argv[i]);
            goto out;
        }
        *eq = '\0';
        if (madrip_tags_add(tags, argv[i], eq + 1, NULL) != MADRIP_OK) {
            fprintf(stderr, "bad tag: %s\n", argv[i]);
            goto out;
        }
    }
    FILE *f = madrip_fopen(argv[1], "r+b");
    if (!tags || !f) {
        perror(argv[1]);
        goto out;
    }
    madrip_error err;
    madrip_status st =
        madrip_mp4_write_tags(f, argv[1], tags, image ? &picture : NULL, &err);
    if (fclose(f) != 0 && st == MADRIP_OK) {
        perror(argv[1]);
        goto out;
    }
    if (st != MADRIP_OK) {
        fprintf(stderr, "%s\n", err.message);
        status = st == MADRIP_ERR_PARSE ? 3 : 1;
        goto out;
    }
    status = 0;
out:
    madrip_tags_free(tags);
    free(image);
    return status;
}
