/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A program for test_command.c to run as a command format's encoder:
 *
 *   command_tool encode IN OUT [ARGS-FILE [ARG...]]
 *       Read a WAV file of CD audio from IN ("-": standard input), check
 *       its header, and write "CMDT", its frames (8 bytes, little-endian)
 *       and its samples to OUT ("-": standard output).  With ARGS-FILE,
 *       write the ARGs there first, one a line.
 *   command_tool raw IN OUT
 *       The same from raw samples, without a header.
 *   command_tool fail CODE MESSAGE [ARG...]
 *       Read standard input to its end, print MESSAGE on standard error,
 *       end with CODE.
 *   command_tool flood BYTES
 *       Print BYTES on standard error, then copy standard input to
 *       standard output.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

static FILE *open_in(const char *path)
{
    if (strcmp(path, "-") == 0)
        return stdin;
    return fopen(path, "rb");
}

static FILE *open_out(const char *path)
{
    if (strcmp(path, "-") == 0)
        return stdout;
    return fopen(path, "wb");
}

static uint32_t le32(const unsigned char *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 |
           (uint32_t)p[3] << 24;
}

static int encode(const char *in_path, const char *out_path, bool header)
{
    FILE *in = open_in(in_path), *out = open_out(out_path);
    if (!in || !out) {
        fprintf(stderr, "command_tool: cannot open %s or %s\n", in_path,
                out_path);
        return 2;
    }
    if (header) {
        unsigned char h[44];
        if (fread(h, 1, 44, in) != 44 || memcmp(h, "RIFF", 4) != 0 ||
            memcmp(h + 8, "WAVEfmt ", 8) != 0 || h[20] != 1 || h[22] != 2 ||
            le32(h + 24) != 44100 || h[34] != 16 ||
            memcmp(h + 36, "data", 4) != 0) {
            fprintf(stderr, "command_tool: not a WAV header of CD audio\n");
            return 3;
        }
    }
    /* The samples, kept: their count goes first. */
    size_t cap = 1 << 20, n = 0, got;
    unsigned char *pcm = malloc(cap);
    while (pcm && (got = fread(pcm + n, 1, cap - n, in)) > 0) {
        n += got;
        if (n == cap) {
            unsigned char *p = realloc(pcm, cap * 2);
            if (!p) {
                free(pcm);
                pcm = NULL;
                break;
            }
            pcm = p;
            cap *= 2;
        }
    }
    if (!pcm)
        return 4;
    uint64_t frames = n / 4;
    unsigned char head[12] = {'C', 'M', 'D', 'T'};
    for (int i = 0; i < 8; i++)
        head[4 + i] = (unsigned char)(frames >> (8 * i));
    int rc = fwrite(head, 1, 12, out) == 12 && fwrite(pcm, 1, n, out) == n
                 ? 0
                 : 5;
    free(pcm);
    if (out != stdout && fclose(out) != 0)
        rc = 5;
    if (in != stdin)
        fclose(in);
    return rc;
}

int main(int argc, char **argv)
{
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (argc >= 4 && strcmp(argv[1], "encode") == 0) {
        if (argc >= 5) {
            FILE *f = fopen(argv[4], "wb");
            if (!f)
                return 2;
            for (int i = 5; i < argc; i++)
                fprintf(f, "%s\n", argv[i]);
            fclose(f);
        }
        return encode(argv[2], argv[3], true);
    }
    if (argc == 4 && strcmp(argv[1], "raw") == 0)
        return encode(argv[2], argv[3], false);
    if (argc >= 4 && strcmp(argv[1], "fail") == 0) {
        char buf[4096];
        while (fread(buf, 1, sizeof(buf), stdin) > 0)
            ;
        fprintf(stderr, "working\n%s\n", argv[3]);
        return atoi(argv[2]);
    }
    if (argc == 3 && strcmp(argv[1], "flood") == 0) {
        long n = atol(argv[2]);
        for (long i = 0; i < n; i++)
            fputc(i % 64 == 63 ? '\n' : 'x', stderr);
        char buf[4096];
        size_t got;
        while ((got = fread(buf, 1, sizeof(buf), stdin)) > 0)
            fwrite(buf, 1, got, stdout);
        return 0;
    }
    fprintf(stderr, "usage: command_tool encode|raw|fail|flood ...\n");
    return 1;
}
