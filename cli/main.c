/*
 * This file is part of madrip.
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * madrip is free software: you can redistribute it and/or modify it under
 * the terms of the GNU General Public License as published by the Free
 * Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * madrip is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
 * for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with madrip.  If not, see <https://www.gnu.org/licenses/>.
 */

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L /* fileno, isatty */
#endif

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <unistd.h>
#endif

#include <madrip/madrip.h>

enum { EXIT_USAGE = 2, EXIT_INEXACT = 3 };

enum format { FORMAT_PCM, FORMAT_WAV };

struct options {
    const char *device;
    const char *tracks;
    const char *output;
    enum format format;
    int paranoia;
    int retries;
    bool quiet;
    int verbose;
};

static volatile sig_atomic_t interrupted;

static void on_signal(int sig)
{
    (void)sig;
    interrupted = 1;
}

static int log_verbosity;

static void log_message(void *opaque, madrip_log_level level,
                        const char *message)
{
    (void)opaque;
    static const char *const names[] = {"debug", "info", "warning", "error"};
    int threshold = log_verbosity >= 2   ? MADRIP_LOG_DEBUG
                    : log_verbosity == 1 ? MADRIP_LOG_INFO
                                         : MADRIP_LOG_WARNING;
    if ((int)level < threshold)
        return;
    size_t n = strlen(message);
    fprintf(stderr, "madrip: %s: %s%s", names[level], message,
            n && message[n - 1] == '\n' ? "" : "\n");
}

static void usage(FILE *f)
{
    fprintf(f,
        "Usage: madrip [OPTIONS] COMMAND\n"
        "\n"
        "Commands:\n"
        "  drives          list the CD drives\n"
        "  toc             print the disc's table of contents\n"
        "  rip             read audio tracks to files\n"
        "\n"
        "Options:\n"
        "  -d, --device DEV      drive or disc image (.cue, .bin, .toc, .nrg);\n"
        "                        the default drive if not given\n"
        "  -t, --tracks LIST     tracks to rip, such as 1,3-5 (default: all\n"
        "                        audio tracks)\n"
        "  -f, --format FMT      pcm (raw 16-bit little-endian stereo, the\n"
        "                        audio exactly as read) or wav (default)\n"
        "  -o, --output DIR      directory for the files (default: .), or -\n"
        "                        to write the audio to standard output\n"
        "  -p, --paranoia LEVEL  off, overlap or full (default: full for\n"
        "                        drives, off for images)\n"
        "  -r, --retries N       retries of a bad sector (default: 20)\n"
        "  -q, --quiet           no progress\n"
        "  -v, --verbose         more messages; twice for debugging\n"
        "  -h, --help            this help\n"
        "  -V, --version         the version\n");
}

/* --------------------------------------------------------------------- */

static void print_duration(int32_t sectors)
{
    int32_t s = sectors / MADRIP_SECTORS_PER_SECOND;
    printf("%02d:%02d.%02d", s / 60, s % 60,
           sectors % MADRIP_SECTORS_PER_SECOND);
}

