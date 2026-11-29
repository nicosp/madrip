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
#define _POSIX_C_SOURCE 200809L /* fileno, isatty, mkdir */
#endif

#include <errno.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <direct.h>
#include <fcntl.h>
#include <io.h>
#define isatty _isatty
#define fileno _fileno
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <madrip/madrip.h>

enum { EXIT_USAGE = 2, EXIT_INEXACT = 3 };

#define MAX_FORMATS 8
#define MAX_SETTINGS 32

struct options {
    const char *device;
    const char *tracks;
    const char *output;
    const char *formats;
    const char *settings[MAX_SETTINGS]; /* -O FORMAT:NAME=VALUE */
    int setting_count;
    madrip_tags *tags;                  /* -T KEY=VALUE */
    int paranoia;
    int retries;
    bool replaygain;
    bool true_peak;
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
        "  formats         list the output formats and their options\n"
        "\n"
        "Options:\n"
        "  -d, --device DEV      drive or disc image (.cue, .bin, .toc, .nrg);\n"
        "                        the default drive if not given\n"
        "  -t, --tracks LIST     tracks to rip, such as 1,3-5 (default: all\n"
        "                        audio tracks)\n"
        "  -f, --format LIST     formats to write, all at once, such as\n"
        "                        flac,wav (default: flac); pcm is the audio\n"
        "                        exactly as read\n"
        "  -O, --option F:N=V    set format F's option N to V, such as\n"
        "                        flac:compression-level=5\n"
        "  -o, --output DIR      directory for the files (default: .), with a\n"
        "                        subdirectory per format when there are\n"
        "                        several; - writes one format to standard\n"
        "                        output\n"
        "  -T, --tag KEY=VALUE   tag every track, such as ARTIST=Someone\n"
        "  -p, --paranoia LEVEL  off, overlap or full (default: full for\n"
        "                        drives, off for images)\n"
        "  -r, --retries N       retries of a bad sector (default: 20)\n"
        "      --no-replaygain   do not measure or tag ReplayGain\n"
        "      --peak KIND       true (default) or sample: the ReplayGain\n"
        "                        peak to tag\n"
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

static int cmd_formats(void)
{
    const madrip_encoder_info *e;
    for (size_t i = 0; (e = madrip_encoder_get(i)); i++) {
        printf("%-6s %s%s\n", e->name, e->description,
               e->tags ? "" : " (no tags)");
        const char *line = e->options;
        while (line && *line) {
            const char *end = strchr(line, '\n');
            int n = end ? (int)(end - line) : (int)strlen(line);
            printf("         %.*s\n", n, line);
            line = end ? end + 1 : NULL;
        }
    }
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

static int make_dir(const char *path)
{
#ifdef _WIN32
    int r = _mkdir(path);
#else
    int r = mkdir(path, 0777);
#endif
    return r == 0 || errno == EEXIST ? 0 : -1;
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

/* What is kept of each track ripped, for the album's ReplayGain. */
struct ripped {
    int number;
    madrip_tags *tags;
    char *paths[MAX_FORMATS];
};

struct rip {
    const struct options *o;
    madrip_drive *drive;
    madrip_toc toc;
    madrip_output *outputs[MAX_FORMATS];
    char dirs[MAX_FORMATS][4096];
    size_t output_count;
    bool to_stdout;
    madrip_replaygain *rg;
    struct ripped ripped[MADRIP_MAX_TRACKS];
    int ripped_count;
    int first_audio, last_audio, audio_count;
};

static int setup_outputs(struct rip *r)
{
    const struct options *o = r->o;
    madrip_error err;
    const char *p = o->formats ? o->formats : "flac";

    while (*p) {
        const char *end = strchr(p, ',');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char name[32];
        if (n == 0 || n >= sizeof(name) || r->output_count == MAX_FORMATS) {
            fprintf(stderr, "madrip: bad format list \"%s\"\n", o->formats);
            return EXIT_USAGE;
        }
        memcpy(name, p, n);
        name[n] = '\0';
        for (size_t i = 0; i < r->output_count; i++) {
            if (strcmp(madrip_output_encoder(r->outputs[i])->name, name) == 0) {
                fprintf(stderr, "madrip: %s is listed twice\n", name);
                return EXIT_USAGE;
            }
        }
        if (madrip_output_new(name, &r->outputs[r->output_count], &err) !=
            MADRIP_OK) {
            fprintf(stderr, "madrip: %s (madrip formats lists them)\n",
                    err.message);
            return EXIT_USAGE;
        }
        r->output_count++;
        p = end ? end + 1 : p + n;
    }

    /* -O FORMAT:NAME=VALUE */
    for (int i = 0; i < o->setting_count; i++) {
        const char *s = o->settings[i];
        const char *colon = strchr(s, ':'), *eq = strchr(s, '=');
        if (!colon || !eq || eq < colon || colon == s || eq == colon + 1) {
            fprintf(stderr, "madrip: -O takes FORMAT:NAME=VALUE, not \"%s\"\n",
                    s);
            return EXIT_USAGE;
        }
        char format[32], name[64];
        size_t fn = (size_t)(colon - s), nn = (size_t)(eq - colon - 1);
        if (fn >= sizeof(format) || nn >= sizeof(name)) {
            fprintf(stderr, "madrip: bad option \"%s\"\n", s);
            return EXIT_USAGE;
        }
        memcpy(format, s, fn);
        format[fn] = '\0';
        memcpy(name, colon + 1, nn);
        name[nn] = '\0';
        madrip_output *out = NULL;
        for (size_t k = 0; k < r->output_count; k++)
            if (strcmp(madrip_output_encoder(r->outputs[k])->name, format) == 0)
                out = r->outputs[k];
        if (!out) {
            fprintf(stderr, "madrip: -O %s: %s is not among the formats "
                            "written\n", s, format);
            return EXIT_USAGE;
        }
        if (madrip_output_set_option(out, name, eq + 1, &err) != MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            return EXIT_USAGE;
        }
    }

    r->to_stdout = o->output && strcmp(o->output, "-") == 0;
    if (r->to_stdout && r->output_count > 1) {
        fprintf(stderr, "madrip: standard output takes one format\n");
        return EXIT_USAGE;
    }

    /* One directory, or one per format. */
    const char *base = o->output && !r->to_stdout ? o->output : ".";
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        const char *name = madrip_output_encoder(r->outputs[i])->name;
        if (r->output_count == 1)
            snprintf(r->dirs[i], sizeof(r->dirs[i]), "%s", base);
        else
            snprintf(r->dirs[i], sizeof(r->dirs[i]), "%s/%s", base, name);
        if (make_dir(base) != 0 || make_dir(r->dirs[i]) != 0) {
            fprintf(stderr, "madrip: %s: %s\n", r->dirs[i], strerror(errno));
            return EXIT_FAILURE;
        }
    }
    return EXIT_SUCCESS;
}

/* The tags every track gets from the disc and the command line. */
static madrip_tags *track_tags(const struct rip *r, const madrip_track *t)
{
    madrip_tags *tags = madrip_tags_new();
    if (!tags)
        return NULL;
    char number[16], total[16];
    snprintf(number, sizeof(number), "%d", t->number);
    snprintf(total, sizeof(total), "%d", r->audio_count);
    bool ok = madrip_tags_set(tags, "TRACKNUMBER", number) &&
              madrip_tags_set(tags, "TRACKTOTAL", total);
    if (ok && t->isrc[0])
        ok = madrip_tags_set(tags, "ISRC", t->isrc);
    /* The MCN is the release's UPC/EAN barcode. */
    if (ok && r->toc.mcn[0])
        ok = madrip_tags_set(tags, "BARCODE", r->toc.mcn);
    if (ok && r->o->tags)
        ok = madrip_tags_merge(tags, r->o->tags);
    if (!ok) {
        madrip_tags_free(tags);
        return NULL;
    }
    return tags;
}

static void update_tags(struct rip *r, struct ripped *t)
{
    for (size_t i = 0; i < r->output_count && !r->to_stdout; i++) {
        madrip_error err;
        if (madrip_output_update_tags(r->outputs[i], t->paths[i], t->tags,
                                      &err) != MADRIP_OK)
            fprintf(stderr, "madrip: %s\n", err.message);
    }
}

/* Rip one track; EXIT_INEXACT if paranoia skipped sectors. */
static int rip_track(struct rip *r, int n, struct progress *progress)
{
    const struct options *o = r->o;
    const madrip_track *t = madrip_toc_track(&r->toc, n);
    struct ripped *done = &r->ripped[r->ripped_count];
    madrip_error err;

    memset(done, 0, sizeof(*done));
    done->number = n;
    if (!(done->tags = track_tags(r, t))) {
        fprintf(stderr, "madrip: out of memory\n");
        return EXIT_FAILURE;
    }
    r->ripped_count++; /* from here on, cmd_rip frees it */

    const char *paths[MAX_FORMATS];
    for (size_t i = 0; i < r->output_count; i++) {
        char path[4096 + 32] = "-";
        if (!r->to_stdout)
            snprintf(path, sizeof(path), "%s/track%02d.%s", r->dirs[i], n,
                     madrip_output_encoder(r->outputs[i])->extension);
        if (!(done->paths[i] = malloc(strlen(path) + 1))) {
            fprintf(stderr, "madrip: out of memory\n");
            return EXIT_FAILURE;
        }
        strcpy(done->paths[i], path);
        paths[i] = done->paths[i];
    }

    uint64_t frames = (uint64_t)t->length * MADRIP_FRAMES_PER_SECTOR;
    madrip_writer *writer;
    if (madrip_writer_open(&writer, r->output_count, r->outputs, paths,
                           done->tags, frames, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: track %d: %s\n", n, err.message);
        return EXIT_FAILURE;
    }

    madrip_checksum checksum;
    madrip_checksum_init(&checksum, frames, n == r->first_audio,
                         n == r->last_audio);

    madrip_tee tee = {0};
    madrip_tee_add(&tee, madrip_writer_sink, writer);
    madrip_tee_add(&tee, madrip_checksum_sink, &checksum);
    if (r->rg) {
        if (madrip_replaygain_start_track(r->rg, &err) != MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            madrip_writer_abort(writer);
            return EXIT_FAILURE;
        }
        madrip_tee_add(&tee, madrip_replaygain_sink, r->rg);
    }

    madrip_read_stats stats;
    madrip_read_options ro;
    madrip_read_options_init(&ro);
    ro.paranoia = o->paranoia;
    ro.max_retries = o->retries;
    ro.sink = madrip_tee_sink;
    ro.sink_opaque = &tee;
    ro.progress = show_progress;
    ro.progress_opaque = progress;
    ro.stats = &stats;

    progress->track = n;
    progress->last_percent = -1;
    madrip_status st = madrip_read_track(r->drive, &r->toc, n, &ro, &err);
    if (progress->show)
        fprintf(stderr, "\r");

    if (st == MADRIP_ERR_SINK) {
        /* The writer's own error says more; the analysers do not fail. */
        madrip_writer_error(writer, &err);
    }
    if (st != MADRIP_OK) {
        fprintf(stderr, "madrip: track %d: %s\n", n, err.message);
        madrip_writer_abort(writer);
        return st == MADRIP_ERR_CANCELLED ? 130 : EXIT_FAILURE;
    }
    if (madrip_writer_finish(writer, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: track %d: %s\n", n, err.message);
        return EXIT_FAILURE;
    }

    madrip_checksums sums;
    madrip_checksum_result(&checksum, &sums);
    madrip_gain gain = {0};
    if (r->rg && madrip_replaygain_end_track(r->rg, &gain, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        return EXIT_FAILURE;
    }
    if (r->rg) {
        madrip_gain_to_tags(&gain, false, o->true_peak, done->tags);
        update_tags(r, done);
    }

    if (!o->quiet) {
        fprintf(stderr, "Track %02d: %d sectors", n, stats.sectors);
        if (stats.read_errors || stats.fixups || stats.drift)
            fprintf(stderr, ", %u read errors, %u fixups, %u drift",
                    stats.read_errors, stats.fixups, stats.drift);
        fprintf(stderr, "%s\n", stats.skips ? "" : ", ok");
        fprintf(stderr, "          AccurateRip v1 %08X  v2 %08X  CRC32 %08X\n",
                sums.accuraterip_v1, sums.accuraterip_v2, sums.crc32);
        if (r->rg && gain.valid)
            fprintf(stderr, "          ReplayGain %+.2f dB, peak %.6f "
                            "(true peak %.6f), %.2f LUFS\n",
                    gain.gain, gain.peak, gain.true_peak, gain.loudness);
        else if (r->rg)
            fprintf(stderr, "          ReplayGain: silence, no gain\n");
    }
    if (stats.skips) {
        fprintf(stderr, "madrip: track %d: %u sectors could not be read back "
                        "the same and were skipped: the rip is not exact\n",
                n, stats.skips);
        return EXIT_INEXACT;
    }
    return EXIT_SUCCESS;
}

static int cmd_rip(const struct options *o)
{
    static struct rip rip;
    struct rip *r = &rip;
    memset(r, 0, sizeof(*r));
    r->o = o;

    int ret = setup_outputs(r);
    if (ret == EXIT_SUCCESS)
        ret = open_drive(o, &r->drive);

    madrip_error err;
    if (ret == EXIT_SUCCESS &&
        madrip_read_toc(r->drive, &r->toc, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        ret = EXIT_FAILURE;
    }

    bool selected[MADRIP_MAX_TRACKS + 1] = {false};
    for (int i = 0; ret == EXIT_SUCCESS && i < r->toc.track_count; i++) {
        const madrip_track *t = &r->toc.tracks[i];
        if (!t->audio)
            continue;
        if (!r->first_audio)
            r->first_audio = t->number;
        r->last_audio = t->number;
        r->audio_count++;
        selected[t->number] = !o->tracks;
    }
    if (ret == EXIT_SUCCESS && o->tracks) {
        if (!parse_tracks(o->tracks, selected)) {
            fprintf(stderr, "madrip: bad track list \"%s\"\n", o->tracks);
            ret = EXIT_USAGE;
        }
        for (int n = 1; ret == EXIT_SUCCESS && n <= MADRIP_MAX_TRACKS; n++) {
            const madrip_track *t = madrip_toc_track(&r->toc, n);
            if (selected[n] && (!t || !t->audio)) {
                fprintf(stderr, "madrip: track %d is %s\n", n,
                        t ? "a data track" : "not on the disc");
                ret = EXIT_USAGE;
            }
        }
    }
    int count = 0;
    for (int n = 1; n <= MADRIP_MAX_TRACKS; n++)
        count += selected[n];
    if (ret == EXIT_SUCCESS && r->to_stdout && count > 1 &&
        strcmp(madrip_output_encoder(r->outputs[0])->name, "pcm") != 0) {
        fprintf(stderr, "madrip: standard output takes one %s track; choose "
                        "one with -t, or use -f pcm\n",
                madrip_output_encoder(r->outputs[0])->name);
        ret = EXIT_USAGE;
    }
    if (ret == EXIT_SUCCESS && r->audio_count == 0) {
        fprintf(stderr, "madrip: no audio tracks to rip\n");
        ret = EXIT_FAILURE;
    }

    if (ret == EXIT_SUCCESS && o->replaygain &&
        madrip_replaygain_new(&r->rg, &err) != MADRIP_OK) {
        fprintf(stderr, "madrip: %s\n", err.message);
        ret = EXIT_FAILURE;
    }
    if (ret == EXIT_SUCCESS && r->to_stdout) {
#ifdef _WIN32
        _setmode(_fileno(stdout), _O_BINARY);
#endif
        if (r->rg && !o->quiet)
            fprintf(stderr, "madrip: standard output cannot be tagged "
                            "afterwards: the ReplayGain is only shown\n");
    }

    struct progress progress = {0};
    progress.show = !o->quiet && isatty(fileno(stderr));

    bool inexact = false;
    for (int n = 1; ret == EXIT_SUCCESS && n <= MADRIP_MAX_TRACKS; n++) {
        if (!selected[n])
            continue;
        int r2 = rip_track(r, n, &progress);
        if (r2 == EXIT_INEXACT)
            inexact = true;
        else
            ret = r2;
    }

    /* Album gain: over every track ripped, so with -t it covers only
     * those. */
    if (ret == EXIT_SUCCESS && r->rg && r->ripped_count) {
        madrip_gain album;
        if (madrip_replaygain_album(r->rg, &album, &err) != MADRIP_OK) {
            fprintf(stderr, "madrip: %s\n", err.message);
            ret = EXIT_FAILURE;
        } else {
            for (int i = 0; i < r->ripped_count; i++) {
                madrip_gain_to_tags(&album, true, o->true_peak,
                                    r->ripped[i].tags);
                update_tags(r, &r->ripped[i]);
            }
            if (!o->quiet && album.valid)
                fprintf(stderr, "Album: ReplayGain %+.2f dB, peak %.6f "
                                "(true peak %.6f), %.2f LUFS\n",
                        album.gain, album.peak, album.true_peak,
                        album.loudness);
        }
    }

    for (int i = 0; i < r->ripped_count; i++) {
        madrip_tags_free(r->ripped[i].tags);
        for (size_t k = 0; k < MAX_FORMATS; k++)
            free(r->ripped[i].paths[k]);
    }
    for (size_t i = 0; i < r->output_count; i++)
        madrip_output_free(r->outputs[i]);
    madrip_replaygain_free(r->rg);
    madrip_drive_close(r->drive);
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
    if ((!s || strcmp(a, s) != 0) && strcmp(a, l) != 0)
        return false;
    if (*i + 1 >= argc) {
        fprintf(stderr, "madrip: %s needs a value\n", a);
        exit(EXIT_USAGE);
    }
    *value = argv[++*i];
    return true;
}

static int run(int argc, char **argv, struct options *o)
{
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
            o->quiet = true;
        } else if (strcmp(a, "-v") == 0 || strcmp(a, "--verbose") == 0) {
            o->verbose++;
        } else if (strcmp(a, "-vv") == 0) {
            o->verbose += 2;
        } else if (strcmp(a, "--no-replaygain") == 0) {
            o->replaygain = false;
        } else if (take(argc, argv, &i, NULL, "--peak", &v)) {
            if (strcmp(v, "true") == 0 || strcmp(v, "sample") == 0) {
                o->true_peak = strcmp(v, "true") == 0;
            } else {
                fprintf(stderr, "madrip: --peak is true or sample\n");
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-d", "--device", &v)) {
            o->device = v;
        } else if (take(argc, argv, &i, "-t", "--tracks", &v)) {
            o->tracks = v;
        } else if (take(argc, argv, &i, "-o", "--output", &v)) {
            o->output = v;
        } else if (take(argc, argv, &i, "-f", "--format", &v)) {
            o->formats = v;
        } else if (take(argc, argv, &i, "-O", "--option", &v)) {
            if (o->setting_count == MAX_SETTINGS) {
                fprintf(stderr, "madrip: too many -O\n");
                return EXIT_USAGE;
            }
            o->settings[o->setting_count++] = v;
        } else if (take(argc, argv, &i, "-T", "--tag", &v)) {
            const char *eq = strchr(v, '=');
            char key[128];
            size_t n = eq ? (size_t)(eq - v) : 0;
            if (!eq || n == 0 || n >= sizeof(key)) {
                fprintf(stderr, "madrip: -T takes KEY=VALUE, not \"%s\"\n", v);
                return EXIT_USAGE;
            }
            memcpy(key, v, n);
            key[n] = '\0';
            if (!madrip_tags_add(o->tags, key, eq + 1)) {
                fprintf(stderr, "madrip: bad tag \"%s\"\n", v);
                return EXIT_USAGE;
            }
        } else if (take(argc, argv, &i, "-p", "--paranoia", &v)) {
            if (!parse_level(v, &o->paranoia)) {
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
            o->retries = (int)n;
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

    log_verbosity = o->verbose;
    madrip_set_log_handler(log_message, NULL);

    signal(SIGINT, on_signal);
#ifdef SIGTERM
    signal(SIGTERM, on_signal);
#endif

    if (strcmp(command, "drives") == 0)
        return cmd_drives();
    if (strcmp(command, "formats") == 0)
        return cmd_formats();
    if (strcmp(command, "toc") == 0)
        return cmd_toc(o);
    if (strcmp(command, "rip") == 0)
        return cmd_rip(o);

    fprintf(stderr, "madrip: unknown command \"%s\"\n", command);
    usage(stderr);
    return EXIT_USAGE;
}

int main(int argc, char **argv)
{
    struct options o = {0};
    o.paranoia = -1;
    o.replaygain = true;
    o.true_peak = true;
    if (!(o.tags = madrip_tags_new())) {
        fprintf(stderr, "madrip: out of memory\n");
        return EXIT_FAILURE;
    }
    int ret = run(argc, argv, &o);
    madrip_tags_free(o.tags);
    return ret;
}
