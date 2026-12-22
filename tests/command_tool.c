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
 *   command_tool spoil IN OUT
 *       As encode, then write over IN: a command that changes its input.
 *   command_tool flood BYTES
 *       Print BYTES on standard error, then copy standard input to
 *       standard output.
 *   command_tool late SECONDS FILE
 *       Wait, then make FILE.
 *   command_tool hang FILE
 *       Start itself, as late 3 FILE, and read nothing, for a minute.
 *   command_tool leave IN OUT
 *       Start itself, as late 20, with the standard output and error it
 *       has; then as encode, and end without waiting.
 *   command_tool ansi FILE IN OUT ARG...
 *       Write its ARGs to FILE, one a line, as a program that has its
 *       command line in the ANSI code page reads them (on Windows; else
 *       as they are), then as encode.
 *   command_tool files FILE IN OUT
 *       Write which descriptors but the standard ones it was given to
 *       FILE (Linux), then as encode.
 */

#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L /* fork(), nanosleep() */
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>
#else
#include <dirent.h>
#include <time.h>
#include <unistd.h>
#endif

static void wait_seconds(int s)
{
#ifdef _WIN32
    Sleep((DWORD)s * 1000);
#else
    struct timespec t = {s, 0};
    nanosleep(&t, NULL);
#endif
}

/* Itself again, as "late @seconds @file", not waited for. */
static void start_late(const char *self, const char *seconds, const char *file)
{
#ifdef _WIN32
    char line[1024];
    snprintf(line, sizeof(line), "\"%s\" late %s %s", self, seconds, file);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    if (CreateProcessA(NULL, line, NULL, NULL, TRUE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
#else
    if (fork() == 0) {
        execl(self, self, "late", seconds, file, (char *)NULL);
        _exit(127);
    }
#endif
}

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
    int rc =
        fwrite(head, 1, 12, out) == 12 && fwrite(pcm, 1, n, out) == n ? 0 : 5;
    free(pcm);
    if (out != stdout && fclose(out) != 0)
        rc = 5;
    if (in != stdin)
        fclose(in);
    return rc;
}

/* Its @i th argument as it was given, in UTF-8: on Windows from the wide
 * command line, which argv has only in the ANSI code page. */
static void put_arg(FILE *f, char **argv, int i)
{
#ifdef _WIN32
    int n = 0;
    wchar_t **w = CommandLineToArgvW(GetCommandLineW(), &n);
    if (w && i < n) {
        int len =
            WideCharToMultiByte(CP_UTF8, 0, w[i], -1, NULL, 0, NULL, NULL);
        char *u = len > 0 ? malloc((size_t)len) : NULL;
        if (u && WideCharToMultiByte(CP_UTF8, 0, w[i], -1, u, len, NULL,
                                     NULL) == len) {
            fprintf(f, "%s\n", u);
            free(u);
            LocalFree(w);
            return;
        }
        free(u);
    }
    if (w)
        LocalFree(w);
#endif
    fprintf(f, "%s\n", argv[i]);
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
                put_arg(f, argv, i);
            fclose(f);
        }
        return encode(argv[2], argv[3], true);
    }
    if (argc == 4 && strcmp(argv[1], "spoil") == 0) {
        int r = encode(argv[2], argv[3], true);
        FILE *f = r == 0 ? fopen(argv[2], "wb") : NULL;
        if (f) {
            fputs("spoilt", f);
            fclose(f);
        }
        return r;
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
    if (argc == 4 && strcmp(argv[1], "late") == 0) {
        wait_seconds(atoi(argv[2]));
        FILE *f = fopen(argv[3], "wb");
        if (f)
            fclose(f);
        return 0;
    }
    if (argc >= 3 && strcmp(argv[1], "hang") == 0) {
        start_late(argv[0], "3", argv[2]);
        wait_seconds(60);
        return 0;
    }
    if (argc == 4 && strcmp(argv[1], "leave") == 0) {
        start_late(argv[0], "20", "test-command-left.out");
        return encode(argv[2], argv[3], true);
    }
    if (argc >= 5 && strcmp(argv[1], "ansi") == 0) {
        FILE *f = fopen(argv[2], "wb");
        if (!f)
            return 2;
#ifdef _WIN32
        static wchar_t line[32768];
        int n = 0;
        MultiByteToWideChar(CP_ACP, 0, GetCommandLineA(), -1, line, 32768);
        wchar_t **w = CommandLineToArgvW(line, &n);
        for (int i = 5; w && i < n; i++) {
            char u[1024] = "";
            WideCharToMultiByte(CP_UTF8, 0, w[i], -1, u, (int)sizeof(u), NULL,
                                NULL);
            fprintf(f, "%s\n", u);
        }
        LocalFree(w);
#else
        for (int i = 5; i < argc; i++)
            fprintf(f, "%s\n", argv[i]);
#endif
        fclose(f);
        return encode(argv[3], argv[4], true);
    }
    if (argc == 5 && strcmp(argv[1], "files") == 0) {
        FILE *f = fopen(argv[2], "wb");
        if (!f)
            return 2;
#ifdef __linux__
        DIR *d = opendir("/proc/self/fd");
        for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
            int n = atoi(e->d_name);
            if (n > 2 && n != dirfd(d) && n != fileno(f))
                fprintf(f, "%d ", n);
        }
        if (d)
            closedir(d);
#endif
        fclose(f);
        return encode(argv[3], argv[4], true);
    }
    fprintf(stderr, "usage: command_tool encode|raw|spoil|fail|flood|late|"
                    "hang|leave|ansi|files ...\n");
    return 1;
}