static int open_drive(const struct options *o, madrip_drive **drive)
{
    madrip_error err;
    if (madrip_drive_open(o->device, drive, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}

static int cmd_drives(void)
{
    char **devices;
    madrip_error err;
    if (madrip_list_devices(&devices, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    if (!devices[0])
        fprintf(stderr, "madrip: no CD drives found\n");
    for (char **d = devices; *d; d++) {
        madrip_drive *drive;
        madrip_drive_info info;
        printf("%s", *d);
        if (madrip_drive_open(*d, &drive, NULL) == MADRIP_OK) {
            if (madrip_drive_get_info(drive, &info, NULL) == MADRIP_OK &&
                info.vendor[0])
                printf("\t%s %s %s", info.vendor, info.model, info.revision);
            madrip_drive_close(drive);
        }
        printf("\n");
    }
    madrip_device_list_free(devices);
    return EXIT_SUCCESS;
}

static int cmd_toc(const struct options *o)
{
    madrip_drive *drive;
    int ret = open_drive(o, &drive);
    if (ret != EXIT_SUCCESS)
        return ret;

    madrip_error err;
    madrip_toc toc;
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        madrip_drive_close(drive);
        return EXIT_FAILURE;
    }

    madrip_drive_info info;
    printf("%s: %s", madrip_drive_is_image(drive) ? "Image" : "Drive",
           madrip_drive_device(drive));
    if (madrip_drive_get_info(drive, &info, NULL) == MADRIP_OK &&
        info.vendor[0])
        printf(" (%s %s %s)", info.vendor, info.model, info.revision);
    printf("\n");
    if (toc.mcn[0])
        printf("MCN: %s\n", toc.mcn);

    printf("\nTrack  Start   Length  Duration  Type   Flags     ISRC\n");
    for (int i = 0; i < toc.track_count; i++) {
        const madrip_track *t = &toc.tracks[i];
        printf("%5d  %6d  %6d  ", t->number, t->start, t->length);
        print_duration(t->length);
        printf("  %-5s  %-3s %-4s  %s\n", t->audio ? "audio" : "data",
               t->preemphasis ? "pre" : "-", t->copy_permitted ? "copy" : "-",
               t->isrc);
    }
    printf("Lead-out %6d          ", toc.leadout);
    print_duration(toc.leadout);
    printf("\n");

    madrip_drive_close(drive);
    return EXIT_SUCCESS;
}

/* --------------------------------------------------------------------- */

/* Parse "1,3-5" into @selected[1..99]. */
static bool parse_tracks(const char *list, bool selected[MADRIP_MAX_TRACKS + 1])
{
    const char *p = list;
    while (*p) {
        char *end;
        long a = strtol(p, &end, 10), b = a;
        if (end == p)
            return false;
        p = end;
        if (*p == '-') {
            b = strtol(++p, &end, 10);
            if (end == p)
                return false;
            p = end;
        }
        if (a < 1 || b > MADRIP_MAX_TRACKS || a > b)
            return false;
        for (long n = a; n <= b; n++)
            selected[n] = true;
        if (*p == ',')
            p++;
        else if (*p)
            return false;
    }
    return true;
}

static void put_le16(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
}

static void put_le32(unsigned char *p, uint32_t v)
{
    put_le16(p, v);
    put_le16(p + 2, v >> 16);
}

static bool write_wav_header(FILE *f, uint32_t data_bytes)
{
    unsigned char h[44];
    const uint32_t block = MADRIP_CHANNELS * MADRIP_BITS_PER_SAMPLE / 8;
    memcpy(h, "RIFF", 4);
    put_le32(h + 4, 36 + data_bytes);
    memcpy(h + 8, "WAVEfmt ", 8);
    put_le32(h + 16, 16);
    put_le16(h + 20, 1); /* PCM */
    put_le16(h + 22, MADRIP_CHANNELS);
    put_le32(h + 24, MADRIP_SAMPLE_RATE);
    put_le32(h + 28, MADRIP_SAMPLE_RATE * block);
    put_le16(h + 32, block);
    put_le16(h + 34, MADRIP_BITS_PER_SAMPLE);
    memcpy(h + 36, "data", 4);
    put_le32(h + 40, data_bytes);
    return fwrite(h, sizeof(h), 1, f) == 1;
}

struct sink {
    FILE *file;
    bool big_endian_host;
    int16_t swapped[MADRIP_FRAMES_PER_SECTOR * MADRIP_CHANNELS];
};

/* The library hands over host-order samples; the files are little-endian,
 * as the disc is. */
static int write_pcm(void *opaque, const int16_t *samples, size_t frames)
{
    struct sink *s = opaque;
    size_t n = frames * MADRIP_CHANNELS;
    if (s->big_endian_host) {
        if (n > sizeof(s->swapped) / sizeof(s->swapped[0]))
            return -1;
        for (size_t i = 0; i < n; i++) {
            uint16_t v = (uint16_t)samples[i];
            s->swapped[i] = (int16_t)(uint16_t)((v >> 8) | (v << 8));
        }
        samples = s->swapped;
    }
    return fwrite(samples, sizeof(int16_t), n, s->file) == n ? 0 : -1;
}

struct progress {
    int track;
    bool show;
    int last_percent;
};

static bool show_progress(void *opaque, int32_t done, int32_t total)
{
    struct progress *p = opaque;
    if (p->show) {
        int percent = (int)((int64_t)done * 100 / total);
        if (percent != p->last_percent) {
            fprintf(stderr, "\rTrack %02d: %3d%%", p->track, percent);
            p->last_percent = percent;
        }
    }
    return !interrupted;
}

static int cmd_rip(const struct options *o)
{
    bool to_stdout = o->output && strcmp(o->output, "-") == 0;
    const char *dir = o->output && !to_stdout ? o->output : ".";

    madrip_drive *drive;
    int ret = open_drive(o, &drive);
    if (ret != EXIT_SUCCESS)
        return ret;

    madrip_error err;
    madrip_toc toc;
    if (madrip_read_toc(drive, &toc, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        madrip_drive_close(drive);
        return EXIT_FAILURE;
    }

    bool selected[MADRIP_MAX_TRACKS + 1] = {false};
    if (o->tracks) {
        if (!parse_tracks(o->tracks, selected)) {
            fprintf(stderr, "madrip: bad track list \"%s\"\n", o->tracks);
            madrip_drive_close(drive);
            return EXIT_USAGE;
        }
        for (int n = 1; n <= MADRIP_MAX_TRACKS; n++) {
            const madrip_track *t = madrip_toc_track(&toc, n);
            if (selected[n] && (!t || !t->audio)) {
                fprintf(stderr, "madrip: track %d is %s\n", n,
                        t ? "a data track" : "not on the disc");
                madrip_drive_close(drive);
                return EXIT_USAGE;
            }
        }
    } else {
        for (int i = 0; i < toc.track_count; i++)
            selected[toc.tracks[i].number] = toc.tracks[i].audio;
    }

    int count = 0;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++)
        count += selected[n];
    if (count == 0) {
        fprintf(stderr, "madrip: no audio tracks to rip\n");
        madrip_drive_close(drive);
        return EXIT_FAILURE;
    }
    if (to_stdout && o->format == FORMAT_WAV && count > 1) {
        fprintf(stderr, "madrip: standard output takes one WAV track; "
                        "choose one with -t, or use -f pcm\n");
        madrip_drive_close(drive);
        return EXIT_USAGE;
    }
    if (to_stdout) {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
    }

    static struct sink sink;
    const uint16_t one = 1;
    sink.big_endian_host = *(const uint8_t *)&one == 0;

    struct progress progress = {0};
    progress.show = !o->quiet && isatty(fileno(stderr));

    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.paranoia = o->paranoia;
    ro.max_retries = o->retries;
    ro.sink = write_pcm;
    ro.sink_opaque = &sink;
    ro.progress = show_progress;
    ro.progress_opaque = &progress;

    ret = EXIT_SUCCESS;
    bool inexact = false;
    for (int n = 1; n <= MADRIP_MAX_TRACKS && ret == EXIT_SUCCESS; n++) {
        if (!selected[n])
            continue;
        const madrip_track *t = madrip_toc_track(&toc, n);
        char path[4096] = "-";

        if (to_stdout) {
            sink.file = stdout;
        } else {
            snprintf(path, sizeof(path), "%s/track%02d.%s", dir, n,
                     o->format == FORMAT_WAV ? "wav" : "pcm");
            if (!(sink.file = fopen(path, "wb"))) {
                fprintf(stderr, "madrip: %s: %s\n", path, strerror(errno));
                ret = EXIT_FAILURE;
                break;
            }
        }

        if (o->format == FORMAT_WAV &&
            !write_wav_header(sink.file,
                              (uint32_t)t->length * MADRIP_SECTOR_BYTES)) {
            fprintf(stderr, "madrip: %s: cannot write\n", path);
            ret = EXIT_FAILURE;
        }

        madrip_read_stats stats;
        ro.stats = &stats;
        progress.track = n;
        progress.last_percent = -1;
        madrip_status st = ret == EXIT_SUCCESS
            ? madrip_read_track(drive, &toc, n, &ro, &err)
            : MADRIP_ERR_SINK;
        if (progress.show)
            fprintf(stderr, "\r");

        if (!to_stdout && fclose(sink.file) != 0 && st == MADRIP_OK) {
            fprintf(stderr, "madrip: %s: %s\n", path, strerror(errno));
            st = MADRIP_ERR_SINK;
        }
        if (to_stdout && fflush(stdout) != 0 && st == MADRIP_OK)
            st = MADRIP_ERR_SINK;

        if (st != MADRIP_OK) {
            if (ret == EXIT_SUCCESS)
                fprintf(stderr, "madrip: track %d: %s\n", n,
                        st == MADRIP_ERR_SINK ? "cannot write the output"
                                              : err.message);
            if (!to_stdout)
                remove(path);
            ret = st == MADRIP_ERR_CANCELLED ? 130 : EXIT_FAILURE;
            break;
        }

        if (!o->quiet) {
            fprintf(stderr, "Track %02d: %d sectors", n, stats.sectors);
            if (stats.read_errors || stats.fixups || stats.drift)
                fprintf(stderr, ", %u read errors, %u fixups, %u drift",
                        stats.read_errors, stats.fixups, stats.drift);
            fprintf(stderr, "%s\n", stats.skips ? "" : ", ok");
        }
        if (stats.skips) {
            fprintf(stderr, "madrip: track %d: %u sectors could not be read "
                            "back the same and were skipped: the rip is not "
                            "exact\n", n, stats.skips);
            inexact = true;
        }
    }

    madrip_drive_close(drive);
    return ret == EXIT_SUCCESS && inexact ? EXIT_INEXACT : ret;
}

/* --------------------------------------------------------------------- */

static bool parse_level(const char *s, int *level)
{
    if (strcmp(s, "off") == 0)
        *level = MADRIP_PARANOIA_OFF;
    else if (strcmp(s, "overlap") == 0)
        *level = MADRIP_PARANOIA_OVERLAP;
    else if (strcmp(s, "full") == 0)
        *level = MADRIP_PARANOIA_FULL;
    else
        return false;
    return true;
}

/* Match argv[*i] against -s/--long, taking a value as the next argument
 * or after "=". */
static bool take(int argc, char **argv, int *i, const char *s,
                 const char *l, const char **value)
{
    const char *a = argv[*i];
    size_t n = strlen(l);
    if (strncmp(a, l, n) == 0 && a[n] == '=') {
        *value = a + n + 1;
        return true;
    }
    if (strcmp(a, s) != 0 && strcmp(a, l) != 0)
        return false;
    if (*i + 1 >= argc) {
        fprintf(stderr, "madrip: %s needs a value\n", a);
        exit(EXIT_USAGE);
    }
    *value = argv[++*i];
    return true;
}

int main(int argc, char **argv)
{
    struct options o = {0};
    o.format = FORMAT_WAV;
    o.paranoia = -1;
    const char *command = NULL;

    for (int i = 1; i < argc; i++) {
        const char *a = argv[i], *v;
        if (strcmp(a, "-h") == 0 || strcmp(a, "--help") == 0) {
            usage(stdout);
            return EXIT_SUCCESS;
        } else if (strcmp(a, "-V") == 0 || strcmp(a, "--version") == 0) {
            printf("madrip %s\n", madrip_version());
            return EXIT_SUCCESS;
        } else if (strcmp(a, "-q") == 0 || strcmp(a, "--quiet") == 0) {
            o.quiet = true;
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            o.verbose++;
        } else if (strcmp(a, "-vv") == 0) {
            o.verbose += 2;
        } else if (take(argc, argv, &i, "-d", "--device", &v)) {
            o.device = v;
        } else if (take(argc, argv, &i, "-t", "--tracks", &v)) {
            o.tracks = v;
        } else if (take(argc, argv, &i, "-o", "--output", &v)) {
            o.output = v;
        } else if (take(argc, argv, &i, "-f", "--format", &v)) {
            if (strcmp(v, "pcm") == 0) {
                o.format = FORMAT_PCM;
            } else if (strcmp(v, "wav") == 0) {
                o.format = FORMAT_WAV;
            } else {
                fprintf(stderr, "madrip: unknown format \"%s\"\n", v);
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-p", "--paranoia", &v)) {
            if (!parse_level(v, &o.paranoia)) {
                fprintf(stderr, "madrip: unknown paranoia level \"%s\"\n", v);
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-r", "--retries", &v)) {
            char *end;
            long n = strtol(v, &end, 10);
            if (*v == '\0' || *end || n < 1 || n > 1000) {
                fprintf(stderr, "madrip: bad retry count \"%s\"\n", v);
                return EXIT_USAGE;
            }
            o.retries = (int)n;
        } else if (a[0] == '-' && a[1]) {
            fprintf(stderr, "madrip: unknown option \"%s\"\n", a);
            usage(stderr);
            return EXIT_USAGE;
        } else if (!command) {
            command = a;
        } else {
            fprintf(stderr, "madrip: unexpected \"%s\"\n", a);
            return EXIT_USAGE;
        }
    }

    if (!command) {
        usage(stderr);
        return EXIT_USAGE;
    }

    log_verbosity = o.verbose;
    madrip_set_log_handler(log_message, NULL);

    signal(SIGINT, on_signal);
#ifdef SIGTERM
    signal(SIGTERM, on_signal);
#endif

    if (strcmp(command, "drives") == 0)
        return cmd_drives();
    if (strcmp(command, "toc") == 0)
        return cmd_toc(&o);
    if (strcmp(command, "rip") == 0)
        return cmd_rip(&o);

    fprintf(stderr, "madrip: unknown command \"%s\"\n", command);
    usage(stderr);
    return EXIT_USAGE;
}
